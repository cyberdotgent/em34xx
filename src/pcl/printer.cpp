// SPDX-License-Identifier: GPL-3.0-or-later
#include "printer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace pcl {

namespace {

constexpr double kDotsPerDecipoint = 300.0 / 720.0;

// Page sizes the LaserJet III feeds, in dots at 300 dpi, with the offsets of
// the logical page from the physical edges (PCL 5 TRM, "Printable Area",
// Fig. 2-4 and 2-5, pp. 2-9, 2-10; LaserJet III sizes: CG p. 1-8).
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
    // Fanfold for Proprinter mode: 14 7/8 x 11 inches with the tractor
    // strips, the 13.6 inch print line centred on it (hypothesis: where the
    // line sits on the form).
    {Printer::kFanfoldPaper, "Fanfold", 4463, 3300, 191, 191},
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

Printer::Printer(FontProvider* fonts) : provider_(fonts) {
    reset_environment();
    hpgl_.reset(picture_frame());
}

void Printer::write(const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; ++i)
        write(data[i]);
}

void Printer::write(uint8_t byte) {
    if (!defining_ && proprinter_.write(byte))
        return;
    if (defining_) {
        if (!parser_.in_sequence())
            sequence_start_ = definition_.size();
        definition_.push_back(byte);
    }
    parser_.write(byte);
}

void Printer::reset() {
    parser_.reset();
    proprinter_.abandon();
    defining_ = false;
    printer_reset();
}

// ESC E (PCL 5 TRM p. 4-3): print a marked page, restore the defaults,
// delete temporary soft fonts and macros.
void Printer::printer_reset() {
    raster_.active = false;
    if (language_ == Language::HpGl2)
        hpgl_.finish();  // draw what is pending
    parser_in_use_->set_mode(Parser::Mode::Pcl);
    language_ = Language::Pcl;
    if (page_pending())
        eject();
    reset_environment();
    delete_temporary();
    proprinter_.reset();
    hpgl_.reset(picture_frame());  // ESC E executes an IN (PCL 5 TRM p. 18-18)
}

void Printer::delete_temporary() {
    for (auto it = soft_fonts_.begin(); it != soft_fonts_.end();)
        it = it->second.temporary ? soft_fonts_.erase(it) : std::next(it);
    for (auto it = macros_.begin(); it != macros_.end();)
        it = it->second.temporary ? macros_.erase(it) : std::next(it);
}

