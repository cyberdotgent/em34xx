// SPDX-License-Identifier: GPL-3.0-or-later
// The printer's fonts from macOS, for em34xx.app: each of the LaserJet
// III's internal fonts is drawn with the family tray/host_fonts.hpp names
// for macOS (Courier New, Menlo, Times New Roman, Arial; all installed with
// macOS 11 and later), rasterised by Core Text into an 8-bit grey bitmap.
// When Core Text substitutes another family, that is logged once; no
// dialog. Usable from any thread (the output tray renders on a worker
// thread): faces are immutable and each glyph has its own bitmap context.
// Plain C++ interface, so that C++ and Objective-C++ can include it.
#pragma once

#include "pcl/font.hpp"
#include "tray/host_fonts.hpp"

#include <memory>
#include <mutex>
#include <set>
#include <string>

namespace em34xx::cocoa {

class CocoaPrinterFonts : public pcl::FontProvider {
public:
    std::unique_ptr<pcl::Font> open(const pcl::FontRequest& request) override;
    // The families to open from now on (a session's printer settings).
    void set_choice(const HostFontChoice& choice) { families_.set(choice); }

private:
    HostFontFamilies families_;
    void warn_once(const std::string& wanted, const std::string& got, uint16_t typeface);
    std::mutex mu_;
    std::set<std::string> warned_;
};

} // namespace em34xx::cocoa
