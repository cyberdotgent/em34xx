// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/host_printer.hpp"

#include "tray/job_recorder.hpp"
#include "util/log.hpp"
#include "util/strings.hpp"

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace em34xx {

namespace fs = std::filesystem;

PageFolder::~PageFolder() {
    {
        std::lock_guard<std::mutex> g(mu_);
        stop_ = true;
    }
    cv_.notify_one();
    if (thread_.joinable()) thread_.join();
}

bool PageFolder::open(const std::string& dir, std::string& error) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        error = "printer pages " + dir + ": " + ec.message();
        return false;
    }
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        unsigned n = 0;
        if (std::sscanf(e.path().filename().string().c_str(), "page-%u.bmp", &n) == 1 && n >= next_) next_ = n + 1;
    }
    dir_ = dir;
    thread_ = std::thread([this] { run(); });
    LOG_INFO("printer", "printed pages go to %s, from page-%04u.bmp", dir.c_str(), next_);
    return true;
}

void PageFolder::page(pcl::Page&& page) {
    {
        std::lock_guard<std::mutex> g(mu_);
        queue_.push_back(std::move(page));
    }
    cv_.notify_one();
}

void PageFolder::run() {
    std::unique_lock<std::mutex> lock(mu_);
    for (;;) {
        cv_.wait(lock, [this] { return stop_ || !queue_.empty(); });
        if (queue_.empty()) return;
        pcl::Page page = std::move(queue_.front());
        queue_.pop_front();
        const unsigned n = next_++;
        lock.unlock();
        const std::string path = (fs::path(dir_) / format("page-%04u.bmp", n)).string();
        std::ofstream out(path, std::ios::binary);
        if (out && pcl::write_bmp(page, out))
            LOG_INFO("printer", "page %u: %s (%dx%d, %d copies)", n, path.c_str(), page.width, page.height, page.copies);
        else
            LOG_ERROR("printer", "cannot write %s", path.c_str());
        lock.lock();
    }
}

HostPrinter::HostPrinter(PageSink* pages, JobRecorder* recorder) : pages_(pages), recorder_(recorder) {
    printer_.set_page_handler([pages](pcl::Page&& p) {
        if (pages) pages->page(std::move(p));
    });
    printer_.set_diagnostic_handler([](const std::string& d) { LOG_DEBUG("printer", "%s", d.c_str()); });
}

HostPrinter::~HostPrinter() {
    if (pages_) printer_.flush();
    if (capture_) std::fclose(capture_);
}

bool HostPrinter::capture_to(const std::string& path, std::string& error) {
    capture_ = std::fopen(path.c_str(), "ab");
    if (!capture_) {
        error = "printer capture " + path + ": " + std::strerror(errno);
        return false;
    }
    std::setvbuf(capture_, nullptr, _IONBF, 0);   // a debugging aid: as it arrives
    LOG_INFO("printer", "capturing the printer port to %s", path.c_str());
    return true;
}

void HostPrinter::strobe(uint8_t data) {
    LOG_TRACE("printer", "byte %02X", data);
    // Once per condition: a terminal that ignores BUSY would strobe on.
    if (condition() != PrinterCondition::Ready && !strobe_warned_.exchange(true))
        LOG_WARN("printer", "byte %02X strobed while the printer is %s", data, printer_condition_name(condition()));
    ++bytes_;
    if (capture_) std::fputc(data, capture_);
    if (recorder_) recorder_->byte(data);
    if (pages_) printer_.write(data);
}

void HostPrinter::end_of_job(const std::string& source) {
    LOG_DEBUG("printer", "end of job after %llu bytes", bytes_);
    if (recorder_) recorder_->end_of_job(source);
    if (pages_) printer_.flush();
}

void HostPrinter::init() {
    LOG_DEBUG("printer", "nINIT after %llu bytes", bytes_);
    if (capture_) std::fflush(capture_);
    if (recorder_) recorder_->printer_reset();
    if (pages_) printer_.reset();
}

// The status lines of a parallel printer in each condition, as IEEE 1284
// has them: a printer that cannot print holds BUSY and asserts nERROR; out
// of paper it raises PE and, as a LaserJet does, goes off line (SELECT
// low) [hypothesis: printers differ in SELECT here]; an error (a jam, the
// cover open) keeps it selected.
ParallelStatus HostPrinter::status() const {
    ParallelStatus s;
    switch (condition()) {
    case PrinterCondition::Ready:
        s.error = false;
        s.selected = true;
        break;
    case PrinterCondition::PaperOut:
        s.paper_end = true;
        s.busy = true;
        break;
    case PrinterCondition::Offline:
        s.busy = true;
        break;
    case PrinterCondition::Error:
        s.busy = true;
        s.selected = true;
        break;
    }
    return s;
}

bool HostPrinter::set_condition(PrinterCondition c) {
    condition_.store(int(c));
    strobe_warned_.store(false);
    LOG_INFO("printer", "printer %s", printer_condition_name(c));
    return true;
}

} // namespace em34xx
