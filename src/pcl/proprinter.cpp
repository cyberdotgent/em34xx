// SPDX-License-Identifier: GPL-3.0-or-later
// Sources (docs/pcl.md, "Proprinter commands"): IBM 4247 Printer Model A00
// User's Guide, SA24-4404-02, Appendix D "Personal Printer Data Stream
// (PPDS)" (the "4247 guide"); IBM 6400 ASCII Programmer's Reference,
// S246-0118-00, chapter 2 "IBM Proprinter III XL Emulation" (the "6400
// reference").
#include "proprinter.hpp"

#include "printer.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace pcl {

namespace {

constexpr uint8_t ESC = 0x1B;

// PCL's parameterised characters; the Proprinter uses only '-' of them.
bool pcl_parameterised(uint8_t b) { return b >= 33 && b <= 47 && b != '-'; }

// Parameter bytes after ESC x, as far as known before reading them; -1 when
// ESC x is not a Proprinter command. ESC B and ESC D run to a NUL, ESC C 0
// takes one more byte, the counted commands add their 16-bit count.
int parameter_bytes(uint8_t c) {
    switch (c) {
    case 0x00: case 0x07: case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D:
    case 0x0E: case 0x0F: case 0x11: case 0x12: case 0x13: case 0x14: case 0x18:
    case '0': case '1': case '2': case '4': case '6': case '7': case ':': case '<':
    case 'E': case 'F': case 'G': case 'H': case 'O': case 'R': case 'T': case ']':
        return 0;
    case 0x19: case '-': case '3': case '5': case 'A': case 'B': case 'C': case 'D': case 'I':
    case 'J': case 'N': case 'P': case 'Q': case 'S': case 'U': case 'W': case '^': case '_': case 'x':
        return 1;
    case 'X': case 'd': case 'e': case '\\':
    case 'K': case 'L': case 'Y': case 'Z': case '=':
        return 2;
    case '[':
        return 3;
    default:
        return -1;
    }
}

}  // namespace

std::vector<int> Proprinter::default_tabs() {
    std::vector<int> tabs;
    for (int column = 9; column <= 255; column += 8)
        tabs.push_back(column);
    return tabs;
}

void Proprinter::reset() { settings_ = Settings{}; }

void Proprinter::abandon() {
    state_ = State::Ground;
    parameters_.clear();
    print_all_ = 0;
}

bool Proprinter::write(uint8_t byte) {
    switch (state_) {
    case State::Ground:
        if (print_all_ > 0) {
            --print_all_;
            print(byte);
            return true;
        }
        if (byte != ESC || printer_.parser_.in_sequence() || printer_.parser_.mode() != Parser::Mode::Pcl)
            return false;
        state_ = State::Escape;
        return true;
    case State::Escape:
        return escape(byte);
    case State::Parameters:
        return parameter(byte);
    case State::EscE:
        if (byte == ESC) {
            state_ = State::EscEEscape;
            return true;
        }
        state_ = State::Ground;
        emphasize();
        return write(byte);
    case State::EscEEscape:
        if (pcl_parameterised(byte)) {  // ESC E ESC & ...: a PCL job begins
            state_ = State::Ground;
            forward('E');
            forward(byte);
            return true;
        }
        emphasize();
        return escape(byte);
    }
    return false;
}

void Proprinter::flush() {
    if (state_ != State::EscE && state_ != State::EscEEscape)
        return;
    state_ = state_ == State::EscEEscape ? State::Escape : State::Ground;
    forward('E');
}

// The rules for sequences both languages define are in docs/pcl.md.
bool Proprinter::escape(uint8_t byte) {
    state_ = State::Ground;
    if (byte == ESC) {  // ESC ESC: the first is dropped, as in PCL
        state_ = State::Escape;
        return true;
    }
    if (byte == 'E' && settings_.active) {
        state_ = State::EscE;
        return true;
    }
    const bool pcl_meaning = byte == 'E' || (!settings_.active && (byte == 'Y' || byte == '='));
    if (pcl_meaning || pcl_parameterised(byte) || parameter_bytes(byte) < 0) {
        if (pcl_parameterised(byte))
            settings_.active = false;
        forward(byte);
        return true;
    }
    begin(byte);
    return true;
}

void Proprinter::forward(uint8_t byte) {
    printer_.parser_.write(ESC);
    printer_.parser_.write(byte);
}

