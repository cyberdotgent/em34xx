// SPDX-License-Identifier: GPL-3.0-or-later
#include "tray/paper.hpp"

#include "pcl/fallback_font.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

namespace em34xx {

const char* paper_style_name(PaperStyle s) {
    switch (s) {
    case PaperStyle::GreenBar: return "green";
    case PaperStyle::BlueBar: return "blue";
    default: return "plain";
    }
}

bool parse_paper_style(const std::string& text, PaperStyle& out) {
    if (text == "plain") out = PaperStyle::Plain;
    else if (text == "green") out = PaperStyle::GreenBar;
    else if (text == "blue") out = PaperStyle::BlueBar;
    else return false;
    return true;
}

const char* paper_style_label(PaperStyle s) {
    switch (s) {
    case PaperStyle::GreenBar: return "Green bar";
    case PaperStyle::BlueBar: return "Blue bar";
    default: return "Plain";
    }
}

namespace {

struct Rgb {
    uint8_t r, g, b;
};

// Measured on the virtual1403 sample page rendered at 300 dpi (observed,
// 2026-12-09; docs/output-tray.md, "Paper"). Positions are in dots at 300
// dpi on the 14 7/8 x 11 inch sheet.
constexpr Rgb kHoleFill{230, 230, 230};
constexpr Rgb kHoleEdge{200, 200, 200};
constexpr Rgb kGreenBand{219, 240, 219};
constexpr Rgb kGreenRule{99, 182, 99};
constexpr Rgb kBlueBand{214, 239, 255};
constexpr Rgb kBlueRule{66, 178, 255};   // hypothesis: from a small sample image, scaled like the green

constexpr double kHoleLeftX = 83, kHoleRightX = 4379;
constexpr double kHoleFirstY = 74.5, kHolePitch = 150;
constexpr int kHoles = 22;
constexpr double kHoleRadius = 24, kEndHoleRadius = 28, kHoleEdgeWidth = 4;

constexpr double kFrameTop = 296, kFrameBottom = 3295;
constexpr double kFrameLeft = 124, kFrameRight = 4339;
constexpr double kInnerLeft = 166, kInnerRight = 4297;
constexpr double kRule = 3;
constexpr double kBand = 150;       // three lines at 6 an inch
constexpr int kLeftLines = 60;      // numbered at 6 lines an inch
constexpr int kRightLines = 80;     // and at 8
constexpr double kNumberPoints = 7;
constexpr double kPageNumberPoints = 23;

// A canvas in sheet dots, drawn at scale k (pixels a dot).
class Canvas {
public:
    Canvas(RgbImage& img, double k) : img_(img), k_(k) {}

    // Blend `c` over the pixel by alpha 0..1.
    void blend(int x, int y, Rgb c, double a) {
        if (x < 0 || y < 0 || x >= img_.width || y >= img_.height || a <= 0) return;
        a = std::min(1.0, a);
        uint8_t* p = &img_.rgb[(size_t(y) * size_t(img_.width) + size_t(x)) * 3];
        p[0] = uint8_t(std::lround(p[0] + (c.r - p[0]) * a));
        p[1] = uint8_t(std::lround(p[1] + (c.g - p[1]) * a));
        p[2] = uint8_t(std::lround(p[2] + (c.b - p[2]) * a));
    }

    // A rectangle in dots, each pixel covered by the part of it inside: a
    // rule thinner than a pixel still shows, lighter.
    void rect(double x0, double y0, double x1, double y1, Rgb c) {
        const double px0 = x0 * k_, py0 = y0 * k_, px1 = x1 * k_, py1 = y1 * k_;
        for (int y = int(std::floor(py0)); y < int(std::ceil(py1)); ++y) {
            const double cy = std::min(py1, y + 1.0) - std::max(py0, double(y));
            for (int x = int(std::floor(px0)); x < int(std::ceil(px1)); ++x) {
                const double cx = std::min(px1, x + 1.0) - std::max(px0, double(x));
                blend(x, y, c, cx * cy);
            }
        }
    }

    // A filled disc, edge anti-aliased.
    void disc(double cx, double cy, double r, Rgb c) {
        const double pcx = cx * k_, pcy = cy * k_, pr = r * k_;
        for (int y = int(std::floor(pcy - pr - 1)); y <= int(std::ceil(pcy + pr + 1)); ++y)
            for (int x = int(std::floor(pcx - pr - 1)); x <= int(std::ceil(pcx + pr + 1)); ++x) {
                const double d = std::hypot(x + 0.5 - pcx, y + 0.5 - pcy);
                blend(x, y, c, std::clamp(pr - d + 0.5, 0.0, 1.0));
            }
    }

