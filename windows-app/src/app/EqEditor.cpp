#include "EqEditor.h"

#include "engine/Equalizer.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace {
constexpr double kPad = 12;
constexpr double kGrab = 11; // pixels: how close a click must be to grab a handle
constexpr double kMinFreq = 20, kMaxFreq = 20000;
constexpr double kSampleRate = 48000; // the mixer's rate: the graph shows exactly what is heard

const QColor kBandColors[cl::kEqBands] = {QColor(0xff, 0x6b, 0x6b), QColor(0xff, 0xa9, 0x4d), QColor(0xf2, 0xd7, 0x4e),
                                          QColor(0x5f, 0xc8, 0x8c), QColor(0x4c, 0x8d, 0xff), QColor(0xb1, 0x7c, 0xff)};
const char* const kBandNames[cl::kEqBands] = {"High-pass", "Low shelf", "Bell 1", "Bell 2", "High shelf", "Low-pass"};

bool hasGain(int band)
{
    const cl::EqKind k = cl::eqKindOf(band);
    return k != cl::EqKind::HighPass && k != cl::EqKind::LowPass;
}
} // namespace

EqEditor::EqEditor(QWidget* parent) : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumSize(264, 170);
    setFixedHeight(190);
    setToolTip("Drag a dot to set its frequency and gain. Scroll over a dot to change its width (Q).\n"
               "Right-click a dot to switch that band off or on.");
}

void EqEditor::setEq(const cl::AudioEq& eq)
{
    if (dragging_ >= 0)
        return; // the user is in the middle of an edit
    eq_ = eq;
    update();
}

QRectF EqEditor::plot() const
{
    return QRectF(kPad + 14, kPad, width() - 2 * kPad - 14, height() - 2 * kPad - 8);
}

double EqEditor::xOf(double freq) const
{
    const QRectF r = plot();
    return r.left() + r.width() * std::log(std::clamp(freq, kMinFreq, kMaxFreq) / kMinFreq) / std::log(kMaxFreq / kMinFreq);
}

double EqEditor::freqAt(double x) const
{
    const QRectF r = plot();
    const double t = std::clamp((x - r.left()) / r.width(), 0.0, 1.0);
    return kMinFreq * std::exp(t * std::log(kMaxFreq / kMinFreq));
}

double EqEditor::yOf(double db) const
{
    const QRectF r = plot();
    return r.center().y() - std::clamp(db, -cl::kEqMaxGainDb, cl::kEqMaxGainDb) / cl::kEqMaxGainDb * r.height() / 2;
}

double EqEditor::dbAt(double y) const
{
    const QRectF r = plot();
    return std::clamp((r.center().y() - y) / (r.height() / 2) * cl::kEqMaxGainDb, -cl::kEqMaxGainDb, cl::kEqMaxGainDb);
}

QPointF EqEditor::handle(int band) const
{
    const cl::EqBand& b = eq_.bands[band];
    return {xOf(b.freq), yOf(hasGain(band) ? b.gainDb : 0.0)};
}

int EqEditor::bandAt(QPointF pos) const
{
    int best = -1;
    double bestDist = kGrab;
    for (int i = 0; i < cl::kEqBands; ++i) {
        const QPointF h = handle(i);
        const double d = std::hypot(h.x() - pos.x(), h.y() - pos.y());
        if (d <= bestDist) {
            bestDist = d;
            best = i;
        }
    }
    return best;
}