void Proprinter::begin(uint8_t command) {
    if (!settings_.active) {
        settings_.active = true;
        // A Proprinter feeds wide continuous forms, not the LaserJet's
        // sheets: on a blank page the stream gets them, in portrait (a
        // page with marks keeps its paper). ESC E or the UEL load the
        // LaserJet's paper again (Printer::reset_environment).
        Printer& p = printer_;
        if (!p.page_pending() && !p.continuous_form()) {
            p.env_.orientation = 0;
            p.env_.direction = 0;
            p.load_paper(Printer::kFanfoldPaper);
        }
        apply_pitch();
    }
    command_ = command;
    parameters_.clear();
    needed_ = static_cast<size_t>(parameter_bytes(command));
    if (needed_ == 0)
        execute();
    else
        state_ = State::Parameters;
}

bool Proprinter::parameter(uint8_t byte) {
    parameters_.push_back(byte);
    const size_t n = parameters_.size();
    const auto count = [this](size_t i) { return static_cast<size_t>(parameters_[i] | parameters_[i + 1] << 8); };
    switch (command_) {
    case 'B':  // tab stops up to a NUL (4247 guide, pp. 200-201)
    case 'D':
        if (byte != 0 && n > 64)  // past the most stops: skipped up to the NUL
            parameters_.pop_back();
        needed_ = byte == 0 ? parameters_.size() : parameters_.size() + 1;
        break;
    case 'C':  // ESC C NUL n: in inches
        if (n == 1 && byte == 0)
            needed_ = 2;
        break;
    case 'K':
    case 'L':
    case 'Y':
    case 'Z':
    case '=':
        if (n == 2)
            needed_ += count(0);
        break;
    case '[':  // ESC [ x, count, data
        if (n == 3)
            needed_ += count(1);
        break;
    default:
        break;
    }
    if (n >= needed_) {
        state_ = State::Ground;
        execute();
    }
    return true;
}

void Proprinter::ignored(const char* what) { printer_.diagnostic(std::string("ignored: Proprinter ") + what); }

void Proprinter::emphasize() {
    settings_.emphasized = true;
    apply_pitch();
}

// The commands, as the 4247 guide (Appendix D, pp. 191-213) describes
// them unless noted; the 6400 reference fills in parameter ranges.
void Proprinter::execute() {
    Printer& p = printer_;
    Printer::Environment& env = p.env_;
    Settings& s = settings_;
    if (p.raster_.active)
        p.end_raster();
    const std::vector<uint8_t>& a = parameters_;
    const int n = a.empty() ? 0 : a[0];
    switch (command_) {
    case 0x19:
        ignored("ESC EM (sheet feeder)");
        break;
    case '-':  // odd on, even off (6400 reference, p. 2-65)
        env.underline = (n & 1) != 0;
        break;
    case '0':
        env.vmi = 300.0 / 8;
        break;
    case '1':
        env.vmi = 300.0 * 7 / 72;
        break;
    case '2':
        env.vmi = s.text_spacing;
        break;
    case '3':
        if (n > 0)
            env.vmi = n * 300.0 / 216;
        break;
    case 'A':
        if (n > 0)
            s.text_spacing = n * 300.0 / 72;
        break;
    case '4':
        ignored("ESC 4 (top of form): a sheet starts at its top margin");
        break;
    case '5':
        s.auto_line_feed = n == 1;
        break;
    case '6':
    case '7':
        s.set2 = command_ == '6';
        break;
    case ':':
        s.cpi = 12;
        apply_pitch();
        break;
    case '<':
        ignored("ESC < (unidirectional line)");
        break;
    case 'B':
    case 'D': {
        std::vector<int>& tabs = command_ == 'B' ? s.vertical_tabs : s.tabs;
        const size_t most = command_ == 'B' ? 64 : 28;
        tabs.clear();
        for (size_t i = 0; i + 1 < a.size() && tabs.size() < most; ++i)
            if (tabs.empty() || a[i] > tabs.back())  // out of order: ignored
                tabs.push_back(a[i]);
        break;
    }
    case 'C':  // form length in lines, or NUL and inches; ends skip perforation
        if (n > 0)
            s.form_length = n * env.vmi;
        else if (a.size() > 1 && a[1] > 0)
            s.form_length = a[1] * 300.0;
        s.form_top = p.y_;  // the current line becomes the top of the form
        skip_perforation(-1);
        break;
    case 'F':
        s.emphasized = false;
        apply_pitch();
        break;
    case 'G':
    case 'H':
        s.double_strike = command_ == 'G';
        apply_pitch();
        break;
    case 'I':
        ignored("ESC I (print mode)");
        break;
    case 'J':
        if (n > 0)
            line_feed(n * 300.0 / 216);
        break;
    case 'K':
        graphics(60);
        break;
    case 'L':
    case 'Y':
        graphics(120);
        break;
    case 'Z':
        graphics(240);
        break;
    case 'N':
        skip_perforation(n);
        break;
    case 'O':
        skip_perforation(-1);
        break;
    case 'P':
        ignored("ESC P (proportional spacing)");
        break;
    case 'Q':
        ignored("ESC Q (deselect): the printer stays selected");
        break;
    case 'R':
        s.tabs = default_tabs();
        s.vertical_tabs.clear();
        break;
    case 'S':
    case 'T':
        ignored("ESC S / ESC T (superscript, subscript)");
        break;
    case 'U':
        ignored("ESC U (print direction)");
        break;
    case 'W':  // odd on, even off (6400 reference, p. 2-31); ends SO
        s.wide = (n & 1) != 0;
        s.line_wide = false;
        apply_pitch();
        break;
    case 'X': {  // margins in columns from the left edge, 0 = unchanged
        const double w = column();
        if (n > 0 && (n - 1) * w < env.right_margin)
            env.left_margin = (n - 1) * w;
        if (a[1] > 0) {
            const double right = a[1] * w;
            env.right_margin = (right > p.logical_width() || right <= env.left_margin) ? p.logical_width() : right;
        }
        break;
    }
    case ']':
        p.set_y(p.y_ - env.vmi);
        break;
    case '^':
        print(a[0]);
        break;
    case '\\':
        print_all_ = static_cast<size_t>(a[0] | a[1] << 8);
        break;
    case '_':
        ignored("ESC _ (overscore)");
        break;
    case 'x':
        ignored("ESC x (print quality)");
        break;
    case '=':
        ignored("ESC = (character download)");
        break;
    case 'd':  // the 4247 guide's table: d right, e left, in 1/120 inch
    case 'e': {
        const double distance = (a[0] | a[1] << 8) * 300.0 / 120;
        p.set_x(command_ == 'd' ? p.x_ + distance : std::max(env.left_margin, p.x_ - distance));
        break;
    }
    case '[':
        bracket(a[0], a.data() + 3, a.size() - 3);
        break;
    default:  // ESC + a control: the control
        control(command_);
        break;
    }
}

