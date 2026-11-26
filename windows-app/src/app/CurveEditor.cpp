#include "CurveEditor.h"

#include "engine/Curves.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace {
constexpr double kPad = 12;        // space around the plot
constexpr double kGrab = 9;        // pixels: how close a click must be to grab a point
constexpr double kMinGap = 0.01;   // smallest x distance between two points
} // namespace

CurveEditor::CurveEditor(QWidget* parent) : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setFixedSize(264, 264);
    setToolTip("Click to add a point, drag to move it, double-click or right-click a point to remove it.\n"
               "Arrow keys nudge the selected point (Shift = bigger steps).");
}

void CurveEditor::setCurve(const cl::Curve& curve)
{
    if (dragging_)
        return; // the user is in the middle of an edit
    curve_ = cl::normalizedCurve(curve);
    selected_ = std::min(selected_, int(curve_.points.size()) - 1);
    update();
}

void CurveEditor::setColor(const QColor& color)
{
    color_ = color;
    update();
}

QRectF CurveEditor::plot() const
{
    const double side = std::min(width(), height()) - 2 * kPad;
    return QRectF((width() - side) / 2, (height() - side) / 2, side, side);
}

QPointF CurveEditor::toWidget(const cl::CurvePoint& p) const
{
    const QRectF r = plot();
    return {r.left() + p.x * r.width(), r.bottom() - p.y * r.height()};
}

cl::CurvePoint CurveEditor::fromWidget(QPointF p) const
{
    const QRectF r = plot();
    return {std::clamp((p.x() - r.left()) / r.width(), 0.0, 1.0), std::clamp((r.bottom() - p.y()) / r.height(), 0.0, 1.0)};
}

int CurveEditor::pointAt(QPointF pos) const
{
    int best = -1;
    double bestDist = kGrab;
    for (int i = 0; i < int(curve_.points.size()); ++i) {
        const QPointF w = toWidget(curve_.points[size_t(i)]);
        const double d = std::hypot(w.x() - pos.x(), w.y() - pos.y());
        if (d <= bestDist) {
            bestDist = d;
            best = i;
        }
    }
    return best;
}

void CurveEditor::movePoint(int index, double x, double y)
{
    auto& pts = curve_.points;
    const bool end = index == 0 || index == int(pts.size()) - 1;
    if (end) {
        x = pts[size_t(index)].x; // the ends stay at 0 and 1
    } else {
        const double lo = pts[size_t(index) - 1].x + kMinGap, hi = pts[size_t(index) + 1].x - kMinGap;
        x = std::clamp(x, lo, std::max(lo, hi));
    }
    pts[size_t(index)] = {x, std::clamp(y, 0.0, 1.0)};
    update();
    emit curveChanged(curve_);
}

void CurveEditor::removePoint(int index)
{
    if (index <= 0 || index >= int(curve_.points.size()) - 1)
        return; // the end points stay
    curve_.points.erase(curve_.points.begin() + index);
    selected_ = -1;
    update();
    emit curveChanged(curve_);
}

