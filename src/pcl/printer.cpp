// SPDX-License-Identifier: GPL-3.0-or-later
#include "printer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace pcl {

namespace {

constexpr double kDotsPerDecipoint = 300.0 / 720.0;

// Page sizes the LaserJet III feeds, in dots at 300 dpi, with the offsets of
// the logical page from the physical edges (PCL 5 TRM, logical page tables).
struct Paper {
    int code;
    const char* name;
    int width;
    int length;
    int portrait_offset;   // left and right, portrait
    int landscape_offset;  // left and right, landscape
};

constexpr Paper kPapers[] = {
    {1, "Executive", 2175, 3150, 75, 60},
    {2, "Letter", 2550, 3300, 75, 60},
    {3, "Legal", 2550, 4200, 75, 60},
    {26, "A4", 2480, 3507, 71, 59},
    {80, "Monarch", 1162, 2250, 75, 60},
    {81, "COM-10", 1237, 2850, 75, 60},
    {90, "DL", 1299, 2598, 71, 59},
    {91, "C5", 1913, 2704, 71, 59},
};

const Paper& paper(int code) {
    for (const Paper& p : kPapers)
        if (p.code == code)
            return p;
    return kPapers[1];
}

bool landscape(int orientation) { return orientation == 1 || orientation == 3; }

constexpr int key(char parameterised, char group, char letter) {
    return (static_cast<unsigned char>(parameterised) << 16) | (static_cast<unsigned char>(group) << 8) |
           static_cast<unsigned char>(letter);
}

}  // namespace

Printer::Printer() { reset_environment(); }

void Printer::write(const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; ++i)
        write(data[i]);
}

void Printer::write(uint8_t byte) { parser_.write(byte); }

void Printer::reset() {
    parser_.reset();
    if (page_pending())
        eject();
    reset_environment();
}

void Printer::flush() {
    if (page_pending())
        eject();
}

double Printer::logical_width() const {
    const Paper& p = paper(env_.paper);
    return landscape(env_.orientation) ? p.length - 2 * p.landscape_offset : p.width - 2 * p.portrait_offset;
}

double Printer::logical_length() const {
    const Paper& p = paper(env_.paper);
    return landscape(env_.orientation) ? p.width : p.length;
}

void Printer::reset_environment() {
    env_ = Environment{};
    position_stack_.clear();
    default_layout();
}

// Margins and text length back to their defaults for the page size and
// orientation, cursor to the first line (PCL 5 TRM: 1/2 inch top margin,
// text length to 1/2 inch above the bottom).
void Printer::default_layout() {
    env_.top_margin = 150;
    env_.text_length = env_.vmi > 0 ? std::floor((logical_length() - 300) / env_.vmi) * env_.vmi
                                    : logical_length() - 300;
    env_.left_margin = 0;
    env_.right_margin = logical_width();
    home();
}

void Printer::home() {
    x_ = env_.left_margin;
    y_ = first_line();
}

void Printer::diagnostic(const std::string& message) {
    if (diagnostic_handler_)
        diagnostic_handler_(message);
}

void Printer::unsupported(const Command& c) {
    if (!diagnostic_handler_)
        return;
    std::string s = "ignored: ESC ";
    if (c.parameterised)
        s += c.parameterised;
    if (c.group)
        s += c.group;
    if (c.parameterised) {
        char value[32];
        std::snprintf(value, sizeof value, "%g", c.value);
        s += value;
    }
    s += c.letter;
    diagnostic(s);
}

