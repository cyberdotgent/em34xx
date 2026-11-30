// SPDX-License-Identifier: GPL-3.0-or-later
// PCL symbol sets: character codes to Unicode.
#pragma once

#include <cstdint>

namespace pcl {

// A symbol set's PCL code: its value times 32 plus its letter minus 64,
// as in ESC ( 8 U.
constexpr int symbol_set_code(int value, char letter) { return value * 32 + (letter - 64); }

constexpr int kAscii = symbol_set_code(0, 'U');
constexpr int kRoman8 = symbol_set_code(8, 'U');
constexpr int kPc8 = symbol_set_code(10, 'U');
constexpr int kPc850 = symbol_set_code(12, 'U');
constexpr int kLatin1 = symbol_set_code(0, 'N');

bool symbol_set_supported(int code);

// The character `code` stands for in symbol set `set` (Roman-8 for a set
// not supported), or 0 where the set has none. Codes below 32 are only
// characters in PC-8 and PC-850, and print only as transparent data.
char32_t to_unicode(int set, uint8_t code);

}  // namespace pcl
