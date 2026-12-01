// SPDX-License-Identifier: GPL-3.0-or-later
// IBM Proprinter commands (the Personal Printer Data Stream, PPDS) in the
// same byte stream as PCL, with no mode switch: the LaserJet III of this
// library also prints what a terminal sends to a Proprinter (docs/pcl.md,
// "Proprinter commands").
#pragma once

#include "symbol_set.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pcl {

class Printer;

// Sits in front of the PCL parser. Outside a PCL sequence it takes the
// escape sequences that are Proprinter commands, with their parameters,
// and hands every other byte on. While the stream speaks Proprinter (since
// the last Proprinter command, until a PCL parameterised sequence or
// reset), it also prints the text.
class Proprinter {
public:
    explicit Proprinter(Printer& printer) : printer_(printer) {}
    Proprinter(const Proprinter&) = delete;
    Proprinter& operator=(const Proprinter&) = delete;

    // A byte from the port. False: not taken, the PCL parser gets it.
    bool write(uint8_t byte);
    // A text byte from the PCL parser. False: PCL prints it.
    bool text(uint8_t byte);
    // Form-feed timeout: a pending ESC E is the end of a PCL job, a reset.
    void flush();
    // ESC E, UEL, nInit: back to the power-on Proprinter state, speaking PCL.
    void reset();
    // nInit: drop a partial sequence.
    void abandon();

private:
    enum class State {
        Ground,
        Escape,          // after ESC
        Parameters,      // collecting a command's parameter bytes
        EscE,            // ESC E while speaking Proprinter: emphasis or PCL reset?
        EscEEscape,      // ESC E ESC
    };

    struct Settings {
        bool active = false;          // the stream speaks Proprinter
        int symbol_set = kPc8;        // code page 437
        bool set2 = false;            // ESC 6: 0x80..0x9F (and some below 0x20) print
        double cpi = 10;              // DC2 10, ESC : 12
        bool condensed = false;       // SI
        bool wide = false;            // ESC W, ESC [ @
        bool line_wide = false;       // SO: for the rest of the line
        bool high = false;            // ESC [ @
        bool double_feed = false;     // ESC [ @: line feeds twice the spacing
        bool emphasized = false;      // ESC E / F
        bool double_strike = false;   // ESC G / H
        bool auto_line_feed = false;  // ESC 5
        double text_spacing = 50;     // ESC A, dots; ESC 2 selects it
        double form_length = 0;       // ESC C, dots; 0 = the sheet
        double form_top = -1;         // where ESC C was given; forms repeat from it
        std::vector<int> tabs = default_tabs();  // columns, from 1
        std::vector<int> vertical_tabs;          // lines, from 1
    };

    static std::vector<int> default_tabs();

    bool escape(uint8_t byte);
    void begin(uint8_t command);
    bool parameter(uint8_t byte);
    void execute();
    void bracket(uint8_t command, const uint8_t* data, size_t size);
    void forward(uint8_t byte);  // ESC byte, to the PCL parser
    void emphasize();
    void ignored(const char* what);

    void control(uint8_t byte);
    void print(uint8_t code);
    void graphics(int dpi);
    void apply_pitch();
    double column() const;  // a single-width character, dots
    void new_line();        // CR, LF, FF, VT: SO ends
    void line_feed(double distance);
    void skip_perforation(int lines);
    void set_code_page(int code_page);

    Printer& printer_;
    Settings settings_;
    State state_ = State::Ground;
    uint8_t command_ = 0;
    std::vector<uint8_t> parameters_;
    size_t needed_ = 0;      // parameter bytes the command takes, as far as known yet
    size_t print_all_ = 0;   // ESC \: bytes still to print as characters
};

}  // namespace pcl