void Printer::flush() {
    proprinter_.flush();
    if (language_ == Language::HpGl2)
        hpgl_.finish();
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

double Printer::frame_width() const { return env_.direction % 2 ? logical_length() : logical_width(); }

double Printer::frame_length() const { return env_.direction % 2 ? logical_width() : logical_length(); }

// The print direction turns the PCL coordinate system counterclockwise on
// the logical page, a quarter turn per step (PCL 5 TRM, "Print Direction
// Command", p. 5-11). Frame (u, v) to logical (x, y), for positions.
Printer::Position Printer::to_logical(Position p) const {
    const double w = logical_width();
    const double l = logical_length();
    switch (env_.direction) {
    case 1: return {p.y, l - p.x};
    case 2: return {w - p.x, l - p.y};
    case 3: return {w - p.y, p.x};
    default: return p;
    }
}

Printer::Position Printer::to_frame(Position p) const {
    const double w = logical_width();
    const double l = logical_length();
    switch (env_.direction) {
    case 1: return {l - p.y, p.x};
    case 2: return {w - p.x, l - p.y};
    case 3: return {p.y, w - p.x};
    default: return p;
    }
}

// ESC & a # P (PCL 5 TRM p. 5-11): the cursor stays at the same place on the
// page and the text area turns with the coordinate system (the left margin
// becomes the top margin, the top margin the right margin); HMI is kept.
void Printer::set_direction(int direction) {
    const Position a = to_logical({env_.left_margin, env_.top_margin});
    const Position b = to_logical({env_.right_margin, env_.top_margin + env_.text_length});
    const Position c = to_logical({x_, y_});
    env_.direction = direction;
    const Position na = to_frame(a);
    const Position nb = to_frame(b);
    env_.left_margin = std::min(na.x, nb.x);
    env_.right_margin = std::max(na.x, nb.x);
    env_.top_margin = std::min(na.y, nb.y);
    env_.text_length = std::abs(nb.y - na.y);
    const Position nc = to_frame(c);
    x_ = nc.x;
    y_ = nc.y;
}

void Printer::reset_environment() {
    env_ = Environment{};
    position_stack_.clear();
    default_layout();
}

// Margins and text length back to their defaults for the page size and
// orientation, cursor to the first line (PCL 5 TRM pp. 5-18, 5-20: 1/2 inch top margin,
// text length to 1/2 inch above the bottom).
void Printer::default_layout() {
    if (continuous_form()) {
        // A continuous form has no unprintable band: 66 lines at 6 an inch
        // from its top (4247 guide: 11 inch forms).
        env_.top_margin = 0;
        env_.text_length = frame_length();
        env_.left_margin = 0;
        env_.right_margin = frame_width();
        home();
        return;
    }
    env_.top_margin = 150;
    env_.text_length = env_.vmi > 0 ? std::floor((frame_length() - 300) / env_.vmi) * env_.vmi
                                    : frame_length() - 300;
    env_.left_margin = 0;
    env_.right_margin = frame_width();
    home();
}

void Printer::load_paper(int code) {
    if (page_pending())
        eject();
    env_.paper = code;
    env_.overlay = -1;  // PCL 5 TRM p. 5-2
    default_layout();
    frame_changed();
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
    if (defining_)
        return;
    switch (language_) {
    case Language::Pcl:
        break;
    case Language::Pjl:
        pjl_byte(byte);
        return;
    case Language::HpGl2:
        hpgl_.write(byte);
        return;
    case Language::Skip:
        return;
    }
    if (raster_.active)
        end_raster();
    if (parser_in_use_->mode() == Parser::Mode::DisplayFunctions) {
        print_char(byte);
        if (byte == '\r') {  // documented: CR is printed, then performs CR LF
            carriage_return();
            line_feed(env_.vmi);
        }
        return;
    }
    if (proprinter_.text(byte))
        return;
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
    case '\b':  // PCL 5 TRM p. 6-9
        if (x_ > env_.right_margin)
            x_ = env_.right_margin - (proportional() ? env_.last_width : hmi());
        else if (x_ > env_.left_margin)
            x_ = std::max(env_.left_margin, x_ - (proportional() ? env_.last_width : hmi()));
        break;
    case 0x0E:  // SO
    case 0x0F:  // SI
        env_.shift = byte == 0x0E ? 1 : 0;
        env_.hmi_from_font = true;
        break;
    case '\t':
        if (hmi() > 0) {
            const double stop = 8 * hmi();
            move_right(std::min(env_.right_margin,
                                env_.left_margin + (std::floor((x_ - env_.left_margin) / stop) + 1) * stop));
        }
        break;
    case ' ':  // the Space control code moves by the HMI (PCL 5 TRM p. 6-8)
        if (env_.wrap && x_ + hmi() > env_.right_margin) {
            carriage_return();
            line_feed(env_.vmi);
        }
        move_right(x_ + hmi());
        break;
    case 0:
    case 7:
    case 27:
        break;  // not printable outside transparent data (PCL 5 TRM p. 8-34)
    default:
        print_char(byte);
        break;
    }
}

