// SPDX-License-Identifier: GPL-3.0-or-later
#include "tray/host_fonts.hpp"

#include "pcl/font.hpp"

namespace em34xx {

FontPlatform this_font_platform() {
#if defined(_WIN32)
    return FontPlatform::Windows;
#elif defined(__APPLE__)
    return FontPlatform::MacOS;
#else
    return FontPlatform::Linux;
#endif
}

// Installed by default (documented):
// - Windows 7: Courier New, Lucida Console, Times New Roman, Arial
//   (Microsoft Typography, "Windows 7 font list").
// - macOS 11 Big Sur: Courier New, Menlo, Times New Roman, Arial are among
//   the fonts "installed and enabled automatically" (Apple, "Fonts included
//   with macOS Big Sur", HT211240), not the downloadable ones.
// - Linux: no standard set; Liberation (fonts-liberation / liberation-fonts)
//   and DejaVu (fonts-dejavu / dejavu-fonts) are the most widely installed
//   libre families [hypothesis: by distribution defaults and dependants such
//   as LibreOffice and browsers]. A front end warns when they are missing.
const char* default_host_family(uint16_t typeface, FontPlatform platform) {
    switch (typeface) {
    case pcl::kLinePrinter:
        return platform == FontPlatform::Windows ? "Lucida Console"
               : platform == FontPlatform::MacOS ? "Menlo"
                                                 : "DejaVu Sans Mono";
    case pcl::kCgTimes:
        return platform == FontPlatform::Linux ? "Liberation Serif" : "Times New Roman";
    case pcl::kUnivers:
        return platform == FontPlatform::Linux ? "Liberation Sans" : "Arial";
    default:
        return platform == FontPlatform::Linux ? "Liberation Mono" : "Courier New";
    }
}

const std::string& HostFontChoice::for_typeface(uint16_t typeface) const {
    switch (typeface) {
    case pcl::kLinePrinter: return line_printer;
    case pcl::kCgTimes: return cg_times;
    case pcl::kUnivers: return univers;
    default: return courier;
    }
}

void HostFontFamilies::set(const HostFontChoice& choice) {
    std::lock_guard<std::mutex> g(mu_);
    choice_ = choice;
}

std::string HostFontFamilies::family(uint16_t typeface, FontPlatform platform) const {
    std::lock_guard<std::mutex> g(mu_);
    const std::string& chosen = choice_.for_typeface(typeface);
    return chosen.empty() ? std::string(default_host_family(typeface, platform)) : chosen;
}

const char* laserjet_font_name(uint16_t typeface) {
    switch (typeface) {
    case pcl::kLinePrinter: return "Line Printer";
    case pcl::kCgTimes: return "CG Times";
    case pcl::kUnivers: return "Univers";
    default: return "Courier";
    }
}

const char* linux_font_package(uint16_t typeface) {
    return typeface == pcl::kLinePrinter ? "fonts-dejavu-core (Debian, Ubuntu) or dejavu-sans-mono-fonts (Fedora)"
                                         : "fonts-liberation (Debian, Ubuntu) or liberation-fonts (Fedora)";
}

} // namespace em34xx
