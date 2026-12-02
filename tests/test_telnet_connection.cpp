// SPDX-License-Identifier: GPL-3.0-or-later
// telnet::Connection, the I/O loop every session kind shares: negotiation
// to Ready, the two hooks, record framing both ways, the inbound bound.
#include <doctest/doctest.h>

#include "telnet/connection.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

using namespace em34xx;
using namespace em34xx::telnet;

namespace {

struct Wire {
    std::mutex mu;
    std::deque<uint8_t> to_client;
    std::vector<uint8_t> from_client;
};

class WireTransport : public Transport {
public:
    explicit WireTransport(Wire& w) : w_(w) {}
    bool connect(const std::string&, uint16_t, std::string&) override { return true; }
    int recv(uint8_t* buf, size_t len, int timeout_ms) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms > 1 ? 1 : timeout_ms));
        std::lock_guard<std::mutex> g(w_.mu);
        size_t n = 0;
        while (n < len && !w_.to_client.empty()) {
            buf[n++] = w_.to_client.front();
            w_.to_client.pop_front();
        }
        return int(n);
    }
    bool send(const uint8_t* buf, size_t len) override {
        std::lock_guard<std::mutex> g(w_.mu);
        w_.from_client.insert(w_.from_client.end(), buf, buf + len);
        return true;
    }
    void close() override {}
    std::string describe() const override { return "wire"; }

private:
    Wire& w_;
};

void host_send(Wire& w, const std::vector<uint8_t>& bytes) {
    std::lock_guard<std::mutex> g(w.mu);
    w.to_client.insert(w.to_client.end(), bytes.begin(), bytes.end());
}

// BINARY, EOR and TERMINAL-TYPE: what makes TelnetCodec transparent.
const std::vector<uint8_t> kNegotiation = {IAC, DO,         OPT_TTYPE, IAC,  SB, OPT_TTYPE, TT_SEND,
                                           IAC, SE,         IAC,       DO,   OPT_BINARY, IAC, WILL,
                                           OPT_BINARY, IAC, DO,        OPT_EOR, IAC, WILL, OPT_EOR};

std::vector<uint8_t> record(std::vector<uint8_t> data) {
    data.push_back(IAC);
    data.push_back(EOR);
    return data;
}

bool wait_for(const std::function<bool()>& pred, int ms = 3000) {
    for (int i = 0; i < ms / 5; ++i) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

TelnetConfig config() {
    TelnetConfig cfg;
    cfg.host = "host.example";
    return cfg;
}

Connection::TransportFactory over(Wire& w) {
    return [&w](std::string&) { return std::make_unique<WireTransport>(w); };
}

} // namespace

TEST_CASE("telnet connection: negotiates to Ready, queues records, frames what it sends") {
    Wire wire;
    Connection conn(config(), TelnetSettings{}, Connection::Options{}, over(wire));
    std::string err;
    REQUIRE(conn.start(err));
    host_send(wire, kNegotiation);
    REQUIRE(wait_for([&] { return conn.state() == ConnState::Ready; }));

    // IAC IAC in a record is one 0xFF data byte.
    host_send(wire, record({0x01, IAC, IAC, 0x02}));
    std::deque<std::vector<uint8_t>> got;
    REQUIRE(wait_for([&] {
        for (auto& r : conn.take_records()) got.push_back(std::move(r));
        return !got.empty();
    }));
    CHECK(got.front() == std::vector<uint8_t>{0x01, 0xFF, 0x02});

    conn.send_record({0xFF, 0x10});
    conn.send_command(IP);
    REQUIRE(wait_for([&] {
        std::lock_guard<std::mutex> g(wire.mu);
        const std::vector<uint8_t> want = {IAC, IAC, 0x10, IAC, EOR, IAC, IP};
        return std::search(wire.from_client.begin(), wire.from_client.end(), want.begin(), want.end()) !=
               wire.from_client.end();
    }));
    conn.stop();
    CHECK(conn.state() == ConnState::Closed);
}

TEST_CASE("telnet connection: hooks decide Ready and which records reach the owner") {
    Wire wire;
    Connection conn(config(), TelnetSettings{}, Connection::Options{}, over(wire));
    // A session the host starts with a record of its own (a TN5250
    // printer): negotiation alone is not Ready. 'S' starts it, 'C' cancels
    // what is queued, 'X' is dropped.
    Connection::Hooks hooks;
    hooks.on_transparent = [](const TelnetCodec&) { return false; };
    hooks.on_record = [&](std::vector<uint8_t>& r) {
        if (r == std::vector<uint8_t>{'S'}) {
            conn.set_ready();
            return false;
        }
        if (r == std::vector<uint8_t>{'C'}) {
            conn.clear_records();
            return false;
        }
        return r != std::vector<uint8_t>{'X'};
    };
    conn.set_hooks(hooks);
    std::string err;
    REQUIRE(conn.start(err));
    host_send(wire, kNegotiation);
    REQUIRE(wait_for([&] {
        std::lock_guard<std::mutex> g(wire.mu);
        return wire.to_client.empty();
    }));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(conn.state() == ConnState::Negotiating);

    host_send(wire, record({'S'}));
    REQUIRE(wait_for([&] { return conn.state() == ConnState::Ready; }));

    std::vector<uint8_t> batch = record({'a'});
    for (uint8_t b : record({'C'})) batch.push_back(b);
    for (uint8_t b : record({'X'})) batch.push_back(b);
    for (uint8_t b : record({'b'})) batch.push_back(b);
    host_send(wire, batch);
    std::deque<std::vector<uint8_t>> got;
    REQUIRE(wait_for([&] {
        for (auto& r : conn.take_records()) got.push_back(std::move(r));
        return !got.empty();
    }));
    // 'a' was cancelled by 'C' before the owner took it; 'X' was dropped.
    REQUIRE(got.size() == 1);
    CHECK(got.front() == std::vector<uint8_t>{'b'});
}

TEST_CASE("telnet connection: unread records pause the socket, or fail the session when asked to") {
    // Some 4.5 MB in 65000-byte records: more than kMaxQueuedBytes.
    std::vector<uint8_t> flood;
    for (int i = 0; i < 70; ++i) {
        std::vector<uint8_t> r = record(std::vector<uint8_t>(65000, 0x40));
        flood.insert(flood.end(), r.begin(), r.end());
    }

    SUBCASE("paused, and reading on once the owner takes them") {
        Wire wire;
        Connection conn(config(), TelnetSettings{}, Connection::Options{}, over(wire));
        std::string err;
        REQUIRE(conn.start(err));
        host_send(wire, kNegotiation);
        host_send(wire, flood);
        // The I/O thread stops with data still in the socket.
        size_t left = 0;
        REQUIRE(wait_for([&] {
            std::lock_guard<std::mutex> g(wire.mu);
            const size_t now = wire.to_client.size();
            const bool stalled = now != 0 && now == left;
            left = now;
            return stalled;
        }, 20000));
        CHECK(conn.state() == ConnState::Ready);
        size_t taken = 0;
        REQUIRE(wait_for([&] {
            taken += conn.take_records().size();
            return taken == 70;
        }, 20000));
    }

    SUBCASE("failed, with the session's error") {
        Wire wire;
        Connection::Options opts;
        opts.overflow_error = "the host did not wait";
        Connection conn(config(), TelnetSettings{}, opts, over(wire));
        std::string err;
        REQUIRE(conn.start(err));
        host_send(wire, kNegotiation);
        host_send(wire, flood);
        REQUIRE(wait_for([&] { return conn.state() == ConnState::Failed; }, 20000));
        CHECK(conn.last_error() == "the host did not wait");
    }
}
