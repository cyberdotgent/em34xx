// SPDX-License-Identifier: GPL-3.0-or-later
// Soft fonts: font ID control, bitmap font and character downloads,
// selection by ID and by characteristics.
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
    const pcl::Page& eject() {
        send("\f");
        return pages.back();
    }
};

void put16(std::string& s, size_t at, int v) {
    s[at] = static_cast<char>((v >> 8) & 0xFF);
    s[at + 1] = static_cast<char>(v & 0xFF);
}

// ESC * c # D, then a format 0 font header: Roman-8, 300 dpi bitmap.
std::string header(int id, bool proportional, int pitch_dots, int height_points, int typeface = 99,
                   int orientation = 0, int weight = 0) {
    std::string h(64, '\0');
    put16(h, 0, 64);
    h[3] = 1;  // font type: 32..127 and 160..255
    put16(h, 6, 40);
    put16(h, 8, 40);
    put16(h, 10, 50);
    h[12] = static_cast<char>(orientation);
    h[13] = proportional ? 1 : 0;
    put16(h, 14, 8 * 32 + 'U' - 64);
    put16(h, 16, pitch_dots * 4);
    put16(h, 18, height_points * 300 / 72 * 4);
    h[24] = static_cast<char>(weight);
    h[25] = static_cast<char>(typeface);
    return "\x1b*c" + std::to_string(id) + "D\x1b)s64W" + h;
}

// ESC * c # E, then a character: class 1 or 2, `data` after the descriptor.
std::string character(int code, int cls, int left, int top, int width, int height, int delta_quarter_dots,
                      const std::string& data, int orientation = 0) {
    std::string d(16, '\0');
    d[0] = 4;
    d[2] = 14;
    d[3] = static_cast<char>(cls);
    d[4] = static_cast<char>(orientation);
    put16(d, 6, left);
    put16(d, 8, top);
    put16(d, 10, width);
    put16(d, 12, height);
    put16(d, 14, delta_quarter_dots);
    d += data;
    return "\x1b*c" + std::to_string(code) + "E\x1b(s" + std::to_string(d.size()) + "W" + d;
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

// The first base line is at dot 188 (150 + 37.5); the logical page starts
// 75 dots into the sheet.
TEST_CASE("pcl soft font: a bitmap font downloads and prints by ID") {
    Harness h;
    h.send(header(5, false, 30, 12));
    h.send(character('A', 1, 1, 10, 8, 4, 0, std::string(4, '\xFF')));
    h.send("\x1b(5XAB");  // B is not defined: a Space
    CHECK(h.x() == 60);
    const Box b = marks(h.eject());
    CHECK(b.count == 32);
    CHECK(b.x0 == 75 + 1);
    CHECK(b.x1 == 75 + 9);
    CHECK(b.y0 == 188 - 10);
    CHECK(b.y1 == 188 - 6);
    CHECK(h.diagnostics.empty());
}

TEST_CASE("pcl soft font: compressed characters, continuation blocks, proportional spacing") {
    Harness h;
    h.send(header(1, true, 25, 10));
    // Class 2: row 0 (repeated once) is 2 white, 6 black, 2 white; row 2 all black.
    h.send(character('a', 2, 0, 3, 10, 3, 80, std::string("\x01\x02\x06\x02\x00\x00\x0A", 7)));
    // Class 1 sent in two blocks: 8 x 2, the second row in a continuation.
    h.send(character('b', 1, 0, 2, 8, 2, 40, "\xFF"));
    h.send(std::string("\x1b(s3W\x04\x01\xFF", 8));
    h.send("\x1b(1Xa b");
    CHECK(h.x() == doctest::Approx(20 + 25 + 10));  // delta X; the Space control code by the pitch
    const Box b = marks(h.eject());
    CHECK(b.count == 6 * 2 + 10 + 16);
}

TEST_CASE("pcl soft font: selection by characteristics prefers downloaded fonts") {
    Harness h;
    h.send(header(7, false, 25, 10, 99));  // 12 pitch, 10 point
    h.send(character('A', 1, 0, 10, 8, 4, 0, std::string(4, '\xFF')));
    h.send("\x1b(s0p12h10v99T" "A");     // the soft font: 32 dots
    h.send("\x1b(s0p10h12v3T" "A");      // Courier 10 pitch: the fallback stroke font
    CHECK(h.x() == 25 + 30);
    h.send("\x1b(s0p12h10v3T" "A");      // typeface 3 is not downloaded: ignored, the soft font wins
    CHECK(h.x() == 25 + 30 + 25);
    h.send("\x1b(s16.67H" "A");          // no 16.67 pitch download: Line Printer
    CHECK(h.x() == doctest::Approx(25 + 30 + 25 + 18));
}

TEST_CASE("pcl soft font: font control and ESC E") {
    Harness h;
    h.send(header(3, false, 25, 10) + header(4, false, 20, 8));
    h.send("\x1b*c4d5F");      // font 4 permanent
    h.send("\x1b(3X" "A");
    CHECK(h.x() == 25);
    h.send("\x1b*c3d2F" "A");  // deleted: back to the characteristics, Courier 12 pitch
    CHECK(h.x() == 25 + 25);
    h.send("\x1b" "E\x1b(3X\x1b(4X" "A");
    CHECK(h.x() == 20);        // 3 was temporary, 4 survived
    CHECK(h.diagnostics.size() == 1);
    h.send("\x1b*c0F\x1b(4X");
    CHECK(h.diagnostics.size() == 2);  // all deleted
}

TEST_CASE("pcl soft font: a landscape font is turned to print on a portrait page") {
    Harness h;
    // Designed in landscape: 2 dots across, 6 down the sheet; upright it is
    // 6 wide and 2 high.
    h.send(header(2, false, 30, 12, 99, 1));
    h.send(character('A', 1, -4, 6, 2, 6, 0, std::string(6, '\xC0'), 1));
    h.send("\x1b(2XA");
    const Box b = marks(h.eject());
    CHECK(b.count == 12);
    CHECK(b.x1 - b.x0 == 6);
    CHECK(b.y1 - b.y0 == 2);
}

TEST_CASE("pcl soft font: Intellifont headers are accepted and ignored") {
    Harness h;
    std::string f(80, '\0');
    f[2] = 10;
    h.send("\x1b*c9D\x1b)s80W" + f + "\x1b*c65E\x1b(s4W" + std::string("\x0a\x00\x02\x03", 4));
    h.send("\x1b(9XA");
    CHECK(h.diagnostics.size() == 2);  // the header, and selecting a font that is not there
    CHECK(h.x() == 30);                // still Courier
}
