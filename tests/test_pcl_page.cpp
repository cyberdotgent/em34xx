// SPDX-License-Identifier: GPL-3.0-or-later
// Page model and cursor of the PCL printer: positions in dots (1/300 inch).
#include "pcl/printer.hpp"

#include <doctest/doctest.h>

#include <sstream>
#include <string>
#include <vector>

namespace {

struct Harness {
    pcl::Printer printer;
    std::vector<pcl::Page> pages;

    Harness() {
        printer.set_page_handler([this](pcl::Page&& p) { pages.push_back(std::move(p)); });
    }
    void send(const std::string& s) {
        printer.write(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    }
    double x() const { return printer.cursor().x; }
    double y() const { return printer.cursor().y; }
};

constexpr double kFirstLine = 150 + 0.75 * 50;  // top margin + 3/4 VMI

}  // namespace

TEST_CASE("pcl page: power-on defaults are Letter portrait, 6 lpi, 10 cpi") {
    Harness h;
    CHECK(h.printer.logical_width() == 2400);
    CHECK(h.printer.logical_length() == 3300);
    CHECK(h.x() == 0);
    CHECK(h.y() == kFirstLine);
    h.send("abc");
    CHECK(h.x() == 90);
    h.send("\r\n");
    CHECK(h.x() == 0);
    CHECK(h.y() == kFirstLine + 50);
    h.send("ab\b\b\b");  // backspace stops at the left margin
    CHECK(h.x() == 0);
    CHECK(h.printer.page_pending());  // text marked it
}

TEST_CASE("pcl page: line termination modes") {
    Harness h;
    h.send("ab\n");
    CHECK(h.x() == 60);
    h.send("\x1b&k2Gab\n");
    CHECK(h.x() == 0);
    h.send("\x1b&k1Gab\r");
    CHECK(h.x() == 0);
    CHECK(h.y() == kFirstLine + 3 * 50);
    h.send("\x1b&k0Gab\r");
    CHECK(h.y() == kFirstLine + 3 * 50);
}

TEST_CASE("pcl page: form feed ejects a blank sheet; perforation skip") {
    Harness h;
    h.send("\f");
    REQUIRE(h.pages.size() == 1);
    CHECK(h.pages[0].width == 2550);
    CHECK(h.pages[0].height == 3300);
    CHECK(h.pages[0].dpi == 300);
    CHECK(h.pages[0].at(1000, 1000) == 255);

    // 60 lines on Letter: the 60th line feed passes the bottom margin.
    h.send(std::string(59, '\n'));
    CHECK(h.pages.size() == 1);
    h.send("\n");
    CHECK(h.pages.size() == 2);
    CHECK(h.y() == kFirstLine);

    // Without perforation skip it runs to the bottom of the logical page.
    h.send("\x1b&l0L" + std::string(62, '\n'));
    CHECK(h.pages.size() == 2);
    h.send("\n");
    CHECK(h.pages.size() == 3);
}

TEST_CASE("pcl page: page size and orientation") {
    Harness h;
    h.send("\x1b&l26A");
    CHECK(h.printer.logical_width() == 2338);
    CHECK(h.printer.logical_length() == 3507);
    h.send("\x1b&l1O");
    CHECK(h.printer.logical_width() == 3389);
    CHECK(h.printer.logical_length() == 2480);
    h.send("\x1b&l3a0O");  // combined: Legal, then portrait
    CHECK(h.printer.logical_width() == 2400);
    CHECK(h.printer.logical_length() == 4200);
    h.send("\x1b&l99A");  // unknown size: ignored
    CHECK(h.printer.logical_length() == 4200);
    h.send("\f");
    REQUIRE(h.pages.size() == 1);
    CHECK(h.pages[0].height == 4200);
}

TEST_CASE("pcl page: cursor positioning in columns, rows, decipoints and dots") {
    Harness h;
    h.send("\x1b&a10C");
    CHECK(h.x() == 300);
    h.send("\x1b&a+5C");
    CHECK(h.x() == 450);
    h.send("\x1b&a-0.5C");
    CHECK(h.x() == 435);
    h.send("\x1b&a720H");
    CHECK(h.x() == 300);
    h.send("\x1b*p100X");
    CHECK(h.x() == 100);
    h.send("\x1b*p-200X");  // relative, clamped at the left of the logical page
    CHECK(h.x() == 0);
    h.send("\x1b&a2R");
    CHECK(h.y() == kFirstLine + 100);
    h.send("\x1b&a720V");
    CHECK(h.y() == 150 + 300);
    h.send("\x1b*p+10Y");
    CHECK(h.y() == 460);
    h.send("\x1b*p0Y");
    CHECK(h.y() == 150);

    h.send("\x1b*p10x20Y\x1b&f0S\x1b*p500x600Y");
    CHECK(h.x() == 500);
    h.send("\x1b&f1S");
    CHECK(h.x() == 10);
    CHECK(h.y() == 170);
}

TEST_CASE("pcl page: VMI, HMI and lines per inch") {
    Harness h;
    h.send("\x1b&l8D\n");
    CHECK(h.y() == kFirstLine + 37.5);
    h.send("\x1b&l12C\n");
    CHECK(h.y() == kFirstLine + 37.5 + 75);
    h.send("\x1b&k6HA");  // 6/120 inch
    CHECK(h.x() == 15);
    h.send("\x1b&l5D");  // not a valid lpi: ignored
    h.send("\n");
    CHECK(h.y() == kFirstLine + 37.5 + 150);
}

TEST_CASE("pcl page: margins, tabs and end-of-line wrap") {
    Harness h;
    h.send("\x1b&a5L\r");
    CHECK(h.x() == 150);
    h.send("\t");
    CHECK(h.x() == 150 + 240);
    h.send("\r\x1b&a9M\x1b&s0C");  // right margin at the right of column 9 (300 dots)
    h.send("abcde");
    CHECK(h.x() == 300);
    const double y = h.y();
    h.send("f");
    CHECK(h.x() == 180);
    CHECK(h.y() == y + 50);
    h.send("\x1b" "9\r");  // clear margins
    CHECK(h.x() == 0);
}

TEST_CASE("pcl page: top margin and text length") {
    Harness h;
    h.send("\x1b&l6E");  // 6 lines = 1 inch
    h.send("\x1b&a0R");
    CHECK(h.y() == 300 + 37.5);
    h.send("\x1b&l2F\n");  // two lines of text
    CHECK(h.pages.empty());
    h.send("\n");
    CHECK(h.pages.size() == 1);
}

TEST_CASE("pcl page: copies, registration and ESC E") {
    Harness h;
    h.send("\x1b&l3X\x1b&a10C\x1b&l1O\f");
    REQUIRE(h.pages.size() == 1);
    CHECK(h.pages[0].copies == 3);
    h.send("\x1b" "E");
    CHECK(h.x() == 0);
    CHECK(h.y() == kFirstLine);
    CHECK(h.printer.logical_width() == 2400);
    h.send("\f");
    REQUIRE(h.pages.size() == 2);
    CHECK(h.pages[1].copies == 1);
}

TEST_CASE("pcl page: what the manuals say page commands reset") {
    Harness h;
    h.send("\x1b&l8D\x1b&l1O");  // orientation: VMI back to 6 lpi
    h.send("\x1b&a0R");
    CHECK(h.y() == kFirstLine);
    h.send("\x1b&l10E\x1b&l0L");  // perforation skip: top margin back to 1/2 inch
    h.send("\x1b&a0R");
    CHECK(h.y() == kFirstLine);
    h.send("A\x1b&a2G");  // duplex page side on a simplex printer: a conditional eject
    CHECK(h.pages.size() == 1);
    h.send("\x1b&a2G");
    CHECK(h.pages.size() == 1);
    h.send("A\x1b&l0X\x1b&l9H");  // copies below 1 and paper source 9 are ignored
    CHECK(h.pages.size() == 1);
}

TEST_CASE("pcl page: registration moves the page along the sheet in landscape too") {
    Harness h;
    h.send("\x1b&l1O\x1b&l72U\x1b*p0x0Y\x1b*c10a10b0P\f");  // 72 decipoints = 30 dots
    const pcl::Page& page = h.pages.back();
    int left = page.width;
    for (int y = 0; y < page.height; ++y)
        for (int x = 0; x < page.width; ++x)
            if (page.at(x, y) == 0)
                left = std::min(left, x);
    CHECK(left == 150 + 30);  // the landscape top margin runs along the sheet's left edge
}

TEST_CASE("pcl page: backspace from beyond the right margin") {
    Harness h;
    h.send("\x1b&a10M\x1b&a20C\b");  // right margin at 330
    CHECK(h.x() == 330 - 30);
}

TEST_CASE("pcl page: escape sequences split across writes") {
    Harness a;
    Harness b;
    const std::string stream = "\x1b&l1o26A\x1b*p+77x99Y\x1b&k2G";
    a.send(stream);
    for (char ch : stream)
        b.send(std::string(1, ch));
    CHECK(a.x() == 77);
    CHECK(a.y() == 150 + 99);
    CHECK(b.x() == a.x());
    CHECK(b.y() == a.y());
    CHECK(b.printer.logical_width() == a.printer.logical_width());
}

TEST_CASE("pcl page: BMP writer") {
    pcl::Page page;
    page.width = 3;
    page.height = 2;
    page.pixels = {0, 255, 0, 255, 0, 255};
    std::ostringstream out;
    REQUIRE(pcl::write_bmp(page, out));
    const std::string bmp = out.str();
    CHECK(bmp.size() == 14 + 40 + 1024 + 4 * 2);
    CHECK(bmp.substr(0, 2) == "BM");
    // Bottom-up: the first stored row is the page's last.
    CHECK(static_cast<uint8_t>(bmp[1078]) == 255);
    CHECK(static_cast<uint8_t>(bmp[1079]) == 0);
    CHECK(static_cast<uint8_t>(bmp[1082]) == 0);
}