// The LaserJet III's internal fonts (PCL 5 Comparison Guide, Tables 3-1, 3-3):
// bitmapped Courier 10 pitch 12 point and 12 pitch 10 point, Line Printer
// 16.67 pitch 8.5 point, in medium and bold (Line Printer medium only),
// and the scalable CG Times and Univers. Spacing and pitch outrank the
// typeface in PCL font selection, so a fixed-pitch request lands on a
// bitmap whatever its typeface.
FontRequest Printer::resolve(const FontSpec& spec) const {
    FontRequest r;
    r.symbol_set = spec.symbol_set;
    r.italic = (spec.style & 3) != 0;
    r.weight = spec.weight > 0 ? 3 : 0;
    r.proportional = spec.proportional;
    if (!spec.proportional) {
        // The next greater pitch the bitmaps have, else the greatest
        // (PCL 5 TRM, "Summary of Font Selection by Characteristic", p. 8-28).
        r.pitch = spec.pitch <= 10 ? 10 : spec.pitch <= 12 ? 12 : 50.0 / 3;
        if (r.pitch > 16) {
            r.typeface = kLinePrinter;
            r.height = 8.5;
            r.italic = false;
            r.weight = 0;
        } else {
            r.typeface = kCourier;
            r.height = 120 / r.pitch;
        }
    } else {
        const bool univers = spec.typeface == 4 || spec.typeface == 52 || spec.typeface == kUnivers;
        r.typeface = univers ? kUnivers : kCgTimes;
        r.pitch = 0;
        r.height = std::clamp(std::round(spec.height * 4) / 4, 0.25, 999.75);
    }
    r.host_families = host_families(r.typeface);
    return r;
}

Printer::LoadedFont& Printer::font() { return load(resolve(env_.fonts[env_.shift])); }

Printer::LoadedFont& Printer::load(const FontRequest& r) {
    char key[96];
    std::snprintf(key, sizeof key, "%u/%d/%g/%g/%d/%d", r.typeface, r.symbol_set, r.pitch, r.height,
                  r.italic ? 1 : 0, r.weight);
    auto it = fonts_.find(key);
    if (it != fonts_.end())
        return it->second;
    LoadedFont& f = fonts_[key];
    if (provider_ && r.typeface != kStick)
        f.face = provider_->open(r);
    if (!f.face)
        f.face = fallback_.open(r);
    f.proportional = r.proportional;
    if (r.proportional) {
        const Glyph* space = glyph(f, ' ');
        f.hmi = space ? space->advance : r.height * r.dpi / 72 / 4;
    } else {
        f.hmi = r.dpi / r.pitch;
    }
    return f;
}

const Glyph* Printer::glyph(LoadedFont& font, char32_t cp) {
    auto it = font.glyphs.find(cp);
    if (it == font.glyphs.end()) {
        auto g = std::make_unique<Glyph>();
        if (!font.face->glyph(cp, *g))
            g.reset();
        it = font.glyphs.emplace(cp, std::move(g)).first;
    }
    return it->second.get();
}

bool Printer::proportional() {
    const SoftFont* soft = soft_font();
    return soft ? soft->proportional : font().proportional;
}

double Printer::hmi() {
    if (env_.hmi_from_font) {
        const SoftFont* soft = soft_font();
        env_.hmi = soft ? soft->hmi : font().hmi;
        env_.hmi_from_font = false;
    }
    return env_.hmi;
}

