// SPDX-License-Identifier: GPL-3.0-or-later
// A printer on the parallel port that appends every byte it is sent to a
// file, as it arrives: the raw stream the terminal's firmware produces
// (--printer-capture). Always on line and ready.
#pragma once

#include "machine/peripherals.hpp"

#include <cstdio>
#include <string>

namespace em34xx {

class PrinterCapture : public ParallelDevice {
public:
    PrinterCapture() = default;
    ~PrinterCapture() override;
    PrinterCapture(const PrinterCapture&) = delete;
    PrinterCapture& operator=(const PrinterCapture&) = delete;

    bool open(const std::string& path, std::string& error);

    void strobe(uint8_t data) override;
    void init() override;
    ParallelStatus status() const override;

private:
    std::FILE* file_ = nullptr;
    unsigned long long bytes_ = 0;
};

} // namespace em34xx
