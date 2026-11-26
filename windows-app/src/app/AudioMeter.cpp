#include "AudioMeter.h"

#include "Theme.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace {
constexpr double kFloorDb = -60;
constexpr double kFallDbPerSec = 24;  // how fast the bar drops after a peak
constexpr qint64 kHoldMs = 1500;
} // namespace

AudioMeter::AudioMeter(PeakSource source, QWidget* parent) : QWidget(parent), source_(std::move(source))
{
    setFixedWidth(64);
    setMinimumHeight(60);
    setToolTip("Audio levels (dBFS). The red lights mean a sample hit full scale (clipping) - click to reset.");
    clock_.start();
    connect(&timer_, &QTimer::timeout, this, &AudioMeter::tick);
    timer_.start(33);
}

void AudioMeter::tick()
{
    const qint64 now = clock_.elapsed();
    const double dt = std::clamp((now - lastTick_) / 1000.0, 0.0, 0.2);
    lastTick_ = now;

    const auto [l, r] = source_();
    const float peaks[2] = {l, r};
    bool changed = false;
    for (int ch = 0; ch < 2; ++ch) {
        const double db = peaks[ch] > 0 ? 20.0 * std::log10(peaks[ch]) : -90.0;
        const double fallen = level_[ch] - kFallDbPerSec * dt;
        const double next = std::max(db, fallen);
        if (std::abs(next - level_[ch]) > 0.05)
            changed = true;
        level_[ch] = std::max(next, -90.0);
        if (db >= hold_[ch]) { // new peak: hold it for a moment
            hold_[ch] = db;
            holdAt_[ch] = now;
            changed = true;
        } else if (now - holdAt_[ch] > kHoldMs && hold_[ch] > -90) { // then let it fall
            hold_[ch] = std::max(-90.0, hold_[ch] - kFallDbPerSec * dt);
            changed = true;
        }
        if (peaks[ch] >= 0.999f && !clipped_[ch]) {
            clipped_[ch] = true;
            changed = true;
        }
    }
    if (changed)
        update();
}

double AudioMeter::dbToY(double db, const QRect& bar) const
{
    const double t = std::clamp((db - kFloorDb) / -kFloorDb, 0.0, 1.0);
    return bar.bottom() - t * bar.height();
}

void AudioMeter::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::kPanel));
    const int top = 30, bottom = height() - 14;
    const QRect bars(30, top + 12, 26, bottom - top - 12);

    // Scale labels.
    QFont f("Consolas", 7);
    p.setFont(f);
    for (int db : {0, -6, -12, -18, -24, -36, -48, -60}) {
        const int y = int(dbToY(db, bars));
        p.setPen(QColor(0x5a, 0x5e, 0x66));
        p.drawLine(24, y, 28, y);
        p.setPen(QColor(theme::kTextDim));
        p.drawText(QRect(0, y - 6, 22, 12), Qt::AlignRight | Qt::AlignVCenter, QString::number(db));
    }

    for (int ch = 0; ch < 2; ++ch) {
        const QRect bar(bars.x() + ch * 14, bars.y(), 11, bars.height());
        p.fillRect(bar, QColor(0x15, 0x16, 0x18));
        // Lit part, coloured by zone.
        const double lit = dbToY(level_[ch], bar);
        const double y12 = dbToY(-12, bar), y3 = dbToY(-3, bar);
        auto zone = [&](double from, double to, QColor c) {
            const double a = std::max(from, lit), b = to;
            if (a < b)
                p.fillRect(QRectF(bar.x(), a, bar.width(), b - a), c);
        };
        zone(y12, bar.bottom() + 1, QColor(0x3d, 0xc4, 0x6b));
        zone(y3, y12, QColor(0xe8, 0xc5, 0x3a));
        zone(bar.top(), y3, QColor(0xe5, 0x48, 0x4d));
        // Segment lines for a classic meter look.
        p.setPen(QColor(0x15, 0x16, 0x18));
        for (int y = bar.bottom(); y > bar.top(); y -= 3)
            p.drawLine(bar.left(), y, bar.right(), y);
        if (hold_[ch] > kFloorDb) {
            const double hy = dbToY(hold_[ch], bar);
            p.fillRect(QRectF(bar.x(), hy - 1, bar.width(), 2), hold_[ch] > -3 ? QColor(0xff, 0x6b, 0x6b) : QColor(0xf1, 0xf3, 0xf5));
        }
        // Clip light.
        const QRect clip(bar.x(), top, bar.width(), 8);
        p.fillRect(clip, clipped_[ch] ? QColor(0xff, 0x3b, 0x3b) : QColor(0x30, 0x33, 0x3a));
        p.setPen(QColor(theme::kTextDim));
        p.drawText(QRect(bar.x(), bottom, bar.width(), 14), Qt::AlignCenter, ch == 0 ? "L" : "R");
    }
    p.setPen(QColor(theme::kTextDim));
    QFont t = font();
    t.setPointSizeF(7.5);
    p.setFont(t);
    p.drawText(QRect(0, 6, width(), 16), Qt::AlignCenter, "dB");
}

void AudioMeter::mousePressEvent(QMouseEvent*)
{
    clipped_[0] = clipped_[1] = false;
    update();
}
