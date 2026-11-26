#include "ScopesWidget.h"

#include <QComboBox>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

// Brightness of a trace point from its count: square-root scaling keeps faint detail visible without
// the dense areas washing out.
inline int traceLevel(uint32_t count, uint32_t maxCount)
{
    if (count == 0 || maxCount == 0)
        return 0;
    const double v = std::sqrt(double(count) / double(maxCount));
    return int(std::lround(std::clamp(95.0 + 160.0 * v, 0.0, 255.0))); // even a single pixel stays visible
}

const QColor kTrace(0x6c, 0xff, 0x9e);
const QColor kRed(0xff, 0x5a, 0x5a), kGreen(0x5f, 0xe0, 0x8c), kBlue(0x5a, 0x9a, 0xff);

// Plot rectangle inside the canvas, leaving room for the scale labels on the left.
QRectF plotRect(QSize size, bool square)
{
    QRectF r(34, 10, size.width() - 44, size.height() - 20);
    if (square) {
        const double side = std::min(r.width(), r.height());
        r = QRectF(r.center().x() - side / 2, r.center().y() - side / 2, side, side);
    }
    return r;
}

void drawLevelScale(QPainter& p, const QRectF& r)
{
    p.setFont(QFont("Consolas", 7));
    for (int pct = 0; pct <= 100; pct += 25) {
        const double y = r.bottom() - r.height() * pct / 100.0;
        p.setPen(QPen(QColor(255, 255, 255, pct % 50 == 0 ? 60 : 32), 1));
        p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        p.setPen(QColor(0x9a, 0x9f, 0xaa));
        p.drawText(QRectF(0, y - 7, r.left() - 4, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(pct));
    }
    // Legal broadcast range (16..235 of 255) as faint dashed lines.
    p.setPen(QPen(QColor(0xff, 0x8a, 0x5a, 90), 1, Qt::DashLine));
    for (int level : {16, 235}) {
        const double y = r.bottom() - r.height() * level / 255.0;
        p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
    }
}

void drawWaveform(QPainter& p, const cl::Waveform& w, const QRectF& area, const QColor& color)
{
    const int pw = std::max(1, int(area.width())), ph = std::max(1, int(area.height()));
    QImage img(pw, ph, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    for (int py = 0; py < ph; ++py) {
        const int level = std::clamp(int(std::lround((ph - 1 - py) * 255.0 / std::max(1, ph - 1))), 0, 255);
        auto* line = reinterpret_cast<QRgb*>(img.scanLine(py));
        for (int px = 0; px < pw; ++px) {
            const int column = std::min(w.columns - 1, px * w.columns / pw);
            const int v = traceLevel(w.at(column, level), w.maxCount);
            if (v)
                line[px] = qPremultiply(qRgba(color.red() * v / 255, color.green() * v / 255, color.blue() * v / 255, v));
        }
    }
    p.drawImage(area.topLeft(), img);
}

} // namespace

ScopesWidget::ScopesWidget(QWidget* parent) : QWidget(parent)
{
    combo_ = new QComboBox;
    combo_->addItem("Waveform");
    combo_->addItem("RGB Parade");
    combo_->addItem("Vectorscope");
    combo_->addItem("Histogram");
    combo_->setToolTip("Measurements of the picture in the viewer (the viewer's own 8-bit picture).");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 6, 8, 8);
    layout->addWidget(combo_, 0, Qt::AlignTop);
    layout->addStretch(1);
    setMinimumSize(220, 200);
    connect(combo_, &QComboBox::currentIndexChanged, this, [this](int i) { setMode(Mode(i)); });
    retry_.setSingleShot(true);
    retry_.setInterval(40);
    connect(&retry_, &QTimer::timeout, this, [this] {
        if (stale_ && isVisible()) {
            measure();
            update();
        }
    });
    sinceMeasured_.start();
}

void ScopesWidget::setMode(Mode mode)
{
    mode_ = mode;
    {
        const QSignalBlocker block(combo_);
        combo_->setCurrentIndex(int(mode));
    }
    measure();
    update();
}

void ScopesWidget::setFrame(const QImage& image)
{
    image_ = image;
    if (!isVisible())
        return; // measured when the panel is shown
    stale_ = true;
    if (sinceMeasured_.elapsed() >= 33) { // at most about 30 measurements a second
        measure();
        update();
    } else {
        retry_.start();
    }
}