// ESC [ x LL HH data: the count makes every one safe to skip.
void Proprinter::bracket(uint8_t command, const uint8_t* d, size_t size) {
    Printer& p = printer_;
    Printer::Environment& env = p.env_;
    Settings& s = settings_;
    switch (command) {
    case 'T':  // select code page: 00 00 high low (4247 guide, p. 211)
        if (size >= 4)
            set_code_page(d[2] << 8 | d[3]);
        break;
    case '@':  // M1 italics, M2 0, M3 height and line feeds, M4 width (p. 208)
        if (size > 2) {
            if ((d[2] & 0x0F) != 0)
                s.high = (d[2] & 0x0F) == 2;
            if ((d[2] & 0xF0) != 0)
                s.double_feed = (d[2] & 0xF0) == 0x20;
        }
        if (size > 3 && (d[3] & 0x0F) != 0)
            s.wide = (d[3] & 0x0F) == 2;
        apply_pitch();
        break;
    case 'K':  // set initial conditions: INIT, ID, P1, P2 (pp. 209-210)
        s = Settings{};
        s.active = true;
        if (size > 2 && !(d[2] & 0x80)) {
            s.set2 = (d[2] & 0x01) != 0;
            s.auto_line_feed = (d[2] & 0x08) != 0;
        }
        if (size > 3 && !(d[3] & 0x80))
            s.symbol_set = (d[3] & 0x40) ? kPc850 : kPc8;
        env.vmi = 50;
        env.underline = false;
        env.left_margin = 0;
        env.right_margin = p.logical_width();
        skip_perforation(-1);
        apply_pitch();
        break;
    case '-':  // line scoring: 1 underscore, then 0 off (p. 207)
        if (size >= 2 && d[0] == 1)
            env.underline = d[1] != 0;
        break;
    default: {
        const std::string what = std::string("ESC [ ") + static_cast<char>(command);
        ignored(what.c_str());
        break;
    }
    }
}

