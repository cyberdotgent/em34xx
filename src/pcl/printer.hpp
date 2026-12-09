// SPDX-License-Identifier: GPL-3.0-or-later
// A virtual HP LaserJet III: PCL 5 and plain text in, 300 dpi pages out.
#pragma once

#include "fallback_font.hpp"
#include "font.hpp"
#include "hpgl2.hpp"
#include "page.hpp"
#include "parser.hpp"
#include "proprinter.hpp"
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
class Printer : private Parser::Sink, private HpGl2::Host {
public:
    using PageHandler = std::function<void(Page&&)>;
    using DiagnosticHandler = std::function<void(const std::string&)>;

    // Position in dots (1/300 inch) in the PCL coordinate system: x from the
    // left edge of the logical page, y from its top, in the current
    // orientation and print direction.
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
    // End of a host job: eject the page if it has marks on it. The
    // LaserJet III has no job timeout (PJL TRM p. A-34); a front end that
    // wants one owns the clock.
    void flush();
    // A page has marks and waits for more data, a form feed or flush().
    bool page_pending() const { return !sheet_.empty(); }
    // Processing is synchronous, so the port never has to hold off data.
    bool busy() const { return false; }

    // The paper a Proprinter feeds: continuous forms 14 7/8 inches wide with
    // the tractor strips and 11 long, 13.6 inches of print line (4247 guide, Proprinter III XL
    // emulation; docs/pcl.md, "Proprinter commands"). Not a PCL page size.
    static constexpr int kFanfoldPaper = 1000;
    // The paper loaded: an ESC & l # A code or kFanfoldPaper.
    int paper_code() const { return env_.paper; }

    Position cursor() const { return {x_, y_}; }
    // Size of the current logical page in dots.
    double logical_width() const;
    double logical_length() const;

private:
    friend class Proprinter;  // IBM Proprinter commands in the same stream
    // What the bytes outside escape sequences are: PCL text, HP-GL/2
    // instructions, PJL lines (after the Universal Exit Language), or the
    // data of another language, skipped to the next UEL.
    enum class Language { Pcl, HpGl2, Pjl, Skip };

    // Font characteristics as the host asked for them (ESC ( s ...).
    struct FontSpec {
        int symbol_set = kRoman8;
        bool proportional = false;
        double pitch = 10;
        double height = 12;
        int style = 0;
        int weight = 0;
        int typeface = kCourier;
        int soft_id = -1;  // selected by ID (ESC ( # X), -1 by characteristics
    };

    // Area fill: 0 solid black, 1 white, 2 shading (id = percent), 3 cross-hatch
    // (id 1..6), as in ESC * c # P and ESC * v # T.
    struct Pattern {
        int type = 0;
        int id = 0;
    };

    struct Environment {
        int paper = 2;  // ESC & l # A code (2 = Letter)
        int orientation = 0;
        int direction = 0;         // print direction in quarter turns counterclockwise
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
        double last_width = 0;     // of the last character printed, for BS in a proportional font
        // Print model
        bool source_transparent = true;
        bool pattern_transparent = true;
        int current_pattern = 0;   // ESC * v # T: the pattern type text and raster print in
        int pattern_id = 0;        // ESC * c # G
        double rect_width = 0;     // dots
        double rect_height = 0;
        // Raster graphics
        int raster_resolution = 75;
        int presentation = 3;      // ESC * r # F
        int compression = 0;
        int raster_width = 0;      // pixels, 0 = to the right of the logical page
        int raster_height = 0;     // rows, 0 = unlimited
        // Picture frame (ESC * c # X/Y/T/K/L), logical-page dots; 0 or -1: default
        double frame_width = 0;
        double frame_height = 0;
        double anchor_x = -1;
        double anchor_y = -1;
        double plot_width = 0;
        double plot_height = 0;
        // Font management
        int font_id = 0;           // ESC * c # D
        int char_code = 0;         // ESC * c # E
        // Macros
        int macro_id = 0;          // ESC & f # Y
        int overlay = -1;          // macro run at the end of each page, -1 none
    };

    struct Macro {
        std::vector<uint8_t> bytes;
        bool temporary = true;
    };

    struct Raster {
        bool active = false;
        bool turned = false;  // presentation mode 3 a quarter turn off: rows along +y
        int margin = 0;       // left raster margin: x, or y when turned
        double next = 0;      // where the next row starts: y, or x when turned
        int rows = 0;
        std::vector<uint8_t> seed;
    };

    // A downloaded character, as received and as the upright bitmap.
    struct SoftGlyph {
        bool compressed = false;  // class 2
        int left = 0;             // offsets and size in dots, as downloaded
        int top = 0;
        int width = 0;
        int height = 0;
        double advance = 0;       // delta X in dots
        std::vector<uint8_t> data;
        Glyph glyph;
    };

