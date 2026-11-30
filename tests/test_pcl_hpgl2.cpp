// SPDX-License-Identifier: GPL-3.0-or-later
// HP-GL/2: the picture frame, vectors, polygons, fills, line attributes
// and labels. Portrait Letter: the default picture frame is the logical
// page's 2400 dots wide and 3000 high from dot 150 down, so plotter unit
// (x, y) is logical dot (x * 300 / 1016, 3150 - y * 300 / 1016), and the
// sheet is 75 dots to the right of the logical page.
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
    // A plot: enter HP-GL/2, the instructions, back to PCL at the pen.
    void plot(const std::string& hpgl) { send("\x1b%0B" + hpgl + "\x1b%1A"); }
    const pcl::Page& eject() {
        send("\f");
        return pages.back();
    }
};

// Black dots in a logical-page rectangle, end exclusive.
int black(const pcl::Page& page, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            n += page.at(75 + x, y) == 0;
    return n;
}

bool is_black(const pcl::Page& page, int x, int y) { return page.at(75 + x, y) == 0; }

}  // namespace

TEST_CASE("pcl hpgl2: a line in plotter units, 1 mm wide with butt ends") {
    Harness h;
    h.plot("IN;SP1;PW1;PA1016,1016;PD2032,1016;");
    CHECK(h.printer.cursor().x == doctest::Approx(600));  // ESC % 1 A: the cursor at the pen
    CHECK(h.printer.cursor().y == doctest::Approx(2850));
    const pcl::Page& page = h.eject();
    // 1 mm = 11.8 dots: rows 2845..2855 around y 2850, from x 300 to 599.
    CHECK(black(page, 300, 2845, 600, 2856) == 300 * 11);
    CHECK(black(page, 290, 2830, 300, 2870) == 0);
    CHECK(black(page, 600, 2830, 610, 2870) == 0);
    CHECK(black(page, 300, 2830, 600, 2844) == 0);
    CHECK(h.diagnostics.empty());
}

TEST_CASE("pcl hpgl2: nothing is drawn before a pen is selected") {
    Harness h;
    h.plot("IN;PA0,0;PD1016,1016;RA2032,2032;");
    CHECK_FALSE(h.printer.page_pending());
    h.plot("SP0;PD0,0;");  // the white pen draws white: still nothing on the page
    CHECK_FALSE(h.printer.page_pending());
}

TEST_CASE("pcl hpgl2: rectangles, fill types and the white pen") {
    Harness h;
    h.plot("IN;SP1;PA0,0;RA1016,1016;");                 // solid: dots 0..299, 2850..3149
    h.plot("PA2032,0;FT10,50;RR1016,1016;");             // 50 % shading
    h.plot("PA4064,0;FT;RR1016,1016;SP0;PA4064,0;RR508,508;");  // a white quarter
    const pcl::Page& page = h.eject();
    CHECK(black(page, 0, 2850, 300, 3150) == 300 * 300);
    CHECK(black(page, 0, 2840, 310, 2850) == 0);
    const int shaded = black(page, 600, 2850, 900, 3150);
    CHECK(shaded > 300 * 300 * 4 / 10);
    CHECK(shaded < 300 * 300 * 6 / 10);
    CHECK(black(page, 1200, 2850, 1500, 3150) == 300 * 300 - 150 * 150);
}

TEST_CASE("pcl hpgl2: circles, arcs and wedges") {
    Harness h;
    h.plot("IN;SP1;PA4064,5080;CI1016;");  // centre (1200, 1650), radius 300 dots
    h.plot("PA4064,2032;WG508,0,90;");       // a filled quarter: up and right of (1200, 2550)
    h.plot("PU1016,8128;PD;AA1016,7112,180;PU;");  // half circle about (300, 1050), radius 300
    const pcl::Page& page = h.eject();
    CHECK(is_black(page, 1500, 1650));
    CHECK(is_black(page, 1200, 1350));
    CHECK(is_black(page, 900, 1650));
    CHECK_FALSE(is_black(page, 1200, 1650));
    const int quarter = black(page, 1195, 2395, 1360, 2560);  // pi * 150^2 / 4 = 17671
    CHECK(quarter > 17671 * 98 / 100);
    CHECK(quarter < 17671 * 102 / 100);
    CHECK(black(page, 1050, 2560, 1190, 2700) == 0);
    // The arc runs counterclockwise from the top through the left.
    CHECK(is_black(page, 0, 1050));
    CHECK_FALSE(is_black(page, 599, 1050));
}

TEST_CASE("pcl hpgl2: scaling, P1 and P2, and rotation") {
    Harness h;
    h.plot("IN;SP1;SC0,100,0,100;PA50,50;");  // the middle of the picture frame
    CHECK(h.printer.cursor().x == doctest::Approx(1200));
    CHECK(h.printer.cursor().y == doctest::Approx(1650));
    h.plot("IR25,25,75,75;PA0,0;");  // P1 now a quarter in
    CHECK(h.printer.cursor().x == doctest::Approx(600));
    CHECK(h.printer.cursor().y == doctest::Approx(2400));
    h.plot("SC;IP;RO90;IP;PA0,0;");  // rotated: the origin at the lower right, +x up
    CHECK(h.printer.cursor().x == doctest::Approx(2400));
    CHECK(h.printer.cursor().y == doctest::Approx(3150));
    h.plot("PA1016,0;");
    CHECK(h.printer.cursor().y == doctest::Approx(2850));
    h.plot("SC0,1.016,0,1.016,2;PA1000,0;");  // point factor: thousandths of an inch
    CHECK(h.printer.cursor().y == doctest::Approx(2850));
}

