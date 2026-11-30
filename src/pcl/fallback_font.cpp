// SPDX-License-Identifier: GPL-3.0-or-later
#include "fallback_font.hpp"

#include <algorithm>
#include <cmath>

namespace pcl {

namespace {

// Glyphs for 0x20..0x7E as polylines on a 5 x 9 grid: each point is two
// digits, x (0..4) and y (0..8: 0 descender, 2 base line, 6 x-height,
// 8 cap height); points are separated by spaces, strokes by ';'. A stroke
// of one point is a dot.
constexpr const char* kStrokes[95] = {
    "",                                                   // space
    "28 24;22",                                           // !
    "18 16;38 36",                                        // "
    "18 12;38 32;06 46;04 44",                            // #
    "47 38 18 07 06 15 35 44 43 32 12 03;28 21",          // $
    "48 02;08 18 17 07 08;33 43 42 32 33",                // %
    "42 15 17 28 37 35 03 02 12 32 44",                   // &
    "28 26",                                              // '
    "38 27 23 31",                                        // (
    "18 27 23 11",                                        // )
    "27 23;16 34;14 36",                                  // *
    "26 22;04 44",                                        // +
    "22 11",                                              // ,
    "04 44",                                              // -
    "22",                                                 // .
    "48 01",                                              // /
    "18 38 47 43 32 12 03 07 18;03 47",                   // 0
    "17 28 22;12 32",                                     // 1
    "07 18 38 47 46 02 42",                               // 2
    "07 18 38 47 46 35 15;35 44 43 32 12 03",             // 3
    "38 04 44;38 32",                                     // 4
    "48 08 05 35 44 43 32 02",                            // 5
    "38 18 07 03 12 32 43 44 35 05",                      // 6
    "08 48 22",                                           // 7
    "15 06 07 18 38 47 46 35 15 04 03 12 32 43 44 35",    // 8
    "45 15 06 07 18 38 47 43 32 12",                      // 9
    "25;22",                                              // :
    "25;22 11",                                           // ;
    "46 04 42",                                           // <
    "05 45;03 43",                                        // =
    "06 44 02",                                           // >
    "07 18 38 47 46 25 24;22",                            // ?
    "33 35 15 13 33 43 46 37 17 06 03 12 42",             // @
    "02 28 42;14 34",                                     // A
    "02 08 38 47 46 35 05;35 44 43 32 02",                // B
    "47 38 18 07 03 12 32 43",                            // C
    "08 02 32 43 47 38 08",                               // D
    "48 08 02 42;05 35",                                  // E
    "48 08 02;05 35",                                     // F
    "47 38 18 07 03 12 32 43 45 25",                      // G
    "08 02;48 42;05 45",                                  // H
    "18 38;28 22;12 32",                                  // I
    "48 43 32 12 03",                                     // J
    "08 02;48 04;15 42",                                  // K
    "08 02 42",                                           // L
    "02 08 25 48 42",                                     // M
    "02 08 42 48",                                        // N
    "18 38 47 43 32 12 03 07 18",                         // O
    "02 08 38 47 46 35 05",                               // P
    "18 38 47 43 32 12 03 07 18;23 41",                   // Q
    "02 08 38 47 46 35 05;25 42",                         // R
    "47 38 18 07 06 15 35 44 43 32 12 03",                // S
    "08 48;28 22",                                        // T
    "08 03 12 32 43 48",                                  // U
    "08 22 48",                                           // V
    "08 12 25 32 48",                                     // W
    "08 42;48 02",                                        // X
    "08 25 48;25 22",                                     // Y
    "08 48 02 42",                                        // Z
    "38 18 11 31",                                        // [
    "08 41",                                              // backslash
    "18 38 31 11",                                        // ]
    "16 28 36",                                           // ^
    "00 40",                                              // _
    "18 27",                                              // `
    "16 36 45 42;44 14 03 12 32 43",                      // a
    "08 02;05 16 36 45 43 32 12 03",                      // b
    "45 36 16 05 03 12 32 43",                            // c
    "48 42;45 36 16 05 03 12 32 43",                      // d
    "04 44 45 36 16 05 03 12 32 43",                      // e
    "47 38 28 17 12;06 36",                               // f
    "46 41 30 10;45 36 16 05 04 13 33 44",                // g
    "08 02;05 16 36 45 42",                               // h
    "16 26 22;12 32;28",                                  // i
    "16 36 31 20 10;38",                                  // j
    "08 02;46 03;14 42",                                  // k
    "18 28 22;12 32",                                     // l
    "06 02;05 16 25 22;25 36 45 42",                      // m
    "06 02;05 16 36 45 42",                               // n
    "16 36 45 43 32 12 03 05 16",                         // o
    "06 00;05 16 36 45 43 32 12 03",                      // p
    "46 40;45 36 16 05 03 12 32 43",                      // q
    "06 02;04 16 36 45",                                  // r
    "45 36 16 05 14 34 43 32 12 03",                      // s
    "18 13 22 32 43;06 36",                               // t
    "06 03 12 32 43;46 42",                               // u
    "06 22 46",                                           // v
    "06 12 24 32 46",                                     // w
    "06 42;46 02",                                        // x
    "06 22;46 10",                                        // y
    "06 46 02 42",                                        // z
    "38 27 25 14 23 21 30",                               // {
    "28 20",                                              // |
    "18 27 25 34 23 21 10",                               // }
    "05 16 25 34 45",                                     // ~
};

// Everything outside printable ASCII.
constexpr const char* kMissing = "08 48 42 02 08";

struct Point {
    double x;
    double y;  // up from the base line
};

double distance_to_segment(Point p, Point a, Point b) {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double length2 = dx * dx + dy * dy;
    double t = length2 > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / length2 : 0;
    t = std::clamp(t, 0.0, 1.0);
    return std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}

class StrokeFont : public Font {
public:
    explicit StrokeFont(const FontRequest& r) {
        const double em = r.height * r.dpi / 72.0;
        unit_ = em / 10;
        advance_ = (!r.proportional && r.pitch > 0) ? r.dpi / r.pitch : 0.6 * em;
        pen_ = std::max(1.0, em * (r.weight > 0 ? 0.11 : r.weight < 0 ? 0.05 : 0.075));
        slant_ = r.italic ? 0.2 : 0;
    }

