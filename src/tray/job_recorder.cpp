// SPDX-License-Identifier: GPL-3.0-or-later
#include "tray/job_recorder.hpp"

#include "tray/tray_render.hpp"
#include "util/log.hpp"

namespace em34xx {

JobRecorder::JobRecorder() : JobRecorder(Options()) {}

JobRecorder::JobRecorder(Options options) : opt_(options) { thread_ = std::thread([this] { run(); }); }

JobRecorder::~JobRecorder() {
    {
        std::lock_guard<std::mutex> g(mu_);
        finish_locked("", false);
        stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void JobRecorder::set_tray(std::shared_ptr<OutputTray> tray) {
    std::lock_guard<std::mutex> g(mu_);
    tray_ = std::move(tray);
}

std::shared_ptr<OutputTray> JobRecorder::tray() const {
    std::lock_guard<std::mutex> g(mu_);
    return tray_;
}

void JobRecorder::set_stored_handler(StoredHandler handler) {
    std::lock_guard<std::mutex> g(mu_);
    stored_ = std::move(handler);
}

void JobRecorder::byte(uint8_t b) { bytes(&b, 1); }

void JobRecorder::bytes(const uint8_t* data, size_t size) {
    bool wake = false;
    {
        std::lock_guard<std::mutex> g(mu_);
        wake = current_.empty();   // the idle clock starts
        while (size) {
            const size_t room = opt_.max_job - current_.size();
            const size_t n = std::min(room, size);
            current_.insert(current_.end(), data, data + n);
            data += n;
            size -= n;
            if (current_.size() >= opt_.max_job) {
                finish_locked("", false);
                wake = true;
            }
        }
        last_byte_ = std::chrono::steady_clock::now();
    }
    if (wake) cv_.notify_all();
}

void JobRecorder::printer_reset() {
    {
        std::lock_guard<std::mutex> g(mu_);
        finish_locked("", true);
    }
    cv_.notify_all();
}

void JobRecorder::end_of_job(const std::string& source) {
    {
        std::lock_guard<std::mutex> g(mu_);
        finish_locked(source, false);
    }
    cv_.notify_all();
}

void JobRecorder::finish_locked(const std::string& source, bool reset) {
    if (current_.empty() && !reset) return;
    Item item;
    item.data.swap(current_);
    item.source = source;
    item.reset_after = reset;
    item.tray = tray_;
    queue_.push_back(std::move(item));
}

void JobRecorder::drain() {
    std::unique_lock<std::mutex> lk(mu_);
    idle_cv_.wait(lk, [this] { return queue_.empty() && !busy_; });
}

void JobRecorder::run() {
    std::unique_lock<std::mutex> lk(mu_);
    for (;;) {
        if (!queue_.empty()) {
            Item item = std::move(queue_.front());
            queue_.pop_front();
            busy_ = true;
            lk.unlock();
            store(item);
            lk.lock();
            busy_ = false;
            idle_cv_.notify_all();
            continue;
        }
        if (stop_) return;
        if (current_.empty()) {
            cv_.wait(lk);
            continue;
        }
        const auto deadline = last_byte_ + opt_.idle;
        if (std::chrono::steady_clock::now() >= deadline) {
            finish_locked("", false);
            continue;
        }
        cv_.wait_until(lk, deadline);
    }
}

void JobRecorder::store(Item& item) {
    if (!item.data.empty()) {
        std::vector<uint8_t> all(setup_);
        all.insert(all.end(), item.data.begin(), item.data.end());
        const unsigned pages = render_job(all.data(), all.size(), setup_.size(), nullptr, nullptr);
        if (pages != 0 && head_) {
            // The first job since nINIT: what comes before its first mark is
            // printer setup, kept for the jobs after it.
            const size_t mark = first_mark(item.data.data(), item.data.size(), setup_.data(), setup_.size());
            if (mark > 0 && mark < item.data.size() && setup_.size() + mark <= opt_.max_setup) {
                setup_.insert(setup_.end(), item.data.begin(), item.data.begin() + long(mark));
                item.data.erase(item.data.begin(), item.data.begin() + long(mark));
            }
            head_ = false;
        }
        if (pages == 0) {
            // Printer commands only: part of the state later jobs print in.
            if (setup_.size() + item.data.size() <= opt_.max_setup)
                setup_.insert(setup_.end(), item.data.begin(), item.data.end());
            else
                LOG_WARN("tray", "printer setup beyond %zu bytes not kept", opt_.max_setup);
        } else if (item.tray) {
            TrayJobData job;
            job.setup = setup_;
            job.data = std::move(item.data);
            job.source = item.source;
            job.title = job_title(job.data.data(), job.data.size());
            job.pages = pages;
            std::string id, error;
            if (item.tray->add(job, id, error))
                LOG_INFO("tray", "job %s: %u page(s), %zu bytes%s%s", id.c_str(), pages, job.data.size(),
                         job.source.empty() ? "" : ", ", job.source.c_str());
            else
                LOG_WARN("tray", "job not stored: %s", error.c_str());
            StoredHandler handler;
            {
                std::lock_guard<std::mutex> g(mu_);
                handler = stored_;
            }
            if (handler) handler(id, error);
        }
    }
    if (item.reset_after) {
        setup_.clear();
        head_ = true;
    }
}

} // namespace em34xx