void Printer::font_command(const Command& c) {
    const int slot = c.parameterised == ')' ? 1 : 0;
    FontSpec& spec = env_.fonts[slot];
    const int n = c.ivalue();
    if (c.group == 's' && c.letter == 'W') {
        if (slot == 1)
            download_header(c);
        else
            download_char(c);
        return;
    }
    if (c.group == 0 && c.letter == 'X') {
        select_by_id(slot, n);
        if (slot == env_.shift)
            env_.hmi_from_font = true;
        return;
    }
    spec.soft_id = -1;  // any characteristic: selection by characteristics again
    if (c.group == 0 && c.letter == '@') {
        spec = FontSpec{};
    } else if (c.group == 0) {
        const int code = symbol_set_code(n, c.letter);
        if (!symbol_set_supported(code))
            diagnostic("symbol set " + std::to_string(n) + c.letter + " not supported: Roman-8 used");
        spec.symbol_set = code;
    } else if (c.group == 's' && c.letter == 'P' && (n == 0 || n == 1)) {
        spec.proportional = n == 1;
    } else if (c.group == 's' && c.letter == 'H' && c.value > 0) {
        spec.pitch = c.value;
    } else if (c.group == 's' && c.letter == 'V' && c.value > 0) {
        spec.height = c.value;
    } else if (c.group == 's' && c.letter == 'S') {
        spec.style = n;
    } else if (c.group == 's' && c.letter == 'B') {
        spec.weight = std::clamp(n, -7, 7);
    } else if (c.group == 's' && c.letter == 'T') {
        spec.typeface = n;
    } else {
        unsupported(c);
        return;
    }
    if (slot == env_.shift)
        env_.hmi_from_font = true;
}

// A code without a character prints as a Space (PCL 5 TRM pp. 8-34, 11-53);
// in ordinary text, unless `any_code` (transparent data), such a code below
// 32 is a control code without a function.
void Printer::print_char(uint8_t code, bool any_code) {
    const bool display = parser_in_use_->mode() == Parser::Mode::DisplayFunctions;
    any_code = any_code || display;
    const Glyph* g = nullptr;
    bool proportional = false;
    if (const SoftFont* soft = soft_font()) {
        // A bound font: the code is the character (PCL 5 TRM p. 11-18).
        const int t = soft->font_type;
        const bool printable = t == 2 || (code >= 32 && code <= 127) || (t == 1 && code >= 160);
        if (!printable && code < 32 && !any_code)
            return;
        auto it = soft->glyphs.find(code);
        if (printable && it != soft->glyphs.end())
            g = &it->second.glyph;
        proportional = soft->proportional;
    } else {
        char32_t cp = to_unicode(env_.fonts[env_.shift].symbol_set, code);
        if (!cp && code < 32 && display)
            cp = code;  // hypothesis: control codes have their own glyphs in display functions
        if (!cp && code < 32 && !any_code)
            return;
        LoadedFont& f = font();
        g = (cp && cp != ' ') ? glyph(f, cp) : nullptr;
        proportional = f.proportional;
    }
    const double width = (proportional && g) ? g->advance : hmi();
    if (env_.wrap && x_ + width > env_.right_margin) {
        carriage_return();
        line_feed(env_.vmi);
    }
    if (g) {
        const int ox = static_cast<int>(std::lround(x_)) + g->left;
        const int oy = static_cast<int>(std::lround(y_)) - g->top;
        const Pattern pattern = current_pattern();
        for (int row = 0; row < g->height; ++row)
            for (int col = 0; col < g->width; ++col)
                paint(ox + col, oy + row, g->coverage[static_cast<size_t>(row) * g->width + col] >= 128,
                      pattern);
    }
    env_.last_width = width;
    move_right(x_ + width);
}

// Underlining covers every positive horizontal move, text and cursor
// motion alike; the fixed underline is 3 dots thick, 5 dots below the base
// line (PCL 5 TRM, "Underline Command", p. 8-35).
void Printer::move_right(double x) {
    if (env_.underline && x > x_) {
        const int y = static_cast<int>(std::lround(y_));
        fill(static_cast<int>(std::lround(x_)), y + 5, static_cast<int>(std::lround(x)), y + 8,
             current_pattern());
    }
    x_ = x;
}