void ScopesWidget::measure()
{
    stale_ = false;
    sinceMeasured_.restart();
    if (image_.isNull())
        return;
    const QImage rgba = image_.format() == QImage::Format_RGBA8888 ? image_ : image_.convertToFormat(QImage::Format_RGBA8888);
    const uint8_t* bits = rgba.constBits();
    const int w = rgba.width(), h = rgba.height(), stride = int(rgba.bytesPerLine());
    measuredFrom_ = rgba.size();
    switch (mode_) {
    case Mode::Waveform:
        wave_[0] = cl::computeWaveform(bits, w, h, stride, cl::ScopeChannel::Luma, std::min(w, 720));
        break;
    case Mode::Parade:
        wave_[0] = cl::computeWaveform(bits, w, h, stride, cl::ScopeChannel::Red, std::min(w, 360));
        wave_[1] = cl::computeWaveform(bits, w, h, stride, cl::ScopeChannel::Green, std::min(w, 360));
        wave_[2] = cl::computeWaveform(bits, w, h, stride, cl::ScopeChannel::Blue, std::min(w, 360));
        break;
    case Mode::Vectorscope:
        vector_ = cl::computeVectorscope(bits, w, h, stride, 256);
        break;
    case Mode::Histogram:
        hist_ = cl::computeHistogram(bits, w, h, stride);
        break;
    }
}

