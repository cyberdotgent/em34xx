// SPDX-License-Identifier: GPL-3.0-or-later
// Macros (ESC & f), overlays, the HP-GL/2 stub and the Universal Exit Language.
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
    double x() const { return printer.cursor().x; }
};

int black(const pcl::Page& page, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            n += page.at(x, y) == 0;
    return n;
}

}  // namespace

TEST_CASE("pcl macro: definition records, execute replays") {
    Harness h;
    h.send("\x1b&f5y0X" "AB\x1b&a+3C\x1b&f1X");
    CHECK(h.x() == 0);
    CHECK_FALSE(h.printer.page_pending());
    h.send("\x1b&f5y2X");
    CHECK(h.x() == 150);
    CHECK(h.printer.page_pending());
    h.send("\x1b&f2X");
    CHECK(h.x() == 300);
    h.send("\x1b&f7y2X");  // not defined
    CHECK(h.x() == 300);
    CHECK(h.diagnostics.size() == 1);
}

TEST_CASE("pcl macro: the stop command is found byte by byte, not inside payloads") {
    Harness h;
    const std::string body = std::string("\x1b*b7W") + "\x1b&f1X\x1b" "E" + "C";
    const std::string stream = "\x1b&f1y0X" + body + "\x1b&f1X\x1b&f2X";
    for (char ch : stream)
        h.send(std::string(1, ch));
    // The macro drew one raster row and printed C: implicit raster start at
    // x 0, the text ended raster graphics, C advanced 30.
    CHECK(h.x() == 30);
}

TEST_CASE("pcl macro: call restores the environment, execute keeps it") {
    Harness h;
    h.send("\x1b&f1y0X\x1b(s16.67H" "A\x1b&f1X");
    h.send("\x1b&f3X" "A");  // call: Line Printer inside, Courier after
    CHECK(h.x() == doctest::Approx(18 + 30));
    h.send("\x1b&f2X" "A");  // execute: Line Printer stays
    CHECK(h.x() == doctest::Approx(18 + 30 + 18 + 18));
}

TEST_CASE("pcl macro: overlay on every page, cursor kept") {
    Harness h;
    h.send("\x1b&f9y0X\x1b*p0x0Y\x1b*c100a10b0P\x1b&f1X\x1b&f4X");
    h.send("\x1b*p500x500YA\f\f");
    REQUIRE(h.pages.size() == 2);
    for (const pcl::Page& page : h.pages)
        CHECK(black(page, 75, 150, 175, 160) == 1000);
    CHECK(h.x() == 530);
    h.send("\x1b&f5X\f");
    CHECK(black(h.pages.back(), 75, 150, 175, 160) == 0);
}

TEST_CASE("pcl macro: ESC E deletes temporary macros only, and is ignored inside one") {
    Harness h;
    h.send("\x1b&f1y0XA\x1b&f1X\x1b&f10X");  // permanent
    h.send("\x1b&f2y0XB\x1b" "E\x1b&f1X");  // temporary, with ESC E inside
    h.send("\x1b&f2y2X");
    CHECK(h.x() == 30);  // ESC E in the macro did nothing
    h.send("\x1b" "E");
    h.send("\x1b&f1y2X\x1b&f2y2X");
    CHECK(h.x() == 30);
}

TEST_CASE("pcl macro: HP-GL/2 is skipped up to ESC % # A") {
    Harness h;
    h.send("\x1b%0BIN;SP1;PD100,100;LB\x1b&a5C;\x1b%0A");
    CHECK(h.x() == 0);
    CHECK_FALSE(h.printer.page_pending());
    CHECK(h.diagnostics.size() == 1);
    h.send("A");
    CHECK(h.x() == 30);
    h.send("\x1b%1BPD;\x1b" "EA");  // ESC E leaves HP-GL/2 too
    CHECK(h.x() == 30);
    CHECK(h.pages.size() == 1);
}

TEST_CASE("pcl macro: Universal Exit Language resets like ESC E") {
    Harness h;
    h.send("\x1b&l1O\x1b%-12345X");
    CHECK(h.printer.logical_width() == 2400);
}
