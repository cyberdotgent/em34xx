// SPDX-License-Identifier: GPL-3.0-or-later
// Text through fonts: selection, symbol sets, underline, SI/SO, rendering
// with the built-in fallback font.
#include "pcl/printer.hpp"

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

namespace {

// A face that records the characters asked for and draws a 4 x 10 block.
struct BlockFont : pcl::Font {
    double advance;
    std::vector<char32_t>* seen;
    BlockFont(double a, std::vector<char32_t>* s) : advance(a), seen(s) {}
    bool glyph(char32_t cp, pcl::Glyph& g) override {
        seen->push_back(cp);
        if (cp == U'?')
            return false;  // not in this face
        g.left = 0;
        g.top = 10;
        g.width = 4;
        g.height = 10;
        g.advance = advance;
        g.coverage.assign(40, 255);
        return true;
    }
};

struct RecordingProvider : pcl::FontProvider {
    std::vector<pcl::FontRequest> requests;
    std::vector<char32_t> seen;
    bool refuse = false;
    std::unique_ptr<pcl::Font> open(const pcl::FontRequest& r) override {
        requests.push_back(r);
        if (refuse)
            return nullptr;
        return std::make_unique<BlockFont>(r.proportional ? 20 : 999, &seen);
    }
};

struct Harness {
    pcl::Printer printer;
    std::vector<pcl::Page> pages;

