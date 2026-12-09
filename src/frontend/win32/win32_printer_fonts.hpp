// SPDX-License-Identifier: GPL-3.0-or-later
// The printer's fonts from Windows, for em34xxw: each of the LaserJet
// III's internal fonts is drawn with the family tray/host_fonts.hpp names
// for Windows (Courier New, Lucida Console, Times New Roman, Arial; all
// installed with Windows 7 and later), rasterised by GDI from the outline
// (GetGlyphOutline, 8-bit grey). When GDI substitutes another face, that is
// logged once; no dialog. Usable from any thread (the output tray renders
// on a worker thread): each face has its own memory DC.
#pragma once

#include "pcl/font.hpp"
#include "tray/host_fonts.hpp"

#include <memory>
#include <mutex>
#include <set>
#include <string>

namespace em34xx::win32 {

class Win32PrinterFonts : public pcl::FontProvider {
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

} // namespace em34xx::win32
