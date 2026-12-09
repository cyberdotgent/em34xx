// SPDX-License-Identifier: GPL-3.0-or-later
// Which of the host's fonts stands in for each of the LaserJet III's
// internal fonts (docs/output-tray.md, "Fonts"). Each platform's choice is
// a font its oldest supported release installs by default, so the printer
// looks the same on every machine of that platform:
//
//   LaserJet III   Windows 7+        macOS 11+         Linux
//   Courier        Courier New       Courier New       Liberation Mono
//   Line Printer   Lucida Console    Menlo             DejaVu Sans Mono
//   CG Times       Times New Roman   Times New Roman   Liberation Serif
//   Univers        Arial             Arial             Liberation Sans
//
// Liberation's faces are metric-compatible with Courier New, Times New Roman
// and Arial, so proportional text sets the same on all three platforms.
// Front ends own the rasterising (pcl::FontProvider); this is only the
// choice.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>

namespace em34xx {

enum class FontPlatform { Windows, MacOS, Linux };

// The platform this build is for.
FontPlatform this_font_platform();

// The family for a pcl typeface (pcl::kCourier, kLinePrinter, kCgTimes,
// kUnivers; anything else is taken as Courier).
const char* default_host_family(uint16_t typeface, FontPlatform platform);
inline const char* default_host_family(uint16_t typeface) {
    return default_host_family(typeface, this_font_platform());
}

// The LaserJet III's name for the typeface ("Courier"), for messages.
const char* laserjet_font_name(uint16_t typeface);

// Where a Linux user gets the default families (for a warning): the
// package name on Debian/Ubuntu and Fedora.
const char* linux_font_package(uint16_t typeface);

// The user's choice of host families for the four faces (a profile
// session's printer settings); "" = the platform's default.
struct HostFontChoice {
    std::string courier, line_printer, cg_times, univers;
    const std::string& for_typeface(uint16_t typeface) const;
    bool operator==(const HostFontChoice& o) const {
        return courier == o.courier && line_printer == o.line_printer && cg_times == o.cg_times &&
               univers == o.univers;
    }
};

// The family a front end's provider opens for `typeface`: the choice, or
// the default. A provider keeps one HostFontFamilies and is told the
// choice before a job renders; safe from the preview thread.
class HostFontFamilies {
public:
    void set(const HostFontChoice& choice);
    std::string family(uint16_t typeface, FontPlatform platform) const;

private:
    mutable std::mutex mu_;
    HostFontChoice choice_;
};

} // namespace em34xx
