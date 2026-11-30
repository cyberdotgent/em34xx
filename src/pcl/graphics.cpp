// SPDX-License-Identifier: GPL-3.0-or-later
// The PCL 5 print model, rectangular area fills, user-defined patterns and
// raster graphics.
#include "printer.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace pcl {

namespace {

constexpr double kDotsPerDecipoint = 300.0 / 720.0;

// Ordered-dither thresholds for the shading levels. The LaserJet III's own
// shading bitmaps are not reproduced; these give the same grey levels.
constexpr uint8_t kBayer[8][8] = {
    {0, 32, 8, 40, 2, 34, 10, 42},  {48, 16, 56, 24, 50, 18, 58, 26},
    {12, 44, 4, 36, 14, 46, 6, 38}, {60, 28, 52, 20, 62, 30, 54, 22},
    {3, 35, 11, 43, 1, 33, 9, 41},  {51, 19, 59, 27, 49, 17, 57, 25},
    {15, 47, 7, 39, 13, 45, 5, 37}, {63, 31, 55, 23, 61, 29, 53, 21},
};

// PCL 5 TRM: shading ids fall into eight levels (1-2, 3-10, 11-20, 21-35,
// 36-55, 56-80, 81-99, 100 percent). Returned in 64ths.
int shading_level(int percent) {
    static const int upper[] = {2, 10, 20, 35, 55, 80, 99, 100};
    static const int density[] = {2, 6, 10, 19, 29, 45, 58, 64};
    for (int i = 0; i < 8; ++i)
        if (percent <= upper[i])
            return density[i];
    return 64;
}

int mod(int a, int m) { return ((a % m) + m) % m; }

// Cross-hatch lines: period and thickness in dots (hypothesis).
constexpr int kHatchPeriod = 16;
constexpr int kHatchLine = 2;

bool hatch(int id, int x, int y) {
    const bool horizontal = mod(y, kHatchPeriod) < kHatchLine;
    const bool vertical = mod(x, kHatchPeriod) < kHatchLine;
    const bool rising = mod(x + y, kHatchPeriod) < kHatchLine;
    const bool falling = mod(x - y, kHatchPeriod) < kHatchLine;
    switch (id) {
    case 1: return horizontal;
    case 2: return vertical;
    case 3: return rising;
    case 4: return falling;
    case 5: return horizontal || vertical;
    default: return rising || falling;
    }
}

}  // namespace

bool Printer::valid(Pattern p) const {
    switch (p.type) {
    case 0:
    case 1:
        return true;
    case 2:
        return p.id >= 0 && p.id <= 100;
    case 3:
        return p.id >= 1 && p.id <= 6;
    case 4:
        return patterns_.count(p.id) != 0;
    default:
        return false;
    }
}

// Patterns tile from the pattern reference point in logical coordinates,
// so they turn with the orientation (ESC * p 0 R, the default).
bool Printer::pattern_black(Pattern p, int x, int y) const {
    x -= env_.pattern_x;
    y -= env_.pattern_y;
    switch (p.type) {
    case 1:
        return false;
    case 2:
        return p.id > 0 && kBayer[mod(y, 8)][mod(x, 8)] < shading_level(p.id);
    case 3:
        return hatch(p.id, x, y);
    case 4: {
        auto it = patterns_.find(p.id);
        if (it == patterns_.end())
            return true;
        const UserPattern& u = it->second;
        const int px = mod(x, u.width);
        const int py = mod(y, u.height);
        const int stride = (u.width + 7) / 8;
        return (u.bits[static_cast<size_t>(py) * stride + px / 8] >> (7 - px % 8)) & 1;
    }
    default:
        return true;
    }
}

// PCL 5 TRM print model: a black source pixel takes the pattern's colour,
// where a white pattern pixel is left alone when patterns are transparent;
// a white source pixel paints white only when the source is opaque.
void Printer::paint(int x, int y, bool source_black, Pattern pattern) {
    int px = 0, py = 0;
    if (!to_sheet(x, y, px, py))
        return;
    if (!source_black) {
        if (!env_.source_transparent)
            set_pixel(px, py, false);
        return;
    }
    if (pattern_black(pattern, x, y))
        set_pixel(px, py, true);
    else if (!env_.pattern_transparent || pattern.type == 1)
        set_pixel(px, py, false);
}

void Printer::fill(int x0, int y0, int x1, int y1, Pattern pattern) {
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            paint(x, y, true, pattern);
}