// ESC & f # X (PCL 5 TRM p. 12-9): 0 start definition, 1 stop (handled while
// recording), 2 execute, 3 call, 4 enable overlay, 5 disable it, 6 delete
// all, 7 delete temporary, 8 delete this one, 9 make temporary, 10 permanent.
void Printer::macro_command(int control) {
    const int id = env_.macro_id;
    // "Other than call and execute, no macro control operations may occur
    // within a macro" (PCL 5 TRM p. 12-9).
    if (macro_depth_ > 0 && control != 2 && control != 3)
        return;
    switch (control) {
    case 0:
        defining_ = true;
        definition_.clear();
        sequence_start_ = 0;
        break;
    case 2:
    case 3:
        run_macro(id, control == 3);
        break;
    case 4:
        env_.overlay = id;
        break;
    case 5:
        env_.overlay = -1;
        break;
    case 6:
        macros_.clear();
        break;
    case 7:
        for (auto it = macros_.begin(); it != macros_.end();)
            it = it->second.temporary ? macros_.erase(it) : std::next(it);
        break;
    case 8:
        macros_.erase(id);
        break;
    case 9:
    case 10:
        if (macros_.count(id))
            macros_[id].temporary = control == 9;
        break;
    default:
        break;
    }
}

// Execute keeps what the macro changes in the environment; call (and the
// overlay) restores it afterwards. Macros nest two levels deep (PCL 5 TRM p. 12-9).
void Printer::run_macro(int id, bool call) {
    auto it = macros_.find(id);
    if (it == macros_.end() || macro_depth_ >= 3) {
        diagnostic("macro " + std::to_string(id) + (it == macros_.end() ? " not defined" : " nested too deep"));
        return;
    }
    const std::vector<uint8_t> bytes = it->second.bytes;  // the macro may delete itself
    const Environment saved = env_;
    Parser parser(*this);
    Parser* outer = parser_in_use_;
    parser_in_use_ = &parser;
    ++macro_depth_;
    for (uint8_t b : bytes)
        parser.write(b);
    --macro_depth_;
    parser_in_use_ = outer;
    if (raster_.active)
        end_raster();
    if (call)
        env_ = saved;
}

// PJL (PJL Technical Reference Manual, ch. 3 and 4): after a UEL, lines
// that start with "@PJL" and end with LF are PJL commands. Anything else
// ends PJL and is PCL. ENTER LANGUAGE = PCL selects PCL for the data after
// its LF; another language is skipped up to the next UEL.
void Printer::pjl_byte(uint8_t byte) {
    static const char prefix[] = "@PJL";
    if (pjl_line_.size() < 4 && byte != prefix[pjl_line_.size()]) {
        leave_pjl();
        text(byte);
    } else if (byte == '\n') {
        std::string line;
        line.swap(pjl_line_);
        pjl_command(line);
    } else if (pjl_line_.size() < 1024) {
        pjl_line_ += static_cast<char>(byte);
    }
}

// Not PJL after all: what was read of the line is PCL text. An "@PJL"
// line cut short by an escape sequence is dropped.
void Printer::leave_pjl() {
    std::string line;
    line.swap(pjl_line_);
    language_ = Language::Pcl;
    if (line.size() >= 4)
        diagnostic("PJL line without its LF dropped: " + line);
    else
        for (char b : line)
            text(static_cast<uint8_t>(b));
}

void Printer::pjl_command(const std::string& line) {
    std::string words;  // upper case, without blanks or the CR
    for (size_t i = 4; i < line.size(); ++i)
        if (line[i] != ' ' && line[i] != '\t' && line[i] != '\r')
            words += static_cast<char>(std::toupper(static_cast<unsigned char>(line[i])));
    if (words.empty())
        return;
    if (words.compare(0, 14, "ENTERLANGUAGE=") == 0) {
        const std::string language = words.substr(14);
        if (language == "PCL") {
            language_ = Language::Pcl;
            return;
        }
        diagnostic("PJL: language " + language + " not available, skipped to the next UEL");
        language_ = Language::Skip;
        return;
    }
    diagnostic("PJL ignored: " + line);
}

void Printer::line_feed(double distance) {
    y_ += distance;
    const double limit = env_.perforation_skip ? env_.top_margin + env_.text_length : frame_length();
    if (y_ > limit)
        form_feed();
}

void Printer::form_feed() {
    eject();
    y_ = first_line();
}

