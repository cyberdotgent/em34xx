// SPDX-License-Identifier: GPL-3.0-or-later
#include "frontend/win32/win32_printer_fonts.hpp"

#include "frontend/win32/win32_util.hpp"
#include "tray/host_fonts.hpp"
#include "util/log.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <vector>

namespace em34xx::win32 {

namespace {

// Identity transform for GetGlyphOutline.
const MAT2 kIdentity = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};

LOGFONTW logfont(const pcl::FontRequest& r, const std::wstring& family, double pixels, LONG width) {
    LOGFONTW lf{};
    lf.lfHeight = -LONG(std::lround(pixels));   // negative: the em size, not the cell
    lf.lfWidth = width;
    lf.lfWeight = r.weight >= 3 ? FW_BOLD : r.weight <= -3 ? FW_LIGHT : FW_NORMAL;
    lf.lfItalic = r.italic ? TRUE : FALSE;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfOutPrecision = OUT_OUTLINE_PRECIS;     // an outline face, never a bitmap one
    lf.lfClipPrecision = CLIP_DEFAULT_PRECIS;
    lf.lfQuality = ANTIALIASED_QUALITY;
    lf.lfPitchAndFamily = BYTE(r.typeface == pcl::kCgTimes   ? VARIABLE_PITCH | FF_ROMAN
                               : r.typeface == pcl::kUnivers ? VARIABLE_PITCH | FF_SWISS
                                                             : FIXED_PITCH | FF_MODERN);
    lstrcpynW(lf.lfFaceName, family.c_str(), LF_FACESIZE);
    return lf;
}

bool same_name(const std::wstring& a, const std::wstring& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](wchar_t x, wchar_t y) {
               return std::towlower(x) == std::towlower(y);
           });
}

class GdiPrinterFont : public pcl::Font {
public:
    GdiPrinterFont(HDC dc, HFONT font) : dc_(dc), font_(font) { old_ = SelectObject(dc_, font_); }
    ~GdiPrinterFont() override {
        SelectObject(dc_, old_);
        DeleteObject(font_);
        DeleteDC(dc_);
    }

    bool glyph(char32_t cp, pcl::Glyph& out) override {
        if (cp > 0xFFFF) return false;   // outside the BMP: no LaserJet III symbol set has one
        std::lock_guard<std::mutex> g(mu_);
        const WCHAR ch = WCHAR(cp);
        WORD index = 0;
        if (GetGlyphIndicesW(dc_, &ch, 1, &index, GGI_MARK_NONEXISTING_GLYPHS) == GDI_ERROR || index == 0xFFFF)
            return false;
        GLYPHMETRICS gm{};
        const UINT format = GGO_GRAY8_BITMAP | GGO_GLYPH_INDEX;
        const DWORD size = GetGlyphOutlineW(dc_, index, format, &gm, 0, nullptr, &kIdentity);
        if (size == GDI_ERROR) return false;
        out.advance = gm.gmCellIncX;
        if (size == 0 || gm.gmBlackBoxX == 0 || gm.gmBlackBoxY == 0) {   // a space
            out.width = out.height = 0;
            out.coverage.clear();
            return true;
        }
        std::vector<BYTE> bits(size);
        if (GetGlyphOutlineW(dc_, index, format, &gm, size, bits.data(), &kIdentity) == GDI_ERROR) return false;
        // GGO_GRAY8_BITMAP: 0..64 per pixel, rows top down, each DWORD aligned.
        const int w = int(gm.gmBlackBoxX), h = int(gm.gmBlackBoxY);
        const size_t pitch = (size_t(w) + 3) & ~size_t(3);
        out.left = gm.gmptGlyphOrigin.x;
        out.top = gm.gmptGlyphOrigin.y;
        out.width = w;
        out.height = h;
        out.coverage.resize(size_t(w) * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t at = size_t(y) * pitch + size_t(x);
                const unsigned v = at < bits.size() ? bits[at] : 0;
                out.coverage[size_t(y) * w + x] = uint8_t(std::min(255u, v * 255u / 64u));
            }
        return true;
    }

private:
    std::mutex mu_;
    HDC dc_;
    HFONT font_;
    HGDIOBJ old_ = nullptr;
};

} // namespace

std::unique_ptr<pcl::Font> Win32PrinterFonts::open(const pcl::FontRequest& r) {
    const std::string family = families_.family(r.typeface, FontPlatform::Windows);
    const std::wstring wfamily = widen(family);
    const double pixels = r.height * r.dpi / 72.0;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return nullptr;
    LOGFONTW lf = logfont(r, wfamily, pixels, 0);
    HFONT font = CreateFontIndirectW(&lf);
    if (!font) {
        DeleteDC(dc);
        return nullptr;
    }
    HGDIOBJ old = SelectObject(dc, font);
    // A fixed-pitch face wider than the pitch (Line Printer's 16.67
    // characters an inch) is narrowed to it; never widened.
    const double target = r.proportional || r.pitch <= 0 ? 0 : r.dpi / r.pitch;
    INT natural = 0;
    if (target > 0 && GetCharWidth32W(dc, L'M', L'M', &natural) && natural > target * 1.01) {
        TEXTMETRICW tm{};
        GetTextMetricsW(dc, &tm);
        // lfWidth is the average character width; scale it as the advance.
        const LONG width = std::max<LONG>(1, LONG(std::lround(tm.tmAveCharWidth * target / natural)));
        SelectObject(dc, old);
        DeleteObject(font);
        lf = logfont(r, wfamily, pixels, width);
        font = CreateFontIndirectW(&lf);
        if (!font) {
            DeleteDC(dc);
            return nullptr;
        }
        old = SelectObject(dc, font);
    }
    WCHAR face[LF_FACESIZE] = {};
    GetTextFaceW(dc, LF_FACESIZE, face);
    if (!same_name(face, wfamily)) warn_once(family, narrow(face), r.typeface);
    SelectObject(dc, old);
    return std::make_unique<GdiPrinterFont>(dc, font);
}

void Win32PrinterFonts::warn_once(const std::string& wanted, const std::string& got, uint16_t typeface) {
    std::lock_guard<std::mutex> g(mu_);
    if (!warned_.insert(wanted).second) return;
    LOG_WARN("printer", "the printer's %s font is drawn with \"%s\", which is not installed; Windows uses \"%s\" "
                        "instead",
             laserjet_font_name(typeface), wanted.c_str(), got.c_str());
}

} // namespace em34xx::win32