// Code page numbers to the symbol sets the printer has.
void Proprinter::set_code_page(int code_page) {
    switch (code_page) {
    case 437: settings_.symbol_set = kPc8; break;
    case 819: settings_.symbol_set = kLatin1; break;
    case 850: settings_.symbol_set = kPc850; break;
    case 860: settings_.symbol_set = kPc860; break;
    case 863: settings_.symbol_set = kPc863; break;
    case 865: settings_.symbol_set = kPc865; break;
    default:
        printer_.diagnostic("Proprinter code page " + std::to_string(code_page) + " not supported: kept");
        break;
    }
}

// Code points by character set (4247 guide, pp. 187-188): set 1 takes
// 0x80..0x9F as the controls 0x00..0x1F; set 2 prints them and 0x03..0x06
// and 0x15 (p. 198). 0x7F is a NUL.
bool Proprinter::text(uint8_t byte) {
    if (!settings_.active)
        return false;
    const bool set2 = settings_.set2;
    if (byte == 0x7F)
        return true;
    if (byte >= 0x80 && byte < 0xA0 && !set2)
        control(static_cast<uint8_t>(byte - 0x80));
    else if (byte < 0x20 && !(set2 && ((byte >= 0x03 && byte <= 0x06) || byte == 0x15)))
        control(byte);
    else
        print(byte);
    return true;
}

void Proprinter::control(uint8_t byte) {
    Printer& p = printer_;
    Printer::Environment& env = p.env_;
    Settings& s = settings_;
    const double spacing = env.vmi * (s.double_feed ? 2 : 1);
    switch (byte) {
    case '\r':
        p.carriage_return();
        new_line();
        if (s.auto_line_feed)
            p.line_feed(spacing);
        break;
    case '\n':
        line_feed(spacing);
        break;
    case '\f': {
        // To the top of the next form. Forms (ESC C) shorter than the text
        // area follow one another down the sheet, from the line where ESC C
        // was given or, on later sheets, the first line; a form that no
        // longer fits, or one as long as the sheet or longer, ejects it (a
        // page printer has no continuous forms).
        new_line();
        p.carriage_return();
        const double form = s.form_length;
        if (form > 0 && form < env.text_length) {
            if (s.form_top < 0 || p.y_ < s.form_top - 1e-6)  // a sheet since
                s.form_top = p.first_line();
            const double next = s.form_top + (std::floor((p.y_ - s.form_top) / form + 1e-6) + 1) * form;
            if (next + form <= env.top_margin + env.text_length + 1e-6) {
                p.y_ = next;
                break;
            }
        }
        p.form_feed();
        s.form_top = p.y_;
        break;
    }
    case 0x0B: {  // vertical tab: lines from the first line; none below: a line feed
        if (env.vmi <= 0)
            break;
        const double first = p.first_line();
        const int line = static_cast<int>(std::floor((p.y_ - first) / env.vmi + 1e-6)) + 1;
        const auto next = std::find_if(s.vertical_tabs.begin(), s.vertical_tabs.end(),
                                       [line](int tab) { return tab > line; });
        line_feed(next == s.vertical_tabs.end() ? spacing : first + (*next - 1) * env.vmi - p.y_);
        break;
    }
    case '\b':
        if (p.x_ > env.left_margin)
            p.x_ = std::max(env.left_margin, p.x_ - p.hmi());
        break;
    case '\t': {  // to the next stop, in single-width columns from the left edge
        const double w = column();
        const int current = static_cast<int>(std::floor(p.x_ / w + 1e-6)) + 1;
        const auto next = std::find_if(s.tabs.begin(), s.tabs.end(), [current](int tab) { return tab > current; });
        if (next != s.tabs.end() && (*next - 1) * w <= env.right_margin)
            p.x_ = (*next - 1) * w;
        break;
    }
    case 0x0E:  // SO: double width to the end of the line
        s.line_wide = true;
        apply_pitch();
        break;
    case 0x0F:  // SI: condensed
        s.condensed = true;
        apply_pitch();
        break;
    case 0x12:  // DC2: 10 cpi, not condensed
        s.cpi = 10;
        s.condensed = false;
        apply_pitch();
        break;
    case 0x14:  // DC4: SO ends
        s.line_wide = false;
        apply_pitch();
        break;
    default:  // NUL, BEL, DC1, DC3, CAN and the undefined: nothing on a page printer
        break;
    }
}

