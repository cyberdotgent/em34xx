// SPDX-License-Identifier: GPL-3.0-or-later
// PCL 5 byte-stream tokenizer: splits printer input into text bytes and
// escape sequences, whatever the chunking of the input.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pcl {

// One PCL command. A parameterised sequence such as ESC & l 66 p 2 A yields
// two commands ('&', 'l', 'P', 66) and ('&', 'l', 'A', 2); a two-character
// sequence such as ESC E yields (0, 0, 'E').
struct Command {
    char parameterised = 0;  // '&', '*', '(', ')', '%', ...; 0 for two-character sequences
    char group = 0;          // 'l', 's', 'b', ...; 0 when the sequence has none (ESC ( 8 U)
    char letter = 0;         // terminator in upper case, or the second character of ESC x
    double value = 0;        // 0 when the value field is empty
    bool sign = false;       // the value had an explicit + or - (relative positioning)
    const uint8_t* data = nullptr;  // binary payload of data commands (ESC * b # W ...)
    size_t data_size = 0;

    int ivalue() const { return static_cast<int>(value); }
};

// Feeds bytes one at a time; calls the sink for each text byte and each
// complete command. Data commands (terminator W, and ESC & p # X) take the
// next `value` bytes as their payload, also inside combined sequences.
class Parser {
public:
    class Sink {
    public:
        virtual ~Sink() = default;
        virtual void text(uint8_t byte) = 0;
        virtual void command(const Command& command) = 0;
        virtual void diagnostic(const std::string& message) = 0;
    };

    // Pcl: normal. DisplayFunctions (ESC Y): every byte is text, ESC Z
    // included, which then returns to Pcl. HpGl2 (ESC % # B): bytes other
    // than escape sequences are dropped; escape sequences are still parsed.
    enum class Mode { Pcl, DisplayFunctions, HpGl2 };

    explicit Parser(Sink& sink) : sink_(sink) {}

    void write(uint8_t byte);
    void reset();  // drop any partial sequence, back to Mode::Pcl

    Mode mode() const { return mode_; }
    void set_mode(Mode mode) { mode_ = mode; }
    // True while inside an escape sequence or its payload.
    bool in_sequence() const { return state_ != State::Ground; }

private:
    enum class State { Ground, Escape, Parameterised, Data };

    void parameter_byte(uint8_t byte);
    void finish_value(char letter, bool more);
    void abandon(uint8_t byte);
    void clear_value();

    Sink& sink_;
    Mode mode_ = Mode::Pcl;
    State state_ = State::Ground;
    bool display_escape_ = false;  // DisplayFunctions: previous byte was ESC

    char parameterised_ = 0;
    char group_ = 0;
    bool first_parameter_byte_ = false;
    // Value field being read
    bool negative_ = false;
    bool sign_ = false;
    bool digits_ = false;
    bool fraction_ = false;
    double value_ = 0;
    double scale_ = 1;
    // Data command waiting for its payload
    Command pending_;
    bool continues_ = false;  // the data command was lower case: more parameters follow
    size_t data_left_ = 0;
    std::vector<uint8_t> data_;
};

}  // namespace pcl
