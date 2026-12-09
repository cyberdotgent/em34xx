// SPDX-License-Identifier: GPL-3.0-or-later
// IBM Proprinter commands in the LaserJet's byte stream: parameters are
// consumed, layout and text commands apply, and PCL jobs still print.
#include "pcl/printer.hpp"

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

namespace {

// Records the characters asked for; draws nothing.
struct SeenFont : pcl::Font {
    std::vector<char32_t>* seen;
    explicit SeenFont(std::vector<char32_t>* s) : seen(s) {}
    bool glyph(char32_t cp, pcl::Glyph& g) override {
        seen->push_back(cp);
        g = pcl::Glyph{};
        return true;
    }
};

struct SeenProvider : pcl::FontProvider {
    std::vector<char32_t> seen;
    std::vector<pcl::FontRequest> requests;
    std::unique_ptr<pcl::Font> open(const pcl::FontRequest& r) override {
        requests.push_back(r);
        return std::make_unique<SeenFont>(&seen);
    }
};

struct Harness {
    pcl::Printer printer;
    std::vector<pcl::Page> pages;
    std::vector<std::string> diagnostics;

    explicit Harness(pcl::FontProvider* fonts = nullptr) : printer(fonts) {
        printer.set_page_handler([this](pcl::Page&& p) { pages.push_back(std::move(p)); });
        printer.set_diagnostic_handler([this](const std::string& m) { diagnostics.push_back(m); });
    }
    void send(const std::string& s) { printer.write(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
    template <size_t N>
    void send(const char (&s)[N]) {  // a literal, NULs included
        send(std::string(s, N - 1));
    }
    double x() const { return printer.cursor().x; }
    double y() const { return printer.cursor().y; }
};

int black_pixels(const pcl::Page& page, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            n += page.at(x, y) == 0;
    return n;
}

// A Proprinter stream is printed on fanfold (pcl::Printer::kFanfoldPaper,
// 14 7/8 x 11 inches): the logical page starts 191 dots from the sheet's left
// edge and at its top, so the first base line is 3/4 of a 1/6 inch line
// down (37.5 dots).
constexpr int L = 191;

int black_pixels(const pcl::Page& page) { return black_pixels(page, 0, 0, page.width, page.height); }

// What the IBM 3477 sends on going on line (docs/bringup-3477.md, "Printer port").
const std::string k3477Init("\x1b[T\x05\x00\x00\x00\x03\x52\x00"
                            "\x1b\x41\x12\x1b\x32"
                            "\x1b[@\x03\x00\x00\x00\x01"
                            "\x1b\x57\x01"
                            "\x12\x0f"
                            "\x1b\x49\x01"
                            "\x1b\x43\x01"
                            "\x1b\x36",
                            36);

// A small PCL job of the kind IBM i Host Print Transform sends.
std::string pcl_job() {
    const char bytes[] = "\x1b" "E\x1b&l0O\x1b&l6D\x1b(10U\x1b(s0p10h12v0s0b3T"
                         "\x1b&a5C\x1b*p300YPCL text\r\n"
                         "\x1b*t75R\x1b*r1A\x1b*b2W\xff\x0f\x1b*rB\f";
    return std::string(bytes, sizeof bytes - 1);
}

}  // namespace

TEST_CASE("proprinter: the 3477 initialisation and a job print the job alone") {
    REQUIRE(k3477Init.size() == 36);
    Harness h;
    h.send(k3477Init);
    CHECK_FALSE(h.printer.page_pending());  // no parameter byte printed
    CHECK(h.diagnostics == std::vector<std::string>{"ignored: Proprinter ESC I (print mode)"});
    h.send("HELLO WORLD\r\nSecond line, 123.\r\n\r\f");
    // ESC C 1 (given on the first line, 3/4 of a 1/6 inch line down): a
    // form is one line, so the form feed moves to the next line, three lines
    // down, and the sheet stays in the printer until the job ends.
    CHECK(h.pages.empty());
    CHECK(h.y() == doctest::Approx(37.5 + 3 * 75));
    h.printer.flush();
    REQUIRE(h.pages.size() == 1);
    const pcl::Page& page = h.pages[0];
    CHECK(page.width == 4463);  // 14 7/8 x 11 inch fanfold
    CHECK(page.height == 3300);
    CHECK(page.fanfold);
    // Double wide (ESC W 1) condensed (SI): 300 / (120 / 7) * 2 = 35 dots a
    // character. Base lines at 38 and 18/72 inch (75 dots) below.
    const int first = black_pixels(page, L, 0, L + 11 * 35, 45);
    const int second = black_pixels(page, L, 75, L + 17 * 35, 120);
    CHECK(first > 0);
    CHECK(second > 0);
    CHECK(black_pixels(page) == first + second);
    CHECK(black_pixels(page, L + 10 * 35, 0, L + 11 * 35, 45) > 0);    // the D
    CHECK(black_pixels(page, L + 16 * 35, 75, L + 17 * 35, 120) > 0);  // the full stop
    CHECK(black_pixels(page, 0, 42, page.width, 75) == 0);            // nothing between the lines
}

TEST_CASE("proprinter: one-line forms fill the sheet line by line") {
    // The 3477 emulating a 5219 ends every line with CR CR CR FF after ESC C 1.
    Harness h;
    h.send(k3477Init);
    for (int i = 0; i < 13; ++i)
        h.send("LINE\r\r\r\f");
    CHECK(h.pages.empty());
    h.printer.flush();
    REQUIRE(h.pages.size() == 1);
    for (int i = 0; i < 13; ++i)  // a line every 75 dots, base lines from 38
        CHECK(black_pixels(h.pages[0], L, 75 * i, L + 4 * 35, 45 + 75 * i) > 0);

    Harness full;  // a form that no longer fits ejects the sheet
    full.send(k3477Init);
    for (int i = 0; i < 60; ++i)
        full.send("LINE\r\f");
    CHECK(full.pages.size() == 1);
    CHECK(full.printer.page_pending());
}

TEST_CASE("proprinter: a form as long as the sheet or longer ejects it") {
    Harness h;
    h.send("\x1b" "C\x42" "A\r\f");  // 66 lines of 1/6 inch: 11 inches
    CHECK(h.pages.size() == 1);
    h.send("\x1b" "C\x00\x0b" "B\r\f");  // 11 inches
    CHECK(h.pages.size() == 2);
}

TEST_CASE("proprinter: the stream may arrive a byte at a time") {
    Harness whole;
    whole.send(k3477Init + "HELLO\r\n\f");
    whole.printer.flush();
    Harness bytes;
    for (char c : k3477Init + "HELLO\r\n\f")
        bytes.send(std::string(1, c));
    bytes.printer.flush();
    REQUIRE(whole.pages.size() == 1);
    REQUIRE(bytes.pages.size() == 1);
    CHECK(whole.pages[0].pixels == bytes.pages[0].pixels);
}

TEST_CASE("proprinter: every command takes its parameters and prints none") {
    Harness h;
    const char bytes[] =
        "\x1b-A\x1b" "0\x1b" "1\x1b" "2\x1b" "3A\x1b" "4\x1b" "5B\x1b" "6\x1b" "7\x1b:\x1b<"
        "\x1b" "AC\x1b" "BDEF\x00\x1b" "CG\x1b" "C\x00H\x1b" "DIJ\x00\x1b" "F\x1bG\x1bH\x1bIK\x1bJL"
        "\x1bK\x02\x00\x00\x00\x1bL\x01\x00\x00\x1bY\x00\x00\x1bZ\x01\x00\x00"
        "\x1bNM\x1bO\x1bPN\x1bQO\x1bR\x1bSP\x1bT\x1bUQ\x1bW\x00\x1bXRS\x1b_T\x1bxU"
        "\x1b=\x03\x00VWX\x1b\x19Y\x1b" "d\x00\x00\x1b" "e\x00\x00"
        "\x1b[g\x04\x00" "abcd\x1b[\\\x04\x00" "efgh\x1b[I\x02\x00ij\x1b[K\x04\x00\x00\x16kl"
        "\x1b[d\x01\x00m\x1b[-\x02\x00\x01\x00";
    h.send(std::string(bytes, sizeof bytes - 1));
    CHECK_FALSE(h.printer.page_pending());
    for (const std::string& d : h.diagnostics)  // none reached the PCL parser
        CHECK(d.rfind("ignored: Proprinter", 0) == 0);
    CHECK(h.diagnostics.size() == 16);
    h.send("\x1b]");  // reverse line feed: no marks either
    CHECK_FALSE(h.printer.page_pending());
}

TEST_CASE("proprinter: line spacing") {
    Harness h;
    h.send("\x1b" "6");  // Proprinter from here: the fanfold is loaded
    const double y0 = h.y();
    h.send("\x1b" "0\n");  // 1/8 inch
    CHECK(h.y() == doctest::Approx(y0 + 37.5));
    h.send("\x1b" "1\n");  // 7/72 inch
    CHECK(h.y() == doctest::Approx(y0 + 37.5 + 300.0 * 7 / 72));
    const double y1 = h.y();
    h.send("\x1b" "3\x48\n");  // 72/216 inch
    CHECK(h.y() == doctest::Approx(y1 + 100));
    h.send("\x1b" "A\x18\n");  // stored, not yet used
    CHECK(h.y() == doctest::Approx(y1 + 200));
    h.send("\x1b" "2\n");  // 24/72 inch
    CHECK(h.y() == doctest::Approx(y1 + 300));
    h.send("\x1bJ\x6c");  // one move of 108/216 inch
    CHECK(h.y() == doctest::Approx(y1 + 450));
    h.send("\x1b]");  // reverse line feed at the 24/72 spacing
    CHECK(h.y() == doctest::Approx(y1 + 350));
}

TEST_CASE("proprinter: pitch, double width and condensed") {
    Harness h;
    h.send("\x1b" "6AA");  // 10 cpi
    CHECK(h.x() == doctest::Approx(60));
    h.send("\x1b:A");  // 12 cpi
    CHECK(h.x() == doctest::Approx(85));
    h.send("\x0f" "A");  // 12 condensed: 20 cpi
    CHECK(h.x() == doctest::Approx(100));
    h.send("\x12" "A");  // DC2: 10 cpi
    CHECK(h.x() == doctest::Approx(130));
    h.send("\x0f" "A");  // 17.1 cpi
    CHECK(h.x() == doctest::Approx(147.5));
    h.send("\x12\x0e" "A\x14" "A");  // SO: double width, DC4 ends it
    CHECK(h.x() == doctest::Approx(147.5 + 60 + 30));
    h.send("\x0e" "A\r");  // SO ends with the line
    CHECK(h.x() == 0);
    h.send("A");
    CHECK(h.x() == 30);
    h.send("\x1bW\x01" "A\r\nA\x1bW\x00" "A");  // ESC W lasts over lines
    CHECK(h.x() == doctest::Approx(90));
    h.send("\x1b[@\x04\x00\x00\x00\x00\x02" "A");  // ESC [ @ double width
    CHECK(h.x() == doctest::Approx(150));
}

TEST_CASE("proprinter: double width stretches the glyph, emphasis makes it bold") {
    Harness h;
    h.send("\x1b" "6H\x1bW\x01H\x1bW\x00\x1b" "EH\x1b" "FH\x1bGH\x1bHH\f");
    REQUIRE(h.pages.size() == 1);
    const pcl::Page& page = h.pages[0];
    const int normal = black_pixels(page, L, 0, L + 30, 45);
    CHECK(black_pixels(page, L + 30, 0, L + 90, 45) == doctest::Approx(2 * normal).epsilon(0.05));
    const int bold = black_pixels(page, L + 90, 0, L + 120, 45);
    CHECK(bold > normal * 4 / 3);
    CHECK(black_pixels(page, L + 120, 0, L + 150, 45) == normal);  // ESC F
    CHECK(black_pixels(page, L + 150, 0, L + 180, 45) == bold);    // ESC G: double strike, bold too
    CHECK(black_pixels(page, L + 180, 0, L + 210, 45) == normal);  // ESC H
}

TEST_CASE("proprinter: underline") {
    Harness h;
    h.send("\x1b" "6\x1b-\x01" "A \x1b-\x00" "A\f");
    const pcl::Page& page = h.pages.at(0);
    CHECK(black_pixels(page, L, 43, L + 60, 46) == 60 * 3);  // both cells, the space included
    CHECK(black_pixels(page, L + 60, 43, L + 90, 46) == 0);
}

TEST_CASE("proprinter: code pages and character sets") {
    SeenProvider fonts;
    Harness h(&fonts);
    // The printer asks the font for each character once.
    h.send("\x1b" "6\x9b\x80");  // code page 437 by default
    h.send("\x1b[T\x04\x00\x00\x00\x03\x52\x9b");  // 850
    h.send("\x1b[T\x04\x00\x00\x00\x03\x61\xaf");  // 865
    h.send("\x1b[T\x04\x00\x00\x00\x03\x5c\x84");  // 860
    h.send("\x1b[T\x04\x00\x00\x00\x03\x5f\x8d");  // 863
    h.send("\x1b[T\x04\x00\x00\x00\x04\x16\x86");  // 1046: not here, 863 kept
    h.send("\x15\x03");  // set 2: printable
    h.send("\x1b" "7\x15\x83\x8d" "A");  // set 1: controls; 0x8D is CR
    const std::vector<char32_t> expected = {U'\u00a2', U'\u00c7', U'\u00f8', U'\u00a4', U'\u00e3',
                                            U'\u2017', U'\u00b6', U'\u00a7', U'\u2665', U'A'};
    CHECK(fonts.seen == expected);
    CHECK(h.x() == 30);  // after the CR from 0x8D
}

TEST_CASE("proprinter: print all characters and the next one") {
    SeenProvider fonts;
    Harness h(&fonts);
    h.send("\x1b\\\x03\x00\x1b\x0d\x0c\x1b^\x0a");
    CHECK(fonts.seen == std::vector<char32_t>{U'\u2190', U'\u266a', U'\u2640', U'\u25d9'});
    CHECK(h.pages.empty());
}

TEST_CASE("proprinter: tabs and margins") {
    Harness h;
    h.send("\x1b" "6\t");
    CHECK(h.x() == 240);  // column 9
    h.send("\x1b" "D\x03\x0a\x05\x00\r\t");  // 3, 10 (5 out of order)
    CHECK(h.x() == 60);
    h.send("\t");
    CHECK(h.x() == 270);
    h.send("\t");  // no stop to the right
    CHECK(h.x() == 270);
    h.send("\x1bR\r\t\t");
    CHECK(h.x() == 480);
    h.send("\x1bX\x05\x0a\r");  // columns 5 to 10
    CHECK(h.x() == 120);
    h.send("AAAAAAA");  // the seventh wraps
    CHECK(h.x() == 150);
    CHECK(h.y() == doctest::Approx(37.5 + 50));
    const double y = h.y();
    h.send("\x1b" "B\x08\x0c\x00\x0b");  // vertical tabs at lines 8 and 12
    CHECK(h.y() == doctest::Approx(37.5 + 7 * 50));
    h.send("\x0b");
    CHECK(h.y() == doctest::Approx(37.5 + 11 * 50));
    h.send("\x0b");  // none below: a line feed
    CHECK(h.y() == doctest::Approx(37.5 + 12 * 50));
    CHECK(y < h.y());
}

TEST_CASE("proprinter: skip perforation ends the page early") {
    Harness h;
    h.send("\x1bN\x0a" "A");  // 10 lines above the bottom of the 66-line form: 56 lines a page
    for (int i = 0; i < 55; ++i)
        h.send("\n");
    CHECK(h.pages.empty());
    h.send("\n");
    CHECK(h.pages.size() == 1);
    h.send("\x1bO" "A");
    for (int i = 0; i < 65; ++i)
        h.send("\n");
    CHECK(h.pages.size() == 1);
    h.send("\n");
    CHECK(h.pages.size() == 2);
    h.send("\x1b" "C\x14\x1bN\x04" "A");  // a 20-line form, 4 lines skipped
    for (int i = 0; i < 15; ++i)
        h.send("\n");
    CHECK(h.pages.size() == 2);
    h.send("\n");
    CHECK(h.pages.size() == 3);
}

TEST_CASE("proprinter: bit image graphics at 60 dpi") {
    Harness h;
    h.send("\x1b" "6\x1bK\x02\x00\x81\xff\f");
    const pcl::Page& page = h.pages.at(0);
    // Columns 5 dots wide from x = 0; dots 300/72 high from 25 dots above
    // the base line (37.5): rows 13..45.
    CHECK(black_pixels(page, L, 13, L + 5, 17) == 20);       // column 1, top dot
    CHECK(black_pixels(page, L, 17, L + 5, 42) == 0);        // nothing between
    CHECK(black_pixels(page, L, 42, L + 5, 46) == 20);       // column 1, bottom dot
    CHECK(black_pixels(page, L + 5, 13, L + 10, 46) == 165); // column 2, all eight
    CHECK(black_pixels(page) == 20 + 20 + 165);
    CHECK(h.pages.size() == 1);
}

TEST_CASE("proprinter: bit image cursor and densities") {
    Harness h;
    h.send("\x1b" "6\x1bL\x04\x00\x00\x00\x00\x00");
    CHECK(h.x() == doctest::Approx(10));
    h.send("\x1bZ\x04\x00\x00\x00\x00\x00");
    CHECK(h.x() == doctest::Approx(15));
    h.send("\x1bY\x02\x00\x80\x80\f");  // no two dots side by side: the second goes
    const pcl::Page& page = h.pages.at(0);
    CHECK(black_pixels(page) == black_pixels(page, L + 15, 0, L + 18, page.height));
}

TEST_CASE("proprinter: conflicting escapes follow the language the stream speaks") {
    SUBCASE("ESC E while speaking Proprinter, before text: emphasized") {
        SeenProvider fonts;
        Harness h(&fonts);
        h.send("\x1b" "6A\x1b" "EB");
        REQUIRE(fonts.requests.size() == 2);
        CHECK(fonts.requests[1].weight == 3);
        CHECK(h.x() == 60);  // no reset
    }
    SUBCASE("ESC E ESC & while speaking Proprinter: a PCL job begins") {
        Harness h;
        h.send("\x1b" "6A\x1b" "E\x1b&a2C");
        CHECK(h.pages.size() == 1);  // the marked page went out
        CHECK(h.x() == 60);
        h.send("\x0e");  // SO is PCL's again: the secondary font, no double width
        h.send("A");
        CHECK(h.x() == 90);
    }
    SUBCASE("ESC E while speaking PCL: the reset") {
        Harness h;
        h.send("A\x1b" "E");
        CHECK(h.pages.size() == 1);
    }
    SUBCASE("ESC E at the end of the data: the reset at the timeout") {
        Harness h;
        h.send("\x1b" "6A\x1b" "E");
        CHECK(h.pages.empty());
        h.printer.flush();
        CHECK(h.pages.size() == 1);
    }
    SUBCASE("ESC Y: display functions in PCL, graphics in Proprinter") {
        Harness pcl;
        pcl.send("\x1bY\x01\x00" "A");
        CHECK(pcl.x() == 3 * 30);  // 01, 00 and A print as characters
        Harness pp;
        pp.send("\x1b" "6\x1bY\x01\x00\x00" "A");
        CHECK(pp.x() == doctest::Approx(2.5 + 30));
    }
    SUBCASE("ESC =: half line feed in PCL, a skipped download in Proprinter") {
        Harness pcl;
        pcl.send("\x1b=");
        CHECK(pcl.y() == doctest::Approx(187.5 + 25));
        Harness pp;
        pp.send("\x1b" "6\x1b=\x02\x00" "AB");
        CHECK(pp.y() == doctest::Approx(37.5));  // on the fanfold
        CHECK_FALSE(pp.printer.page_pending());
    }
    SUBCASE("a PCL parameterised sequence returns the stream to PCL") {
        Harness h;
        h.send("\x1b" "6\x1b&a0C\x1bY" "A");  // ESC Y: display functions again
        CHECK(h.x() == 30);
        CHECK(h.printer.page_pending());
    }
}

TEST_CASE("proprinter: a PCL job prints as before, also after the 3477's stream") {
    Harness fresh;
    fresh.send(pcl_job());
    REQUIRE(fresh.pages.size() == 1);
    CHECK(black_pixels(fresh.pages[0]) > 0);

    Harness after;
    after.send(k3477Init + "HELLO\r\n\r\f");
    after.printer.flush();  // the job ends
    after.send(pcl_job());
    REQUIRE(after.pages.size() == 2);
    CHECK(after.pages[1].pixels == fresh.pages[0].pixels);
}

TEST_CASE("proprinter: nInit drops a partial command") {
    Harness h;
    h.send("\x1b" "6\x1bK\x10\x00\x01");
    h.printer.reset();
    h.send("A");  // PCL again, and the A is text, not graphics data
    CHECK(h.x() == 30);
    CHECK(h.printer.page_pending());
}
