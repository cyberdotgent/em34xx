// SPDX-License-Identifier: GPL-3.0-or-later
#include "hpgl2.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace pcl {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kPluPerInch = 1016;
constexpr double kDotsPerMm = 300 / 25.4;

using Point = HpGl2::Point;

Point operator+(Point a, Point b) { return {a.x + b.x, a.y + b.y}; }
Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y}; }
Point operator*(Point a, double k) { return {a.x * k, a.y * k}; }
double length(Point a) { return std::hypot(a.x, a.y); }
Point unit(Point a) {
    const double l = length(a);
    return l > 0 ? a * (1 / l) : Point{1, 0};
}

bool is_letter(uint8_t b) { return (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z'); }

// Numbers separated by commas, blanks, or a sign (PCL 5 TRM p. 17-11).
std::vector<double> numbers(const std::string& s) {
    std::vector<double> out;
    for (size_t i = 0; i < s.size();) {
        const char c = s[i];
        if (c != '+' && c != '-' && c != '.' && (c < '0' || c > '9')) {
            ++i;
            continue;
        }
        double sign = 1;
        if (c == '+' || c == '-') {
            sign = c == '-' ? -1 : 1;
            ++i;
        }
        double v = 0, scale = 0;
        bool digits = false;
        for (; i < s.size() && ((s[i] >= '0' && s[i] <= '9') || (s[i] == '.' && scale == 0)); ++i) {
            if (s[i] == '.') {
                scale = 1;
                continue;
            }
            digits = true;
            if (scale > 0) {
                scale /= 10;
                v += (s[i] - '0') * scale;
            } else {
                v = v * 10 + (s[i] - '0');
            }
        }
        if (digits)
            out.push_back(sign * std::min(v, 1073741823.0));
    }
    return out;
}

// LT pattern percentages, pen down first (PCL 5 TRM Fig. 22-13, p. 22-34).
constexpr double kFixedTypes[8][8] = {
    {0, 100}, {50, 50}, {70, 30}, {80, 10, 0, 10}, {70, 10, 10, 10}, {50, 10, 10, 10, 10, 10},
    {70, 10, 0, 10, 0, 10}, {50, 10, 0, 10, 10, 10, 0, 10},
};
constexpr int kFixedGaps[8] = {2, 2, 2, 4, 4, 6, 6, 8};

std::vector<Point> circle(Point c, double r) {
    const int n = std::max(8, static_cast<int>(r * 2));
    std::vector<Point> p;
    for (int i = 0; i < n; ++i)
        p.push_back({c.x + r * std::cos(2 * kPi * i / n), c.y + r * std::sin(2 * kPi * i / n)});
    return p;
}

}  // namespace

// ---------------------------------------------------------------- state

void HpGl2::reset(const Frame& frame) {
    frame_ = frame;
    read_ = Read::Idle;
    buffer_.clear();
    path_.clear();
    initialize();
    selected_ = -1;  // no pen after ESC E (TRM p. 17-26)
}

void HpGl2::set_frame(const Frame& frame, bool reset) {
    flush_path();
    frame_ = frame;
    if (!reset)
        return;
    default_p1p2();
    window_ = false;
    polygon_mode_ = false;
    polygon_.clear();
    pen_ = p1_;
    carriage_ = pen_;
}

// DF (PCL 5 TRM Table 19-3, p. 19-22): everything but P1/P2, the pen, its
// width and position, and RO.
void HpGl2::defaults() {
    flush_path();
    scaling_ = false;
    window_ = false;
    relative_ = false;
    polygon_mode_ = false;
    polygon_.clear();
    line_type_ = 0;
    previous_type_ = 0;
    pattern_length_ = 4;
    pattern_absolute_ = false;
    for (auto& t : user_types_)
        t.clear();
    cap_ = 1;
    join_ = 1;
    miter_ = 5;
    fill_type_ = 1;
    hatch_spacing_[0] = hatch_spacing_[1] = 0;
    hatch_angle_[0] = hatch_angle_[1] = 0;
    shading_ = 0;
    cross_hatch_ = 1;
    transparent_ = true;
    standard_ = alternate_ = FontDef{};
    alternate_selected_ = false;
    size_mode_ = 0;
    direction_relative_ = false;
    run_ = 1;
    rise_ = 0;
    origin_ = 1;
    extra_[0] = extra_[1] = 0;
    slant_ = 0;
    terminator_ = 3;
    print_terminator_ = false;
    carriage_ = pen_;
}

// IN (PCL 5 TRM p. 19-24): DF, pen up at the picture frame's lower left,
// no rotation, default P1 and P2, metric pen widths of 0.35 mm.
void HpGl2::initialize() {
    defaults();
    down_ = false;
    rotation_ = 0;
    default_p1p2();
    pen_ = {0, 0};
    carriage_ = pen_;
    width_relative_ = false;
    width_[0] = width_[1] = 0.35;
}

// ---------------------------------------------------------------- geometry

// The plot size in plotter units, unrotated: the picture frame unless an
// HP-GL/2 plot size scales it (PCL 5 TRM pp. 18-14, 18-15).
double HpGl2::frame_plu_width() const {
    const double w = (frame_.plot_width > 0 ? frame_.plot_width : frame_.width) * kPluPerInch / 300;
    const double h = (frame_.plot_height > 0 ? frame_.plot_height : frame_.height) * kPluPerInch / 300;
    return rotation_ % 2 ? h : w;
}

double HpGl2::frame_plu_height() const {
    const double w = (frame_.plot_width > 0 ? frame_.plot_width : frame_.width) * kPluPerInch / 300;
    const double h = (frame_.plot_height > 0 ? frame_.plot_height : frame_.height) * kPluPerInch / 300;
    return rotation_ % 2 ? w : h;
}

// Plotter units (the origin at the picture frame's lower left, +y up,
// turned by RO) to logical-page dots.
Point HpGl2::to_dots(Point p) const {
    const double w = rotation_ % 2 ? frame_plu_height() : frame_plu_width();  // unrotated
    const double h = rotation_ % 2 ? frame_plu_width() : frame_plu_height();
    Point u = p;
    switch (rotation_) {
    case 1: u = {w - p.y, p.x}; break;
    case 2: u = {w - p.x, h - p.y}; break;
    case 3: u = {p.y, h - p.x}; break;
    default: break;
    }
    return {frame_.x + u.x * frame_.width / w, frame_.y + frame_.height - u.y * frame_.height / h};
}

Point HpGl2::to_plu(Point d) const {
    const double w = rotation_ % 2 ? frame_plu_height() : frame_plu_width();
    const double h = rotation_ % 2 ? frame_plu_width() : frame_plu_height();
    const Point u{(d.x - frame_.x) * w / frame_.width, (frame_.y + frame_.height - d.y) * h / frame_.height};
    switch (rotation_) {
    case 1: return {u.y, w - u.x};
    case 2: return {w - u.x, h - u.y};
    case 3: return {h - u.y, u.x};
    default: return u;
    }
}

// SC (PCL 5 TRM pp. 19-45 to 19-53): user units onto P1 and P2.
Point HpGl2::user_to_plu(Point u) const {
    if (!scaling_)
        return u;
    double ax = 0, ay = 0, bx = 0, by = 0;
    if (sc_type_ == 2) {
        ax = sc_[1];
        ay = sc_[3];
        bx = p1_.x - sc_[0] * ax;
        by = p1_.y - sc_[2] * ay;
    } else {
        const double dxp = p2_.x - p1_.x, dyp = p2_.y - p1_.y;
        const double dxu = sc_[1] - sc_[0], dyu = sc_[3] - sc_[2];
        ax = dxp / dxu;
        ay = dyp / dyu;
        double ox = 0, oy = 0;
        if (sc_type_ == 1) {
            const double s = std::min(std::abs(ax), std::abs(ay));
            ax = std::copysign(s, ax);
            ay = std::copysign(s, ay);
            ox = (dxp - ax * dxu) * sc_left_ / 100;
            oy = (dyp - ay * dyu) * sc_bottom_ / 100;
        }
        bx = p1_.x + ox - sc_[0] * ax;
        by = p1_.y + oy - sc_[2] * ay;
    }
    return {ax * u.x + bx, ay * u.y + by};
}

Point HpGl2::plu_to_user(Point p) const {
    if (!scaling_)
        return p;
    const Point o = user_to_plu({0, 0});
    const Point x = user_to_plu({1, 0}) - o;
    const Point y = user_to_plu({0, 1}) - o;
    return {(p.x - o.x) / x.x, (p.y - o.y) / y.y};
}

double HpGl2::unit_x() const { return std::abs(user_to_plu({1, 0}).x - user_to_plu({0, 0}).x); }

double HpGl2::scale() const {
    const Point o = to_dots({0, 0});
    return std::min(length(to_dots({1, 0}) - o), length(to_dots({0, 1}) - o));
}

double HpGl2::diagonal() const { return length(p2_ - p1_); }

void HpGl2::default_p1p2() {
    p1_ = {0, 0};
    p2_ = {frame_plu_width(), frame_plu_height()};
}

HpGl2::Point HpGl2::pen() const { return to_dots(pen_); }

void HpGl2::set_pen(Point dots) {
    flush_path();
    pen_ = to_plu(dots);
    carriage_ = pen_;
}

// ---------------------------------------------------------------- input

void HpGl2::write(uint8_t b) {
    switch (read_) {
    case Read::Idle:
        if (is_letter(b)) {
            mnemonic_[0] = static_cast<char>(std::toupper(b));
            read_ = Read::Mnemonic;
        }
        return;
    case Read::Mnemonic:
        if (!is_letter(b)) {
            if (b != ' ' && b != '\r' && b != '\n')
                read_ = Read::Idle;  // stray byte between the letters: dropped
            return;
        }
        mnemonic_[1] = static_cast<char>(std::toupper(b));
        buffer_.clear();
        if (mnemonic_[0] == 'L' && mnemonic_[1] == 'B') {
            flush_path();
            read_ = Read::Label;
        } else if (mnemonic_[0] == 'D' && mnemonic_[1] == 'T') {
            read_ = Read::Terminator;
        } else if (mnemonic_[0] == 'P' && mnemonic_[1] == 'E') {
            read_ = Read::Encoded;
        } else if (mnemonic_[0] == 'C' && mnemonic_[1] == 'O') {
            read_ = Read::Comment;
        } else if (mnemonic_[0] == 'S' && mnemonic_[1] == 'M') {
            read_ = Read::Symbol;
        } else {
            read_ = Read::Parameters;
        }
        return;
    case Read::Parameters:
        if (b == ';' || is_letter(b)) {
            read_ = Read::Idle;
            command(mnemonic_[0], mnemonic_[1], buffer_);
            if (is_letter(b))
                write(b);
        } else {
            buffer_ += static_cast<char>(b);
        }
        return;
    case Read::Label:
        if (b == terminator_) {
            if (print_terminator_)
                buffer_ += static_cast<char>(b);
            read_ = Read::Idle;
            label(buffer_);
        } else {
            buffer_ += static_cast<char>(b);
        }
        return;
    case Read::Terminator:  // DT: the next byte is the terminator, then the mode
        if (b == ';') {
            terminator_ = 3;
            print_terminator_ = false;
            read_ = Read::Idle;
        } else {
            terminator_ = b;
            print_terminator_ = false;
            read_ = Read::Parameters;
        }
        return;
    case Read::Encoded:
        if (b == ';') {
            read_ = Read::Idle;
            encoded(buffer_);
        } else {
            buffer_ += static_cast<char>(b);
        }
        return;
    case Read::Comment:  // CO "text"
        if (buffer_.empty() && b == '"') {
            buffer_ = "\"";
        } else if (!buffer_.empty()) {
            if (b == '"')
                read_ = Read::Idle;
        } else if (b != ' ') {
            read_ = Read::Idle;
            write(b);
        }
        return;
    case Read::Symbol:
        read_ = Read::Idle;
        if (b != ';')
            host_.hpgl_diagnostic("HP-GL/2 SM (symbol mode) not supported");
        return;
    }
}

void HpGl2::finish() {
    if (read_ == Read::Parameters)
        command(mnemonic_[0], mnemonic_[1], buffer_);
    else if (read_ == Read::Encoded)
        encoded(buffer_);
    read_ = Read::Idle;
    flush_path();
}

// ---------------------------------------------------------------- commands

void HpGl2::command(char a, char b, const std::string& parameters) {
    const std::vector<double> v = numbers(parameters);
    const size_t n = v.size();
    const int mnemonic = a << 8 | b;
    auto is = [mnemonic](const char* m) { return mnemonic == (m[0] << 8 | m[1]); };
    const bool vector_move = is("PD") || is("PU") || is("PA") || is("PR");
    if (!vector_move)
        flush_path();

    if (is("IN")) {
        initialize();
    } else if (is("DF")) {
        defaults();
    } else if (is("IP")) {
        const Point old = p2_ - p1_;
        if (n >= 2) {
            p1_ = {v[0], v[1]};
            p2_ = n >= 4 ? Point{v[2], v[3]} : p1_ + old;
        } else {
            default_p1p2();
        }
    } else if (is("IR")) {
        const Point old = p2_ - p1_;
        const double w = frame_plu_width(), h = frame_plu_height();
        if (n >= 2) {
            p1_ = {v[0] / 100 * w, v[1] / 100 * h};
            p2_ = n >= 4 ? Point{v[2] / 100 * w, v[3] / 100 * h} : p1_ + old;
        } else {
            default_p1p2();
        }
    } else if (is("IW")) {
        window_ = n >= 4;
        if (window_) {
            const Point c0 = to_dots(user_to_plu({v[0], v[1]}));
            const Point c1 = to_dots(user_to_plu({v[2], v[3]}));
            window_box_[0] = std::min(c0.x, c1.x);
            window_box_[1] = std::min(c0.y, c1.y);
            window_box_[2] = std::max(c0.x, c1.x);
            window_box_[3] = std::max(c0.y, c1.y);
        }
    } else if (is("RO")) {
        const int angle = n ? static_cast<int>(v[0]) : 0;
        if (angle % 90 == 0 && angle >= 0 && angle <= 270) {
            const Point p = to_dots(pen_), c = to_dots(carriage_);
            rotation_ = angle / 90;
            pen_ = to_plu(p);
            carriage_ = to_plu(c);
        }
    } else if (is("SC")) {
        if (n == 0) {
            scaling_ = false;
        } else {
            const int type = n >= 5 ? static_cast<int>(v[4]) : 0;
            const bool ok = type == 2 ? (n == 5 && v[1] != 0 && v[3] != 0)
                                      : (n >= 4 && n != 6 && v[0] != v[1] && v[2] != v[3]);
            if (ok) {
                scaling_ = true;
                sc_type_ = type;
                std::copy(v.begin(), v.begin() + 4, sc_);
                sc_left_ = n >= 7 ? v[5] : 50;
                sc_bottom_ = n >= 7 ? v[6] : 50;
            }
        }
    } else if (vector_move) {
        if (is("PD"))
            down_ = true;
        else if (is("PU"))
            down_ = false;
        else
            relative_ = is("PR");
        if (n == 0 && is("PD"))
            move(pen_, true);  // a dot at the pen
        for (size_t i = 0; i + 1 < n; i += 2) {
            const Point p{v[i], v[i + 1]};
            move(relative_ ? pen_ + (user_to_plu(p) - user_to_plu({0, 0})) : user_to_plu(p), down_);
        }
        if (n >= 2)
            carriage_ = pen_;
        if (!down_)
            flush_path();
    } else if (is("AA") || is("AR")) {
        if (n >= 3) {
            const Point c = is("AA") ? Point{v[0], v[1]} : plu_to_user(pen_) + Point{v[0], v[1]};
            arc(c, v[2], n >= 4 ? v[3] : 5, down_);
            carriage_ = pen_;
        }
    } else if (is("AT")) {
        if (n >= 4) {
            const Point p0 = plu_to_user(pen_), p1{v[0], v[1]}, p2{v[2], v[3]};
            const double d = 2 * (p0.x * (p1.y - p2.y) + p1.x * (p2.y - p0.y) + p2.x * (p0.y - p1.y));
            if (std::abs(d) < 1e-9) {
                move(user_to_plu(p2), down_);
            } else {
                auto sq = [](Point p) { return p.x * p.x + p.y * p.y; };
                const Point c{(sq(p0) * (p1.y - p2.y) + sq(p1) * (p2.y - p0.y) + sq(p2) * (p0.y - p1.y)) / d,
                              (sq(p0) * (p2.x - p1.x) + sq(p1) * (p0.x - p2.x) + sq(p2) * (p1.x - p0.x)) / d};
                auto angle = [&](Point p) { return std::atan2(p.y - c.y, p.x - c.x) * 180 / kPi; };
                const double a0 = angle(p0), a1 = angle(p1), a2 = angle(p2);
                auto ccw = [](double from, double to) { return std::fmod(to - from + 720, 360.0); };
                // The sweep that passes the intermediate point.
                const double sweep = ccw(a0, a1) <= ccw(a0, a2) ? ccw(a0, a2) : ccw(a0, a2) - 360;
                arc(c, sweep, n >= 5 ? v[4] : 5, down_);
            }
            carriage_ = pen_;
        }
    } else if (is("CI")) {
        if (n >= 1) {
            const Point c = plu_to_user(pen_);
            const double chord = std::clamp(n >= 2 ? v[1] : 5, 0.5, 180.0);
            std::vector<Point> ring;
            const int steps = static_cast<int>(std::ceil(360 / chord));
            for (int i = 0; i <= steps; ++i) {
                const double t = 2 * kPi * i / steps;
                ring.push_back(user_to_plu({c.x + v[0] * std::cos(t), c.y + v[0] * std::sin(t)}));
            }
            if (polygon_mode_) {
                polygon_.push_back(ring);
                polygon_.push_back({});
            } else {
                std::vector<Point> dots;
                for (const Point& p : ring)
                    dots.push_back(to_dots(p));
                stroke(dots, true);
            }
        }
    } else if (is("EA") || is("ER") || is("RA") || is("RR")) {
        if (n >= 2) {
            const Point p{v[0], v[1]};
            const Point corner = (is("EA") || is("RA")) ? user_to_plu(p) : pen_ + (user_to_plu(p) - user_to_plu({0, 0}));
            rectangle(corner, is("RA") || is("RR"));
        }
    } else if (is("EW") || is("WG")) {
        if (n >= 3)
            wedge(v, is("WG"));
    } else if (is("PM")) {
        const int mode = n ? static_cast<int>(v[0]) : 0;
        if (mode == 0) {
            polygon_mode_ = true;
            polygon_ = {{pen_}};
        } else if (polygon_mode_) {
            if (!polygon_.back().empty())
                polygon_.push_back({});
            if (mode == 2)
                polygon_mode_ = false;
        }
    } else if (is("EP") || is("FP")) {
        std::vector<std::vector<Point>> dots;
        for (const auto& sub : polygon_) {
            if (sub.size() < 2)
                continue;
            dots.emplace_back();
            for (const Point& p : sub)
                dots.back().push_back(to_dots(p));
        }
        if (is("EP"))
            edge(dots);
        else
            fill_area(dots);  // even-odd; FP1 (non-zero winding) is not on the LaserJet III
    } else if (is("LT")) {
        if (n == 0) {
            previous_type_ = line_type_;
            line_type_ = 0;
        } else if (static_cast<int>(v[0]) == 99) {
            if (line_type_ == 0)
                line_type_ = previous_type_;
        } else if (std::abs(v[0]) <= 8 && (n < 2 || v[1] > 0) && (n < 3 || v[2] == 0 || v[2] == 1)) {
            line_type_ = v[0] == 0 ? 100 : static_cast<int>(v[0]);
            if (n >= 2)
                pattern_length_ = v[1];
            if (n >= 3)
                pattern_absolute_ = v[2] == 1;
        }
    } else if (is("UL")) {
        if (n == 0) {
            for (auto& t : user_types_)
                t.clear();
        } else {
            const int index = static_cast<int>(std::abs(v[0]));
            double sum = 0;
            bool negative = false;
            for (size_t i = 1; i < n; ++i) {
                sum += v[i];
                negative = negative || v[i] < 0;
            }
            if (index >= 1 && index <= 8 && !negative && (n == 1 || sum > 0))
                user_types_[index - 1].assign(v.begin() + 1, v.begin() + std::min<size_t>(n, 21));
        }
    } else if (is("LA")) {
        if (n == 0) {
            cap_ = join_ = 1;
            miter_ = 5;
        }
        for (size_t i = 0; i + 1 < n; i += 2) {
            const int kind = static_cast<int>(v[i]);
            if (kind == 1 && v[i + 1] >= 1 && v[i + 1] <= 4)
                cap_ = static_cast<int>(v[i + 1]);
            else if (kind == 2 && v[i + 1] >= 1 && v[i + 1] <= 6)
                join_ = static_cast<int>(v[i + 1]);
            else if (kind == 3)
                miter_ = std::max(1.0, v[i + 1]);
        }
    } else if (is("PW")) {
        const double w = n ? v[0] : (width_relative_ ? 0.1 : 0.35);
        if (n >= 2 && v[1] != 0 && v[1] != 1)
            return;
        if (n < 2 || v[1] == 0)
            width_[0] = w;
        if (n < 2 || v[1] == 1)
            width_[1] = w;
    } else if (is("WU")) {
        const int type = n ? static_cast<int>(v[0]) : 0;
        if (type == 0 || type == 1) {
            width_relative_ = type == 1;
            width_[0] = width_[1] = width_relative_ ? 0.1 : 0.35;
        }
    } else if (is("SP")) {
        selected_ = n ? std::clamp(static_cast<int>(v[0]), 0, 1) : 0;
    } else if (is("FT")) {
        const int type = n ? static_cast<int>(v[0]) : 1;
        if (n == 0) {
            hatch_spacing_[0] = hatch_spacing_[1] = hatch_angle_[0] = hatch_angle_[1] = 0;
            shading_ = 0;
            cross_hatch_ = 1;
        }
        if (type == 1 || type == 2) {
            fill_type_ = type;
        } else if (type == 3 || type == 4) {
            fill_type_ = type;
            if (n >= 2)
                hatch_spacing_[type - 3] = std::max(0.0, v[1]);
            if (n >= 3)
                hatch_angle_[type - 3] = v[2];
        } else if (type == 10) {
            fill_type_ = type;
            if (n >= 2)
                shading_ = std::clamp(v[1], 0.0, 100.0);
        } else if (type == 21) {
            fill_type_ = type;
            if (n >= 2 && v[1] >= 1 && v[1] <= 6)
                cross_hatch_ = static_cast<int>(v[1]);
        } else {
            host_.hpgl_diagnostic("HP-GL/2 FT" + std::to_string(type) + " not supported: solid fill");
            fill_type_ = 1;
        }
    } else if (is("TR")) {
        transparent_ = n == 0 || v[0] != 0;
    } else if (is("SD") || is("AD")) {
        FontDef& def = is("SD") ? standard_ : alternate_;
        if (n == 0)
            def = FontDef{};
        for (size_t i = 0; i + 1 < n; i += 2) {
            switch (static_cast<int>(v[i])) {
            case 1: def.symbol_set = static_cast<int>(v[i + 1]); break;
            case 2: def.proportional = v[i + 1] == 1; break;
            case 3: if (v[i + 1] > 0) def.pitch = v[i + 1]; break;
            case 4: if (v[i + 1] > 0) def.height = v[i + 1]; break;
            case 5: def.posture = static_cast<int>(v[i + 1]); break;
            case 6: def.weight = static_cast<int>(v[i + 1]); break;
            case 7: def.typeface = static_cast<int>(v[i + 1]); break;
            default: break;
            }
        }
    } else if (is("SS") || is("SA")) {
        alternate_selected_ = is("SA");
    } else if (is("SI") || is("SR")) {
        size_mode_ = n >= 2 ? (is("SI") ? 1 : 2) : (is("SI") ? 0 : 2);
        size_[0] = n >= 2 ? v[0] : 0.75;
        size_[1] = n >= 2 ? v[1] : 1.5;
    } else if (is("DI") || is("DR")) {
        direction_relative_ = is("DR");
        run_ = n >= 2 ? v[0] : 1;
        rise_ = n >= 2 ? v[1] : 0;
        if (run_ == 0 && rise_ == 0)
            run_ = 1;
        carriage_ = pen_;
    } else if (is("LO")) {
        const int o = n ? static_cast<int>(v[0]) : 1;
        if ((o >= 1 && o <= 9) || (o >= 11 && o <= 19))  // 21 came with the LaserJet 4 (CG p. 1-24)
            origin_ = o;
        carriage_ = pen_;
    } else if (is("ES")) {
        extra_[0] = n ? v[0] : 0;
        extra_[1] = n >= 2 ? v[1] : 0;
    } else if (is("SL")) {
        slant_ = n ? v[0] : 0;
    } else if (is("CP")) {
        if (n == 0) {
            label("\r\n");
        } else {
            Point dir, up;
            label_axes(dir, up);
            double cell = 0, lf = 0;
            label_cell(alternate_selected_, cell, lf);
            const Point step = up * (lf * (n >= 2 ? v[1] : 0));
            pen_ = to_plu(to_dots(pen_) + dir * (cell * v[0]) + step);
            carriage_ = to_plu(to_dots(carriage_) + step);
        }
    } else if (is("PG") || is("RP")) {
        // Ignored by PCL printers: pages eject only from PCL (TRM pp. 19-37, 19-44).
    } else if (is("AC") || is("SB") || is("CF") || is("TD")) {
        // Accepted; the defaults they select are what is drawn.
    } else {
        host_.hpgl_diagnostic(std::string("HP-GL/2 ") + a + b + " not supported");
    }
}

// ---------------------------------------------------------------- vectors

void HpGl2::move(Point p, bool draw) {
    if (polygon_mode_) {
        if (polygon_.back().empty())
            polygon_.back().push_back(pen_);
        if (draw)
            polygon_.back().push_back(p);
        else if (polygon_.back().size() > 1)
            polygon_.push_back({p});
        else
            polygon_.back() = {p};
        pen_ = p;
        return;
    }
    if (draw) {
        if (path_.empty())
            path_.push_back(to_dots(pen_));
        path_.push_back(to_dots(p));
    }
    pen_ = p;
}

// An arc about `centre` (current units) from the pen through `sweep`
// degrees, counterclockwise when positive, in chords of `chord` degrees.
void HpGl2::arc(Point centre, double sweep, double chord, bool draw) {
    const Point start = plu_to_user(pen_);
    const double r = length(start - centre);
    const double a0 = std::atan2(start.y - centre.y, start.x - centre.x);
    chord = std::clamp(std::abs(chord), 0.5, 180.0);
    const int steps = std::max(1, static_cast<int>(std::ceil(std::abs(sweep) / chord)));
    for (int i = 1; i <= steps; ++i) {
        const double t = a0 + sweep * kPi / 180 * i / steps;
        move(user_to_plu({centre.x + r * std::cos(t), centre.y + r * std::sin(t)}), draw);
    }
}

void HpGl2::rectangle(Point corner, bool filled) {
    const Point a = pen_;
    const std::vector<Point> plu = {a, {corner.x, a.y}, corner, {a.x, corner.y}};
    std::vector<Point> dots;
    for (const Point& p : plu)
        dots.push_back(to_dots(p));
    if (filled)
        fill_area({dots});
    else
        stroke(dots, true);
}

void HpGl2::wedge(const std::vector<double>& v, bool filled) {
    const Point c = plu_to_user(pen_);
    const double r = v[0], start = v[1] * kPi / 180, sweep = std::clamp(v[2], -360.0, 360.0);
    const double chord = std::clamp(v.size() >= 4 ? std::abs(v[3]) : 5, 0.5, 180.0);
    const int steps = std::max(1, static_cast<int>(std::ceil(std::abs(sweep) / chord)));
    std::vector<Point> dots;
    if (std::abs(sweep) < 360)
        dots.push_back(to_dots(pen_));
    for (int i = 0; i <= steps; ++i) {
        const double t = start + sweep * kPi / 180 * i / steps;
        dots.push_back(to_dots(user_to_plu({c.x + r * std::cos(t), c.y + r * std::sin(t)})));
    }
    if (filled)
        fill_area({dots});
    else
        stroke(dots, true);
}

void HpGl2::flush_path() {
    if (path_.empty())
        return;
    std::vector<Point> path;
    path.swap(path_);
    stroke(path, false);
}

double HpGl2::pen_width() const {
    const int pen = std::max(selected_, 0);
    double w = 0;
    if (width_relative_) {
        w = width_[pen] / 100 * diagonal() * scale();
    } else {
        const double factor = std::min(frame_.width / (frame_.plot_width > 0 ? frame_.plot_width : frame_.width),
                                       frame_.height / (frame_.plot_height > 0 ? frame_.plot_height : frame_.height));
        w = width_[pen] * kDotsPerMm * factor;
    }
    return std::max(w, 1.0);
}

HpGl2::Paint HpGl2::line_paint() const { return {selected_ == 1, 0, 0, transparent_}; }

bool HpGl2::in_window(int x, int y) const {
    const double cx = x + 0.5, cy = y + 0.5;
    if (cx < frame_.x || cy < frame_.y || cx >= frame_.x + frame_.width || cy >= frame_.y + frame_.height)
        return false;
    return !window_ || (cx >= window_box_[0] && cy >= window_box_[1] && cx < window_box_[2] && cy < window_box_[3]);
}

// Even-odd scan conversion at dot centres, clipped to the effective window.
void HpGl2::fill(const std::vector<std::vector<Point>>& polygons, const Paint& paint) {
    double y0 = 1e18, y1 = -1e18;
    for (const auto& poly : polygons)
        for (const Point& p : poly) {
            y0 = std::min(y0, p.y);
            y1 = std::max(y1, p.y);
        }
    if (y0 > y1)
        return;
    std::vector<double> xs;
    for (int y = static_cast<int>(std::floor(y0)); y <= static_cast<int>(std::ceil(y1)); ++y) {
        const double cy = y + 0.5;
        xs.clear();
        for (const auto& poly : polygons)
            for (size_t i = 0; i < poly.size(); ++i) {
                const Point a = poly[i], b = poly[(i + 1) % poly.size()];
                if ((a.y <= cy) != (b.y <= cy))
                    xs.push_back(a.x + (cy - a.y) * (b.x - a.x) / (b.y - a.y));
            }
        std::sort(xs.begin(), xs.end());
        for (size_t i = 0; i + 1 < xs.size(); i += 2)
            for (int x = static_cast<int>(std::ceil(xs[i] - 0.5)); x < static_cast<int>(std::ceil(xs[i + 1] - 0.5)); ++x)
                if (in_window(x, y))
                    host_.plot(x, y, paint);
    }
}

// FP, RA, RR, WG: the area in the current fill type (PCL 5 TRM, "FT, Fill
// Type", pp. 22-11 to 22-20).
void HpGl2::fill_area(const std::vector<std::vector<Point>>& polygons) {
    if (selected_ < 0)
        return;
    Paint paint = line_paint();
    if (fill_type_ == 10) {
        paint.pattern = 2;
        paint.id = static_cast<int>(std::lround(shading_));
    } else if (fill_type_ == 21) {
        paint.pattern = 3;
        paint.id = cross_hatch_;
    }
    if (fill_type_ != 3 && fill_type_ != 4) {
        fill(polygons, paint);
        return;
    }
    // Hatching: lines in the current pen and line attributes, clipped to the area.
    const int k = fill_type_ - 3;
    const double spacing = (hatch_spacing_[k] > 0 ? hatch_spacing_[k] * unit_x() : diagonal() / 100) * scale();
    const Point origin = to_dots({0, 0});
    for (int set = 0; set < (fill_type_ == 4 ? 2 : 1); ++set) {
        const double angle = (hatch_angle_[k] + 90 * set) * kPi / 180;
        const Point dir = unit(to_dots({std::cos(angle) * 1000, std::sin(angle) * 1000}) - origin);
        const Point normal{-dir.y, dir.x};
        double lo = 1e18, hi = -1e18;
        for (const auto& poly : polygons)
            for (const Point& p : poly) {
                const double d = (p.x - origin.x) * normal.x + (p.y - origin.y) * normal.y;
                lo = std::min(lo, d);
                hi = std::max(hi, d);
            }
        for (double d = std::ceil(lo / spacing) * spacing; d <= hi; d += spacing) {
            const Point base = origin + normal * d;
            std::vector<double> ts;
            for (const auto& poly : polygons)
                for (size_t i = 0; i < poly.size(); ++i) {
                    const Point a = poly[i], b = poly[(i + 1) % poly.size()];
                    const double da = (a.x - base.x) * normal.x + (a.y - base.y) * normal.y;
                    const double db = (b.x - base.x) * normal.x + (b.y - base.y) * normal.y;
                    if ((da <= 0) != (db <= 0)) {
                        const Point hit = a + (b - a) * (da / (da - db));
                        ts.push_back((hit.x - base.x) * dir.x + (hit.y - base.y) * dir.y);
                    }
                }
            std::sort(ts.begin(), ts.end());
            for (size_t i = 0; i + 1 < ts.size(); i += 2)
                stroke({base + dir * ts[i], base + dir * ts[i + 1]}, false);
        }
    }
}

void HpGl2::edge(const std::vector<std::vector<Point>>& polygons) {
    for (const auto& poly : polygons)
        stroke(poly, true);
}

// A polyline in dots in the current pen, width, line type, caps and joins
// (PCL 5 TRM, "LA, Line Attributes", pp. 22-21 to 22-29, "LT, Line Type",
// pp. 22-30 to 22-37).
void HpGl2::stroke(std::vector<Point> path, bool closed) {
    if (selected_ < 0 || path.empty())
        return;
    if (closed)
        path.push_back(path.front());
    const Paint paint = line_paint();
    const double w = pen_width();
    const double h = w / 2;
    const bool thin = w <= 0.35 * kDotsPerMm + 1e-6;  // butt ends and no joins (TRM p. 22-22)
    const int cap = thin ? 1 : cap_;
    const int join = thin ? 6 : join_;

    auto dot = [&](Point c) {
        if (cap == 4 || w > 2)
            fill({circle(c, std::max(h, 0.5))}, paint);
        else
            fill({{{c.x - h, c.y - h}, {c.x + h, c.y - h}, {c.x + h, c.y + h}, {c.x - h, c.y + h}}}, paint);
    };
    auto end = [&](Point p, Point d) {  // the cap beyond p, d pointing out of the line
        const Point n{-d.y * h, d.x * h};
        if (cap == 2)
            fill({{p + n, p + n + d * h, p - n + d * h, p - n}}, paint);
        else if (cap == 3)
            fill({{p + n, p + d * h, p - n}}, paint);
        else if (cap == 4)
            fill({circle(p, h)}, paint);
    };
    auto joint = [&](Point v, Point d1, Point d2) {
        if (join == 6)
            return;
        if (join == 4) {
            fill({circle(v, h)}, paint);
            return;
        }
        const double cross = d1.x * d2.y - d1.y * d2.x;
        if (std::abs(cross) < 1e-9 && d1.x * d2.x + d1.y * d2.y > 0)
            return;  // straight on
        const double s = cross > 0 ? -1 : 1;  // the outer side
        const Point n1 = Point{-d1.y, d1.x} * (s * h), n2 = Point{-d2.y, d2.x} * (s * h);
        const Point bisector = unit(n1 + n2);
        fill({{v, v + n1, v + n2}}, paint);  // bevel
        if (join == 3) {
            fill({{v + n1, v + bisector * h, v + n2}}, paint);
        } else if (join == 1 || join == 2) {
            const double c = std::max(1e-9, length(n1 + n2) / (2 * h));  // cos of half the turn
            if (1 / c <= miter_)
                fill({{v + n1, v + bisector * (h / c), v + n2}}, paint);
        }
    };
    auto polyline = [&](const std::vector<Point>& pts, bool loop) {
        std::vector<Point> p;
        for (const Point& q : pts)
            if (p.empty() || length(q - p.back()) > 1e-9)
                p.push_back(q);
        if (p.size() == 1) {
            dot(p[0]);
            return;
        }
        for (size_t i = 0; i + 1 < p.size(); ++i) {
            const Point d = unit(p[i + 1] - p[i]);
            const Point n{-d.y * h, d.x * h};
            fill({{p[i] + n, p[i + 1] + n, p[i + 1] - n, p[i] - n}}, paint);
            if (i > 0)
                joint(p[i], unit(p[i] - p[i - 1]), d);
        }
        if (loop && p.size() > 2) {
            joint(p.front(), unit(p.front() - p[p.size() - 2]), unit(p[1] - p[0]));
        } else {
            end(p.front(), unit(p.front() - p[1]));
            end(p.back(), unit(p.back() - p[p.size() - 2]));
        }
    };

    if (line_type_ == 0) {
        polyline(path, closed);
        return;
    }
    if (line_type_ == 100) {  // LT0: a dot at each point
        for (const Point& p : path)
            dot(p);
        return;
    }
    const int index = std::abs(line_type_) - 1;
    const std::vector<double> pattern =
        user_types_[index].empty()
            ? std::vector<double>(kFixedTypes[index], kFixedTypes[index] + kFixedGaps[index])
            : user_types_[index];
    double total = 0;
    for (double g : pattern)
        total += g;
    const double frame_factor =
        std::min(frame_.width / (frame_.plot_width > 0 ? frame_.plot_width : frame_.width),
                 frame_.height / (frame_.plot_height > 0 ? frame_.plot_height : frame_.height));
    const double length_dots = pattern_absolute_ ? pattern_length_ * kDotsPerMm * frame_factor
                                                 : pattern_length_ / 100 * diagonal() * scale();
    if (length_dots <= 0 || total <= 0) {
        polyline(path, closed);
        return;
    }
    // Walk the path through the pattern: fixed types run on across
    // vectors, adaptive ones fit whole patterns into each vector.
    std::vector<Point> dash;
    size_t g = 0;
    double left = pattern[0] / total * length_dots;
    for (size_t i = 0; i + 1 < path.size(); ++i) {
        const Point a = path[i], b = path[i + 1];
        const double len = length(b - a);
        double unit_len = length_dots;
        if (line_type_ < 0) {
            unit_len = len / std::max(1.0, std::round(len / length_dots));
            g = 0;
            left = pattern[0] / total * unit_len;
            if (!dash.empty()) {
                polyline(dash, false);
                dash.clear();
            }
        }
        const Point d = len > 0 ? (b - a) * (1 / len) : Point{0, 0};
        double at = 0;
        while (true) {
            const bool on = g % 2 == 0;
            if (on && dash.empty())
                dash.push_back(a + d * at);
            if (at + left > len) {
                left -= len - at;
                if (on)
                    dash.push_back(b);
                break;
            }
            at += left;
            if (on) {
                dash.push_back(a + d * at);
                polyline(dash, false);
                dash.clear();
            }
            g = (g + 1) % pattern.size();
            left = pattern[g] / total * unit_len;
        }
    }
    if (!dash.empty())
        polyline(dash, false);
}

// PE (PCL 5 TRM pp. 20-41 to 20-51): flags and base 64 (or base 32 after
// the 7 flag) numbers, least significant digit first, the last digit in
// the terminator range; the low bit is the sign.
void HpGl2::encoded(const std::string& data) {
    if (data.empty()) {
        carriage_ = pen_;
        return;
    }
    bool seven = false, up = false, absolute = false;
    int fraction = 0;
    char flag = 0;
    std::vector<double> values;
    long long number = 0, place = 1;
    auto apply = [&](double value) {
        if (flag == ':') {
            selected_ = std::clamp(static_cast<int>(value), 0, 1);
            flag = 0;
            return;
        }
        if (flag == '>') {
            fraction = static_cast<int>(value);
            flag = 0;
            return;
        }
        values.push_back(value / std::pow(2.0, fraction));
        if (values.size() < 2)
            return;
        const Point v{values[0], values[1]};
        values.clear();
        const Point target = absolute ? user_to_plu(v) : pen_ + (user_to_plu(v) - user_to_plu({0, 0}));
        if (up)
            flush_path();
        move(target, !up);
        down_ = !up;
        up = absolute = false;
    };
    for (unsigned char raw : data) {
        const unsigned char c = raw & 0x7F;
        if (values.empty() && place == 1 && (c == ':' || c == '<' || c == '>' || c == '=' || c == '7')) {
            if (c == '<')
                up = true;
            else if (c == '=')
                absolute = true;
            else if (c == '7')
                seven = true;
            else
                flag = static_cast<char>(c);
            continue;
        }
        const int base = seven ? 32 : 64;
        int digit = -1;
        bool last = false;
        if (seven) {
            if (c >= 63 && c <= 94)
                digit = c - 63;
            else if (c >= 95 && c <= 126)
                digit = c - 95, last = true;
        } else {
            if (raw >= 63 && raw <= 126)
                digit = raw - 63;
            else if (raw >= 191 && raw <= 254)
                digit = raw - 191, last = true;
        }
        if (digit < 0)
            continue;  // blanks, controls and 128..160 are ignored
        number += digit * place;
        place *= base;
        if (last) {
            const double value = static_cast<double>(number >> 1) * ((number & 1) ? -1 : 1);
            number = 0;
            place = 1;
            apply(value);
        }
    }
    carriage_ = pen_;
    if (!down_)
        flush_path();
}

// ---------------------------------------------------------------- labels

// The label direction (DI, DR) and the character's up, as unit vectors in
// dots: DI in plotter units, DR as percentages of P1-P2 (TRM pp. 23-35,
// 23-45).
void HpGl2::label_axes(Point& dir, Point& up) const {
    const Point d = direction_relative_ ? Point{run_ / 100 * (p2_.x - p1_.x), rise_ / 100 * (p2_.y - p1_.y)}
                                        : Point{run_, rise_};
    const Point o = to_dots(pen_);
    dir = unit(to_dots(pen_ + d) - o);
    up = unit(to_dots(pen_ + Point{-d.y, d.x}) - o);
}

// The character cell and line feed of the current label font in dots: a
// line feed of 1.2 point sizes, 1.33 for the Stick font (TRM p. 23-16),
// both widened by ES.
void HpGl2::label_cell(bool alternate, double& cell, double& lf) const {
    const FontDef& def = alternate ? alternate_ : standard_;
    double sx = 1, sy = 1;
    const FontRequest r = label_request(def, sx, sy);
    const Face f = host_.label_face(r);
    cell = f.hmi * sx * (1 + extra_[0]);
    lf = f.em * sy * (def.typeface == kStick ? 4.0 / 3 : 1.2) * (1 + extra_[1]);
}

// The font a label definition asks for, and the scale from what the
// printer resolves it to. Sizes: SD/AD points and pitch, SI centimetres
// or SR percentages of P1-P2 (width: the nominal character, a cell of 1.5
// widths; height: the cap height, about 0.7 em), all scaled with the
// picture frame (hypotheses where the TRM gives no formula).
FontRequest HpGl2::label_request(const FontDef& def, double& sx, double& sy) const {
    const double factor = std::min(frame_.width / (frame_.plot_width > 0 ? frame_.plot_width : frame_.width),
                                   frame_.height / (frame_.plot_height > 0 ? frame_.plot_height : frame_.height));
    double em = def.height * 300 / 72 * factor;
    double cell = 300 / def.pitch * factor;
    if (size_mode_ == 1) {
        cell = 1.5 * size_[0] / 2.54 * 300 * factor;
        em = size_[1] / 2.54 * 300 * factor / 0.7;
    } else if (size_mode_ == 2) {
        cell = 1.5 * size_[0] / 100 * (p2_.x - p1_.x) * scale();
        em = size_[1] / 100 * (p2_.y - p1_.y) * scale() / 0.7;
    }
    FontRequest r;
    r.typeface = static_cast<uint16_t>(def.typeface);
    r.symbol_set = def.symbol_set;
    r.proportional = def.proportional;
    r.pitch = def.proportional ? 0 : 300 / std::max(std::abs(cell), 1.0);
    r.height = std::max(std::abs(em), 1.0) * 72 / 300;
    r.italic = (def.posture & 3) != 0;
    r.weight = def.weight;
    const Face f = host_.label_face(r);
    sy = em / f.em;
    sx = def.proportional ? sy : cell / f.hmi;
    return r;
}

// LB (PCL 5 TRM pp. 23-4 to 23-9, 23-71 to 23-79): characters drawn along
// the label direction from the pen; CR returns to the carriage return
// point, LF moves a line down, BS a cell back, SO and SI switch to the
// alternate and standard font; other control codes are ignored. Each line
// is placed by the label origin (LO).
void HpGl2::label(const std::string& text) {
    if (text.empty())
        return;
    Point pen = to_dots(pen_);
    Point carriage = to_dots(carriage_);
    Point dir, up;
    label_axes(dir, up);

    struct LabelFont {
        FontRequest request;
        Face face;
        double sx = 1, sy = 1;
        double cell = 0, lf = 0, cap = 0;
        bool stick = false;
    };
    auto font = [&](bool alternate) {
        const FontDef& def = alternate ? alternate_ : standard_;
        LabelFont f;
        f.request = label_request(def, f.sx, f.sy);
        f.face = host_.label_face(f.request);
        f.stick = def.typeface == kStick;
        label_cell(alternate, f.cell, f.lf);
        f.cap = f.face.em * f.sy * 0.7;
        return f;
    };
    bool alternate = alternate_selected_;
    LabelFont current = font(alternate);

    auto advance_of = [&](const LabelFont& f, uint8_t code, const Glyph** out) {
        const char32_t cp = host_.label_char(f.request.symbol_set, code);
        const Glyph* g = (cp && cp != ' ') ? host_.label_glyph(f.request, cp) : nullptr;
        if (out)
            *out = g;
        if (f.request.proportional && g)
            return g->advance * f.sx + extra_[0] * f.face.hmi * f.sx;
        return f.cell;
    };

    // Draws (or, with draw false, measures) one line, from `begin` to a CR.
    auto run_line = [&](size_t begin, bool draw, LabelFont& f, bool& alt) -> size_t {
        size_t i = begin;
        for (; i < text.size() && text[i] != '\r'; ++i) {
            const uint8_t code = static_cast<uint8_t>(text[i]);
            if (code == 0x0E || code == 0x0F) {
                alt = code == 0x0E;
                f = font(alt);
                continue;
            }
            if (code == '\n') {
                if (draw) {
                    pen = pen - up * f.lf;
                    carriage = carriage - up * f.lf;
                }
                continue;
            }
            if (code == '\b') {
                if (draw)
                    pen = pen - dir * f.cell;
                continue;
            }
            if (code < 32)
                continue;
            const Glyph* g = nullptr;
            const double advance = advance_of(f, code, draw ? &g : nullptr);
            if (draw && g && selected_ >= 0) {
                // Inverse mapping: device dot -> glyph pixel, through the
                // direction, the size and the slant.
                const double det = dir.x * up.y - dir.y * up.x;
                double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
                for (int cx = 0; cx <= 1; ++cx)
                    for (int cy = 0; cy <= 1; ++cy) {
                        const double gx = g->left + cx * g->width, gy = g->top - cy * g->height;
                        const Point q = pen + dir * (f.sx * gx + slant_ * f.sy * gy) + up * (f.sy * gy);
                        x0 = std::min(x0, q.x);
                        y0 = std::min(y0, q.y);
                        x1 = std::max(x1, q.x);
                        y1 = std::max(y1, q.y);
                    }
                const Paint paint = line_paint();
                for (int y = static_cast<int>(std::floor(y0)); y <= static_cast<int>(std::ceil(y1)); ++y)
                    for (int x = static_cast<int>(std::floor(x0)); x <= static_cast<int>(std::ceil(x1)); ++x) {
                        const Point rel = Point{x + 0.5, y + 0.5} - pen;
                        const double a = (rel.x * up.y - rel.y * up.x) / det;
                        const double b = (dir.x * rel.y - dir.y * rel.x) / det;
                        const double gy = b / f.sy;
                        const double gx = (a - slant_ * b) / f.sx;
                        const int col = static_cast<int>(std::floor(gx - g->left));
                        const int row = static_cast<int>(std::floor(g->top - gy));
                        if (col < 0 || row < 0 || col >= g->width || row >= g->height)
                            continue;
                        if (g->coverage[static_cast<size_t>(row) * g->width + col] >= 128 && in_window(x, y))
                            host_.plot(x, y, paint);
                    }
            }
            if (draw)
                pen = pen + dir * advance;
        }
        return i;
    };

    for (size_t i = 0; i <= text.size();) {
        // Place the line by the label origin: measure it first.
        if (origin_ != 1) {
            LabelFont probe = current;
            bool alt = alternate;
            double width = 0;
            Point saved = pen;
            for (size_t k = i; k < text.size() && text[k] != '\r'; ++k) {
                const uint8_t code = static_cast<uint8_t>(text[k]);
                if (code == 0x0E || code == 0x0F) {
                    alt = code == 0x0E;
                    probe = font(alt);
                } else if (code == '\b') {
                    width -= probe.cell;
                } else if (code >= 32) {
                    width += advance_of(probe, code, nullptr);
                }
            }
            const int o = origin_ % 10;
            const int across = (o - 1) / 3, vertical = (o - 1) % 3;  // 0 left / bottom .. 2 right / top
            const double offset = origin_ > 10 ? current.face.em * current.sy * (current.stick ? 0.33 : 0.25) : 0;
            const double dx = -width * across / 2 + (across == 0 ? offset : across == 2 ? -offset : 0);
            const double dy = -current.cap * vertical / 2 + (vertical == 0 ? offset : vertical == 2 ? -offset : 0);
            pen = saved + dir * dx + up * dy;
        }
        bool alt = alternate;
        const size_t next = run_line(i, true, current, alt);
        alternate = alt;
        if (next >= text.size())
            break;
        pen = carriage;  // CR
        i = next + 1;
        if (i == text.size())
            break;
    }
    alternate_selected_ = alternate;
    pen_ = to_plu(pen);
    carriage_ = to_plu(carriage);
}

}  // namespace pcl