// The overlay runs in the overlay environment: the current page size,
// orientation, registration, copies and position stack, everything else at
// its default; the environment is restored afterwards, the cursor is not
// (PCL 5 TRM pp. 12-5, 12-6).
void Printer::eject() {
    if (env_.overlay >= 0 && !overlay_running_) {
        overlay_running_ = true;
        const Environment saved = env_;
        env_ = Environment{};
        env_.paper = saved.paper;
        env_.orientation = saved.orientation;
        env_.offset_x = saved.offset_x;
        env_.offset_y = saved.offset_y;
        env_.copies = saved.copies;
        default_layout();
        const std::vector<Position> stack = position_stack_;
        run_macro(saved.overlay, false);
        env_ = saved;
        position_stack_ = stack;
        overlay_running_ = false;
    }
    const Paper& p = paper(env_.paper);
    Page page;
    page.width = p.width;
    page.height = p.length;
    page.copies = env_.copies;
    page.orientation = env_.orientation;
    page.fanfold = continuous_form();
    if (sheet_.empty())
        page.pixels.assign(static_cast<size_t>(p.width) * p.length, 255);
    else
        page.pixels.swap(sheet_);
    sheet_.clear();
    if (page_handler_)
        page_handler_(std::move(page));
}

void Printer::set_x(double x) { x_ = std::clamp(x, 0.0, frame_width()); }

void Printer::set_y(double y) { y_ = std::clamp(y, 0.0, frame_length()); }

bool Printer::to_sheet(int x, int y, int& px, int& py) const {
    if (x < 0 || y < 0 || x >= frame_width() || y >= frame_length())
        return false;
    const int w = static_cast<int>(logical_width());
    const int l = static_cast<int>(logical_length());
    switch (env_.direction) {  // frame dot to logical dot, as to_logical()
    case 1: std::swap(x, y); y = l - 1 - y; break;
    case 2: x = w - 1 - x; y = l - 1 - y; break;
    case 3: std::swap(x, y); x = w - 1 - x; break;
    default: break;
    }
    return logical_to_sheet(x, y, px, py);
}

