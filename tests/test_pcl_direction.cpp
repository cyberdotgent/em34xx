// SPDX-License-Identifier: GPL-3.0-or-later
// Print direction (ESC & a # P) and raster presentation mode (ESC * r # F).
#include "pcl/printer.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace {

struct Harness {
    pcl::Printer printer;
    std::vector<pcl::Page> pages;

    Harness() { printer.set_page_handler([this](pcl::Page&& p) { pages.push_back(std::move(p)); }); }
    void send(const std::string& s) {
        printer.write(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    }
    const pcl::Page& eject() {
        send("\f");
        return pages.back();
    }
};

// Sheet pixels, end exclusive.
int black(const pcl::Page& page, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            n += page.at(x, y) == 0;
    return n;
}

struct Box {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1, count = 0;
};

Box marks(const pcl::Page& page) {
    Box b;
    for (int y = 0; y < page.height; ++y)
        for (int x = 0; x < page.width; ++x)
            if (page.at(x, y) == 0) {
                b.x0 = std::min(b.x0, x);
                b.y0 = std::min(b.y0, y);
                b.x1 = std::max(b.x1, x + 1);
                b.y1 = std::max(b.y1, y + 1);
                ++b.count;
            }
    return b;
}

}  // namespace

// Portrait Letter: the logical page is 2400 x 3300 dots, 75 dots in from the
// left edge of the sheet.
TEST_CASE("pcl direction: the cursor stays put and the text area turns") {
    Harness h;
    h.send("\x1b&a90P");
    // Default cursor (0, 187.5) is now 187.5 dots from the new left edge
    // (the bottom of the page), at the new top (the old left edge).
    CHECK(h.printer.cursor().x == doctest::Approx(3300 - 187.5));
    CHECK(h.printer.cursor().y == 0);
    // Left margin 0 became the top margin, the top margin (150) the right margin.
    h.send("\x1b&a0R");  // first line: top margin 0 + 3/4 VMI
    CHECK(h.printer.cursor().y == doctest::Approx(37.5));
    h.send("\r");
    CHECK(h.printer.cursor().x == doctest::Approx(150));  // left margin: the old bottom margin
    h.send("\x1b&a0P");  // and back again
    h.send("\x1b&a0R\r");
    CHECK(h.printer.cursor().x == 0);
    CHECK(h.printer.cursor().y == doctest::Approx(187.5));
}

TEST_CASE("pcl direction: fills and text turn with the coordinate system") {
    Harness h;
    h.send("\x1b&a90P\x1b*p100x200Y\x1b*c10a20b0P");
    // Frame u 100..109 runs up the sheet from y 3199; v 200..219 is x 200..219.
    const pcl::Page& page = h.eject();
    CHECK(black(page, 275, 3190, 295, 3200) == 200);
    CHECK(marks(page).count == 200);

    Harness t;
    t.send("\x1b&a180P\x1b&a0R\rH");  // first line, upside down
    const Box b = marks(t.eject());
    CHECK(b.x1 > 75 + 2400 - 30);  // at the right edge of the logical page
    CHECK(b.x1 <= 75 + 2400);
    CHECK(b.y0 >= 3300 - 188 - 4);  // the glyph hangs from the turned base line (pen radius 2)
    CHECK(b.y1 > 3300 - 188 + 30);
    CHECK(b.y1 < 3300 - 150);
}

TEST_CASE("pcl direction: raster presentation mode 3 prints along the sheet width") {
    // Landscape: the PCL x axis runs up the sheet.
    Harness h;
    h.send("\x1b&l1O\x1b*p100x200Y\x1b*t300R\x1b*r1A\x1b*b1W\xF0\x1b*b1W\xF0\x1b*rB");
    CHECK(h.printer.cursor().x == 98);  // two rows, towards -x
    Box b = marks(h.eject());
    CHECK(b.count == 8);
    CHECK(b.x1 - b.x0 == 4);  // rows across the sheet
    CHECK(b.y1 - b.y0 == 2);

    Harness m;
    m.send("\x1b&l1O\x1b*r0F\x1b*p100x200Y\x1b*t300R\x1b*r1A\x1b*b1W\xF0\x1b*b1W\xF0\x1b*rB");
    CHECK(m.printer.cursor().y == 352);
    b = marks(m.eject());
    CHECK(b.x1 - b.x0 == 2);  // mode 0: rows along the logical page, up the sheet
    CHECK(b.y1 - b.y0 == 4);
}