void Printer::text(uint8_t byte) {
    if (parser_.mode() == Parser::Mode::DisplayFunctions) {
        print_char(byte);
        if (byte == '\r') {  // documented: CR is printed, then performs CR LF
            carriage_return();
            line_feed(env_.vmi);
        }
        return;
    }
    const int lt = env_.line_termination;
    switch (byte) {
    case '\r':
        carriage_return();
        if (lt == 1 || lt == 3)
            line_feed(env_.vmi);
        break;
    case '\n':
        if (lt == 2 || lt == 3)
            carriage_return();
        line_feed(env_.vmi);
        break;
    case '\f':
        if (lt == 2 || lt == 3)
            carriage_return();
        form_feed();
        break;
    case '\b':
        if (x_ > env_.left_margin)
            x_ = std::max(env_.left_margin, x_ - env_.hmi);
        break;
    case '\t':
        if (env_.hmi > 0) {
            const double stop = 8 * env_.hmi;
            set_x(std::min(env_.right_margin,
                           env_.left_margin + (std::floor((x_ - env_.left_margin) / stop) + 1) * stop));
        }
        break;
    default:
        if (byte >= 32 && byte != 127)
            print_char(byte);
        break;
    }
}

void Printer::print_char(uint8_t) {
    const double advance = env_.hmi;
    if (env_.wrap && x_ + advance > env_.right_margin) {
        carriage_return();
        line_feed(env_.vmi);
    }
    x_ += advance;
}

void Printer::line_feed(double distance) {
    y_ += distance;
    const double limit = env_.perforation_skip ? env_.top_margin + env_.text_length : logical_length();
    if (y_ > limit)
        form_feed();
}

void Printer::form_feed() {
    eject();
    y_ = first_line();
}

void Printer::eject() {
    const Paper& p = paper(env_.paper);
    Page page;
    page.width = p.width;
    page.height = p.length;
    page.copies = env_.copies;
    if (sheet_.empty())
        page.pixels.assign(static_cast<size_t>(p.width) * p.length, 255);
    else
        page.pixels.swap(sheet_);
    sheet_.clear();
    if (page_handler_)
        page_handler_(std::move(page));
}

void Printer::set_x(double x) { x_ = std::clamp(x, 0.0, logical_width()); }

void Printer::set_y(double y) { y_ = std::clamp(y, 0.0, logical_length()); }

bool Printer::to_sheet(int x, int y, int& px, int& py) const {
    const Paper& p = paper(env_.paper);
    x += static_cast<int>(env_.offset_x);
    y += static_cast<int>(env_.offset_y);
    switch (env_.orientation) {
    case 0:
        px = p.portrait_offset + x;
        py = y;
        break;
    case 1:  // text runs up the sheet
        px = y;
        py = p.length - 1 - (p.landscape_offset + x);
        break;
    case 2:
        px = p.width - 1 - (p.portrait_offset + x);
        py = p.length - 1 - y;
        break;
    default:
        px = p.width - 1 - y;
        py = p.landscape_offset + x;
        break;
    }
    return px >= 0 && py >= 0 && px < p.width && py < p.length;
}

void Printer::set_pixel(int px, int py, bool black) {
    const Paper& p = paper(env_.paper);
    if (sheet_.empty()) {
        if (!black)
            return;
        sheet_.assign(static_cast<size_t>(p.width) * p.length, 255);
    }
    sheet_[static_cast<size_t>(py) * p.width + px] = black ? 0 : 255;
}

