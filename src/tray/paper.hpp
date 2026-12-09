// SPDX-License-Identifier: GPL-3.0-or-later
// Listing paper under a printed page: what a Proprinter's continuous form
// looks like, for the output tray's preview and for printing through the
// host (docs/output-tray.md, "Paper"). Front-end neutral. The look follows
// the virtual1403 project's sample page, measured from its output only.
#pragma once

#include "pcl/font.hpp"
#include "pcl/page.hpp"
#include "tray/tray_render.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace em34xx {

enum class PaperStyle {
    Plain,     // tractor-feed paper: the strips' holes, nothing printed
    GreenBar,  // pale green bands of three lines, a ruled frame, line numbers
    BlueBar,   // the same in blue
};

// "plain", "green", "blue" (profile files).
const char* paper_style_name(PaperStyle s);
bool parse_paper_style(const std::string& text, PaperStyle& out);
// "Plain", "Green bar", "Blue bar" (dialogs).
const char* paper_style_label(PaperStyle s);

// A colour picture for a screen or a print dialog: 8 bits a channel, RGB,
// rows top down, 3 * width bytes a row.
struct RgbImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgb;
};

// The page on its paper, scaled down like scale_page() to fit max_width x
// max_height (never up): a fanfold page (pcl::Page::fanfold) gets the form
// of `style` under its toner, any other page white paper. `page_number`
// (from 1) is printed in the form's corner; `fonts` gives the form's
// lettering (null: the built-in fallback). The page must be upright.
RgbImage page_on_paper(const pcl::Page& page, PaperStyle style, int page_number, pcl::FontProvider* fonts,
                       int max_width, int max_height);

// The same from a page already scaled with scale_page(): `page` gives the
// sheet's size and whether it is fanfold.
RgbImage page_on_paper(const GreyImage& toner, const pcl::Page& page, PaperStyle style, int page_number,
                       pcl::FontProvider* fonts);

} // namespace em34xx