    bool glyph(char32_t cp, Glyph& out) override {
        const char* spec = (cp >= 0x20 && cp < 0x7F) ? kStrokes[cp - 0x20] : kMissing;
        std::vector<std::vector<Point>> strokes(1);
        const double pad = (advance_ - 4 * unit_) / 2;
        for (const char* s = spec; *s;) {
            if (*s == ';') {
                strokes.emplace_back();
                ++s;
            } else if (*s == ' ') {
                ++s;
            } else {
                const double y = (s[1] - '0' - 2) * unit_;
                strokes.back().push_back({pad + (s[0] - '0') * unit_ + slant_ * y, y});
                s += 2;
            }
        }

        out = Glyph{};
        out.advance = advance_;
        if (strokes.front().empty())
            return true;
        double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
        for (const auto& stroke : strokes)
            for (const Point& p : stroke) {
                x0 = std::min(x0, p.x);
                x1 = std::max(x1, p.x);
                y0 = std::min(y0, p.y);
                y1 = std::max(y1, p.y);
            }
        const double r = pen_ / 2;
        out.left = static_cast<int>(std::floor(x0 - r));
        out.top = static_cast<int>(std::ceil(y1 + r));
        out.width = static_cast<int>(std::ceil(x1 + r)) - out.left;
        out.height = out.top - static_cast<int>(std::floor(y0 - r));
        out.coverage.assign(static_cast<size_t>(out.width) * out.height, 0);
        for (int row = 0; row < out.height; ++row)
            for (int col = 0; col < out.width; ++col) {
                const Point p{out.left + col + 0.5, out.top - row - 0.5};
                for (const auto& stroke : strokes) {
                    bool hit = false;
                    for (size_t i = 0; i < stroke.size() && !hit; ++i)
                        hit = distance_to_segment(p, stroke[i], stroke[i + 1 < stroke.size() ? i + 1 : i]) <= r;
                    if (hit) {
                        out.coverage[static_cast<size_t>(row) * out.width + col] = 255;
                        break;
                    }
                }
            }
        return true;
    }

private:
    double unit_ = 0;
    double advance_ = 0;
    double pen_ = 0;
    double slant_ = 0;
};

}  // namespace

std::unique_ptr<Font> FallbackFontProvider::open(const FontRequest& request) {
    return std::make_unique<StrokeFont>(request);
}

}  // namespace pcl
