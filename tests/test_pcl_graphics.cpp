// SPDX-License-Identifier: GPL-3.0-or-later
// Raster graphics, rectangular area fills, patterns and the print model.
// Portrait Letter: logical (x, y) is sheet (75 + x, y); ESC * p # Y counts
// from the top margin at dot 150.
#include "pcl/printer.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace {

struct Harness {
    pcl::Printer printer;
    std::vector<pcl::Page> pages;
    std::vector<std::string> diagnostics;

    Harness() {
        printer.set_page_handler([this](pcl::Page&& p) { pages.push_back(std::move(p)); });
        printer.set_diagnostic_handler([this](const std::string& m) { diagnostics.push_back(m); });
    }
    void send(const std::string& s) {
        printer.write(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    }
    const pcl::Page& eject() {
        send("\f");
        return pages.back();
    }
};

// Black pixels in a logical rectangle (end exclusive).
int black(const pcl::Page& page, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            n += page.at(75 + x, y) == 0;
    return n;
}

bool is_black(const pcl::Page& page, int x, int y) { return page.at(75 + x, y) == 0; }

std::string bytes(std::initializer_list<int> list) {
    std::string s;
    for (int b : list)
        s += static_cast<char>(b);
    return s;
}

}  // namespace

TEST_CASE("pcl graphics: rectangle fills at the cursor") {
    Harness h;
    h.send("\x1b*p100x100Y\x1b*c50a20b0P");
    CHECK(h.printer.cursor().x == 100);  // the cursor does not move
    h.send("\x1b*p300x100Y\x1b*c72h24v0P");  // decipoints: 30 x 10 dots
    const pcl::Page& page = h.eject();
    CHECK(black(page, 100, 250, 150, 270) == 50 * 20);
    CHECK(black(page, 300, 250, 330, 260) == 30 * 10);
    CHECK(black(page, 0, 0, 2400, 3300) == 50 * 20 + 30 * 10);
}

TEST_CASE("pcl graphics: erase, shading and cross-hatch fills") {
    Harness h;
    h.send("\x1b*p0x0Y\x1b*c64a64b0P\x1b*p16x16Y\x1b*c8a8b1P");  // black square with a white hole
    h.send("\x1b*p128x0Y\x1b*c45g64a64b2P");                       // 45 % shading: level 36-55
    h.send("\x1b*p256x0Y\x1b*c1g32a32b3P");                        // horizontal lines
    h.send("\x1b*p320x0Y\x1b*c999g3P");                            // no such hatch: ignored
    const pcl::Page& page = h.eject();
    CHECK(black(page, 0, 150, 64, 214) == 64 * 64 - 64);
    CHECK_FALSE(is_black(page, 20, 170));
    CHECK(black(page, 128, 150, 192, 214) == 29 * 64);  // 29/64 of an 8 x 8 tile
    CHECK(black(page, 256, 150, 288, 182) == 32 * 4);   // rows 160, 161, 176, 177
    CHECK(is_black(page, 260, 160));
    CHECK_FALSE(is_black(page, 260, 162));
    CHECK(black(page, 320, 150, 400, 250) == 0);
    CHECK(h.diagnostics.size() == 1);
}

TEST_CASE("pcl graphics: pattern transparency") {
    Harness h;
    h.send("\x1b*p0x0Y\x1b*c64a64b0P\x1b*c10g2P");           // transparent: white pattern pixels leave the black
    h.send("\x1b*p100x0Y\x1b*c0P\x1b*v1O\x1b*c10g2P");        // opaque: they paint white
    const pcl::Page& page = h.eject();
    CHECK(black(page, 0, 150, 64, 214) == 64 * 64);
    CHECK(black(page, 100, 150, 164, 214) == 6 * 64);
}

TEST_CASE("pcl graphics: user-defined patterns") {
    Harness h;
    // 2 x 2 checkerboard as pattern 7: header, then rows 10, 01.
    const std::string pattern = bytes({0, 0, 1, 0, 0, 2, 0, 2, 0x80, 0x40});
    h.send("\x1b*c7g10W" + pattern + "\x1b*p100x100Y\x1b*c4a4b4P");
    h.send("\x1b*c1Q");  // delete temporary patterns
    h.send("\x1b*p200x100Y\x1b*c4P");
    const pcl::Page& page = h.eject();
    CHECK(is_black(page, 100, 250));
    CHECK_FALSE(is_black(page, 101, 250));
    CHECK(is_black(page, 101, 251));
    CHECK(black(page, 100, 250, 104, 254) == 8);
    CHECK(black(page, 200, 250, 204, 254) == 0);
}

