// SPDX-License-Identifier: GPL-3.0-or-later
#include "tn5250/printer_client.hpp"

#include "ebcdic/codepage.hpp"
#include "tn5250/record.hpp"
#include "util/log.hpp"
#include "util/strings.hpp"

#include <chrono>
#include <exception>

namespace em34xx {
namespace tn5250 {

namespace {

// RFC 4777 section 11: a record's data flow word (bytes 4-5, bit 0 the
// most significant), the pass-through header's flags and operation codes.
constexpr uint16_t kFlowStartupConfirm = 0x8000;
constexpr uint16_t kFlowPrinter = 0x0100;
constexpr uint8_t kFlagFirstOfChain = 0x10;
constexpr uint8_t kFlagLastOfChain = 0x08;
constexpr uint8_t kOpPrint = 0x01;
constexpr uint8_t kOpClearBuffers = 0x02;

std::string ebcdic_text(const std::vector<uint8_t>& b, size_t from, size_t n) {
    const ebcdic::CodePage* cp = ebcdic::CodePage::find("37");
    std::string s;
    for (size_t i = from; i < from + n && i < b.size(); ++i) {
        const char32_t c = cp->to_unicode(b[i]);
        s += (c >= 0x20 && c < 0x7F) ? char(c) : ' ';
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

// Startup response codes (RFC 4777 section 10.4): I9xx started.
bool startup_ok(const std::string& code) { return code.size() == 4 && code[0] == 'I'; }

} // namespace

telnet::TelnetSettings printer_telnet_settings(const Tn5250Config& cfg) {
    telnet::TelnetSettings s;
    s.terminal_type = "IBM-3812-1";
    auto env = cfg.env;
    auto add = [&](const std::string& name, const std::string& fallback) {
        auto it = env.find(name);
        const std::string v = it == env.end() ? fallback : it->second;
        if (it != env.end()) env.erase(it);
        if (!v.empty()) s.environment.push_back(telnet::EnvVariable{name, std::vector<uint8_t>(v.begin(), v.end()), true});
    };
    add("DEVNAME", cfg.device_name);
    add("IBMMSGQNAME", "QSYSOPR");
    add("IBMMSGQLIB", "*LIBL");
    add("IBMTRANSFORM", "0");
    add("IBMFONT", "11");
    // Autocut: the printer on the terminal's port is a LaserJet with a paper
    // tray. With C (continuous) OS/400 sends Set Print Setup "tractor feed",
    // and a 3477 emulating a 5219 stops on that (manual and tractor feed both
    // stop it; automatic cut sheet does not) [observed].
    add("IBMFORMFEED", "A");
    for (const auto& e : env)
        s.environment.push_back(telnet::EnvVariable{e.first, std::vector<uint8_t>(e.second.begin(), e.second.end()), true});
    return s;
}

PrinterClient::PrinterClient(Tn5250Config cfg, TransportFactory factory)
    : cfg_(std::move(cfg)), factory_(std::move(factory)) {}

PrinterClient::~PrinterClient() { stop(); }

bool PrinterClient::start(std::string& error) {
    if (thread_.joinable()) {
        error = "printer session already started";
        return false;
    }
    state_ = ConnState::Connecting;
    stop_ = false;
    thread_ = std::thread([this] { run(); });
    return true;
}

void PrinterClient::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

std::string PrinterClient::last_error() const {
    std::lock_guard<std::mutex> g(mu_);
    return error_;
}

std::string PrinterClient::device() const {
    std::lock_guard<std::mutex> g(mu_);
    return device_;
}

void PrinterClient::pump() {
    std::lock_guard<std::mutex> g(mu_);
    while (!inbound_.empty()) {
        inbound_bytes_ -= inbound_.front().scs.size();
        ready_.push_back(std::move(inbound_.front()));
        inbound_.pop_front();
    }
}

bool PrinterClient::take(PrintRecord& out) {
    if (outstanding_ || ready_.empty()) return false;
    out = std::move(ready_.front());
    ready_.pop_front();
    outstanding_ = true;
    return true;
}

void PrinterClient::complete() {
    if (!outstanding_) return;
    outstanding_ = false;
    send_print_complete();
}

// Print Complete with the error indicator (flags byte 7 bit 0, 80) and the
// printer negative response as diagnostic information: invalid print
// command 08 11 02 28, invalid print parameter 08 11 02 29 (RFC 4777
// section 11).
void PrinterClient::reject(PrintError why) {
    if (!outstanding_) return;
    outstanding_ = false;
    const uint8_t code = why == PrintError::InvalidCommand ? 0x28 : 0x29;
    const std::vector<uint8_t> rec = {0x00, 0x0E, 0x12, 0xA0, 0x01, 0x02, 0x08, 0x80, 0x00, kOpPrint,
                                      0x08, 0x11, 0x02, code};
    LOG_INFO("tn5250", "printer session: print record rejected (sense 081102%02X)", code);
    std::lock_guard<std::mutex> g(mu_);
    outbound_.push_back(telnet::TelnetCodec::frame(rec));
}

// Print Complete, good response: 000A 12A0 0102 04 00 00 01 (RFC 4777
// section 11.2; flow 0102 = printer record, client to server).
void PrinterClient::send_print_complete() {
    static const std::vector<uint8_t> rec = {0x00, 0x0A, 0x12, 0xA0, 0x01, 0x02, 0x04, 0x00, 0x00, kOpPrint};
    std::lock_guard<std::mutex> g(mu_);
    outbound_.push_back(telnet::TelnetCodec::frame(rec));
}

void PrinterClient::fail(const std::string& why) {
    {
        std::lock_guard<std::mutex> g(mu_);
        error_ = why;
    }
    LOG_DEBUG("tn5250", "printer session: %s", why.c_str());
    state_ = ConnState::Failed;
}

// On the I/O thread.
void PrinterClient::record(const std::vector<uint8_t>& raw) {
    if (raw.size() < 10 || raw[2] != 0x12 || raw[3] != 0xA0) {
        LOG_WARN("tn5250", "printer session: malformed record of %zu bytes ignored", raw.size());
        return;
    }
    const uint16_t flow = uint16_t((raw[4] << 8) | raw[5]);
    if ((flow & kFlowStartupConfirm) || !(flow & kFlowPrinter)) {
        // Startup response (RFC 4777 section 10): code at 16, system at 20,
        // device at 28.
        const std::string code = ebcdic_text(raw, 16, 4);
        const std::string system = ebcdic_text(raw, 20, 8);
        const std::string dev = ebcdic_text(raw, 28, 10);
        {
            std::lock_guard<std::mutex> g(mu_);
            device_ = dev;
        }
        if (!startup_ok(code)) {
            fail(format("the host refused the printer session: %s (device %s)", code.c_str(),
                        dev.empty() ? "?" : dev.c_str()));
            return;
        }
        LOG_INFO("tn5250", "printer session %s on %s started (%s)", dev.c_str(), system.c_str(), code.c_str());
        state_ = ConnState::Ready;
        return;
    }
    const size_t ll = raw[6];
    const uint8_t flags = raw[7];
    const uint8_t op = raw[9];
    if (ll < 4 || 6 + ll > raw.size()) {
        LOG_WARN("tn5250", "printer session: print record header length %zu is invalid", ll);
        return;
    }
    if (op == kOpClearBuffers) {
        // The host discards what it sent; what has reached the printer is
        // printed (hypothesis: the printer cannot take data back).
        std::lock_guard<std::mutex> g(mu_);
        inbound_.clear();
        inbound_bytes_ = 0;
        outbound_.push_back(telnet::TelnetCodec::frame(
            {0x00, 0x0A, 0x12, 0xA0, 0x01, 0x02, 0x04, 0x00, 0x00, kOpClearBuffers}));
        return;
    }
    if (op != kOpPrint) {
        LOG_WARN("tn5250", "printer session: operation %02X ignored", op);
        return;
    }
    PrintRecord rec;
    rec.scs.assign(raw.begin() + long(6 + ll), raw.end());
    rec.first_of_chain = (flags & kFlagFirstOfChain) != 0;
    rec.last_of_chain = (flags & kFlagLastOfChain) != 0;
    LOG_DEBUG("tn5250", "printer session: print record, flags %02X, %zu bytes of SCS", flags, rec.scs.size());
    std::lock_guard<std::mutex> g(mu_);
    if (inbound_bytes_ + rec.scs.size() > kMaxQueuedBytes) {
        error_ = "the host sent print data without waiting for Print Complete";
        state_ = ConnState::Failed;
        return;
    }
    inbound_bytes_ += rec.scs.size();
    inbound_.push_back(std::move(rec));
}

void PrinterClient::run() {
    try {
        run_session();
    } catch (const std::exception& e) {
        try { fail(std::string("I/O thread: ") + e.what()); } catch (...) {}
    } catch (...) {
        state_ = ConnState::Failed;
    }
}

void PrinterClient::run_session() {
    std::string err;
    std::unique_ptr<telnet::Transport> t = factory_ ? factory_(err) : telnet::make_transport(cfg_, err);
    if (!t) { fail(err); return; }
    t->set_log([](LogLevel level, const std::string& line) {
        if (log_enabled("tn5250", level)) log_write("tn5250", level, "%s", line.c_str());
    });
    if (trust_) t->set_trust_handler(trust_);
    t->set_cancel(&stop_);
    if (!t->connect(cfg_.host, cfg_.port, err)) { fail(err); return; }
    state_ = ConnState::Negotiating;

    telnet::TelnetCodec codec(printer_telnet_settings(cfg_));
    std::vector<uint8_t> buf(8192), reply;
    std::vector<std::vector<uint8_t>> records;
    while (!stop_ && state_ != ConnState::Failed) {
        const int n = t->recv(buf.data(), buf.size(), 10);
        if (n < 0) {
            state_ = ConnState::Closed;
            break;
        }
        if (n > 0) {
            reply.clear();
            records.clear();
            codec.receive(buf.data(), size_t(n), reply, records);
            for (auto& line : codec.take_log()) LOG_DEBUG("tn5250", "printer session: %s", line.c_str());
            if (codec.failed()) { fail(codec.error()); break; }
            if (!reply.empty() && !t->send(reply.data(), reply.size())) { fail("send failed"); break; }
            for (const auto& raw : records) record(raw);
        }
        std::deque<std::vector<uint8_t>> out;
        {
            std::lock_guard<std::mutex> g(mu_);
            out.swap(outbound_);
        }
        for (const auto& frame : out)
            if (!t->send(frame.data(), frame.size())) { fail("send failed"); break; }
    }
    t->close();
    if (state_ != ConnState::Failed) state_ = ConnState::Closed;
}

} // namespace tn5250
} // namespace em34xx
