#include "TitleRenderer.h"

#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
QColor argb(uint32_t v)
{
    return QColor::fromRgba(v);
}
} // namespace

bool rasterizeTitle(const cl::TitleStyle& st, int w, int h, double scale, double offsetX, double offsetY,
                    std::vector<uint16_t>& rgba)
{
    if (w <= 0 || h <= 0)
        return false;
    QImage img(w, h, QImage::Format_RGBA64_Premultiplied);
    img.fill(Qt::transparent);

    QFont font(QString::fromStdString(st.font));
    font.setPixelSize(std::max(1, int(std::lround(st.size * h * scale))));
    font.setBold(st.bold);
    font.setItalic(st.italic);
    font.setHintingPreference(QFont::PreferNoHinting); // same shapes at every size: viewer matches export
    font.setStyleStrategy(QFont::PreferAntialias);
    const QFontMetricsF fm(font);

    const QStringList lines = QString::fromStdString(st.text).split('\n');
    const double lineH = fm.lineSpacing();
    double blockW = 0;
    std::vector<double> widths;
    for (const QString& line : lines) {
        widths.push_back(fm.horizontalAdvance(line));
        blockW = std::max(blockW, widths.back());
    }
    const double blockH = lineH * lines.size();
    const double cx = st.x * w + offsetX, cy = st.y * h + offsetY;
    const double left = cx - blockW / 2, top = cy - blockH / 2;

    // All lines as one vector path (shaped by HarfBuzz through QTextLayout).
    QPainterPath path;
    for (int i = 0; i < lines.size(); ++i) {
        double x = left;
        if (st.align == 1)
            x = left + (blockW - widths[size_t(i)]) / 2;
        else if (st.align == 2)
            x = left + blockW - widths[size_t(i)];
        path.addText(QPointF(x, top + i * lineH + fm.ascent()), font, lines[i]);
    }

    QPainter p(&img);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const double em = font.pixelSize();
    if (st.box) {
        const double pad = em * 0.35;
        p.setPen(Qt::NoPen);
        p.setBrush(argb(st.boxColor));
        p.drawRoundedRect(QRectF(left - pad, top - pad * 0.6, blockW + 2 * pad, blockH + 1.2 * pad), em * 0.12, em * 0.12);
    }
    if (st.shadow) {
        const double d = std::max(1.0, em * 0.045);
        p.setPen(Qt::NoPen);
        p.setBrush(argb(st.shadowColor));
        p.drawPath(path.translated(d, d));
    }
    if (st.outline > 0) {
        QPen pen(argb(st.outlineColor), std::max(0.5, st.outline * em * 2), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.strokePath(path, pen);
    }
    p.fillPath(path, argb(st.color));
    p.end();

    rgba.resize(size_t(w) * size_t(h) * 4);
    for (int y = 0; y < h; ++y)
        std::memcpy(rgba.data() + size_t(y) * size_t(w) * 4, img.constScanLine(y), size_t(w) * 8);
    return true;
}
