// SPDX-License-Identifier: GPL-3.0-or-later
// The output tray: what the printer on the terminal's port printed, kept as
// the raw bytes the terminal sent, one folder per job, so a front end can
// list the jobs, preview them, print them through the host's print dialog
// and delete them (docs/output-tray.md). Front-end neutral: the Win32, Cocoa
// and Qt windows and the SDL/headless builds share it.
//
//   <tray>/<job id>/output.prn   the setup bytes (see below), then the job
//   <tray>/<job id>/job.toml     what the list shows
//
// job.toml:
//   format = 1
//   created = 1764588000     Unix time (seconds) the job ended
//   source = "Session 2"     where it came from (free text)
//   title = "Display Library"  a line of its text, for the list
//   pages = 3                sheets it prints
//   setup_bytes = 36         how many bytes at the start of output.prn are
//                            the printer setup the terminal sent before the
//                            job (replayed, prints nothing)
//   unread = true
//
// Job ids sort by time ("20261201-102233-001"). All methods are thread-safe;
// generation() changes with every change, for front ends that poll.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace em34xx {

struct TrayJob {
    std::string id;
    int64_t created = 0;   // Unix time, seconds
    std::string source;
    std::string title;
    unsigned pages = 0;
    uint64_t bytes = 0;      // of the job, without the setup bytes
    uint64_t setup_bytes = 0;
    bool unread = true;
};

// A finished job, as the recorder hands it over.
struct TrayJobData {
    std::vector<uint8_t> setup;   // printer setup sent before the job
    std::vector<uint8_t> data;    // the job
    int64_t created = 0;          // 0 = now
    std::string source;
    std::string title;
    unsigned pages = 0;
};

class OutputTray {
public:
    explicit OutputTray(std::string dir);   // UTF-8
    OutputTray(const OutputTray&) = delete;
    OutputTray& operator=(const OutputTray&) = delete;

    const std::string& dir() const { return dir_; }
    // Create the folder when missing and read the jobs in it. A job folder
    // that cannot be read is skipped (and logged), not deleted.
    bool open(std::string& error);
    // Read the folder again (another program may have changed it).
    void reload();

    // Newest first.
    std::vector<TrayJob> jobs() const;
    bool find(const std::string& id, TrayJob& out) const;
    size_t unread_count() const;
    uint64_t generation() const { return generation_.load(); }

    // Store a job; `id` receives its id.
    bool add(const TrayJobData& job, std::string& id, std::string& error);
    // output.prn: setup bytes then the job.
    bool read_output(const std::string& id, std::vector<uint8_t>& bytes, uint64_t& setup_bytes,
                     std::string& error) const;
    // The job's own bytes, without the setup (what "save raw output" saves).
    bool read_job_bytes(const std::string& id, std::vector<uint8_t>& bytes, std::string& error) const;
    std::string output_path(const std::string& id) const;

    // Read / unread; ids not in the tray are ignored.
    bool set_unread(const std::vector<std::string>& ids, bool unread, std::string& error);
    bool remove(const std::vector<std::string>& ids, std::string& error);
    bool clear(std::string& error);
    // Move every job to `dest` (a session saved as a profile takes its
    // printouts along). A job whose id `dest` has gets a new one.
    bool move_all_to(OutputTray& dest, std::string& error);

private:
    bool write_meta(const TrayJob& job, std::string& error) const;
    std::string job_dir(const std::string& id) const;
    void bump() { generation_.fetch_add(1); }

    std::string dir_;
    mutable std::mutex mu_;
    std::vector<TrayJob> jobs_;   // newest first
    std::atomic<uint64_t> generation_{1};
};

// The tray folder of a profile, or of a session without a saved profile:
//   <root>/output/profiles/<profile>   and   <root>/output/unsaved
// (in two folders, so no profile name can collide with the unsaved one).
std::string output_tray_dir(const std::string& user_root, const std::string& profile);

} // namespace em34xx
