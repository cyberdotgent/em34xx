// SPDX-License-Identifier: GPL-3.0-or-later
#include "font.hpp"

namespace pcl {

const std::vector<std::string>& host_families(uint16_t typeface) {
    static const std::vector<std::string> courier = {
        "Courier New", "Courier", "Liberation Mono", "Nimbus Mono PS", "Nimbus Mono L",
        "DejaVu Sans Mono", "Menlo", "Consolas", "monospace"};
    // Line Printer is a narrow sans-serif monospace.
    static const std::vector<std::string> line_printer = {
        "Letter Gothic", "Lucida Console", "Consolas", "Menlo", "DejaVu Sans Mono",
        "Liberation Mono", "Courier New", "monospace"};
    static const std::vector<std::string> cg_times = {
        "CG Times", "Times New Roman", "Times", "Liberation Serif", "Nimbus Roman",
        "Nimbus Roman No9 L", "DejaVu Serif", "serif"};
    static const std::vector<std::string> univers = {
        "Univers", "Arial", "Helvetica", "Liberation Sans", "Nimbus Sans", "Nimbus Sans L",
        "DejaVu Sans", "sans-serif"};
    switch (typeface) {
    case kLinePrinter:
        return line_printer;
    case kCgTimes:
        return cg_times;
    case kUnivers:
        return univers;
    default:
        return courier;
    }
}

}  // namespace pcl