QImage ScopesWidget::render(QSize size) const
{
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(QColor(0x14, 0x15, 0x18));
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);

    if (image_.isNull() || measuredFrom_.isEmpty()) {
        p.setPen(QColor(0x6e, 0x73, 0x7d));
        p.drawText(QRect(QPoint(0, 0), size), Qt::AlignCenter, "No picture yet");
        return out;
    }

    switch (mode_) {
    case Mode::Waveform: {
        const QRectF r = plotRect(size, false);
        drawLevelScale(p, r);
        drawWaveform(p, wave_[0], r, kTrace);
        break;
    }
    case Mode::Parade: {
        const QRectF r = plotRect(size, false);
        drawLevelScale(p, r);
        const double third = r.width() / 3.0;
        const QColor colors[3] = {kRed, kGreen, kBlue};
        for (int c = 0; c < 3; ++c) {
            const QRectF part(r.left() + c * third + 1, r.top(), third - 2, r.height());
            drawWaveform(p, wave_[c], part, colors[c]);
        }
        break;
    }
    case Mode::Vectorscope: {
        const QRectF r = plotRect(size, true);
        const int n = vector_.size;
        // One pixel per bin, each lit bin spilling a little into its neighbours so a single colour shows
        // as a small soft dot; the picture is then scaled smoothly to the panel.
        QImage bins(n, n, QImage::Format_ARGB32_Premultiplied);
        bins.fill(Qt::transparent);
        std::vector<uint8_t> level(size_t(n) * size_t(n), 0);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const int v = traceLevel(vector_.counts[size_t(y) * size_t(n) + size_t(x)], vector_.maxCount);
                if (!v)
                    continue;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int xx = x + dx, yy = y + dy;
                        if (xx < 0 || yy < 0 || xx >= n || yy >= n)
                            continue;
                        const int spill = (dx || dy) ? v * 55 / 100 : v;
                        uint8_t& cell = level[size_t(yy) * size_t(n) + size_t(xx)];
                        cell = uint8_t(std::max<int>(cell, spill));
                    }
            }
        for (int y = 0; y < n; ++y) {
            auto* line = reinterpret_cast<QRgb*>(bins.scanLine(y));
            for (int x = 0; x < n; ++x) {
                const int v = level[size_t(y) * size_t(n) + size_t(x)];
                if (v)
                    line[x] = qPremultiply(qRgba(kTrace.red() * v / 255, kTrace.green() * v / 255, kTrace.blue() * v / 255, v));
            }
        }
        const int s = std::max(1, int(r.width()));
        QImage img(s, s, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        {
            QPainter ip(&img);
            ip.setRenderHint(QPainter::SmoothPixmapTransform);
            ip.drawImage(QRectF(0, 0, s, s), bins);
        }
        // Graticule under the trace would be hidden by it, so draw it first on a copy.
        QImage base(size, QImage::Format_ARGB32_Premultiplied);
        base.fill(QColor(0x14, 0x15, 0x18));
        QPainter g(&base);
        g.setRenderHint(QPainter::Antialiasing);
        const QPointF c = r.center();
        g.setPen(QPen(QColor(255, 255, 255, 40), 1));
        for (double radius : {0.125, 0.25, 0.375, 0.5})
            g.drawEllipse(c, r.width() * radius, r.height() * radius);
        g.drawLine(QPointF(r.left(), c.y()), QPointF(r.right(), c.y()));
        g.drawLine(QPointF(c.x(), r.top()), QPointF(c.x(), r.bottom()));
        // Skin-tone line (123 degrees on a vectorscope with red at the upper left).
        g.setPen(QPen(QColor(0xff, 0xc0, 0x8a, 150), 1, Qt::DashLine));
        const double a = 123.0 * 3.14159265358979 / 180.0;
        g.drawLine(c, QPointF(c.x() + std::cos(a) * r.width() * 0.5, c.y() - std::sin(a) * r.height() * 0.5));
        // 75 % colour-bar targets, placed by the same function that places the measurements.
        struct Target {
            const char* label;
            double r, g, b;
        };
        const Target targets[] = {{"R", 1, 0, 0}, {"Yl", 1, 1, 0}, {"G", 0, 1, 0}, {"Cy", 0, 1, 1}, {"B", 0, 0, 1}, {"Mg", 1, 0, 1}};
        g.setFont(QFont("Consolas", 7));
        for (const Target& t : targets) {
            double fx, fy;
            cl::vectorscopePosition(0.75 * t.r, 0.75 * t.g, 0.75 * t.b, fx, fy);
            const QPointF pt(r.left() + fx * r.width(), r.top() + fy * r.height());
            g.setPen(QPen(QColor(255, 255, 255, 120), 1));
            g.setBrush(Qt::NoBrush);
            g.drawRect(QRectF(pt.x() - 6, pt.y() - 6, 12, 12));
            g.setPen(QColor(0xbb, 0xbf, 0xc8));
            g.drawText(QRectF(pt.x() - 14, pt.y() - 22, 28, 12), Qt::AlignCenter, t.label);
        }
        g.end();
        p.end();
        QPainter q(&out);
        q.drawImage(0, 0, base);
        q.drawImage(r.topLeft(), img);
        return out;
    }
    case Mode::Histogram: {
        const QRectF r = plotRect(size, false);
        p.setPen(QPen(QColor(255, 255, 255, 40), 1));
        for (int i = 0; i <= 4; ++i) {
            const double x = r.left() + r.width() * i / 4.0;
            p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        }
        p.drawRect(r);
        p.setCompositionMode(QPainter::CompositionMode_Plus);
        const QColor colors[3] = {QColor(0xb4, 0x30, 0x30), QColor(0x30, 0xa0, 0x58), QColor(0x30, 0x58, 0xc8)};
        for (int c = 0; c < 3; ++c) {
            QPainterPath path;
            path.moveTo(r.left(), r.bottom());
            for (int level = 0; level < 256; ++level) {
                const double v = hist_.maxCount ? std::sqrt(double(hist_.bins[c][level]) / double(hist_.maxCount)) : 0.0;
                path.lineTo(r.left() + r.width() * (level + 0.5) / 256.0, r.bottom() - v * (r.height() - 2));
            }
            path.lineTo(r.right(), r.bottom());
            path.closeSubpath();
            p.setPen(Qt::NoPen);
            p.setBrush(colors[c]);
            p.drawPath(path);
        }
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        p.setPen(QPen(QColor(255, 255, 255, 200), 1.2));
        p.setBrush(Qt::NoBrush);
        QPainterPath luma;
        for (int level = 0; level < 256; ++level) {
            const double v = hist_.maxCount ? std::sqrt(double(hist_.bins[3][level]) / double(hist_.maxCount)) : 0.0;
            const QPointF pt(r.left() + r.width() * (level + 0.5) / 256.0, r.bottom() - v * (r.height() - 2));
            level == 0 ? luma.moveTo(pt) : luma.lineTo(pt);
        }
        p.drawPath(luma);
        p.setFont(QFont("Consolas", 7));
        p.setPen(QColor(0x9a, 0x9f, 0xaa));
        for (int i = 0; i <= 4; ++i)
            p.drawText(QRectF(r.left() + r.width() * i / 4.0 - 14, r.bottom() + 1, 28, 10), Qt::AlignCenter, QString::number(i * 25));
        break;
    }
    }
    return out;
}

void ScopesWidget::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    // The combo box sits at the top; the scope takes the rest.
    const int top = combo_->geometry().bottom() + 6;
    const QImage scope = render(QSize(width(), std::max(60, height() - top)));
    p.drawImage(0, top, scope);
}