    // A downloaded bitmap font (format 0 header), by font ID.
    struct SoftFont {
        bool temporary = true;
        bool scalable = false;    // Intellifont: accepted, never printed
        int font_type = 0;        // 0: codes 32..127 print, 1: also 160..255, 2: all but controls
        int orientation = 0;
        bool proportional = false;
        int symbol_set = 0;
        double hmi = 0;           // dots, from the pitch field
        double height = 0;        // points
        int style = 0;
        int weight = 0;
        int typeface = 0;
        std::map<int, SoftGlyph> glyphs;  // by character code
        int pending = -1;         // the character continuation blocks add to

        void decode(SoftGlyph& g) const;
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
    void pjl_byte(uint8_t byte);
    void leave_pjl();
    void pjl_command(const std::string& line);
    void printer_reset();  // ESC E
    void reset_environment();
    void default_layout();
    // Load another paper: a page with marks is ejected first; margins and
    // text length go back to the paper's defaults.
    void load_paper(int code);
    bool continuous_form() const { return env_.paper == kFanfoldPaper; }
    void home();
    double first_line() const { return env_.top_margin + 0.75 * env_.vmi; }
    // The PCL coordinate system: the logical page turned by the print direction.
    double frame_width() const;
    double frame_length() const;
    Position to_logical(Position frame) const;
    Position to_frame(Position logical) const;
    void set_direction(int quarter_turns);

    FontRequest resolve(const FontSpec& spec) const;
    LoadedFont& font();  // the font that prints now
    LoadedFont& load(const FontRequest& request);
    const Glyph* glyph(LoadedFont& font, char32_t cp);
    double hmi();
    bool proportional();  // the font that prints now
    void font_command(const Command& c);

    void print_char(uint8_t code, bool any_code = false);
    void move_right(double x);  // horizontal motion, underlined when underlining is on
    void carriage_return() { x_ = env_.left_margin; }
    void line_feed(double distance);
    void form_feed();
    void eject();
    void set_x(double x);
    void set_y(double y);

    // PCL coordinate system dot -> sheet pixel, false when off the sheet.
    bool to_sheet(int x, int y, int& px, int& py) const;
    bool logical_to_sheet(int x, int y, int& px, int& py) const;  // logical-page dot

    // HP-GL/2 (hpgl2.hpp) and the picture frame
    HpGl2::Frame picture_frame() const;
    void frame_changed();  // a picture frame command, page size or orientation
    void plot(int x, int y, const HpGl2::Paint& paint) override;
    FontRequest label_resolve(const FontRequest& request) const;
    HpGl2::Face label_face(const FontRequest& request) override;
    const Glyph* label_glyph(const FontRequest& request, char32_t cp) override;
    char32_t label_char(int symbol_set, uint8_t code) override { return to_unicode(symbol_set, code); }
    void hpgl_diagnostic(const std::string& message) override { diagnostic(message); }
    void set_pixel(int px, int py, bool black);

    // graphics.cpp: the PCL 5 print model, area fills and raster graphics.
    Pattern current_pattern() const { return {env_.current_pattern, env_.pattern_id}; }
    bool valid(Pattern p) const;
    bool pattern_black(Pattern p, int x, int y) const;
    // A source pixel at a logical dot, through the pattern and transparency modes.
    void paint(int x, int y, bool source_black, Pattern pattern);
    void fill(int x0, int y0, int x1, int y1, Pattern pattern);  // end exclusive
    void graphics_command(const Command& c);
    void start_raster(bool at_cursor);
    void resume_raster();
    void end_raster();
    void raster_advance(int dots);
    void raster_row(const uint8_t* data, size_t size);

    // soft_font.cpp
    void soft_font_command(const Command& c);
    void download_header(const Command& c);
    void download_char(const Command& c);
    void select_by_id(int slot, int id);
    const SoftFont* soft_font();

    void macro_command(int control);
    void run_macro(int id, bool call);
    void delete_temporary();

    FontProvider* provider_;
    FallbackFontProvider fallback_;
    std::map<std::string, LoadedFont> fonts_;  // by resolved request
    Parser parser_{*this};
    HpGl2 hpgl_{*this};
    Parser* parser_in_use_ = &parser_;  // a macro's own parser while it runs
    Proprinter proprinter_{*this};
    PageHandler page_handler_;
    DiagnosticHandler diagnostic_handler_;

    Language language_ = Language::Pcl;
    std::string pjl_line_;
    Environment env_;
    double x_ = 0;
    double y_ = 0;
    std::vector<Position> position_stack_;
    std::vector<uint8_t> sheet_;  // empty until the page is marked
    Raster raster_;
    std::map<int, Macro> macros_;
    std::map<int, SoftFont> soft_fonts_;
    bool defining_ = false;            // recording a macro: commands are stored, not run
    std::vector<uint8_t> definition_;
    size_t sequence_start_ = 0;        // where the escape sequence being parsed began in definition_
    int macro_depth_ = 0;
    bool overlay_running_ = false;
};

}  // namespace pcl