    // A triangle with its apex down at (ax, ay), `half` dots each side at
    // the top `height` dots above.
    void triangle_down(double ax, double ay, double half, double height, Rgb c) {
        const double top = ay - height;
        for (int y = int(std::floor(top * k_)); y <= int(std::ceil(ay * k_)); ++y)
            for (int x = int(std::floor((ax - half) * k_)); x <= int(std::ceil((ax + half) * k_)); ++x) {
                int in = 0;
                for (int sy = 0; sy < 4; ++sy)
                    for (int sx = 0; sx < 4; ++sx) {
                        const double dx = (x + (sx + 0.5) / 4) / k_ - ax;
                        const double dy = (y + (sy + 0.5) / 4) / k_;
                        if (dy >= top && dy <= ay && std::fabs(dx) <= half * (ay - dy) / height) ++in;
                    }
                blend(x, y, c, in / 16.0);
            }
    }

    double k() const { return k_; }

private:
    RgbImage& img_;
    double k_;
};

// The form's lettering: the host's stand-in for Univers (a Helvetica-like
// face, as on the sample), or the fallback.
class Lettering {
public:
    Lettering(pcl::FontProvider* fonts, double points, double k) {
        pcl::FontRequest r;
        r.typeface = pcl::kUnivers;
        r.host_families = pcl::host_families(pcl::kUnivers);
        r.proportional = true;
        r.pitch = 0;
        r.height = points;
        r.dpi = std::max(1, int(std::lround(300 * k)));
        if (fonts) font_ = fonts->open(r);
        if (!font_) font_ = pcl::FallbackFontProvider().open(r);
    }

    bool glyph(char32_t c, pcl::Glyph& g) { return font_ && font_->glyph(c, g); }

    // Width in pixels and the height of a figure above the base line.
    void measure(const std::string& s, double& width, double& cap) {
        width = 0;
        cap = 0;
        pcl::Glyph g;
        for (char c : s)
            if (glyph(char32_t(c), g)) {
                width += g.advance;
                cap = std::max(cap, double(g.top));
            }
    }