bool Printer::logical_to_sheet(int x, int y, int& px, int& py) const {
    if (x < 0 || y < 0 || x >= logical_width() || y >= logical_length())
        return false;
    const Paper& p = paper(env_.paper);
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
    // Registration moves the logical page along the physical width and
    // length whatever the orientation (PCL 5 TRM p. 4-10).
    px += static_cast<int>(std::lround(env_.offset_x));
    py += static_cast<int>(std::lround(env_.offset_y));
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
    const int n = c.ivalue();
    if (defining_) {
        if (c.parameterised == '&' && c.group == 'f' && c.letter == 'X' && n == 1) {
            definition_.resize(sequence_start_);
            Macro& m = macros_[env_.macro_id];
            m.bytes.swap(definition_);
            m.temporary = true;
            defining_ = false;
        }
        return;
    }
    if (c.parameterised == '%' && c.letter == 'X' && n == -12345 && macro_depth_ == 0) {
        // Universal Exit Language: the end of a job, then PJL (docs/pcl.md).
        printer_reset();
        language_ = Language::Pjl;
        pjl_line_.clear();
        return;
    }
    if (language_ == Language::Skip)
        return;
    if (language_ == Language::Pjl)
        leave_pjl();  // an escape sequence is PCL data
    if (c.parameterised == '%') {  // ESC % # B, ESC % # A (PCL 5 TRM pp. 18-16, 18-17)
        const bool odd = std::abs(n) % 2 == 1;
        if (c.letter == 'B' && n != 0 && n != 1) {
            unsupported(c);  // -1, 2 and 3 are not on the LaserJet III (CG p. 1-20)
        } else if (c.letter == 'B' && language_ != Language::HpGl2) {
            if (raster_.active)
                end_raster();
            if (odd) {  // the pen at the PCL cursor
                const Position at = to_logical({x_, y_});
                hpgl_.set_pen({at.x, at.y});
            }
            language_ = Language::HpGl2;
        } else if (c.letter == 'A' && language_ == Language::HpGl2) {
            hpgl_.finish();
            if (odd) {  // the cursor at the pen, kept on the logical page
                const HpGl2::Point pen = hpgl_.pen();
                const Position at = to_frame({std::clamp(pen.x, 0.0, logical_width()),
                                              std::clamp(pen.y, 0.0, logical_length())});
                x_ = at.x;
                y_ = at.y;
            }
            language_ = Language::Pcl;
        } else if (c.letter != 'A' && c.letter != 'B') {
            unsupported(c);
        }
        return;
    }
    if (language_ == Language::HpGl2 && !(c.parameterised == 0 && c.letter == 'E'))
        return;
    const bool raster = c.parameterised == '*' && (c.group == 'b' || c.group == 'r' || c.group == 't');
    if (raster_.active && !raster)
        end_raster();  // hypothesis: any other command ends raster graphics
    if (c.parameterised == '(' || c.parameterised == ')') {
        font_command(c);
        return;
    }
    if (c.parameterised == '*' && c.group != 'p' &&
        !(c.group == 'c' && (c.letter == 'D' || c.letter == 'E' || c.letter == 'F'))) {
        graphics_command(c);
        return;
    }
    const double v = c.value;
    switch (key(c.parameterised, c.group, c.letter)) {
    // Two-character sequences
    case key(0, 0, 'E'):
        if (macro_depth_ == 0)  // hypothesis: ignored inside a macro
            printer_reset();
        break;
    case key(0, 0, 'Y'):
        parser_in_use_->set_mode(Parser::Mode::DisplayFunctions);
        break;
    case key(0, 0, '9'):
        env_.left_margin = 0;
        env_.right_margin = frame_width();
        break;
    case key(0, 0, '='):
        line_feed(env_.vmi / 2);
        break;

    // Page
    case key('&', 'l', 'A'): {
        const bool known = n != kFanfoldPaper && std::any_of(std::begin(kPapers), std::end(kPapers),
                                                             [n](const Paper& p) { return p.code == n; });
        if (!known) {
            unsupported(c);
            break;
        }
        load_paper(n);
        break;
    }
    case key('&', 'l', 'O'):
        if (n < 0 || n > 3 || n == env_.orientation)
            break;
        if (page_pending())
            eject();
        env_.orientation = n;
        env_.direction = 0;  // hypothesis: the orientation sets the default direction of print
        // HMI and VMI back to their defaults, overlay off (PCL 5 TRM p. 5-6).
        env_.vmi = Environment{}.vmi;
        env_.hmi_from_font = true;
        env_.overlay = -1;
        default_layout();
        frame_changed();
        break;
    case key('&', 'a', 'P'):
        if (n == 0 || n == 90 || n == 180 || n == 270)
            set_direction(n / 90);
        break;
    case key('&', 'l', 'H'):  // paper source: prints the current page (0..3 on the LaserJet III)
    case key('&', 'a', 'G'):  // duplex page side: a conditional eject on a simplex printer
        if (c.letter == 'H' && (n < 0 || n > 3))
            break;
        if (page_pending())
            eject();
        x_ = env_.left_margin;
        y_ = first_line();
        break;
    case key('&', 'l', 'X'):
        if (n >= 1)
            env_.copies = std::min(n, 99);
        break;
    case key('&', 'l', 'U'):
        env_.offset_x = v * kDotsPerDecipoint;
        break;
    case key('&', 'l', 'Z'):
        env_.offset_y = v * kDotsPerDecipoint;
        break;
    case key('&', 'l', 'L'):  // also resets the top margin and text length (PCL 5 TRM p. 5-21)
        if (n == 0 || n == 1) {
            env_.perforation_skip = n == 1;
            const double x = x_, y = y_;
            default_layout();
            x_ = x;
            y_ = y;
        }
        break;
    case key('&', 'l', 'E'): {
        const double top = n * env_.vmi;
        if (n < 0 || top > frame_length())
            break;
        env_.top_margin = top;
        const double rest = frame_length() - top - 150;
        env_.text_length = env_.vmi > 0 ? std::max(0.0, std::floor(rest / env_.vmi) * env_.vmi) : rest;
        break;
    }
    case key('&', 'l', 'F'): {
        const double length = n * env_.vmi;
        if (n > 0 && env_.top_margin + length <= frame_length())
            env_.text_length = length;
        break;
    }
    case key('&', 'l', 'C'):
        if (v >= 0)
            env_.vmi = v * 300 / 48;
        break;
    case key('&', 'l', 'D'):
        switch (n) {
        case 0:
            env_.vmi = 0;
            break;
        case 1: case 2: case 3: case 4: case 6: case 8: case 12: case 16: case 24: case 48:
            env_.vmi = 300.0 / n;
            break;
        default:
            unsupported(c);
        }
        break;
    case key('&', 'k', 'H'):
        if (v >= 0) {
            env_.hmi = v * 300 / 120;
            env_.hmi_from_font = false;
        }
        break;
    case key('&', 'k', 'G'):
        if (n >= 0 && n <= 3)
            env_.line_termination = n;
        break;
    case key('&', 's', 'C'):
        env_.wrap = n == 0;
        break;
    // The LaserJet III is simplex: duplex, output bin and job separation are accepted and ignored.
    case key('&', 'l', 'S'):
    case key('&', 'l', 'G'):
    case key('&', 'l', 'T'):
        break;

    // Margins
    case key('&', 'a', 'L'): {
        const double left = n * hmi();
        if (n < 0 || left >= env_.right_margin)
            break;
        env_.left_margin = left;
        x_ = std::max(x_, left);
        break;
    }
    case key('&', 'a', 'M'): {
        const double right = std::min((n + 1) * hmi(), frame_width());
        if (n < 0 || right <= env_.left_margin)
            break;
        env_.right_margin = right;
        x_ = std::min(x_, right);
        break;
    }

    // Cursor: horizontal from the left of the logical page, vertical from the top margin
    case key('&', 'a', 'C'):
        move_right(std::clamp(c.sign ? x_ + v * hmi() : v * hmi(), 0.0, frame_width()));
        break;
    case key('&', 'a', 'H'):
        move_right(std::clamp(c.sign ? x_ + v * kDotsPerDecipoint : v * kDotsPerDecipoint, 0.0, frame_width()));
        break;
    case key('*', 'p', 'X'):
        move_right(std::clamp(c.sign ? x_ + v : v, 0.0, frame_width()));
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
    case key('*', 'c', 'D'):
    case key('*', 'c', 'E'):
    case key('*', 'c', 'F'):
        soft_font_command(c);
        break;
    case key('&', 'f', 'Y'):
        env_.macro_id = n;
        break;
    case key('&', 'f', 'X'):
        macro_command(n);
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

    // Text
    case key('&', 'k', 'S'):  // pitch mode of the primary font
        if (n == 0 || n == 2 || n == 4) {
            env_.fonts[0].pitch = n == 0 ? 10 : n == 2 ? 50.0 / 3 : 12;
            env_.hmi_from_font = env_.hmi_from_font || env_.shift == 0;
        }
        break;
    case key('&', 'd', 'D'):
        if (n == 0 || n == 3)
            env_.underline = true;
        break;
    case key('&', 'd', '@'):
        env_.underline = false;
        break;
    case key('&', 'p', 'X'):  // transparent print data: characters, no control codes
        for (size_t i = 0; i < c.data_size; ++i)
            print_char(c.data[i], true);
        break;

    default:
        unsupported(c);
        break;
    }
}

}  // namespace pcl