// User-defined pattern (ESC * c # W): an 8-byte header (format 0,
// continuation, pixel encoding 1, reserved, height and width big-endian),
// then the rows, each padded to a byte, 1 = black.
void Printer::define_pattern(const Command& c) {
    const uint8_t* d = c.data;
    if (c.data_size < 8 || d[0] != 0 || d[2] != 1) {
        unsupported(c);
        return;
    }
    UserPattern u;
    u.height = d[4] << 8 | d[5];
    u.width = d[6] << 8 | d[7];
    const size_t size = static_cast<size_t>((u.width + 7) / 8) * u.height;
    if (u.width == 0 || u.height == 0 || c.data_size < 8 + size) {
        unsupported(c);
        return;
    }
    u.bits.assign(d + 8, d + 8 + size);
    patterns_[env_.pattern_id] = std::move(u);
}

// Presentation mode 3 (the default) lays raster rows along the width of the
// physical page: when the PCL coordinate system is turned a quarter, rows
// run along +y and follow each other towards -x, and the default margin is
// 50 dots in from the top of the page (PCL 5 TRM, "Raster Graphics
// Presentation Mode Command", pp. 15-9, 15-10).
void Printer::start_raster(bool at_cursor) {
    raster_.active = true;
    raster_.turned = env_.presentation == 3 && (env_.orientation + env_.direction) % 2 == 1;
    if (raster_.turned) {
        raster_.margin = at_cursor ? static_cast<int>(std::lround(y_)) : 50;
        raster_.next = x_;
    } else {
        raster_.margin = at_cursor ? static_cast<int>(std::lround(x_)) : 0;
        raster_.next = y_;
    }
    raster_.rows = 0;
    raster_.seed.clear();
}

// Hypothesis: the cursor ends at the left raster margin, past the last row.
void Printer::end_raster() {
    raster_.active = false;
    if (raster_.turned)
        set_y(raster_.margin);
    else
        set_x(raster_.margin);
}

// Moves the next raster row `dots` on, and the cursor with it.
void Printer::raster_advance(int dots) {
    if (raster_.turned) {
        raster_.next -= dots;
        x_ = raster_.next;
    } else {
        raster_.next += dots;
        y_ = raster_.next;
    }
}

void Printer::raster_row(const uint8_t* data, size_t size) {
    if (!raster_.active)
        start_raster(false);  // implicit start (hypothesis: at the left of the logical page)
    std::vector<uint8_t>& row = raster_.seed;
    switch (env_.compression) {
    case 1:  // run-length: (repeat count - 1, byte) pairs
        row.clear();
        for (size_t i = 0; i + 1 < size; i += 2)
            row.insert(row.end(), data[i] + 1u, data[i + 1]);
        break;
    case 2:  // TIFF PackBits
        row.clear();
        for (size_t i = 0; i < size;) {
            const int control = static_cast<int8_t>(data[i++]);
            if (control >= 0) {
                const size_t n = std::min<size_t>(control + 1u, size - i);
                row.insert(row.end(), data + i, data + i + n);
                i += n;
            } else if (control != -128 && i < size) {
                row.insert(row.end(), static_cast<size_t>(1 - control), data[i++]);
            }
        }
        break;
    case 3:  // delta row: replacements into the previous row (the seed)
        for (size_t i = 0, at = 0; i < size;) {
            const int count = (data[i] >> 5) + 1;
            size_t offset = data[i++] & 31u;
            if (offset == 31) {
                uint8_t more = 255;
                while (more == 255 && i < size) {
                    more = data[i++];
                    offset += more;
                }
            }
            at += offset;
            for (int k = 0; k < count && i < size; ++k, ++at) {
                if (at >= row.size())
                    row.resize(at + 1, 0);
                row[at] = data[i++];
            }
        }
        break;
    default:
        row.assign(data, data + size);
        break;
    }

    const int scale = 300 / env_.raster_resolution;
    const int top = static_cast<int>(std::lround(raster_.next));
    raster_advance(scale);
    if (env_.raster_height > 0 && raster_.rows >= env_.raster_height)
        return;
    ++raster_.rows;
    size_t width = row.size() * 8;
    if (env_.raster_width > 0)
        width = std::min(width, static_cast<size_t>(env_.raster_width));
    const Pattern pattern = current_pattern();
    for (size_t i = 0; i < width; ++i) {
        const bool black = (row[i / 8] >> (7 - i % 8)) & 1;
        if (!black && env_.source_transparent)
            continue;
        const int along = raster_.margin + static_cast<int>(i) * scale;
        for (int across = 0; across < scale; ++across)
            for (int d = 0; d < scale; ++d) {
                if (raster_.turned)
                    paint(top - 1 - across, along + d, black, pattern);
                else
                    paint(along + d, top + across, black, pattern);
            }
    }
}