    // `s` centred on (cx, cy) in pixels; `outline`: only the glyphs' edges.
    void draw_centred(RgbImage& img, Canvas& cv, const std::string& s, double cx, double cy, Rgb c,
                      bool outline = false) {
        double width, cap;
        measure(s, width, cap);
        double pen = cx - width / 2;
        const int base = int(std::lround(cy + cap / 2));
        pcl::Glyph g;
        for (char ch : s) {
            if (!glyph(char32_t(ch), g)) continue;
            const int ring = std::max(1, int(std::lround(3 * cv.k())));
            for (int y = 0; y < g.height; ++y)
                for (int x = 0; x < g.width; ++x) {
                    double a = g.coverage[size_t(y) * g.width + x] / 255.0;
                    if (outline && a > 0) {
                        // Keep what is near the glyph's edge: the least
                        // coverage within `ring` pixels takes the inside out.
                        double inner = 1;
                        for (int dy = -ring; dy <= ring && inner > 0; ++dy)
                            for (int dx = -ring; dx <= ring; ++dx) {
                                const int nx = x + dx, ny = y + dy;
                                const double v = (nx < 0 || ny < 0 || nx >= g.width || ny >= g.height)
                                                     ? 0
                                                     : g.coverage[size_t(ny) * g.width + nx] / 255.0;
                                inner = std::min(inner, v);
                            }
                        a = std::max(0.0, a - inner);
                    }
                    cv.blend(int(std::lround(pen)) + g.left + x, base - g.top + y, c, a);
                }
            pen += g.advance;
        }
        (void)img;
    }

private:
    std::unique_ptr<pcl::Font> font_;
};

void draw_holes(Canvas& cv) {
    for (int i = 0; i < kHoles; ++i) {
        const double y = kHoleFirstY + i * kHolePitch;
        const double r = (i == 0 || i == kHoles - 1) ? kEndHoleRadius : kHoleRadius;
        for (double x : {kHoleLeftX, kHoleRightX}) {
            cv.disc(x, y, r, kHoleEdge);
            cv.disc(x, y, r - kHoleEdgeWidth, kHoleFill);
        }
    }
}

void draw_bar_form(RgbImage& img, Canvas& cv, Rgb band, Rgb rule, int page_number, pcl::FontProvider* fonts) {
    // Registration mark: a cross through the second hole on the left, and a
    // ring round it (drawn before the holes, which go on top).
    const double ry = kHoleFirstY + kHolePitch;
    cv.rect(kHoleLeftX - 45, ry - kRule / 2, kHoleLeftX + 45, ry + kRule / 2, rule);
    cv.rect(kHoleLeftX - kRule / 2, ry - 45, kHoleLeftX + kRule / 2, ry + 45, rule);
    cv.disc(kHoleLeftX, ry, kHoleRadius + 3, rule);

    // Bands: three lines shaded, three white, from the frame's top.
    for (int b = 0; kFrameTop + b * kBand < kFrameBottom; b += 2)
        cv.rect(kInnerLeft, kFrameTop + b * kBand, kInnerRight, std::min(kFrameBottom, kFrameTop + (b + 1) * kBand),
                band);
    for (int b = 1; kFrameTop + b * kBand < kFrameBottom - 1; ++b)
        cv.rect(kInnerLeft, kFrameTop + b * kBand, kInnerRight, kFrameTop + b * kBand + kRule, rule);

    // The frame: outer and inner verticals, top and bottom.
    cv.rect(kFrameLeft, kFrameTop, kFrameRight, kFrameTop + kRule, rule);
    cv.rect(kFrameLeft, kFrameBottom - kRule, kFrameRight, kFrameBottom, rule);
    for (double x : {kFrameLeft, kInnerLeft, kInnerRight - 2, kFrameRight - kRule})
        cv.rect(x, kFrameTop, x + (x == kFrameLeft || x == kInnerLeft || x == kInnerRight - 2 ? 2 : kRule),
                kFrameBottom, rule);

    // Alignment marks over the frame's top corners.
    cv.triangle_down(197, kFrameTop + 1, 21, 43, band);
    cv.triangle_down(4263, kFrameTop + 1, 21, 43, band);

    // Line numbers: 1-60 at 6 an inch on the left, 1-80 at 8 on the right.
    const double k = cv.k();
    Lettering small(fonts, kNumberPoints, k);
    const double left_cx = (kFrameLeft + 2 + kInnerLeft) / 2, right_cx = (kInnerRight + kFrameRight - kRule) / 2;
    const double span = kFrameBottom - kFrameTop;
    for (int n = 1; n <= kLeftLines; ++n) {
        const double cy = kFrameTop + (n - 0.5) * span / kLeftLines;
        small.draw_centred(img, cv, std::to_string(n), left_cx * k, cy * k, rule);
    }
    for (int n = 1; n <= kRightLines; ++n) {
        const double cy = kFrameTop + (n - 0.5) * span / kRightLines;
        small.draw_centred(img, cv, std::to_string(n), right_cx * k, cy * k, rule);
    }

    // The page number, outlined, in the right margin near the bottom.
    if (page_number > 0) {
        Lettering big(fonts, kPageNumberPoints, k);
        big.draw_centred(img, cv, std::to_string(page_number), 4398 * k, 3150 * k, rule, true);
    }
}

} // namespace

RgbImage page_on_paper(const GreyImage& toner, const pcl::Page& page, PaperStyle style, int page_number,
                       pcl::FontProvider* fonts) {
    RgbImage img;
    if (toner.width <= 0 || toner.height <= 0) return img;
    img.width = toner.width;
    img.height = toner.height;
    img.rgb.assign(size_t(img.width) * size_t(img.height) * 3, 255);
    if (page.fanfold && page.width > 0) {
        Canvas cv(img, double(toner.width) / page.width);
        if (style == PaperStyle::GreenBar)
            draw_bar_form(img, cv, kGreenBand, kGreenRule, page_number, fonts);
        else if (style == PaperStyle::BlueBar)
            draw_bar_form(img, cv, kBlueBand, kBlueRule, page_number, fonts);
        draw_holes(cv);
    }
    // Toner over the paper: it darkens what is under it.
    for (size_t i = 0, n = size_t(img.width) * size_t(img.height); i < n; ++i) {
        const unsigned t = toner.pixels[i];
        if (t == 255) continue;
        for (int c = 0; c < 3; ++c) img.rgb[i * 3 + c] = uint8_t(img.rgb[i * 3 + c] * t / 255);
    }
    return img;
}

RgbImage page_on_paper(const pcl::Page& page, PaperStyle style, int page_number, pcl::FontProvider* fonts,
                       int max_width, int max_height) {
    return page_on_paper(scale_page(page, max_width, max_height), page, style, page_number, fonts);
}

} // namespace em34xx
