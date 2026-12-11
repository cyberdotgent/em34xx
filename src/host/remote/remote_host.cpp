// SPDX-License-Identifier: GPL-3.0-or-later
#include "host/remote/remote_host.hpp"

#include "host/twinax/twinax_link.hpp"
#include "telnet/socket.hpp"
#include "util/log.hpp"
#include "util/strings.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace em34xx {

namespace {

constexpr char kGreeting[] = "TWX1\n";
constexpr size_t kGreetingLen = 5;
constexpr size_t kMaxFrames = 8192;
constexpr int kFollowupWaitMs = 3;

class RemoteTwinaxHost : public TwinaxHost {
public:
    RemoteTwinaxHost(std::string host, uint16_t port) : host_(std::move(host)), port_(port) {
        // EM34XX_TWX_CAPTURE=FILE records every exchange that is not an idle
        // poll, for replaying a controller's session without the controller.
        if (const char* path = std::getenv("EM34XX_TWX_CAPTURE")) {
            capture_ = std::fopen(path, "w");
            if (!capture_) LOG_WARN("twinax", "cannot write the capture file %s", path);
        }
    }
    ~RemoteTwinaxHost() override {
        if (capture_) std::fclose(capture_);
    }

    const char* kind() const override { return "remote"; }

    void advance(uint64_t emu_ns) override { now_ns_ = emu_ns; }

    bool to_station(TwinaxMessage& out) override {
        if (awaiting_reply_) return false;
        if (!ensure_connected()) return false;
        if (!pump()) return false;
        if (!greeted_) {
            if (rx_.size() < kGreetingLen) return false;
            if (std::memcmp(rx_.data(), kGreeting, kGreetingLen) != 0) {
                drop("the peer is not a TWX1 controller");
                return false;
            }
            rx_.erase(rx_.begin(), rx_.begin() + kGreetingLen);
            greeted_ = true;
            LOG_INFO("twinax", "remote controller %s: linked", sock_.peer_name().c_str());
        }
        if (rx_.size() < 3) return false;
        if (rx_[0] != 'M') {
            drop("unexpected record from the controller");
            return false;
        }
        const size_t count = size_t(rx_[1]) << 8 | rx_[2];
        if (count == 0 || count > kMaxFrames) {
            drop("bad message length from the controller");
            return false;
        }
        if (rx_.size() < 3 + 2 * count) return false;
        out.clear();
        for (size_t i = 0; i < count; ++i) out.push_back(TwinaxFrame{rx_[3 + 2 * i + 1], uint8_t(rx_[3 + 2 * i] & 7)});
        rx_.erase(rx_.begin(), rx_.begin() + std::ptrdiff_t(3 + 2 * count));
        awaiting_reply_ = true;
        ++messages_;
        // A pause in the controller's polling matters to the terminal: its
        // firmware starts its link over when it has not been polled for a
        // few seconds. Report pauses in the terminal's own time.
        if (last_message_ns_ && now_ns_ - last_message_ns_ >= kSilenceReportNs)
            LOG_INFO("twinax", "remote controller: silent for %llu ms of the terminal's time before message %llu",
                     (unsigned long long)((now_ns_ - last_message_ns_) / 1000000), (unsigned long long)messages_);
        last_message_ns_ = now_ns_;
        last_ = out;
        return true;
    }

    void from_station(const TwinaxMessage& msg) override {
        ++responses_;
        reply(msg);
    }
    void no_response() override { reply({}); }

    std::string describe() const override {
        return format("twinax: remote controller %s:%u, %s; %llu message(s), %llu response(s)\n", host_.c_str(), port_,
                      !sock_.valid() ? "not connected" : greeted_ ? "linked" : "connecting",
                      (unsigned long long)messages_, (unsigned long long)responses_);
    }

    std::vector<TwinaxSessionStatus> session_status() const override {
        TwinaxSessionStatus s;
        s.state = !sock_.valid() ? "connecting" : greeted_ ? "ready" : "connecting";
        s.connected = sock_.valid() && greeted_;
        s.peer = format("%s:%u", host_.c_str(), port_);
        return {s};
    }

private:
    using Clock = std::chrono::steady_clock;

