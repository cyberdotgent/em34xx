// SPDX-License-Identifier: GPL-3.0-or-later
#include "page.hpp"

namespace pcl {

namespace {

void put16(std::ostream& out, uint32_t v) {
    out.put(static_cast<char>(v & 0xFF));
    out.put(static_cast<char>((v >> 8) & 0xFF));
}

void put32(std::ostream& out, uint32_t v) {
    put16(out, v & 0xFFFF);
    put16(out, v >> 16);
}

}  // namespace

bool write_bmp(const Page& page, std::ostream& out) {
    const uint32_t stride = (static_cast<uint32_t>(page.width) + 3) & ~3u;
    const uint32_t header = 14 + 40 + 256 * 4;
    const uint32_t image = stride * static_cast<uint32_t>(page.height);
    const uint32_t ppm = static_cast<uint32_t>(page.dpi * 10000 / 254);  // pixels per metre

    out.put('B');
    out.put('M');
    put32(out, header + image);
    put32(out, 0);
    put32(out, header);
    put32(out, 40);  // BITMAPINFOHEADER
    put32(out, static_cast<uint32_t>(page.width));
    put32(out, static_cast<uint32_t>(page.height));
    put16(out, 1);   // planes
    put16(out, 8);   // bits per pixel
    put32(out, 0);   // BI_RGB
    put32(out, image);
    put32(out, ppm);
    put32(out, ppm);
    put32(out, 256);
    put32(out, 0);
    for (uint32_t i = 0; i < 256; ++i)
        put32(out, i * 0x010101u);
    const std::vector<char> pad(stride - static_cast<uint32_t>(page.width), 0);
    for (int y = page.height - 1; y >= 0; --y) {
        out.write(reinterpret_cast<const char*>(page.pixels.data()) + static_cast<size_t>(y) * page.width,
                  page.width);
        out.write(pad.data(), static_cast<std::streamsize>(pad.size()));
    }
    return static_cast<bool>(out);
}

}  // namespace pcl