void Printer::command(const Command& c) {
    const double v = c.value;
    const int n = c.ivalue();
    switch (key(c.parameterised, c.group, c.letter)) {
    // Two-character sequences
    case key(0, 0, 'E'):
        if (page_pending())
            eject();
        reset_environment();
        break;
    case key(0, 0, 'Y'):
        parser_.set_mode(Parser::Mode::DisplayFunctions);
        break;
    case key(0, 0, '9'):
        env_.left_margin = 0;
        env_.right_margin = logical_width();
        break;
    case key(0, 0, '='):
        line_feed(env_.vmi / 2);
        break;

    // Page
    case key('&', 'l', 'A'): {
        const bool known = std::any_of(std::begin(kPapers), std::end(kPapers),
                                       [n](const Paper& p) { return p.code == n; });
        if (!known) {
            unsupported(c);
            break;
        }
        if (page_pending())
            eject();
        env_.paper = n;
        default_layout();
        break;
    }
    case key('&', 'l', 'O'):
        if (n < 0 || n > 3 || n == env_.orientation)
            break;
        if (page_pending())
            eject();
        env_.orientation = n;
        default_layout();
        break;
    case key('&', 'l', 'H'):  // paper source: prints the current page
        if (page_pending())
            eject();
        y_ = first_line();
        break;
    case key('&', 'l', 'X'):
        env_.copies = std::clamp(n, 1, 99);
        break;
    case key('&', 'l', 'U'):
        env_.offset_x = v * kDotsPerDecipoint;
        break;
    case key('&', 'l', 'Z'):
        env_.offset_y = v * kDotsPerDecipoint;
        break;
    case key('&', 'l', 'L'):
        env_.perforation_skip = n != 0;
        break;
    case key('&', 'l', 'E'): {
        const double top = n * env_.vmi;
        if (n < 0 || top > logical_length())
            break;
        env_.top_margin = top;
        const double rest = logical_length() - top - 150;
        env_.text_length = env_.vmi > 0 ? std::max(0.0, std::floor(rest / env_.vmi) * env_.vmi) : rest;
        break;
    }
    case key('&', 'l', 'F'): {
        const double length = n * env_.vmi;
        if (n > 0 && env_.top_margin + length <= logical_length())
            env_.text_length = length;
        break;
    }
    case key('&', 'l', 'C'):
        if (v >= 0)
            env_.vmi = v * 300 / 48;
        break;
    case key('&', 'l', 'D'):
        switch (n) {
        case 1: case 2: case 3: case 4: case 6: case 8: case 12: case 16: case 24: case 48:
            env_.vmi = 300.0 / n;
            break;
        default:
            unsupported(c);
        }
        break;
    case key('&', 'k', 'H'):
        if (v >= 0)
            env_.hmi = v * 300 / 120;
        break;
    case key('&', 'k', 'G'):
        if (n >= 0 && n <= 3)
            env_.line_termination = n;
        break;
    case key('&', 's', 'C'):
        env_.wrap = n == 0;
        break;
    // The LaserJet III is simplex: duplex, binding side and output bin are accepted and ignored.
    case key('&', 'l', 'S'):
    case key('&', 'a', 'G'):
    case key('&', 'l', 'G'):
    case key('&', 'l', 'T'):
        break;

    // Margins
    case key('&', 'a', 'L'): {
        const double left = n * env_.hmi;
        if (n < 0 || left >= env_.right_margin)
            break;
        env_.left_margin = left;
        x_ = std::max(x_, left);
        break;
    }
    case key('&', 'a', 'M'): {
        const double right = std::min((n + 1) * env_.hmi, logical_width());
        if (n < 0 || right <= env_.left_margin)
            break;
        env_.right_margin = right;
        x_ = std::min(x_, right);
        break;
    }

    // Cursor: horizontal from the left of the logical page, vertical from the top margin
    case key('&', 'a', 'C'):
        set_x(c.sign ? x_ + v * env_.hmi : v * env_.hmi);
        break;
    case key('&', 'a', 'H'):
        set_x(c.sign ? x_ + v * kDotsPerDecipoint : v * kDotsPerDecipoint);
        break;
    case key('*', 'p', 'X'):
        set_x(c.sign ? x_ + v : v);
        break;
    case key('&', 'a', 'R'):
        set_y(c.sign ? y_ + v * env_.vmi : first_line() + v * env_.vmi);
        break;
    case key('&', 'a', 'V'):
        set_y(c.sign ? y_ + v * kDotsPerDecipoint : env_.top_margin + v * kDotsPerDecipoint);
        break;
    case key('*', 'p', 'Y'):
        set_y(c.sign ? y_ + v : env_.top_margin + v);
        break;
    case key('&', 'f', 'S'):
        if (n == 0 && position_stack_.size() < 20) {
            position_stack_.push_back({x_, y_});
        } else if (n == 1 && !position_stack_.empty()) {
            set_x(position_stack_.back().x);
            set_y(position_stack_.back().y);
            position_stack_.pop_back();
        }
        break;

    default:
        unsupported(c);
        break;
    }
}

}  // namespace pcl