    bool ensure_connected() {
        if (sock_.valid()) return true;
        const Clock::time_point now = Clock::now();
        if (now < next_try_) return false;
        next_try_ = now + std::chrono::seconds(1);
        std::string error;
        telnet::TcpSocket s;
        if (!s.connect(host_, port_, error, nullptr, 300)) {
            if (!warned_) LOG_WARN("twinax", "remote controller %s:%u: %s; retrying", host_.c_str(), port_, error.c_str());
            warned_ = true;
            return false;
        }
        warned_ = false;
        sock_ = std::move(s);
        rx_.clear();
        greeted_ = false;
        awaiting_reply_ = false;
        if (!sock_.send_all(kGreeting, kGreetingLen)) {
            drop("cannot send the greeting");
            return false;
        }
        return true;
    }

    // Take what has arrived; false if the link went down.
    bool pump() {
        uint8_t buf[4096];
        // Right after an answer the controller's next message of the same
        // exchange (the poll after a command, the read after a poll) is on
        // its way: on the cable it follows within the turnaround time. Wait
        // for it once, briefly, so that the terminal does not run on for
        // milliseconds of its own time in between and look idle too soon.
        const int wait_ms = followup_ ? kFollowupWaitMs : 0;
        followup_ = false;
        const int n = sock_.recv(buf, sizeof buf, wait_ms);
        if (n < 0) {
            drop("the controller closed the link");
            return false;
        }
        rx_.insert(rx_.end(), buf, buf + n);
        return true;
    }

    void reply(const TwinaxMessage& msg) {
        if (!awaiting_reply_) return;
        awaiting_reply_ = false;
        // Idle polls (no exception, no key; busy or not) are left out: a
        // controller sends hundreds a second, and more while it waits for
        // a busy station.
        const bool poll = last_.size() == 1 && (last_[0].data & 0x1F) == 0x10;
        const bool quiet = poll && (msg.empty() || ((msg[0].data & 0x4E) == 0 && (msg.size() < 2 || msg[1].data == 0)));
        if (!quiet)
            LOG_DEBUG("twinax", "remote: %s -> %s", format_twinax_message(last_).c_str(),
                      msg.empty() ? "no response" : format_twinax_message(msg).c_str());
        if (!quiet && capture_) {
            // One line per exchange, whole: "M aa:dd ... R aa:dd ..." (hex).
            std::fputs("M", capture_);
            for (const TwinaxFrame& f : last_) std::fprintf(capture_, " %x:%02x", unsigned(f.address), unsigned(f.data));
            std::fputs(" R", capture_);
            for (const TwinaxFrame& f : msg) std::fprintf(capture_, " %x:%02x", unsigned(f.address), unsigned(f.data));
            std::fputc('\n', capture_);
            std::fflush(capture_);
        }
        if (!sock_.valid()) return;
        std::vector<uint8_t> rec{'R', uint8_t(msg.size() >> 8), uint8_t(msg.size())};
        for (const TwinaxFrame& f : msg) {
            rec.push_back(f.address);
            rec.push_back(f.data);
        }
        if (!sock_.send_all(rec.data(), rec.size())) drop("cannot send to the controller");
        // Only after a command or a write: the controller's poll for "busy"
        // follows those at once. Waiting after every poll would hold the
        // terminal still while a controller polls a station that is not up.
        followup_ = !(last_.size() == 1 && (last_[0].data & 0x1F) == 0x10);
    }

    void drop(const char* why) {
        LOG_WARN("twinax", "remote controller %s:%u: %s", host_.c_str(), port_, why);
        sock_.close();
        rx_.clear();
        greeted_ = false;
        awaiting_reply_ = false;
    }

    std::string host_;
    uint16_t port_;
    telnet::TcpSocket sock_;
    std::vector<uint8_t> rx_;
    TwinaxMessage last_;
    std::FILE* capture_ = nullptr;
    bool greeted_ = false;
    bool awaiting_reply_ = false;
    bool followup_ = false;   // an answer went out; the next message may follow at once
    bool warned_ = false;
    Clock::time_point next_try_{};
    uint64_t messages_ = 0, responses_ = 0;
    uint64_t now_ns_ = 0, last_message_ns_ = 0;
    static constexpr uint64_t kSilenceReportNs = 500000000;
};

} // namespace

std::unique_ptr<TwinaxHost> make_remote_twinax_host(const TwinaxConfig& twinax, std::string& error) {
    if (twinax.remote_host.empty() || twinax.remote_port == 0) {
        error = "twinax host 'remote' needs --twinax-remote HOST:PORT";
        return nullptr;
    }
    return std::make_unique<RemoteTwinaxHost>(twinax.remote_host, twinax.remote_port);
}

void register_remote_twinax_host() { set_remote_twinax_host_factory(make_remote_twinax_host); }

} // namespace em34xx
