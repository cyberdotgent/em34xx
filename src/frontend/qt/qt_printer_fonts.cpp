// SPDX-License-Identifier: GPL-3.0-or-later
#include "frontend/qt/qt_printer_fonts.hpp"

#include "frontend/qt/qt_util.hpp"
#include "tray/host_fonts.hpp"

#include <QFont>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QRawFont>
#include <QString>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace em34xx::qt {

namespace {

class QtPrinterFont : public pcl::Font {
public:
    QtPrinterFont(QRawFont raw, double pixels, double target_advance) : raw_(std::move(raw)) {
        raw_.setPixelSize(pixels);
        // A fixed-pitch face wider than the pitch (Line Printer's 16.67
        // characters an inch) is narrowed to it; never widened.
        if (target_advance > 0) {
            const QList<quint32> idx = raw_.glyphIndexesForString(QStringLiteral("M"));
            const QList<QPointF> adv = idx.isEmpty() ? QList<QPointF>() : raw_.advancesForGlyphIndexes(idx);
            const double natural = adv.isEmpty() ? 0 : adv[0].x();
            if (natural > target_advance * 1.01) sx_ = target_advance / natural;
        }
    }

    bool glyph(char32_t cp, pcl::Glyph& out) override {
        const char32_t one[1] = {cp};
        const QList<quint32> idx = raw_.glyphIndexesForString(QString::fromUcs4(one, 1));
        if (idx.isEmpty() || idx[0] == 0) return false;
        const QList<QPointF> adv = raw_.advancesForGlyphIndexes(idx);
        out.advance = adv.isEmpty() ? 0 : adv[0].x() * sx_;
        QPainterPath path = raw_.pathForGlyph(idx[0]);   // origin on the base line, y down
        if (path.isEmpty()) {   // a space
            out.width = out.height = 0;
            out.coverage.clear();
            return true;
        }
        path = QTransform::fromScale(sx_, 1).map(path);
        const QRectF box = path.boundingRect();
        const int x0 = int(std::floor(box.left())), y0 = int(std::floor(box.top()));
        const int w = int(std::ceil(box.right())) - x0 + 1, h = int(std::ceil(box.bottom())) - y0 + 1;
        QImage img(w, h, QImage::Format_Grayscale8);
        img.fill(0);
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.translate(-x0, -y0);
            p.fillPath(path, Qt::white);
        }
        out.left = x0;
        out.top = -y0;
        out.width = w;
        out.height = h;
        out.coverage.resize(size_t(w) * h);
        for (int y = 0; y < h; ++y) std::copy_n(img.constScanLine(y), w, out.coverage.data() + size_t(y) * w);
        return true;
    }

private:
    QRawFont raw_;
    double sx_ = 1;
};

} // namespace

std::unique_ptr<pcl::Font> QtPrinterFonts::open(const pcl::FontRequest& r) {
    const QString family = QString::fromStdString(families_.family(r.typeface, this_font_platform()));
    QFont f(family);
    f.setStyleHint(r.typeface == pcl::kCgTimes   ? QFont::Serif
                   : r.typeface == pcl::kUnivers ? QFont::SansSerif
                                                 : QFont::Monospace);
    f.setItalic(r.italic);
    f.setWeight(r.weight >= 3 ? QFont::Bold : r.weight <= -3 ? QFont::Light : QFont::Normal);
    f.setPixelSize(100);   // only to pick the face; QRawFont scales freely
    QRawFont raw = QRawFont::fromFont(f);
    if (!raw.isValid()) {
        warn_once(us(family), "the printer's built-in fallback", r.typeface);
        return nullptr;
    }
    if (raw.familyName().compare(family, Qt::CaseInsensitive) != 0)
        warn_once(us(family), us(raw.familyName()), r.typeface);
    const double pixels = r.height * r.dpi / 72.0;
    const double advance = r.proportional || r.pitch <= 0 ? 0 : r.dpi / r.pitch;
    return std::make_unique<QtPrinterFont>(std::move(raw), pixels, advance);
}

void QtPrinterFonts::warn_once(const std::string& wanted, const std::string& got, uint16_t typeface) {
    std::lock_guard<std::mutex> g(mu_);
    if (!warned_.insert(wanted).second) return;
    std::fprintf(stderr,
                 "em34xx-qt: the printer's %s font is drawn with \"%s\", which is not installed; using \"%s\" "
                 "instead. Install %s for the intended look.\n",
                 laserjet_font_name(typeface), wanted.c_str(), got.c_str(), linux_font_package(typeface));
}

} // namespace em34xx::qt
