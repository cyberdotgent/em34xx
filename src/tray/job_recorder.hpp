// SPDX-License-Identifier: GPL-3.0-or-later
// Cuts what the terminal sends to its printer into jobs for the output tray
// (docs/output-tray.md). Front-end neutral; it sees bytes, not the machine.
//
// A job ends when
//   - the controller says the host's job is printed (end_of_job(), from
//     the TN5250 printer session's spooled-file end; docs/printing.md),
//   - the printer is reset (nINIT), or
//   - nothing has come for Options::idle (output the terminal makes on its
//     own, such as a local screen print, has no other end).
// Each job is replayed on the recorder's thread to count its pages and find
// a title. Output that prints nothing (the setup a terminal sends when it
// goes on line, a job of printer commands only) is not a job: it is kept
// as setup and stored in front of every later job until the next nINIT, so
// a job replays in the printer state it was printed in. So are the bytes
// before the first mark of the first job after an nINIT (the setup often
// arrives right before it, with no gap to tell them apart).
#pragma once

#include "tray/output_tray.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace em34xx {

class JobRecorder {
public:
    struct Options {
        std::chrono::milliseconds idle{30000};
        size_t max_setup = 256 * 1024;        // setup beyond this is not kept
        size_t max_job = 64 * 1024 * 1024;    // a longer job is cut here
    };
    // Called on the recorder's thread after a job is stored (or failed to
    // be: id empty, error set).
    using StoredHandler = std::function<void(const std::string& id, const std::string& error)>;

    JobRecorder();
    explicit JobRecorder(Options options);
    ~JobRecorder();   // finishes the job in progress and stores what is queued
    JobRecorder(const JobRecorder&) = delete;
    JobRecorder& operator=(const JobRecorder&) = delete;

    // Where finished jobs go from now on (null = they are dropped). A job
    // goes to the tray set when it ends.
    void set_tray(std::shared_ptr<OutputTray> tray);
    std::shared_ptr<OutputTray> tray() const;
    void set_stored_handler(StoredHandler handler);

    // --- from the printer port (any one thread; never blocks for long) ---
    void byte(uint8_t b);
    void bytes(const uint8_t* data, size_t size);
    // nINIT: the job in progress ends, and the setup kept so far is dropped.
    void printer_reset();
    // The host's job is printed. `source` labels it in the tray.
    void end_of_job(const std::string& source);

    // Wait until everything ended so far is stored (tests, shutdown).
    void drain();

private:
    struct Item {
        std::vector<uint8_t> data;
        std::string source;
        bool reset_after = false;   // nINIT followed it
        std::shared_ptr<OutputTray> tray;
    };
    void finish_locked(const std::string& source, bool reset);
    void run();
    void store(Item& item);

    Options opt_;
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::condition_variable idle_cv_;
    std::shared_ptr<OutputTray> tray_;
    StoredHandler stored_;
    std::vector<uint8_t> current_;
    std::chrono::steady_clock::time_point last_byte_{};
    std::deque<Item> queue_;
    bool busy_ = false;   // the thread is storing an item
    bool stop_ = false;
    // The thread's own: setup since the last nINIT, and whether a job has
    // printed since (until then, a job's bytes before its first mark are
    // setup too: the terminal's on-line commands often come just before it).
    std::vector<uint8_t> setup_;
    bool head_ = true;
    std::thread thread_;
};

} // namespace em34xx
