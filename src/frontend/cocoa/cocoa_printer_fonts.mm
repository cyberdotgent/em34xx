// SPDX-License-Identifier: GPL-3.0-or-later
#include "frontend/cocoa/cocoa_printer_fonts.h"

#include "tray/host_fonts.hpp"
#include "util/log.hpp"

#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>

#include <cmath>
#include <vector>

namespace em34xx::cocoa {

namespace {

std::string utf8(CFStringRef s) {
    if (!s) return {};
    const CFIndex len = CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1;
    std::string out(size_t(len), '\0');
    if (!CFStringGetCString(s, out.data(), len, kCFStringEncodingUTF8)) return {};
    out.resize(std::char_traits<char>::length(out.c_str()));
    return out;
}

// The glyph for `cp`, 0 when the face has none.
CGGlyph glyph_for(CTFontRef font, char32_t cp) {
    UniChar chars[2];
    CFIndex n = 1;
    if (cp > 0xFFFF) {
        if (cp > 0x10FFFF) return 0;
        const char32_t v = cp - 0x10000;
        chars[0] = UniChar(0xD800 + (v >> 10));
        chars[1] = UniChar(0xDC00 + (v & 0x3FF));
        n = 2;
    } else {
        chars[0] = UniChar(cp);
    }
    CGGlyph glyphs[2] = {0, 0};
    if (!CTFontGetGlyphsForCharacters(font, chars, glyphs, n)) return 0;
    return glyphs[0];
}

class CoreTextPrinterFont : public pcl::Font {
public:
    // Takes ownership of `font`. `sx`: horizontal scale (narrowing).
    CoreTextPrinterFont(CTFontRef font, double sx) : font_(font), sx_(sx) {}
    ~CoreTextPrinterFont() override { CFRelease(font_); }

    bool glyph(char32_t cp, pcl::Glyph& out) override {
        CGGlyph g = glyph_for(font_, cp);
        if (g == 0) return false;
        CGSize adv = CGSizeZero;
        CTFontGetAdvancesForGlyphs(font_, kCTFontOrientationHorizontal, &g, &adv, 1);
        out.advance = adv.width * sx_;
        const CGRect box = CTFontGetBoundingRectsForGlyphs(font_, kCTFontOrientationHorizontal, &g, nullptr, 1);
        if (CGRectIsEmpty(box) || CGRectIsNull(box)) {   // a space
            out.width = out.height = 0;
            out.coverage.clear();
            return true;
        }
        // The bitmap: the glyph's box (y up from the base line), narrowed,
        // with a dot of margin for anti-aliasing.
        const int x0 = int(std::floor(CGRectGetMinX(box) * sx_)) - 1;
        const int x1 = int(std::ceil(CGRectGetMaxX(box) * sx_)) + 1;
        const int y0 = int(std::floor(CGRectGetMinY(box))) - 1;
        const int y1 = int(std::ceil(CGRectGetMaxY(box))) + 1;
        const int w = x1 - x0, h = y1 - y0;
        if (w <= 0 || h <= 0) return false;
        std::vector<uint8_t> bits(size_t(w) * h, 0);
        CGColorSpaceRef grey = CGColorSpaceCreateDeviceGray();
        CGContextRef ctx = CGBitmapContextCreate(bits.data(), size_t(w), size_t(h), 8, size_t(w), grey,
                                                 CGBitmapInfo(kCGImageAlphaNone));
        CGColorSpaceRelease(grey);
        if (!ctx) return false;
        CGContextSetShouldAntialias(ctx, true);
        CGContextSetShouldSmoothFonts(ctx, false);
        CGContextSetGrayFillColor(ctx, 1.0, 1.0);   // ink = coverage 255 on a 0 background
        CGContextTranslateCTM(ctx, -x0, -y0);
        CGContextScaleCTM(ctx, sx_, 1.0);
        const CGPoint origin = CGPointZero;
        CTFontDrawGlyphs(font_, &g, &origin, 1, ctx);
        CGContextFlush(ctx);
        CGContextRelease(ctx);
        // A bitmap context's memory holds the top row first.
        out.left = x0;
        out.top = y1;
        out.width = w;
        out.height = h;
        out.coverage = std::move(bits);
        return true;
    }

private:
    CTFontRef font_;
    double sx_;
};

} // namespace

std::unique_ptr<pcl::Font> CocoaPrinterFonts::open(const pcl::FontRequest& r) {
    const std::string chosen = families_.family(r.typeface, FontPlatform::MacOS);
    const char* family = chosen.c_str();
    const double pixels = r.height * r.dpi / 72.0;   // one point of the font = one dot
    CFStringRef name = CFStringCreateWithCString(kCFAllocatorDefault, family, kCFStringEncodingUTF8);
    if (!name) return nullptr;
    CTFontRef font = CTFontCreateWithName(name, pixels, nullptr);
    if (!font) {
        CFRelease(name);
        return nullptr;
    }
    CTFontSymbolicTraits traits = 0;
    if (r.weight >= 3) traits |= kCTFontTraitBold;
    if (r.italic) traits |= kCTFontTraitItalic;
    if (traits) {
        // The family's bold / italic face; the upright one when it has none.
        if (CTFontRef styled = CTFontCreateCopyWithSymbolicTraits(font, 0, nullptr, traits, traits)) {
            CFRelease(font);
            font = styled;
        }
    }
    CFStringRef got = CTFontCopyFamilyName(font);
    if (!got || CFStringCompare(got, name, kCFCompareCaseInsensitive) != kCFCompareEqualTo)
        warn_once(family, utf8(got), r.typeface);
    if (got) CFRelease(got);
    CFRelease(name);
    // A fixed-pitch face wider than the pitch (Line Printer's 16.67
    // characters an inch) is narrowed to it; never widened.
    double sx = 1;
    const double target = r.proportional || r.pitch <= 0 ? 0 : r.dpi / r.pitch;
    if (target > 0) {
        CGGlyph m = glyph_for(font, U'M');
        CGSize adv = CGSizeZero;
        if (m) CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, &m, &adv, 1);
        if (adv.width > target * 1.01) sx = target / adv.width;
    }
    return std::make_unique<CoreTextPrinterFont>(font, sx);
}

void CocoaPrinterFonts::warn_once(const std::string& wanted, const std::string& got, uint16_t typeface) {
    std::lock_guard<std::mutex> g(mu_);
    if (!warned_.insert(wanted).second) return;
    LOG_WARN("printer", "the printer's %s font is drawn with \"%s\", which is not installed; macOS uses \"%s\" "
                        "instead",
             laserjet_font_name(typeface), wanted.c_str(), got.empty() ? "another font" : got.c_str());
}

} // namespace em34xx::cocoa
