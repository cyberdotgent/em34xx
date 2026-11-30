// SPDX-License-Identifier: GPL-3.0-or-later
// The printer on a terminal's parallel port: em34xx's LaserJet III that also
// takes IBM Proprinter commands (src/pcl, docs/pcl.md). Every byte the
// terminal strobes goes to it, and optionally to a raw capture file too;
// finished pages go to a PageSink. Always on line, ready and with paper.
#pragma once

#include "machine/peripherals.hpp"
#include "pcl/printer.hpp"

#include <condition_variable>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace em34xx {

// Where printed pages go. Called on the emulation thread with the machine
// lock held: an implementation must not block.
class PageSink {
public:
    virtual ~PageSink() = default;
    virtual void page(pcl::Page&& page) = 0;
};

// Writes each page as page-NNNN.bmp (300 dpi, 8-bit grey) into a folder, on
// its own thread. Numbering continues after the highest page already there.
class PageFolder : public PageSink {
public:
    PageFolder() = default;
    ~PageFolder() override;   // writes what is queued, then stops
    PageFolder(const PageFolder&) = delete;
    PageFolder& operator=(const PageFolder&) = delete;

    bool open(const std::string& dir, std::string& error);
    void page(pcl::Page&& page) override;

private:
    void run();

    std::string dir_;
    unsigned next_ = 1;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<pcl::Page> queue_;
    bool stop_ = false;
    std::thread thread_;
};

class HostPrinter : public ParallelDevice {
public:
    explicit HostPrinter(PageSink* pages);   // not owned; null = pages are dropped
    ~HostPrinter() override;                 // prints a page still in the printer
    HostPrinter(const HostPrinter&) = delete;
    HostPrinter& operator=(const HostPrinter&) = delete;

    // Also append every byte to `path`, raw (--printer-capture).
    bool capture_to(const std::string& path, std::string& error);

    // The host's job has been printed (its controller says so): a page
    // still in the printer comes out, so no job shares a sheet with the next.
    void end_of_job();

    void strobe(uint8_t data) override;
    void init() override;
    ParallelStatus status() const override;

private:
    pcl::Printer printer_;
    std::FILE* capture_ = nullptr;
    unsigned long long bytes_ = 0;
};

} // namespace em34xx
