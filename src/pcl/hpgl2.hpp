// SPDX-License-Identifier: GPL-3.0-or-later
// HP-GL/2 in PCL 5: the vector graphics language a LaserJet III runs inside
// the PCL picture frame (PCL 5 TRM, chapters 17 to 23).
#pragma once

#include "font.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace pcl {

class HpGl2 {
public:
    struct Point {
        double x = 0;
        double y = 0;
    };

    // What drawing paints a dot with: the white pen, or the black pen
    // through a PCL area fill (type 0 solid, 2 shading, 3 cross-hatch, as in
    // ESC * c # P), white fill pixels transparent or not (TR).
    struct Paint {
        bool black = true;
        int pattern = 0;
        int id = 0;
        bool transparent = true;
    };

    // A label font as the printer resolved it.
    struct Face {
        double em = 0;     // dots: the height its glyphs are drawn at
        double hmi = 0;    // dots: the cell of a fixed font, the space of a proportional one
        bool proportional = false;
    };

    // The printer behind HP-GL/2. Positions are logical-page dots in the
    // current orientation (not turned by the print direction).
    class Host {
    public:
        virtual ~Host() = default;
        virtual void plot(int x, int y, const Paint& paint) = 0;
        virtual Face label_face(const FontRequest& request) = 0;
        virtual const Glyph* label_glyph(const FontRequest& request, char32_t cp) = 0;
        virtual char32_t label_char(int symbol_set, uint8_t code) = 0;
        virtual void hpgl_diagnostic(const std::string& message) = 0;
    };

    // The PCL picture frame in logical-page dots, and the HP-GL/2 plot size
    // in dots (the size the plot was drawn for; it scales the plot).
    struct Frame {
        double x = 0;
        double y = 0;
        double width = 0;
        double height = 0;
        double plot_width = 0;
        double plot_height = 0;
    };

    explicit HpGl2(Host& host) : host_(host) {}

    // ESC E: an IN with the picture frame given, and no pen selected.
    void reset(const Frame& frame);
    // A new picture frame: P1 and P2, the window and the polygon buffer
    // default, the pen moves to P1. A new plot size only rescales
    // (`reset` false; PCL 5 TRM pp. 18-18, 18-19).
    void set_frame(const Frame& frame, bool reset = true);

    void write(uint8_t byte);  // HP-GL/2 bytes outside escape sequences
    void finish();             // leaving HP-GL/2: run a command still waiting for its terminator

    Point pen() const;         // logical-page dots
    void set_pen(Point dots);  // ESC % 1 B: the pen at the PCL cursor

private:
    enum class Read { Idle, Mnemonic, Parameters, Label, Terminator, Encoded, Comment, Symbol };

    struct FontDef {  // SD / AD
        int symbol_set = 277;  // Roman-8
        bool proportional = false;
        double pitch = 9;
        double height = 11.5;
        int posture = 0;
        int weight = 0;
        int typeface = kStick;
    };

    void command(char a, char b, const std::string& parameters);
    void label(const std::string& text);
    void encoded(const std::string& data);
    void initialize();
    void defaults();

    // Geometry. "plu": plotter units in the current RO coordinate system.
    double frame_plu_width() const;
    double frame_plu_height() const;
    Point to_dots(Point plu) const;
    Point to_plu(Point dots) const;
    Point user_to_plu(Point user) const;
    Point plu_to_user(Point plu) const;
    double unit_x() const;      // plotter units per current unit along X
    double scale() const;       // dots per plotter unit (the smaller axis)
    double diagonal() const;    // P1-P2 distance in plotter units
    void default_p1p2();

    // Drawing, in dots.
    void move(Point plu, bool draw);  // pen to plu, a line when `draw`
    void arc(Point centre_user, double sweep, double chord, bool draw);
    void flush_path();          // stroke the polyline drawn so far
    void stroke(std::vector<Point> path, bool closed);
    double pen_width() const;   // dots
    void fill(const std::vector<std::vector<Point>>& polygons, const Paint& paint);
    void fill_area(const std::vector<std::vector<Point>>& polygons);  // with FT
    void edge(const std::vector<std::vector<Point>>& polygons);
    void wedge(const std::vector<double>& v, bool filled);
    void rectangle(Point corner_plu, bool filled);
    Paint line_paint() const;
    bool in_window(int x, int y) const;

    FontRequest label_request(const FontDef& def, double& sx, double& sy) const;
    void label_axes(Point& dir, Point& up) const;
    void label_cell(bool alternate, double& cell, double& lf) const;

    Host& host_;
    Frame frame_;

    Read read_ = Read::Idle;
    char mnemonic_[2] = {0, 0};
    std::string buffer_;

    // Configuration
    int rotation_ = 0;          // RO / 90
    Point p1_, p2_;
    bool scaling_ = false;
    int sc_type_ = 0;
    double sc_[4] = {0, 1, 0, 1};
    double sc_left_ = 50, sc_bottom_ = 50;
    bool window_ = false;
    double window_box_[4] = {0, 0, 0, 0};  // dots: x0, y0, x1, y1

    // Vectors
    Point pen_;                 // plu
    bool down_ = false;
    bool relative_ = false;
    int selected_ = -1;         // pen 0 (white) or 1 (black); -1 none since ESC E
    std::vector<Point> path_;   // dots: the polyline being drawn
    bool polygon_mode_ = false;
    std::vector<std::vector<Point>> polygon_;  // plu

    // Line and fill attributes
    double width_[2] = {0.35, 0.35};
    bool width_relative_ = false;
    int line_type_ = 0;         // 0 solid (no LT parameter), else -8..8; 100 dots only (LT0)
    int previous_type_ = 0;
    double pattern_length_ = 4;
    bool pattern_absolute_ = false;
    std::vector<double> user_types_[8];
    int cap_ = 1;
    int join_ = 1;
    double miter_ = 5;
    int fill_type_ = 1;
    double hatch_spacing_[2] = {0, 0};  // FT3 and FT4, current units; 0 = 1% of the P1-P2 diagonal
    double hatch_angle_[2] = {0, 0};
    double shading_ = 0;
    int cross_hatch_ = 1;
    bool transparent_ = true;   // TR

    // Labels
    FontDef standard_, alternate_;
    bool alternate_selected_ = false;
    int size_mode_ = 0;         // 0 from SD/AD, 1 SI (cm), 2 SR (% of P1-P2)
    double size_[2] = {0, 0};
    bool direction_relative_ = false;
    double run_ = 1, rise_ = 0;
    int origin_ = 1;            // LO
    double extra_[2] = {0, 0};  // ES
    double slant_ = 0;          // SL, tangent
    uint8_t terminator_ = 3;    // DT
    bool print_terminator_ = false;
    Point carriage_;            // plu: the carriage return point
};

}  // namespace pcl
