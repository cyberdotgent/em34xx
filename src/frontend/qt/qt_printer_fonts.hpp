// SPDX-License-Identifier: GPL-3.0-or-later
// The printer's fonts from the host, for em34xx-qt: each of the LaserJet
// III's internal fonts is drawn with the family tray/host_fonts.hpp names
// for Linux (Liberation Mono / Serif / Sans, DejaVu Sans Mono). When the
// system substitutes another family, that is said once on stderr (which
// family, what it fell back to, and the package that has it); no dialog:
// the defaults are on almost every desktop. Usable from any thread (the
// output tray renders on a worker thread).
#pragma once

#include "pcl/font.hpp"
#include "tray/host_fonts.hpp"

#include <memory>
#include <mutex>
#include <set>
#include <string>

namespace em34xx::qt {

class QtPrinterFonts : public pcl::FontProvider {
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

} // namespace em34xx::qt
