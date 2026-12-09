// SPDX-License-Identifier: GPL-3.0-or-later
// A profile session's printer settings (config/profile.hpp, ProfilePrinter)
// in the output tray's terms: the paper under Proprinter output and the
// host fonts (docs/output-tray.md, "Paper" and "Fonts").
#pragma once

#include "config/profile.hpp"
#include "tray/host_fonts.hpp"
#include "tray/paper.hpp"

namespace em34xx {

struct PrinterLook {
    PaperStyle paper = PaperStyle::Plain;
    HostFontChoice fonts;
};

inline PrinterLook printer_look(const ProfilePrinter& p) {
    PrinterLook look;
    parse_paper_style(p.paper, look.paper);   // "" or unknown: plain
    look.fonts.courier = p.courier;
    look.fonts.line_printer = p.line_printer;
    look.fonts.cg_times = p.cg_times;
    look.fonts.univers = p.univers;
    return look;
}

} // namespace em34xx
