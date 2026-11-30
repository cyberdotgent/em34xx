// SPDX-License-Identifier: GPL-3.0-or-later
// FALLBACK ONLY: a small monospace stroke font drawn for this library, used
// when no host font provider is given or it has no face. Not a LaserJet
// face; it covers printable ASCII and draws a box for everything else. Its
// output is exact and the same everywhere, which the tests rely on.
#pragma once

#include "font.hpp"

namespace pcl {

class FallbackFontProvider : public FontProvider {
public:
    // Any request: a stroke face at the requested size, weight and slant.
    // Every character is fixed width: 1/pitch inch, or 0.6 em when
    // proportional was asked for.
    std::unique_ptr<Font> open(const FontRequest& request) override;
};

}  // namespace pcl