TEST_CASE("pcl hpgl2: the picture frame, its anchor and the plot size") {
    Harness h;
    // 5 x 5 inch frame anchored at (300, 450); a 10 inch plot is drawn at half size.
    h.send("\x1b*c3600x3600Y\x1b*p300x300Y\x1b*c0T\x1b*c10k10L");
    h.plot("IN;SP1;PA0,0;");
    CHECK(h.printer.cursor().x == doctest::Approx(300));
    CHECK(h.printer.cursor().y == doctest::Approx(450 + 1500));
    h.plot("PA1016,1016;");
    CHECK(h.printer.cursor().x == doctest::Approx(450));
    CHECK(h.printer.cursor().y == doctest::Approx(1950 - 150));
    h.plot("PD20000,1016;");  // clipped at the frame's right edge
    const pcl::Page& page = h.eject();
    CHECK(is_black(page, 1799, 1800));
    CHECK_FALSE(is_black(page, 1801, 1800));
}

TEST_CASE("pcl hpgl2: ESC % 1 B starts at the PCL cursor, ESC % 0 A returns to it") {
    Harness h;
    h.send("\x1b*p300x300Y\x1b%1BSP1;PD;PR300,0;\x1b%0A");
    CHECK(h.printer.cursor().x == 300);  // back where PCL left off
    const pcl::Page& page = h.eject();
    CHECK(is_black(page, 330, 450));
}

TEST_CASE("pcl hpgl2: polyline encoded draws as PA and PD") {
    // 1016 encodes as 2032 = 31 * 64 + 48: 'o' then 191 + 31; 0 as 191.
    const std::string x1016 = "o\xDE";
    const std::string zero = "\xBF";
    Harness a, b;
    a.plot("IN;SP1;PW1;PA1016,1016;PD2032,1016;PU;");
    b.plot("IN;SP1;PW1;PE<=" + x1016 + x1016 + x1016 + zero + ";PU;");
    CHECK(b.printer.cursor().x == doctest::Approx(600));
    const pcl::Page& pa = a.eject();
    const pcl::Page& pb = b.eject();
    CHECK(pa.pixels == pb.pixels);
}

TEST_CASE("pcl hpgl2: polygons edged and filled even-odd") {
    Harness h;
    // A square with a square hole: two subpolygons.
    h.plot("IN;SP1;PA0,0;PM0;PD2032,0,2032,2032,0,2032,0,0;PM1;PU508,508;PD1524,508,1524,1524,508,1524,508,508;"
           "PM2;FP;");
    const pcl::Page& page = h.eject();
    CHECK(black(page, 20, 2560, 130, 3130) == 110 * 570);
    CHECK(black(page, 160, 2710, 440, 2990) == 0);  // the hole
}

TEST_CASE("pcl hpgl2: line types, caps and joins") {
    Harness h;
    // A dashed line: LT2 (50 % on) with a 10 mm pattern, 59 dots on, 59 off.
    h.plot("IN;SP1;PA0,1016;LT2,10,1;PD2032,1016;LT;");
    // A thick line with round caps sticks out half its width at each end.
    h.plot("PU1016,2032;PW3;LA1,4;PD2032,2032;");
    const pcl::Page& page = h.eject();
    CHECK(is_black(page, 30, 2850));
    CHECK_FALSE(is_black(page, 90, 2850));
    CHECK(is_black(page, 150, 2850));
    CHECK(is_black(page, 300 - 15, 2550));   // 3 mm = 35 dots: a round end 17 dots out
    CHECK_FALSE(is_black(page, 300 - 15, 2550 - 15));
    CHECK_FALSE(is_black(page, 300 - 20, 2550));
}

TEST_CASE("pcl hpgl2: soft-clip window") {
    Harness h;
    h.plot("IN;SP1;IW0,0,1016,1016;PA0,0;RA2032,2032;");
    const pcl::Page& page = h.eject();
    CHECK(black(page, 0, 2550, 700, 3150) == 300 * 300);
}

TEST_CASE("pcl hpgl2: labels in the Stick font, terminators, origins and directions") {
    Harness h;
    h.plot("IN;SP1;PA1016,1016;LBA\x03");  // Stick 9 cpi: a cell of 33.3 dots
    CHECK(h.printer.cursor().x == doctest::Approx(300 + 300.0 / 9));
    h.plot("DT#;LBAB#");
    CHECK(h.printer.cursor().x == doctest::Approx(300 + 3 * 300.0 / 9));
    h.plot("PA1016,2032;LO7;LBA#");  // right of the label at the pen
    h.plot("PA1016,3048;DI0,1;LO1;LBA#");  // up the page
    CHECK(h.printer.cursor().y == doctest::Approx(3150 - 900 - 300.0 / 9));
    const pcl::Page& page = h.eject();
    CHECK(black(page, 300, 2800, 334, 2851) > 20);  // the first A, above the base line
    CHECK(black(page, 300 - 34, 2500, 299, 2551) > 20);  // LO7: drawn to the left of the pen
    CHECK(black(page, 300, 2500, 334, 2551) == 0);
    CHECK(black(page, 250, 2210, 300, 2250) > 20);  // turned: to the left of the base line
}

TEST_CASE("pcl hpgl2: ESC E and the UEL leave HP-GL/2") {
    Harness h;
    h.send("\x1b%0BIN;SP1;PA0,0;PD1016,1016" "\x1b" "E");  // the pending line is drawn, then ejected
    REQUIRE(h.pages.size() == 1);
    CHECK(black(h.pages[0], 0, 2800, 400, 3150) > 0);
    h.send("A");
    CHECK(h.printer.cursor().x == 30);  // text again
}