TEST_CASE("pcl graphics: text prints in the current pattern") {
    Harness h;
    h.send("\x1b*p0x0Y\x1b*c100a100b0P\x1b*p0x50Y\x1b*v1T" "H");  // white H on black
    const pcl::Page& page = h.eject();
    CHECK_FALSE(is_black(page, 5, 190));  // left stem of the H
    CHECK(is_black(page, 15, 190));
}

TEST_CASE("pcl graphics: raster at 300 and 75 dpi") {
    Harness h;
    h.send("\x1b*p100x100Y\x1b*t300R\x1b*r1A\x1b*b2W" + bytes({0xF0, 0x0F}) + "\x1b*rB");
    CHECK(h.printer.cursor().y == 251);  // one row down
    CHECK(h.printer.cursor().x == 100);
    h.send("\x1b*p50x200Y\x1b*t75R\x1b*r0A\x1b*b1W" + bytes({0x80}) + "\x1b*rB");
    const pcl::Page& page = h.eject();
    CHECK(black(page, 100, 250, 104, 251) == 4);
    CHECK(black(page, 104, 250, 112, 251) == 0);
    CHECK(black(page, 112, 250, 116, 251) == 4);
    CHECK(black(page, 0, 350, 4, 354) == 16);  // 4 x 4 dots, at the left of the logical page
    CHECK(black(page, 0, 0, 2400, 3300) == 24);
}

TEST_CASE("pcl graphics: compression modes 1, 2 and 3") {
    Harness h;
    h.send("\x1b*p0x0Y\x1b*t300R\x1b*r1A");
    h.send("\x1b*b1m4W" + bytes({2, 0xFF, 0, 0}));                  // row 150: FF FF FF 00
    h.send("\x1b*b2m5W" + bytes({0xFE, 0xAA, 0x01, 0xFF, 0x00}));   // row 151: AA AA AA FF 00
    h.send("\x1b*b0m2W" + bytes({0xFF, 0x00}));                     // row 152: FF 00
    h.send("\x1b*b3m2W" + bytes({0x00, 0x0F}));                     // row 153: 0F 00 (seed FF 00)
    h.send("\x1b*b0W");                                             // row 154: seed again
    h.send("\x1b*b3W" + bytes({0x21, 0xAA, 0xBB}));                 // row 155: 0F AA BB
    h.send("\x1b*b2Y");                                             // rows 156, 157 skipped
    h.send("\x1b*b2W" + bytes({0x00, 0x01}));                       // row 158: 01 00 00 (seed zeroed)
    h.send("\x1b*rC\x1b*r1A\x1b*b1W" + bytes({0xFF}));              // compression back to 0
    const pcl::Page& page = h.eject();
    CHECK(black(page, 0, 150, 40, 151) == 24);
    CHECK(black(page, 0, 151, 40, 152) == 4 * 3 + 8);
    CHECK(black(page, 0, 152, 40, 153) == 8);
    CHECK(black(page, 0, 153, 8, 154) == 4);
    CHECK(is_black(page, 7, 153));
    CHECK(black(page, 0, 154, 40, 155) == 4);
    CHECK(black(page, 0, 155, 40, 156) == 4 + 4 + 6);
    CHECK(black(page, 0, 156, 40, 158) == 0);
    CHECK(black(page, 0, 158, 40, 159) == 1);
    CHECK(is_black(page, 7, 158));
    CHECK(black(page, 0, 159, 40, 160) == 8);
}

TEST_CASE("pcl graphics: raster width, height and source transparency") {
    Harness h;
    h.send("\x1b*p0x0Y\x1b*t300R\x1b*r4s2T\x1b*r1A");
    for (int i = 0; i < 3; ++i)
        h.send("\x1b*b1W" + bytes({0xFF}));
    h.send("\x1b*rB\x1b*p100x0Y\x1b*c8a1b0P\x1b*v1N\x1b*r1A\x1b*b1W" + bytes({0x0F}));
    const pcl::Page& page = h.eject();
    CHECK(black(page, 0, 150, 8, 151) == 4);  // clipped to 4 pixels
    CHECK(black(page, 0, 151, 8, 152) == 4);
    CHECK(black(page, 0, 152, 8, 153) == 0);  // beyond 2 rows
    CHECK(black(page, 100, 150, 108, 151) == 4);  // the white half painted white
    CHECK_FALSE(is_black(page, 100, 150));
}

TEST_CASE("pcl graphics: text ends raster graphics") {
    Harness h;
    h.send("\x1b*p40x0Y\x1b*t300R\x1b*r1A\x1b*b1W" + bytes({0xFF}) + "\x1b*p+30X" "A");
    // The cursor command ended raster graphics: x returned to 40, then +30.
    CHECK(h.printer.cursor().x == 40 + 30 + 30);
    CHECK(h.printer.cursor().y == 151);
}
