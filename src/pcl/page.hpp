// SPDX-License-Identifier: GPL-3.0-or-later
// A printed sheet and a dependency-free BMP writer for it.
#pragma once

#include <cstdint>
#include <ostream>
#include <vector>

namespace pcl {

// One side of a sheet as it leaves the printer: portrait, short edge first,
// whatever the orientation of its contents. 8-bit grey, row-major from the
// top-left corner, 255 = paper and 0 = toner. The LaserJet III is a bilevel
// device, so the printer only writes 0 and 255.
struct Page {
    int width = 0;   // pixels
    int height = 0;  // pixels
    int dpi = 300;
    int copies = 1;  // ESC & l # X in effect when the page was ejected
    // ESC & l # O of the contents when the page was ejected: 0 portrait,
    // 1 landscape (text runs up the sheet), 2 reverse portrait, 3 reverse
    // landscape. An orientation change ejects the page first, so one page
    // has one orientation.
    int orientation = 0;
    // Continuous forms (Printer::kFanfoldPaper): what a front end may draw
    // as listing paper (src/tray/paper.hpp).
    bool fanfold = false;
    std::vector<uint8_t> pixels;

    uint8_t at(int x, int y) const { return pixels[static_cast<size_t>(y) * width + x]; }
};

// Writes an 8-bit greyscale BMP (palette, bottom-up rows). False on a stream error.
bool write_bmp(const Page& page, std::ostream& out);

}  // namespace pcl
