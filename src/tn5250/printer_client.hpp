// SPDX-License-Identifier: GPL-3.0-or-later
// A TN5250 printer session (RFC 4777 sections 8-11): terminal type
// IBM-3812-1, the printer's NEW-ENVIRON variables, the startup response
// record, then print records of SCS data, each answered with Print Complete
// once the printer has taken it. Transport and telnet negotiation run on
// an I/O thread, as in tn5250::Client; records cross on mutex-protected
// queues, and the owner calls pump() from its own thread.
#pragma once

#include "telnet/telnet_config.hpp"
#include "tn5250/client.hpp"
#include "tn5250/session_api.hpp"
#include "telnet/telnet.hpp"
#include "telnet/tls_trust.hpp"
#include "telnet/transport.hpp"

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace em34xx {
namespace tn5250 {

// NEW-ENVIRON / TERMINAL-TYPE of a printer session: IBM-3812-1, DEVNAME when
// configured, the message queue QSYSOPR in *LIBL, no host print transform
// (the terminal formats SCS itself), font 11, automatic cut sheet feed; cfg.env
// overrides or adds variables.
telnet::TelnetSettings printer_telnet_settings(const TelnetConfig& cfg);

class PrinterClient : public PrinterSession {
public:
    using TransportFactory = std::function<std::unique_ptr<telnet::Transport>(std::string& error)>;
    // The host waits for Print Complete before it sends more, so little is
    // ever queued; this only bounds a misbehaving host.
    static constexpr size_t kMaxQueuedBytes = 4u << 20;

    explicit PrinterClient(TelnetConfig cfg, TransportFactory factory = nullptr);
    ~PrinterClient() override;
    PrinterClient(const PrinterClient&) = delete;
    PrinterClient& operator=(const PrinterClient&) = delete;

    void set_tls_trust_handler(telnet::TlsTrustHandler fn) { trust_ = std::move(fn); }
    bool start(std::string& error);
    void stop();
    // Ready once the host's startup response says the session started.
    ConnState state() const { return state_.load(); }
    std::string last_error() const;
    std::string device() const;   // the device the host assigned (startup response)

    // PrinterSession.
    void pump() override;
    bool take(PrintRecord& out) override;
    void complete() override;
    void reject(PrintError why) override;

private:
    void run();
    void run_session();
    void fail(const std::string& why);
    void record(const std::vector<uint8_t>& raw);
    void send_print_complete();

    TelnetConfig cfg_;
    TransportFactory factory_;
    telnet::TlsTrustHandler trust_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<ConnState> state_{ConnState::Idle};

    mutable std::mutex mu_;
    std::deque<PrintRecord> inbound_;            // I/O thread -> pump()
    size_t inbound_bytes_ = 0;
    std::deque<std::vector<uint8_t>> outbound_;  // framed, for the I/O thread
    std::string error_;
    std::string device_;

    // Owner's thread.
    std::deque<PrintRecord> ready_;
    bool outstanding_ = false;   // a record taken and not yet complete()
};

} // namespace tn5250
} // namespace em34xx