    explicit Harness(pcl::FontProvider* fonts = nullptr) : printer(fonts) {
        printer.set_page_handler([this](pcl::Page&& p) { pages.push_back(std::move(p)); });
    }
    void send(const std::string& s) {
        printer.write(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    }
    double x() const { return printer.cursor().x; }
    const pcl::Page& eject() {
        send("\f");
        return pages.back();
    }
};

int black_pixels(const pcl::Page& page, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            n += page.at(x, y) == 0;
    return n;
}

}  // namespace

// Fallback Courier 12 point: em 50 dots, grid unit 5 dots, glyph 20 dots
// wide centred in the 30-dot cell. First base line at dot 188 (187.5
// rounded); the logical page starts 75 dots into the sheet.
TEST_CASE("pcl text: the fallback font draws at the cursor on the base line") {
    Harness h;
    h.send("H");
    CHECK(h.printer.page_pending());
    CHECK(h.x() == 30);
    const pcl::Page& page = h.eject();
    CHECK(page.at(80, 170) == 0);    // left stem
    CHECK(page.at(100, 170) == 0);   // right stem
    CHECK(page.at(90, 173) == 0);    // crossbar, 15 dots above the base line
    CHECK(page.at(90, 165) == 255);
    CHECK(page.at(80, 195) == 255);  // nothing below the base line
    CHECK(black_pixels(page, 0, 0, page.width, page.height) == black_pixels(page, 75, 150, 110, 195));
}

TEST_CASE("pcl text: landscape turns the text up the sheet") {
    Harness h;
    h.send("\x1b&l1OH");
    const pcl::Page& page = h.eject();
    // Logical (5, 158..188) -> sheet x = y, y = 3299 - (60 + 5).
    CHECK(page.at(170, 3234) == 0);
    CHECK(page.at(170, 3244) == 255);
}

TEST_CASE("pcl text: bold strokes are heavier, and unknown characters a box") {
    Harness h;
    h.send("H\x1b(s3BH\x1b(s0B\xC5");
    const pcl::Page& page = h.eject();
    const int medium = black_pixels(page, 75, 150, 105, 195);
    const int bold = black_pixels(page, 105, 150, 135, 195);
    CHECK(bold > medium * 4 / 3);
    CHECK(black_pixels(page, 135, 150, 165, 195) > 0);  // Roman-8 0xC5 (e acute): a box
}

TEST_CASE("pcl text: font selection resolves to the LaserJet III fonts") {
    RecordingProvider fonts;
    Harness h(&fonts);
    h.send("A");
    REQUIRE(fonts.requests.size() == 1);
    CHECK(fonts.requests[0].typeface == pcl::kCourier);
    CHECK(fonts.requests[0].pitch == 10);
    CHECK(fonts.requests[0].height == 12);
    CHECK(fonts.requests[0].symbol_set == pcl::kRoman8);
    CHECK(fonts.requests[0].host_families.front() == "Courier New");
    CHECK(h.x() == 30);  // fixed pitch: HMI, not the face's advance

    h.send("\x1b(s11HA");  // no 11 pitch bitmap: the next greater pitch, 12
    CHECK(fonts.requests.back().height == 10);
    CHECK(h.x() == 55);

    h.send("\x1b(s16.67h1s3B" "A");  // Line Printer: upright medium only
    CHECK(fonts.requests.back().typeface == pcl::kLinePrinter);
    CHECK(fonts.requests.back().height == 8.5);
    CHECK_FALSE(fonts.requests.back().italic);
    CHECK(h.x() == doctest::Approx(73));

    h.send("\x1b(s1p18v1s3b4148T" "AA ");  // Univers 18 point bold italic
    const pcl::FontRequest& u = fonts.requests.back();
    CHECK(u.typeface == pcl::kUnivers);
    CHECK(u.proportional);
    CHECK(u.height == 18);
    CHECK(u.italic);
    CHECK(u.weight == 3);
    CHECK(u.host_families.front() == "Univers");
    CHECK(h.x() == doctest::Approx(73 + 20 + 20 + 20));  // proportional: the face's advances; space: its width

    h.send("\x1b(s5T" "A");  // Times Roman: the LaserJet III prints CG Times
    CHECK(fonts.requests.back().typeface == pcl::kCgTimes);

    h.send("\x1b(s0p10h3T\x1b&k2S" "A");  // pitch mode: compressed
    CHECK(h.x() == doctest::Approx(73 + 60 + 20 + 18));  // Line Printer (already loaded)
}

TEST_CASE("pcl text: symbol sets map codes to Unicode") {
    RecordingProvider fonts;
    Harness h(&fonts);
    h.send("\x1b(8U\xC5\x1b(10U\x82\x1b(0N\xE9\x1b(12U\x9B\x1b(0U\xE9");
    CHECK(fonts.seen == std::vector<char32_t>{0xE9, 0xE9, 0xE9, 0xF8});
    CHECK(h.x() == 5 * 30);  // the ASCII set has no 0xE9: a Space

    h.send("\x1b(8U\x85");  // Roman-8 control range: a Space
    CHECK(fonts.seen.size() == 4);
    CHECK(h.x() == 6 * 30);
    h.send("\x01");  // a control code without a character: nothing
    CHECK(h.x() == 6 * 30);
    h.send("?");  // not in the face: a blank of the character's width
    CHECK(h.x() == 7 * 30);
}

TEST_CASE("pcl text: secondary font through SO and SI") {
    RecordingProvider fonts;
    Harness h(&fonts);
    h.send("\x1b)s16.67H" "A\x0e" "A\x0f" "A");
    CHECK(h.x() == doctest::Approx(30 + 18 + 30));
    h.send("\x1b)0U\x0e\xE9");  // no such character: a Space in the secondary font
    CHECK(h.x() == doctest::Approx(30 + 18 + 30 + 18));
    h.send("\x1b)3@" "A");  // secondary back to the default font
    CHECK(h.x() == doctest::Approx(30 + 18 + 30 + 18 + 30));
}

TEST_CASE("pcl text: transparent print data and display functions") {
    RecordingProvider fonts;
    Harness h(&fonts);
    h.send("\x1b(10U\x1b&p3X\x03\r\x1b");  // PC-8 heart, PC-8 note, PC-8 left arrow
    CHECK(fonts.seen == std::vector<char32_t>{0x2665, 0x266A, 0x2190});
    CHECK(h.x() == 90);
    h.send("\x1b(8U\x1b&p1X\r");  // Roman-8 has no character there: a Space
    CHECK(h.x() == 120);

    fonts.seen.clear();
    h.send("\x1bY\x1b&a5C\x1bZ");  // printed, not executed
    CHECK(fonts.seen == std::vector<char32_t>{0x1B, '&', 'a', '5', 'C', 'Z'});  // glyphs are cached
    CHECK(h.x() == 120 + 7 * 30);
    h.send("\x1b&a5C");
    CHECK(h.x() == 150);
}

TEST_CASE("pcl text: fixed underline") {
    Harness h;
    h.send("\x1b&dDA B\x1b&d@C");
    const pcl::Page& page = h.eject();
    // Base line 188: underline rows 193..195 from x 0 to 90 (sheet 75..165).
    CHECK(page.at(76, 193) == 0);
    CHECK(page.at(130, 195) == 0);  // under the space too
    CHECK(page.at(130, 196) == 255);
    CHECK(page.at(180, 194) == 255);  // C is not underlined

    Harness m;  // cursor motion to the right is underlined too, to the left not
    m.send("\x1b&dD\x1b&a3C\x1b&a1C\x1b&d@");
    const pcl::Page& moved = m.eject();
    CHECK(moved.at(75 + 80, 194) == 0);
    CHECK(moved.at(75 + 95, 194) == 255);
}

TEST_CASE("pcl text: a provider without the face falls back to the built-in font") {
    RecordingProvider fonts;
    fonts.refuse = true;
    Harness h(&fonts);
    h.send("H");
    CHECK(fonts.requests.size() == 1);
    CHECK(h.eject().at(80, 170) == 0);
}

TEST_CASE("pcl text: flush and reset eject only a marked page") {
    Harness h;
    h.printer.flush();
    CHECK(h.pages.empty());
    h.send("x");
    h.printer.flush();
    CHECK(h.pages.size() == 1);
    CHECK_FALSE(h.printer.page_pending());
    h.send("\x1b&l2X\x1b&l1Ox");
    h.printer.reset();
    REQUIRE(h.pages.size() == 2);
    CHECK(h.pages[1].copies == 2);
    CHECK(h.printer.logical_width() == 2400);  // defaults again
    h.printer.reset();
    CHECK(h.pages.size() == 2);
}

TEST_CASE("pcl text: wrap at the right margin with text") {
    Harness h;
    h.send("\x1b&s0C\x1b&a3M" "abcde");
    CHECK(h.x() == 30);
    CHECK(h.printer.cursor().y == 187.5 + 50);
}
