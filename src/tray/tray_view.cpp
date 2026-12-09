// SPDX-License-Identifier: GPL-3.0-or-later
#include "tray/tray_view.hpp"

#include "tray/tray_render.hpp"
#include "util/strings.hpp"

#include <ctime>

namespace em34xx {

std::string tray_time_text(int64_t unix_seconds) {
    const std::time_t t = static_cast<std::time_t>(unix_seconds);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm);
    return buf;
}

std::string tray_size_text(uint64_t bytes) {
    if (bytes < 1024) return format("%llu bytes", (unsigned long long)bytes);
    if (bytes < 1024 * 1024) return format("%.1f KB", double(bytes) / 1024.0);
    return format("%.1f MB", double(bytes) / (1024.0 * 1024.0));
}

std::vector<TrayRow> tray_rows(const std::vector<TrayJob>& jobs) {
    std::vector<TrayRow> rows;
    rows.reserve(jobs.size());
    for (const TrayJob& j : jobs) {
        TrayRow r;
        r.id = j.id;
        r.when = tray_time_text(j.created);
        r.title = j.title.empty() ? "(no text)" : j.title;
        r.source = j.source;
        r.pages = j.pages == 1 ? "1 page" : format("%u pages", j.pages);
        r.size = tray_size_text(j.bytes);
        r.unread = j.unread;
        rows.push_back(std::move(r));
    }
    return rows;
}

std::string tray_status_text(size_t unread) {
    if (unread == 0) return "";
    return unread == 1 ? "1 new printout" : format("%zu new printouts", unread);
}

std::string tray_save_name(const TrayJob& job) { return job.id + ".prn"; }

std::string tray_print_title(const OutputTray& tray, const std::vector<std::string>& ids) {
    TrayJob job;
    if (ids.size() == 1 && tray.find(ids[0], job) && !job.title.empty()) return job.title;
    return ids.size() == 1 ? "em34xx printout" : "em34xx printouts";
}

TrayPreview::TrayPreview(pcl::FontProvider* fonts) : fonts_(fonts) { thread_ = std::thread([this] { run(); }); }

TrayPreview::~TrayPreview() {
    {
        std::lock_guard<std::mutex> g(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void TrayPreview::show(std::shared_ptr<OutputTray> tray, const std::string& id) {
    id_ = id;
    {
        std::lock_guard<std::mutex> g(mu_);
        want_tray_ = id.empty() ? nullptr : std::move(tray);
        want_id_ = id;
        ++request_;
        state_ = id.empty() || !want_tray_ ? State::Empty : State::Rendering;
        pages_.reset();
        error_.clear();
        ++generation_;
    }
    cv_.notify_all();
}

TrayPreview::State TrayPreview::state() const {
    std::lock_guard<std::mutex> g(mu_);
    return state_;
}

std::string TrayPreview::error() const {
    std::lock_guard<std::mutex> g(mu_);
    return error_;
}

TrayPreview::Pages TrayPreview::pages() const {
    std::lock_guard<std::mutex> g(mu_);
    return pages_;
}

uint64_t TrayPreview::generation() const {
    std::lock_guard<std::mutex> g(mu_);
    return generation_;
}

bool TrayPreview::render(const OutputTray& tray, const std::string& id, pcl::FontProvider* fonts,
                         std::vector<pcl::Page>& pages, std::string& error) {
    std::vector<uint8_t> bytes;
    uint64_t setup = 0;
    if (!tray.read_output(id, bytes, setup, error)) return false;
    pages = render_job(bytes, size_t(setup), fonts);
    for (pcl::Page& p : pages) p = upright(std::move(p));
    return true;
}

void TrayPreview::run() {
    std::unique_lock<std::mutex> lk(mu_);
    uint64_t done = 0;
    for (;;) {
        cv_.wait(lk, [&] { return stop_ || request_ != done; });
        if (stop_) return;
        const uint64_t request = request_;
        done = request;
        std::shared_ptr<OutputTray> tray = want_tray_;
        const std::string id = want_id_;
        if (!tray || id.empty()) continue;
        lk.unlock();
        auto pages = std::make_shared<std::vector<pcl::Page>>();
        std::string error;
        const bool ok = render(*tray, id, fonts_, *pages, error);
        lk.lock();
        if (request_ != request) continue;   // show() moved on meanwhile
        state_ = ok ? State::Ready : State::Failed;
        error_ = error;
        if (ok) pages_ = std::move(pages);
        ++generation_;
    }
}

} // namespace em34xx
