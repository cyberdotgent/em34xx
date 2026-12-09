// SPDX-License-Identifier: GPL-3.0-or-later
// What an Output Tray window shows, worked out once for every front end
// (docs/output-tray.md): the rows of the job list, the status-bar note, and
// a preview renderer that turns a job into pages on its own thread. A front
// end draws the list and the pages with its own widgets, prints the pages
// through its own print dialog, and calls OutputTray for read/unread,
// delete and clear.
#pragma once

#include "pcl/font.hpp"
#include "pcl/page.hpp"
#include "tray/output_tray.hpp"

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace em34xx {

// One line of the job list (newest first, as OutputTray::jobs()).
struct TrayRow {
    std::string id;
    std::string when;     // local time, "2026-12-01 10:22"
    std::string title;    // the job's title, or "(no text)"
    std::string source;   // "Session 2", or "" when not known
    std::string pages;    // "1 page", "3 pages"
    std::string size;     // "12.3 KB"
    bool unread = true;   // show it bold
};

std::vector<TrayRow> tray_rows(const std::vector<TrayJob>& jobs);
// Local date and time of a Unix time, "YYYY-MM-DD HH:MM".
std::string tray_time_text(int64_t unix_seconds);
std::string tray_size_text(uint64_t bytes);
// For the status bar: "" with nothing unread, else "1 new printout" /
// "3 new printouts".
std::string tray_status_text(size_t unread);
// A file name for saving a job's raw output: "<id>.prn".
std::string tray_save_name(const TrayJob& job);
// The document name of printing jobs `ids` through the host (what the print
// dialog's Save as PDF offers): the printout's title for one that has one,
// else "em34xx printout" or "em34xx printouts".
std::string tray_print_title(const OutputTray& tray, const std::vector<std::string>& ids);

// Renders one job at a time on a worker thread. Front ends poll
// generation() from their UI timer and redraw when it changes.
class TrayPreview {
public:
    enum class State { Empty, Rendering, Ready, Failed };
    using Pages = std::shared_ptr<const std::vector<pcl::Page>>;

    // `fonts`: the host's faces for the printer (not owned; must outlive
    // this; used on the worker thread only). Null = built-in fallback.
    explicit TrayPreview(pcl::FontProvider* fonts = nullptr);
    ~TrayPreview();
    TrayPreview(const TrayPreview&) = delete;
    TrayPreview& operator=(const TrayPreview&) = delete;

    // Start rendering a job (the previous one is abandoned). Empty id: show
    // nothing.
    void show(std::shared_ptr<OutputTray> tray, const std::string& id);
    const std::string& id() const { return id_; }   // UI thread only
    State state() const;
    std::string error() const;
    // The pages once Ready (null before); safe to keep after show() moves on.
    Pages pages() const;
    uint64_t generation() const;
    // Render now on the calling thread (printing a job not shown).
    static bool render(const OutputTray& tray, const std::string& id, pcl::FontProvider* fonts,
                       std::vector<pcl::Page>& pages, std::string& error);

private:
    void run();

    pcl::FontProvider* fonts_;
    std::string id_;
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::shared_ptr<OutputTray> want_tray_;
    std::string want_id_;
    uint64_t request_ = 0;      // bumped by show()
    State state_ = State::Empty;
    std::string error_;
    Pages pages_;
    uint64_t generation_ = 1;
    bool stop_ = false;
    std::thread thread_;
};

} // namespace em34xx