// Glyphs stretch twice for double width and height, from the base line up.
void Proprinter::print(uint8_t code) {
    Printer& p = printer_;
    char32_t cp = to_unicode(settings_.symbol_set, code);
    if (cp == 0x00A0)  // required space
        cp = ' ';
    if (!cp)
        return;
    if (p.x_ + p.hmi() > p.env_.right_margin + 0.5) {  // automatic line wrap (4247 guide, p. 214)
        p.carriage_return();
        line_feed(p.env_.vmi * (settings_.double_feed ? 2 : 1));
    }
    const double width = p.hmi();
    Printer::LoadedFont& font = p.font();
    if (const Glyph* g = cp == ' ' ? nullptr : p.glyph(font, cp)) {
        const int sx = settings_.wide || settings_.line_wide ? 2 : 1;
        const int sy = settings_.high ? 2 : 1;
        const int ox = static_cast<int>(std::lround(p.x_)) + g->left * sx;
        const int oy = static_cast<int>(std::lround(p.y_)) - g->top * sy;
        const Printer::Pattern pattern = p.current_pattern();
        for (int row = 0; row < g->height * sy; ++row)
            for (int col = 0; col < g->width * sx; ++col)
                p.paint(ox + col, oy + row,
                        g->coverage[static_cast<size_t>(row / sy) * g->width + col / sx] >= 128, pattern);
    }
    p.move_right(p.x_ + width);
}

// Bit image: one byte a column of 8 dots at 1/72 inch, the top dot in the
// high bit, `dpi` columns an inch (4247 guide, pp. 203, 206). The band's
// top is 25 dots (3/4 of its height) above the base line (hypothesis), so
// rows of graphics at ESC 3 24 spacing join. Columns past the right margin
// are dropped; ESC Y prints no two dots side by side.
void Proprinter::graphics(int dpi) {
    Printer& p = printer_;
    const double w = 300.0 / dpi;
    const double h = 300.0 / 72;
    const double top = p.y_ - 25;
    double x = p.x_;
    uint8_t previous = 0;
    for (size_t i = 2; i < parameters_.size() && x + w <= p.env_.right_margin + 0.5; ++i, x += w) {
        uint8_t dots = parameters_[i];
        if (command_ == 'Y')
            dots &= static_cast<uint8_t>(~previous);
        previous = dots;
        for (int bit = 0; bit < 8; ++bit)
            if (dots & (0x80 >> bit))
                p.fill(static_cast<int>(std::lround(x)), static_cast<int>(std::lround(top + bit * h)),
                       static_cast<int>(std::lround(x + w)), static_cast<int>(std::lround(top + (bit + 1) * h)),
                       Printer::Pattern{});
    }
    p.x_ = x;
}

// 10 or 12 cpi; condensed 17.1 (12 condensed: 20); see the 4247 guide, p. 190.
double Proprinter::column() const {
    const double cpi = settings_.condensed ? (settings_.cpi == 12 ? 20 : 120.0 / 7) : settings_.cpi;
    return 300 / cpi;
}

// The printer's primary font and HMI follow the Proprinter's pitch, width
// and weight: emphasized and double strike print bold.
void Proprinter::apply_pitch() {
    Printer::Environment& env = printer_.env_;
    Printer::FontSpec& font = env.fonts[0];
    font.proportional = false;
    font.pitch = 300 / column();
    font.weight = settings_.emphasized || settings_.double_strike ? 3 : 0;
    env.shift = 0;
    env.hmi = column() * (settings_.wide || settings_.line_wide ? 2 : 1);
    env.hmi_from_font = false;
}

void Proprinter::new_line() {
    if (settings_.line_wide) {
        settings_.line_wide = false;
        apply_pitch();
    }
}

void Proprinter::line_feed(double distance) {
    new_line();
    printer_.line_feed(distance);
}

// A sheet is one form: a form feed ejects it, and it ends 1/2 inch above
// the bottom, as in PCL. Skip perforation (ESC N n, 4247 guide p. 203)
// ends the page n lines before the end of the form (ESC C) or the sheet,
// whichever comes first; -1 turns it off.
void Proprinter::skip_perforation(int lines) {
    Printer& p = printer_;
    Printer::Environment& env = p.env_;
    const double sheet = p.logical_length() - (p.continuous_form() ? 0 : 150) - env.top_margin;
    double length = sheet;
    if (lines >= 0) {
        const double form = settings_.form_length > 0 ? std::min(settings_.form_length, sheet) : sheet;
        length = std::max(0.75 * env.vmi, form - lines * env.vmi);
    }
    env.text_length = length;
}

}  // namespace pcl