void CurveEditor::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = plot();
    p.fillRect(rect(), QColor(0x1f, 0x21, 0x25));
    p.fillRect(r, QColor(0x16, 0x17, 0x1a));

    // Grid in quarters, and the straight "no change" line.
    p.setPen(QPen(QColor(0x34, 0x37, 0x3e), 1));
    for (int i = 0; i <= 4; ++i) {
        const double t = i / 4.0;
        p.drawLine(QPointF(r.left() + t * r.width(), r.top()), QPointF(r.left() + t * r.width(), r.bottom()));
        p.drawLine(QPointF(r.left(), r.top() + t * r.height()), QPointF(r.right(), r.top() + t * r.height()));
    }
    p.setPen(QPen(QColor(0x5a, 0x5e, 0x66), 1, Qt::DashLine));
    p.drawLine(r.bottomLeft(), r.topRight());

    // The curve, from the same maths the renderer uses.
    const std::vector<float> table = cl::buildCurveTable(curve_, 257);
    QPainterPath path;
    for (int i = 0; i < int(table.size()); ++i) {
        const QPointF w = toWidget({double(i) / 256.0, std::clamp(double(table[size_t(i)]), 0.0, 1.0)});
        i == 0 ? path.moveTo(w) : path.lineTo(w);
    }
    p.setPen(QPen(color_, 2));
    p.drawPath(path);

    for (int i = 0; i < int(curve_.points.size()); ++i) {
        const QPointF w = toWidget(curve_.points[size_t(i)]);
        const bool sel = i == selected_;
        p.setPen(QPen(sel ? Qt::white : color_, 2));
        p.setBrush(sel ? color_ : QColor(0x16, 0x17, 0x1a));
        p.drawEllipse(w, sel ? 5.5 : 4.5, sel ? 5.5 : 4.5);
    }

    if (selected_ >= 0 && selected_ < int(curve_.points.size())) {
        const cl::CurvePoint& pt = curve_.points[size_t(selected_)];
        p.setPen(QColor(0xd7, 0xda, 0xe0));
        p.setFont(QFont("Consolas", 8));
        p.drawText(QRectF(r.left() + 6, r.top() + 4, r.width() - 12, 16), Qt::AlignLeft | Qt::AlignVCenter,
                   QString("in %1   out %2").arg(pt.x, 0, 'f', 3).arg(pt.y, 0, 'f', 3));
    }
    if (hasFocus()) {
        p.setPen(QPen(QColor(0x4c, 0x8d, 0xff), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r.adjusted(-1, -1, 1, 1));
    }
}

void CurveEditor::mousePressEvent(QMouseEvent* e)
{
    setFocus();
    const int hit = pointAt(e->position());
    if (e->button() == Qt::RightButton) {
        if (hit >= 0)
            removePoint(hit);
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    if (hit >= 0) {
        selected_ = hit;
    } else {
        // New point on the curve's x, where the click was: it starts on the existing curve line so
        // adding a point never changes the picture by itself unless the user then drags it.
        const cl::CurvePoint p = fromWidget(e->position());
        if (!plot().adjusted(-kGrab, -kGrab, kGrab, kGrab).contains(e->position()))
            return;
        auto& pts = curve_.points;
        const auto at = std::upper_bound(pts.begin(), pts.end(), p.x, [](double v, const cl::CurvePoint& q) { return v < q.x; });
        const int index = int(at - pts.begin());
        if (index <= 0 || index >= int(pts.size()))
            return;
        if (p.x - pts[size_t(index) - 1].x < kMinGap || pts[size_t(index)].x - p.x < kMinGap)
            return;
        pts.insert(at, {p.x, cl::evalCurve(curve_, p.x)});
        selected_ = index;
        emit curveChanged(curve_);
    }
    dragging_ = true;
    update();
}

void CurveEditor::mouseMoveEvent(QMouseEvent* e)
{
    if (dragging_ && selected_ >= 0) {
        const cl::CurvePoint p = fromWidget(e->position());
        movePoint(selected_, p.x, p.y);
        return;
    }
    setCursor(pointAt(e->position()) >= 0 ? Qt::SizeAllCursor : Qt::CrossCursor);
}

void CurveEditor::mouseReleaseEvent(QMouseEvent*)
{
    dragging_ = false;
}

void CurveEditor::mouseDoubleClickEvent(QMouseEvent* e)
{
    const int hit = pointAt(e->position());
    if (hit >= 0 && e->button() == Qt::LeftButton)
        removePoint(hit);
}

void CurveEditor::keyPressEvent(QKeyEvent* e)
{
    if (selected_ < 0 || selected_ >= int(curve_.points.size())) {
        QWidget::keyPressEvent(e);
        return;
    }
    const double step = (e->modifiers() & Qt::ShiftModifier) ? 0.02 : 0.004;
    const cl::CurvePoint& pt = curve_.points[size_t(selected_)];
    switch (e->key()) {
    case Qt::Key_Up: movePoint(selected_, pt.x, pt.y + step); break;
    case Qt::Key_Down: movePoint(selected_, pt.x, pt.y - step); break;
    case Qt::Key_Left: movePoint(selected_, pt.x - step, pt.y); break;
    case Qt::Key_Right: movePoint(selected_, pt.x + step, pt.y); break;
    case Qt::Key_Delete:
    case Qt::Key_Backspace: removePoint(selected_); break;
    default: QWidget::keyPressEvent(e); return;
    }
}
