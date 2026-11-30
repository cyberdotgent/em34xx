// SPDX-License-Identifier: GPL-3.0-or-later
#include "parser.hpp"

#include <algorithm>

namespace pcl {

namespace {

constexpr uint8_t ESC = 0x1B;

bool is_parameterised(uint8_t b) { return b >= 33 && b <= 47; }
bool is_lower(uint8_t b) { return b >= 96 && b <= 126; }
bool is_upper(uint8_t b) { return b >= 64 && b <= 94; }

// Data commands carry their byte count in the value field.
bool is_data_command(char parameterised, char group, char letter) {
    return letter == 'W' || (parameterised == '&' && group == 'p' && letter == 'X');
}

}  // namespace

void Parser::reset() {
    state_ = State::Ground;
    mode_ = Mode::Pcl;
    display_escape_ = false;
    data_.clear();
}

void Parser::write(uint8_t byte) {
    switch (state_) {
    case State::Ground:
        if (mode_ == Mode::DisplayFunctions) {
            const bool leave = display_escape_ && byte == 'Z';
            display_escape_ = byte == ESC;
            if (leave)
                mode_ = Mode::Pcl;
            sink_.text(byte);
        } else if (byte == ESC) {
            state_ = State::Escape;
        } else if (mode_ == Mode::Pcl) {
            sink_.text(byte);
        }
        return;
    case State::Escape:
        if (is_parameterised(byte)) {
            parameterised_ = static_cast<char>(byte);
            group_ = 0;
            first_parameter_byte_ = true;
            clear_value();
            state_ = State::Parameterised;
        } else if (byte >= 48 && byte <= 126) {
            state_ = State::Ground;
            Command c;
            c.letter = static_cast<char>(byte);
            sink_.command(c);
        } else if (byte != ESC) {
            abandon(byte);
        }
        return;
    case State::Parameterised:
        parameter_byte(byte);
        return;
    case State::Data:
        data_.push_back(byte);
        if (--data_left_ == 0) {
            state_ = continues_ ? State::Parameterised : State::Ground;
            pending_.data = data_.data();
            pending_.data_size = data_.size();
            sink_.command(pending_);
        }
        return;
    }
}

void Parser::parameter_byte(uint8_t byte) {
    const bool first = first_parameter_byte_;
    first_parameter_byte_ = false;
    if (first && is_lower(byte)) {
        group_ = static_cast<char>(byte);
    } else if (byte >= '0' && byte <= '9') {
        digits_ = true;
        if (fraction_) {
            scale_ /= 10;
            value_ += (byte - '0') * scale_;
        } else {
            value_ = std::min(value_ * 10 + (byte - '0'), 99999.0);
        }
    } else if ((byte == '+' || byte == '-') && !digits_ && !sign_ && !fraction_) {
        sign_ = true;
        negative_ = byte == '-';
    } else if (byte == '.' && !fraction_) {
        fraction_ = true;
    } else if (is_upper(byte)) {
        finish_value(static_cast<char>(byte), false);
    } else if (is_lower(byte)) {
        finish_value(static_cast<char>(byte - 32), true);
    } else {
        abandon(byte);
    }
}

void Parser::finish_value(char letter, bool more) {
    Command c;
    c.parameterised = parameterised_;
    c.group = group_;
    c.letter = letter;
    c.value = std::min(value_, 32767.9999) * (negative_ ? -1 : 1);
    c.sign = sign_;
    clear_value();
    if (is_data_command(parameterised_, group_, letter) && c.value >= 1) {
        pending_ = c;
        continues_ = more;
        data_.clear();
        data_left_ = static_cast<size_t>(c.value);
        state_ = State::Data;
        return;
    }
    state_ = more ? State::Parameterised : State::Ground;
    sink_.command(c);
}

void Parser::abandon(uint8_t byte) {
    sink_.diagnostic("malformed escape sequence abandoned at byte " + std::to_string(byte));
    state_ = State::Ground;
    write(byte);
}

void Parser::clear_value() {
    negative_ = sign_ = digits_ = fraction_ = false;
    value_ = 0;
    scale_ = 1;
}

}  // namespace pcl
