// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/printer_capture.hpp"

#include "util/log.hpp"

#include <cerrno>
#include <cstring>

namespace em34xx {

PrinterCapture::~PrinterCapture() {
    if (file_) std::fclose(file_);
}

bool PrinterCapture::open(const std::string& path, std::string& error) {
    file_ = std::fopen(path.c_str(), "ab");
    if (!file_) {
        error = "printer capture " + path + ": " + std::strerror(errno);
        return false;
    }
    LOG_INFO("printer", "capturing the printer port to %s", path.c_str());
    return true;
}

void PrinterCapture::strobe(uint8_t data) {
    LOG_TRACE("printer", "byte %02X", data);
    ++bytes_;
    std::fputc(data, file_);
}

void PrinterCapture::init() {
    LOG_DEBUG("printer", "nINIT after %llu bytes", bytes_);
    std::fflush(file_);
}

ParallelStatus PrinterCapture::status() const {
    ParallelStatus s;
    s.error = false;
    s.selected = true;
    return s;
}

} // namespace em34xx