void EqEditor::mousePressEvent(QMouseEvent* e)
{
    const int band = bandAt(e->position());
    if (band < 0)
        return;
    if (e->button() == Qt::RightButton) {
        eq_.bands[band].enabled = !eq_.bands[band].enabled;
        update();
        emit eqChanged(eq_);
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    dragging_ = band;
    if (!eq_.bands[band].enabled) { // grabbing a switched-off band switches it on
        eq_.bands[band].enabled = true;
        update();
        emit eqChanged(eq_);
    }
}

void EqEditor::mouseMoveEvent(QMouseEvent* e)
{
    if (dragging_ < 0) {
        const int h = bandAt(e->position());
        if (h != hovered_) {
            hovered_ = h;
            setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
            update();
        }
        return;
    }
    cl::EqBand& b = eq_.bands[dragging_];
    b.freq = std::round(freqAt(e->position().x()));
    if (hasGain(dragging_))
        b.gainDb = std::round(dbAt(e->position().y()) * 10) / 10;
    update();
    emit eqChanged(eq_);
}

void EqEditor::mouseReleaseEvent(QMouseEvent*)
{
    dragging_ = -1;
}

void EqEditor::wheelEvent(QWheelEvent* e)
{
    const int band = bandAt(e->position());
    if (band < 0) {
        e->ignore();
        return;
    }
    cl::EqBand& b = eq_.bands[band];
    b.q = std::clamp(b.q * std::pow(1.1, e->angleDelta().y() / 120.0), 0.1, 10.0);
    update();
    emit eqChanged(eq_);
    e->accept();
}

void EqEditor::mouseDoubleClickEvent(QMouseEvent* e)
{
    mousePressEvent(e); // treat as another press: keeps dragging responsive
}

void EqEditor::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = plot();
    p.fillRect(rect(), QColor(0x1f, 0x21, 0x25));
    p.fillRect(r, QColor(0x16, 0x17, 0x1a));

    QFont small = font();
    small.setPointSizeF(7);
    p.setFont(small);
    // Grid: every 6 dB, and the usual frequency marks.
    for (int db = -12; db <= 12; db += 6) {
        const double y = yOf(db);
        p.setPen(QPen(db == 0 ? QColor(0x5a, 0x5e, 0x66) : QColor(0x2c, 0x2f, 0x35), 1));
        p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        p.setPen(QColor(0x6e, 0x73, 0x7d));
        p.drawText(QRectF(0, y - 7, kPad + 10, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(db));
    }
    const struct {
        double f;
        const char* label;
    } marks[] = {{50, "50"}, {100, "100"}, {200, "200"}, {500, "500"}, {1000, "1k"}, {2000, "2k"}, {5000, "5k"}, {10000, "10k"}};
    for (const auto& m : marks) {
        const double x = xOf(m.f);
        p.setPen(QPen(QColor(0x2c, 0x2f, 0x35), 1));
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        p.setPen(QColor(0x6e, 0x73, 0x7d));
        p.drawText(QRectF(x - 14, r.bottom() + 1, 28, 12), Qt::AlignCenter, m.label);
    }

    // The response, computed from the real filter coefficients.
    QPainterPath curve;
    const int steps = std::max(2, int(r.width() / 2));
    for (int i = 0; i <= steps; ++i) {
        const double x = r.left() + r.width() * i / steps;
        const QPointF pt(x, yOf(cl::eqResponseDb(eq_, freqAt(x), kSampleRate)));
        if (i == 0)
            curve.moveTo(pt);
        else
            curve.lineTo(pt);
    }
    QPainterPath fill = curve;
    fill.lineTo(r.right(), yOf(0));
    fill.lineTo(r.left(), yOf(0));
    fill.closeSubpath();
    p.save();
    p.setClipRect(r);
    p.fillPath(fill, QColor(0x4c, 0x8d, 0xff, 40));
    p.setPen(QPen(QColor(0xd7, 0xda, 0xe0), 2));
    p.setBrush(Qt::NoBrush);
    p.drawPath(curve);
    p.restore();

    for (int i = 0; i < cl::kEqBands; ++i) {
        const QPointF h = handle(i);
        const QColor c = kBandColors[i];
        const double radius = i == hovered_ || i == dragging_ ? 6.5 : 5.0;
        p.setPen(QPen(c, 2));
        p.setBrush(eq_.bands[i].enabled ? c : QColor(0x16, 0x17, 0x1a));
        p.drawEllipse(h, radius, radius);
    }
    if (const int b = dragging_ >= 0 ? dragging_ : hovered_; b >= 0) {
        const cl::EqBand& band = eq_.bands[b];
        QString text = QString("%1  %2 Hz").arg(kBandNames[b]).arg(band.freq, 0, 'f', 0);
        if (hasGain(b))
            text += QString("  %1 dB").arg(band.gainDb, 0, 'f', 1);
        text += QString("  Q %1").arg(band.q, 0, 'f', 2);
        p.setPen(QColor(0xd7, 0xda, 0xe0));
        p.drawText(QRectF(r.left() + 4, r.top() + 2, r.width() - 8, 14), Qt::AlignLeft | Qt::AlignVCenter, text);
    }
}
