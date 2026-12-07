// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string_view>

namespace em34xx {

constexpr int kClipboardPasteIntervalMs = 40;
constexpr std::size_t kClipboardPasteMaxChars = 4096;
constexpr char kClipboardPasteError[] = "Paste needs a single line of up to 4096 printable ASCII characters.";
constexpr char kClipboardPasteStopped[] =
    "Paste stopped: requires a US terminal keyboard that is ready to accept input. Some text may already have been typed.";

struct PasteStroke {
    uint32_t hid = 0;
    bool shift = false;
};

// US keyboard positions; no terminal function keys or control characters.
constexpr PasteStroke paste_stroke(unsigned c) {
    if (c >= 'a' && c <= 'z') return {0x04u + c - 'a', false};
    if (c >= 'A' && c <= 'Z') return {0x04u + c - 'A', true};
    if (c == 0x60 || c == '~') return {0x35, c == '~'};
    if (c < 0x20 || c > 0x7e) return {};
    constexpr std::string_view digits = "1234567890", shifted = "!@#$%^&*()";
    auto i = digits.find(char(c));
    if (i != std::string_view::npos) return {0x1eu + uint32_t(i), false};
    i = shifted.find(char(c));
    if (i != std::string_view::npos) return {0x1eu + uint32_t(i), true};
    constexpr std::string_view plain = " -=[]\\;',./", upper = " _+{}|:\"<>?";
    constexpr uint32_t keys[] = {0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x33, 0x34, 0x36, 0x37, 0x38};
    i = plain.find(char(c));
    if (i != std::string_view::npos) return {keys[i], false};
    i = upper.find(char(c));
    return i != std::string_view::npos ? PasteStroke{keys[i], true} : PasteStroke{};
}

// One queue per terminal window. Frontends own the timer and focus checks;
// validation is all-or-nothing, and every tick takes just one character.
class ClipboardPaste {
public:
    template<class Char>
    bool start(std::basic_string_view<Char> text) {
        cancel();
        while (!text.empty() && (text.back() == '\r' || text.back() == '\n'))
            text.remove_suffix(1);
        if (text.size() > kClipboardPasteMaxChars) return false;
        for (Char c : text)
            if (!paste_stroke(static_cast<unsigned>(c)).hid) return false;
        for (Char c : text)
            pending_.push_back(paste_stroke(static_cast<unsigned>(c)));
        return true;
    }

    bool empty() const { return pending_.empty(); }
    void cancel() { pending_.clear(); }
    std::optional<PasteStroke> next() {
        if (empty()) return std::nullopt;
        const auto s = pending_.front();
        pending_.pop_front();
        return s;
    }

private:
    std::deque<PasteStroke> pending_;
};

} // namespace em34xx
