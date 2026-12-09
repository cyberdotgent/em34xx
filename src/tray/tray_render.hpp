// SPDX-License-Identifier: GPL-3.0-or-later
// Turning a stored job back into pages, for the output tray's preview and
// for printing through the host (docs/output-tray.md). Front-end neutral.
#pragma once

#include "pcl/font.hpp"
#include "pcl/page.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace em34xx {

// Replay output.prn through a fresh printer: the first `setup` bytes put the
// printer in the state the terminal left it in (anything they print is
// dropped), the rest is the job; a page still in the printer at the end is
// ejected. Each page goes to `page`; returns how many there were.
// `fonts`: the host's faces (null = the built-in fallback).
unsigned render_job(const uint8_t* bytes, size_t size, size_t setup, pcl::FontProvider* fonts,
                    const std::function<void(pcl::Page&&)>& page);
std::vector<pcl::Page> render_job(const std::vector<uint8_t>& bytes, size_t setup, pcl::FontProvider* fonts);

// Where the first mark on paper comes from: the offset of the byte after
// which the printer, fed `bytes` after `setup`, first has a page with marks
// (or ejects one); `size` when it never does.
size_t first_mark(const uint8_t* bytes, size_t size, const uint8_t* setup, size_t setup_size);

// A greyscale picture for a screen: 8 bits, 255 = paper, rows top down,
// `width` bytes a row.
struct GreyImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;
};

// `page` scaled down (area average) to fit max_width x max_height, aspect
// kept; never scaled up.
GreyImage scale_page(const pcl::Page& page, int max_width, int max_height);

// A line of text from the job for the tray's list: the first line with at
// least three letters once printer commands are taken out, with runs of
// spaces made one, at most 80 characters. "" when there is none. A
// heuristic: PCL and Proprinter text is ASCII; escape sequences are skipped
// by their usual shape.
std::string job_title(const uint8_t* bytes, size_t size);

// `page` turned so that its contents read upright, as a screen or a print
// dialog shows them: a landscape page comes out wider than tall. The sheet
// a printer ejects is portrait whatever its contents (pcl/page.hpp).
pcl::Page upright(pcl::Page page);

// Whether a page, once upright, is printed in landscape.
inline bool is_landscape(const pcl::Page& p) { return p.width > p.height; }

// Paper size of a page in inches (for a print dialog).
inline double page_width_inches(const pcl::Page& p) { return p.dpi ? double(p.width) / p.dpi : 0; }
inline double page_height_inches(const pcl::Page& p) { return p.dpi ? double(p.height) / p.dpi : 0; }

} // namespace em34xx
