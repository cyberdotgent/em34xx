// SPDX-License-Identifier: GPL-3.0-or-later
#include "tray/tray_render.hpp"

#include "pcl/printer.hpp"

#include <algorithm>
#include <cctype>

namespace em34xx {

unsigned render_job(const uint8_t* bytes, size_t size, size_t setup, pcl::FontProvider* fonts,
                    const std::function<void(pcl::Page&&)>& page) {
    pcl::Printer printer(fonts);
    unsigned count = 0;
    bool counting = false;
    printer.set_page_handler([&](pcl::Page&& p) {
        if (!counting) return;
        ++count;
        if (page) page(std::move(p));
    });
    setup = std::min(setup, size);
    if (setup) printer.write(bytes, setup);
    counting = true;
    if (size > setup) printer.write(bytes + setup, size - setup);
    printer.flush();
    return count;
}

std::vector<pcl::Page> render_job(const std::vector<uint8_t>& bytes, size_t setup, pcl::FontProvider* fonts) {
    std::vector<pcl::Page> pages;
    render_job(bytes.data(), bytes.size(), setup, fonts, [&](pcl::Page&& p) { pages.push_back(std::move(p)); });
    return pages;
}

size_t first_mark(const uint8_t* bytes, size_t size, const uint8_t* setup, size_t setup_size) {
    pcl::Printer printer;
    bool ejected = false;
    printer.set_page_handler([&](pcl::Page&&) { ejected = true; });
    if (setup_size) printer.write(setup, setup_size);
    ejected = false;
    for (size_t i = 0; i < size; ++i) {
        printer.write(bytes[i]);
        if (ejected || printer.page_pending()) return i;
    }
    return size;
}

pcl::Page upright(pcl::Page page) {
    const int w = page.width, h = page.height;
    if (page.orientation == 0 || w <= 0 || h <= 0 || page.pixels.size() < size_t(w) * size_t(h)) return page;
    // Where the printer put logical (x, y) on the sheet (pcl::Printer::
    // logical_to_sheet), read back: 1 runs up the sheet, so the sheet turns
    // a quarter clockwise; 3 a quarter anticlockwise; 2 a half turn.
    const bool quarter = page.orientation == 1 || page.orientation == 3;
    const int ow = quarter ? h : w, oh = quarter ? w : h;
    std::vector<uint8_t> out(size_t(ow) * size_t(oh));
    for (int y = 0; y < oh; ++y)
        for (int x = 0; x < ow; ++x) {
            int sx, sy;
            switch (page.orientation) {
            case 1: sx = y; sy = h - 1 - x; break;
            case 2: sx = w - 1 - x; sy = h - 1 - y; break;
            default: sx = w - 1 - y; sy = x; break;
            }
            out[size_t(y) * size_t(ow) + size_t(x)] = page.pixels[size_t(sy) * size_t(w) + size_t(sx)];
        }
    page.width = ow;
    page.height = oh;
    page.pixels.swap(out);
    page.orientation = 0;
    return page;
}

GreyImage scale_page(const pcl::Page& page, int max_width, int max_height) {
    GreyImage out;
    if (page.width <= 0 || page.height <= 0 || max_width <= 0 || max_height <= 0) return out;
    const double s = std::min({1.0, double(max_width) / page.width, double(max_height) / page.height});
    out.width = std::max(1, int(page.width * s + 0.5));
    out.height = std::max(1, int(page.height * s + 0.5));
    out.pixels.assign(size_t(out.width) * out.height, 255);
    // Each output pixel averages the source pixels it covers.
    std::vector<int> x0(out.width + 1);
    for (int x = 0; x <= out.width; ++x) x0[x] = std::min(page.width, int(int64_t(x) * page.width / out.width));
    for (int y = 0; y < out.height; ++y) {
        const int ya = int(int64_t(y) * page.height / out.height);
        const int yb = std::max(ya + 1, int(int64_t(y + 1) * page.height / out.height));
        for (int x = 0; x < out.width; ++x) {
            const int xa = x0[x], xb = std::max(xa + 1, x0[x + 1]);
            unsigned sum = 0, n = 0;
            for (int sy = ya; sy < yb && sy < page.height; ++sy) {
                const uint8_t* row = page.pixels.data() + size_t(sy) * page.width;
                for (int sx = xa; sx < xb && sx < page.width; ++sx) {
                    sum += row[sx];
                    ++n;
                }
            }
            out.pixels[size_t(y) * out.width + x] = uint8_t(n ? sum / n : 255);
        }
    }
    return out;
}

std::string job_title(const uint8_t* bytes, size_t size) {
    std::string line;
    auto take = [&](std::string& result) {
        // Collapse spaces, trim, and accept a line with three letters.
        std::string t;
        for (char c : line) {
            if (c == ' ' && (t.empty() || t.back() == ' ')) continue;
            t += c;
        }
        while (!t.empty() && t.back() == ' ') t.pop_back();
        line.clear();
        const auto letters = std::count_if(t.begin(), t.end(), [](char c) { return std::isalpha(uint8_t(c)) != 0; });
        if (letters < 3) return false;
        result = t.size() > 80 ? t.substr(0, 80) : t;
        return true;
    };
    std::string result;
    for (size_t i = 0; i < size; ++i) {
        const uint8_t b = bytes[i];
        if (b == 0x1B) {
            // PCL: ESC, an optional group character, parameter characters,
            // a capital letter (or @) to end it; or ESC and one character.
            // Proprinter parameters are mostly binary and end the run anyway.
            size_t j = i + 1;
            if (j + 3 < size && bytes[j] == '[') {
                // Proprinter ESC [ x n1 n2: n1 + 256 n2 bytes of data follow.
                const size_t n = size_t(bytes[j + 2]) | size_t(bytes[j + 3]) << 8;
                i = std::min(size, j + 4 + n) - 1;
                continue;
            }
            // Proprinter commands with binary parameters (IBM 4247 guide):
            // skip them, or a parameter byte that happens to be a letter
            // ends up in the title.
            if (j < size) {
                size_t params = 0;
                switch (bytes[j]) {
                case 'A': case 'W': case '-': case 'N': case 'S': case 'J': case '3': case '_': case 'U':
                case 'I': case 'Q': case 'R':
                    params = 1;
                    break;
                case 'C':
                    params = (j + 1 < size && bytes[j + 1] == 0) ? 2 : 1;
                    break;
                case 'd': case 'X':
                    params = 2;
                    break;
                default:
                    break;
                }
                if (params) {
                    i = std::min(size, j + 1 + params) - 1;
                    continue;
                }
            }
            if (j < size && bytes[j] >= 0x21 && bytes[j] <= 0x2F) {
                ++j;
                while (j < size && (std::islower(bytes[j]) || std::isdigit(bytes[j]) || bytes[j] == '.' ||
                                    bytes[j] == '+' || bytes[j] == '-'))
                    ++j;
            }
            i = j < size ? j : size;   // the terminator (or the single command character)
            continue;
        }
        if (b == '\r' || b == '\n' || b == '\f') {
            if (!line.empty() && take(result)) return result;
            line.clear();
            continue;
        }
        if (b >= 0x20 && b < 0x7F) line += char(b);
    }
    if (!line.empty() && take(result)) return result;
    return "";
}

} // namespace em34xx
