// SPDX-License-Identifier: GPL-3.0-or-later
// A virtual HP LaserJet III: PCL 5 and plain text in, 300 dpi pages out.
#pragma once

#include "fallback_font.hpp"
#include "font.hpp"
#include "page.hpp"
#include "parser.hpp"
#include "symbol_set.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace pcl {

// Feed it the bytes of the printer port. Processing is synchronous: each
// write() returns once its bytes are interpreted, and finished pages go to
// the page handler from inside write(), flush() or reset(). No threads, no
// clock; any one thread may drive it.
class Printer : private Parser::Sink {
public:
    using PageHandler = std::function<void(Page&&)>;
    using DiagnosticHandler = std::function<void(const std::string&)>;

    // Logical-page position in dots (1/300 inch): x from the left edge of
    // the logical page, y from its top, in the current orientation.
    struct Position {
        double x = 0;
        double y = 0;
    };

    // `fonts` supplies the faces (not owned, must outlive the printer);
    // nullptr, or a request it cannot serve, uses the built-in fallback.
    explicit Printer(FontProvider* fonts = nullptr);
    Printer(const Printer&) = delete;
    Printer& operator=(const Printer&) = delete;

    void set_page_handler(PageHandler handler) { page_handler_ = std::move(handler); }
    // Unsupported or malformed input, for debugging; never needed to print.
    void set_diagnostic_handler(DiagnosticHandler handler) { diagnostic_handler_ = std::move(handler); }

    void write(const uint8_t* data, size_t size);
    void write(uint8_t byte);

    // Centronics nInit / power-on: abandon any partial escape sequence, then
    // as ESC E: eject a page with marks on it, back to the defaults.
    void reset();
    // Form-feed timeout: eject the page if it has marks on it. The caller
    // owns the clock (the LaserJet III ejects after a timeout of no data).
    void flush();
    // A page has marks and waits for more data, a form feed or flush().
    bool page_pending() const { return !sheet_.empty(); }
    // Processing is synchronous, so the port never has to hold off data.
    bool busy() const { return false; }

    Position cursor() const { return {x_, y_}; }
    // Size of the current logical page in dots.
    double logical_width() const;
    double logical_length() const;

private:
    // Font characteristics as the host asked for them (ESC ( s ...).
    struct FontSpec {
        int symbol_set = kRoman8;
        bool proportional = false;
        double pitch = 10;
        double height = 12;
        int style = 0;
        int weight = 0;
        int typeface = kCourier;
    };

    struct Environment {
        int paper = 2;  // ESC & l # A code (2 = Letter)
        int orientation = 0;
        double top_margin = 150;   // dots below the top of the logical page
        double text_length = 0;    // dots below the top margin
        double left_margin = 0;    // dots from the left of the logical page
        double right_margin = 0;
        double vmi = 50;           // 6 lines per inch
        double hmi = 30;           // valid unless hmi_from_font
        bool hmi_from_font = true; // a font was selected: HMI follows it
        double offset_x = 0;       // registration, ESC & l # U / # Z
        double offset_y = 0;
        bool perforation_skip = true;
        bool wrap = false;
        int line_termination = 0;
        int copies = 1;
        FontSpec fonts[2];         // primary, secondary
        int shift = 0;             // 1 after SO: the secondary font prints
        bool underline = false;
    };

    struct LoadedFont {
        std::unique_ptr<Font> face;
        bool proportional = false;
        double hmi = 0;  // the HMI selecting this font sets
        std::unordered_map<char32_t, std::unique_ptr<Glyph>> glyphs;  // nullptr: not in the face
    };

    // Parser::Sink
    void text(uint8_t byte) override;
    void command(const Command& c) override;
    void diagnostic(const std::string& message) override;

    void unsupported(const Command& c);
    void reset_environment();
    void default_layout();
    void home();
    double first_line() const { return env_.top_margin + 0.75 * env_.vmi; }

    FontRequest resolve(const FontSpec& spec) const;
    LoadedFont& font();  // the font that prints now
    const Glyph* glyph(LoadedFont& font, char32_t cp);
    double hmi();
    void font_command(const Command& c);

    void print_char(uint8_t code);
    void advance(double distance);
    void carriage_return() { x_ = env_.left_margin; }
    void line_feed(double distance);
    void form_feed();
    void eject();
    void set_x(double x);
    void set_y(double y);

    // Logical dot -> sheet pixel, false when off the sheet.
    bool to_sheet(int x, int y, int& px, int& py) const;
    void set_pixel(int px, int py, bool black);
    void fill(int x0, int y0, int x1, int y1);  // logical dots, end exclusive

    FontProvider* provider_;
    FallbackFontProvider fallback_;
    std::map<std::string, LoadedFont> fonts_;  // by resolved request
    Parser parser_{*this};
    PageHandler page_handler_;
    DiagnosticHandler diagnostic_handler_;

    Environment env_;
    double x_ = 0;
    double y_ = 0;
    std::vector<Position> position_stack_;
    std::vector<uint8_t> sheet_;  // empty until the page is marked
};

}  // namespace pcl
