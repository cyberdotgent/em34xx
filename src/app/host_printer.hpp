// SPDX-License-Identifier: GPL-3.0-or-later
// The printer on a terminal's parallel port: em34xx's LaserJet III that also
// takes IBM Proprinter commands (src/pcl, docs/pcl.md). Every byte the
// terminal strobes goes to the output tray's recorder (docs/output-tray.md),
// to the printer when pages are wanted now (a PageSink: finished pages), and
// optionally to a raw capture file. On line, ready and with paper unless the
// monitor's `printer` command puts it in another condition.
#pragma once

#include "machine/peripherals.hpp"
#include "pcl/printer.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace em34xx {

class JobRecorder;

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
    // Neither is owned. pages null: no pages now (nothing is rendered);
    // recorder null: no output tray.
    explicit HostPrinter(PageSink* pages, JobRecorder* recorder = nullptr);
    ~HostPrinter() override;                 // prints a page still in the printer
    HostPrinter(const HostPrinter&) = delete;
    HostPrinter& operator=(const HostPrinter&) = delete;

    // Also append every byte to `path`, raw (--printer-capture).
    bool capture_to(const std::string& path, std::string& error);

    // The host's job has been printed (its controller says so): a page
    // still in the printer comes out, so no job shares a sheet with the next,
    // and the tray's job ends. `source` labels it ("Session 2").
    void end_of_job(const std::string& source = "");

    void strobe(uint8_t data) override;
    void init() override;
    ParallelStatus status() const override;
    bool set_condition(PrinterCondition c) override;
    PrinterCondition condition() const override { return PrinterCondition(condition_.load()); }

private:
    pcl::Printer printer_;
    PageSink* pages_;
    JobRecorder* recorder_;
    std::FILE* capture_ = nullptr;
    unsigned long long bytes_ = 0;
    std::atomic<int> condition_{int(PrinterCondition::Ready)};
    std::atomic<bool> strobe_warned_{false};
};

} // namespace em34xx
