// SPDX-License-Identifier: GPL-3.0-or-later
// Fonts come from the host at run time through a FontProvider; the library
// ships none (fallback_font.hpp is a stand-in, not a LaserJet face).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pcl {

// PCL typeface numbers of the LaserJet III's internal fonts.
constexpr uint16_t kLinePrinter = 0;
constexpr uint16_t kCourier = 3;
constexpr uint16_t kCgTimes = 4101;
constexpr uint16_t kUnivers = 4148;
// HP-GL/2's default label font, the Stick font: drawn by the fallback
// stroke font, never asked of the provider.
constexpr uint16_t kStick = 48;

// Host font families to try, in order, for a LaserJet III typeface; the
// last entry is a generic family name ("monospace", "serif", "sans-serif").
const std::vector<std::string>& host_families(uint16_t typeface);

// A face the printer has already resolved to one of the LaserJet III's
// internal fonts (docs/pcl.md, "Font selection").
struct FontRequest {
    uint16_t typeface = kCourier;            // kLinePrinter, kCourier, kCgTimes or kUnivers
    std::vector<std::string> host_families;  // host_families(typeface)
    int symbol_set = 0;     // PCL code (symbol_set.hpp); informative, glyphs are asked for by Unicode
    bool proportional = false;
    double pitch = 10;      // characters per inch of a fixed-pitch face; 0 when proportional
    double height = 12;     // points (1/72 inch), the em size
    bool italic = false;
    int weight = 0;         // PCL stroke weight, -7..7: 0 medium, 3 bold
    int dpi = 300;
};

// One rasterised character. Coverage is row-major from the top-left of the
// bitmap; the printer marks pixels with coverage >= 128.
struct Glyph {
    int left = 0;          // dots from the pen position to the bitmap's left column
    int top = 0;           // dots from the base line up to the bitmap's top row
    int width = 0;
    int height = 0;
    double advance = 0;    // dots; the printer uses it for proportional faces only
    std::vector<uint8_t> coverage;  // width * height, 0..255
};

class Font {
public:
    virtual ~Font() = default;
    // Rasterise `cp` at the request's size and resolution. False when the
    // face has no such character (the printer then leaves a blank of the
    // character's width). The printer caches results.
    virtual bool glyph(char32_t cp, Glyph& out) = 0;
};

class FontProvider {
public:
    virtual ~FontProvider() = default;
    // A face for the request, or nullptr when the host has none (the
    // printer then uses the built-in fallback). Called from the thread that
    // drives the printer; the printer keeps the face for its lifetime.
    virtual std::unique_ptr<Font> open(const FontRequest& request) = 0;
};

}  // namespace pcl
