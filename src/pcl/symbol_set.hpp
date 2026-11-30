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
// IBM PC code pages 860 (Portuguese), 863 (Canadian French) and 865
// (Nordic), which the Proprinter selects with ESC [ T (proprinter.hpp).
// Their codes lie above any PCL ESC ( # x code.
constexpr int kPc860 = 1 << 21 | 860;
constexpr int kPc863 = 1 << 21 | 863;
constexpr int kPc865 = 1 << 21 | 865;

bool symbol_set_supported(int code);

// The character `code` stands for in symbol set `set` (Roman-8 for a set
// not supported), or 0 where the set has none. Codes below 32 are only
// characters in the PC sets (PC-8, PC-850, 860, 863, 865), and print only
// as transparent data.
char32_t to_unicode(int set, uint8_t code);

}  // namespace pcl