void Printer::graphics_command(const Command& c) {
    const int n = c.ivalue();
    const double v = c.value;
    if (raster_.active && c.parameterised == '*' && c.group == 'r' && c.letter != 'A' && c.letter != 'B' &&
        c.letter != 'C')
        return;  // raster width, height and presentation are ignored while raster graphics run
    switch (c.group << 8 | c.letter) {
    // Raster graphics
    case 't' << 8 | 'R':
        if (raster_.active || n <= 0)
            break;
        // Hypothesis: other values round up to the next resolution the LaserJet III has.
        env_.raster_resolution = n <= 75 ? 75 : n <= 100 ? 100 : n <= 150 ? 150 : 300;
        break;
    case 'r' << 8 | 'A':
        if (!raster_.active)
            start_raster(n == 1);
        break;
    case 'r' << 8 | 'B':
        if (raster_.active)
            end_raster();
        break;
    case 'r' << 8 | 'C':
        if (raster_.active)
            end_raster();
        env_.compression = 0;
        break;
    case 'r' << 8 | 'S':
        env_.raster_width = std::max(n, 0);
        break;
    case 'r' << 8 | 'T':
        env_.raster_height = std::max(n, 0);
        break;
    case 'r' << 8 | 'F':
        if (n == 0 || n == 3)
            env_.presentation = n;
        break;
    case 'b' << 8 | 'M':
        if (n >= 0 && n <= 3)
            env_.compression = n;
        else
            unsupported(c);  // modes 5 and 9 came after the LaserJet III
        break;
    case 'b' << 8 | 'W':
        raster_row(c.data, c.data_size);
        break;
    case 'b' << 8 | 'Y':
        if (!raster_.active)
            start_raster(false);
        raster_advance(std::max(n, 0) * (300 / env_.raster_resolution));
        std::fill(raster_.seed.begin(), raster_.seed.end(), 0);
        break;

    // Rectangular area fill, at the cursor, which does not move
    case 'c' << 8 | 'A':
        env_.rect_width = std::max(v, 0.0);
        break;
    case 'c' << 8 | 'B':
        env_.rect_height = std::max(v, 0.0);
        break;
    case 'c' << 8 | 'H':
        env_.rect_width = std::max(v, 0.0) * kDotsPerDecipoint;
        break;
    case 'c' << 8 | 'V':
        env_.rect_height = std::max(v, 0.0) * kDotsPerDecipoint;
        break;
    case 'c' << 8 | 'G':
        env_.pattern_id = n;
        break;
    case 'c' << 8 | 'P': {
        const Pattern p = n == 5 ? current_pattern() : Pattern{n, env_.pattern_id};
        if (n < 0 || n > 5 || !valid(p)) {
            unsupported(c);
            break;
        }
        const int x0 = static_cast<int>(std::lround(x_));
        const int y0 = static_cast<int>(std::lround(y_));
        fill(x0, y0, x0 + static_cast<int>(std::lround(env_.rect_width)),
             y0 + static_cast<int>(std::lround(env_.rect_height)), p);
        break;
    }
    case 'c' << 8 | 'W':
        define_pattern(c);
        break;
    case 'c' << 8 | 'Q':
        if (n == 0)
            patterns_.clear();
        else if (n == 1)
            for (auto it = patterns_.begin(); it != patterns_.end();)
                it = it->second.temporary ? patterns_.erase(it) : std::next(it);
        else if (n == 2)
            patterns_.erase(env_.pattern_id);
        else if ((n == 4 || n == 5) && patterns_.count(env_.pattern_id))
            patterns_[env_.pattern_id].temporary = n == 4;
        break;

    // Print model
    case 'v' << 8 | 'N':
        env_.source_transparent = n == 0;
        break;
    case 'v' << 8 | 'O':
        env_.pattern_transparent = n == 0;
        break;
    case 'v' << 8 | 'T':
        if (n >= 0 && n <= 4)
            env_.current_pattern = n;
        break;
    case 'p' << 8 | 'R':  // pattern reference point: the cursor
        env_.pattern_x = static_cast<int>(std::lround(x_));
        env_.pattern_y = static_cast<int>(std::lround(y_));
        break;
    default:
        unsupported(c);  // picture frame (ESC * c # X/Y/T/K/L) and others
        break;
    }
}

}  // namespace pcl
