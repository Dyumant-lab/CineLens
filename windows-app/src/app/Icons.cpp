#include "Icons.h"

#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

#include <cmath>
#include <numbers>

namespace icons {

namespace {

// All icons are designed on a 24x24 grid.
void draw(QPainter& p, Id id, QColor c)
{
    QPen pen(c, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    auto triangle = [&](double x, double y, double w, double h, bool right) {
        QPainterPath path;
        if (right) {
            path.moveTo(x, y);
            path.lineTo(x + w, y + h / 2);
            path.lineTo(x, y + h);
        } else {
            path.moveTo(x + w, y);
            path.lineTo(x, y + h / 2);
            path.lineTo(x + w, y + h);
        }
        path.closeSubpath();
        p.setPen(QPen(c, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(c);
        p.drawPath(path);
        p.setBrush(Qt::NoBrush);
        p.setPen(pen);
    };
    auto bar = [&](double x, double y, double h) {
        p.fillRect(QRectF(x, y, 2.2, h), c);
    };
    auto arrowArc = [&](bool mirror) {
        p.save();
        if (mirror) {
            p.translate(24, 0);
            p.scale(-1, 1);
        }
        QPainterPath arc;
        arc.moveTo(6, 10);
        arc.lineTo(15, 10);
        arc.cubicTo(21, 10, 21, 19, 15, 19);
        arc.lineTo(9, 19);
        p.drawPath(arc);
        QPainterPath head;
        head.moveTo(9.5, 6);
        head.lineTo(5.5, 10);
        head.lineTo(9.5, 14);
        p.drawPath(head);
        p.restore();
    };
    auto trash = [&](double dx) {
        p.save();
        p.translate(dx, 0);
        p.drawLine(QPointF(5, 7), QPointF(19, 7));
        p.drawLine(QPointF(10, 7), QPointF(10.5, 4.5));
        p.drawLine(QPointF(10.5, 4.5), QPointF(13.5, 4.5));
        p.drawLine(QPointF(13.5, 4.5), QPointF(14, 7));
        QPainterPath can;
        can.moveTo(6.5, 7);
        can.lineTo(7.5, 20);
        can.lineTo(16.5, 20);
        can.lineTo(17.5, 7);
        p.drawPath(can);
        p.drawLine(QPointF(10.3, 10.5), QPointF(10.6, 16.5));
        p.drawLine(QPointF(13.7, 10.5), QPointF(13.4, 16.5));
        p.restore();
    };
    auto magnifier = [&] {
        p.drawEllipse(QPointF(10.5, 10.5), 6, 6);
        p.drawLine(QPointF(15, 15), QPointF(20, 20));
    };

    switch (id) {
    case Id::Play: triangle(7, 4.5, 12.5, 15, true); break;
    case Id::Pause: p.fillRect(QRectF(7, 5, 3, 14), c); p.fillRect(QRectF(14, 5, 3, 14), c); break;
    case Id::StepBack: bar(6, 6, 12); triangle(9.5, 6, 9, 12, false); break;
    case Id::StepForward: triangle(5.5, 6, 9, 12, true); bar(15.8, 6, 12); break;
    case Id::ToStart: bar(4.5, 6, 12); triangle(7.5, 6, 6.5, 12, false); triangle(13, 6, 6.5, 12, false); break;
    case Id::ToEnd: triangle(4.5, 6, 6.5, 12, true); triangle(10, 6, 6.5, 12, true); bar(17.3, 6, 12); break;
    case Id::Undo: arrowArc(false); break;
    case Id::Redo: arrowArc(true); break;
    case Id::Delete: trash(0); break;
    case Id::RippleDelete:
        p.save();
        p.scale(0.85, 0.85);
        trash(-1);
        p.restore();
        p.drawLine(QPointF(15, 17), QPointF(22, 17));
        p.drawLine(QPointF(15, 17), QPointF(17.5, 14.5));
        p.drawLine(QPointF(15, 17), QPointF(17.5, 19.5));
        break;
    case Id::ZoomIn: magnifier(); p.drawLine(QPointF(8, 10.5), QPointF(13, 10.5)); p.drawLine(QPointF(10.5, 8), QPointF(10.5, 13)); break;
    case Id::ZoomOut: magnifier(); p.drawLine(QPointF(8, 10.5), QPointF(13, 10.5)); break;
    case Id::ZoomFit:
        p.drawLine(QPointF(4, 12), QPointF(20, 12));
        p.drawLine(QPointF(4, 12), QPointF(7.5, 8.5)); p.drawLine(QPointF(4, 12), QPointF(7.5, 15.5));
        p.drawLine(QPointF(20, 12), QPointF(16.5, 8.5)); p.drawLine(QPointF(20, 12), QPointF(16.5, 15.5));
        p.drawLine(QPointF(4, 5), QPointF(4, 19)); p.drawLine(QPointF(20, 5), QPointF(20, 19));
        break;
    case Id::Import:
    case Id::Export: {
        const bool in = id == Id::Import;
        p.drawLine(QPointF(4, 15), QPointF(4, 20)); p.drawLine(QPointF(4, 20), QPointF(20, 20)); p.drawLine(QPointF(20, 20), QPointF(20, 15));
        p.drawLine(QPointF(12, 3.5), QPointF(12, 15));
        const double tip = in ? 15 : 3.5, back = in ? 10.5 : 8;
        p.drawLine(QPointF(12, tip), QPointF(7.5, back)); p.drawLine(QPointF(12, tip), QPointF(16.5, back));
        break;
    }
    case Id::Film:
        p.drawRoundedRect(QRectF(3.5, 5.5, 17, 13), 2, 2);
        for (double x : {6.0, 10.0, 14.0, 18.0}) {
            p.fillRect(QRectF(x - 1, 7, 2, 1.6), c);
            p.fillRect(QRectF(x - 1, 15.4, 2, 1.6), c);
        }
        break;
    case Id::Audio:
        for (int i = 0; i < 7; ++i) {
            const double h = 3 + 11 * std::abs(std::sin(i * 1.3 + 0.6));
            p.drawLine(QPointF(4.5 + i * 2.5, 12 - h / 2), QPointF(4.5 + i * 2.5, 12 + h / 2));
        }
        break;
    case Id::Select: {
        QPainterPath arrow;
        arrow.moveTo(6, 3);
        arrow.lineTo(6, 19.5);
        arrow.lineTo(10.2, 15.6);
        arrow.lineTo(13.2, 21.5);
        arrow.lineTo(15.8, 20.3);
        arrow.lineTo(12.9, 14.6);
        arrow.lineTo(18.5, 14.6);
        arrow.closeSubpath();
        p.setPen(QPen(c, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(c);
        p.drawPath(arrow);
        break;
    }
    case Id::TrackForward:
        p.setPen(QPen(c, 1.5, Qt::DashLine));
        p.drawRect(QRectF(10.5, 5.5, 10, 13));
        p.setPen(pen);
        p.drawLine(QPointF(3, 12), QPointF(14, 12));
        p.drawLine(QPointF(14, 12), QPointF(10.5, 8.5));
        p.drawLine(QPointF(14, 12), QPointF(10.5, 15.5));
        break;
    case Id::Ripple: // a clip edge "]" with arrows pushing the rest along
        p.drawLine(QPointF(10, 5), QPointF(10, 19));
        p.drawLine(QPointF(10, 5), QPointF(7, 5));
        p.drawLine(QPointF(10, 19), QPointF(7, 19));
        p.drawLine(QPointF(13.5, 12), QPointF(21, 12));
        p.drawLine(QPointF(21, 12), QPointF(18, 9));
        p.drawLine(QPointF(21, 12), QPointF(18, 15));
        p.drawLine(QPointF(3, 12), QPointF(6, 12));
        break;
    case Id::Rolling: // "][" moving together
        p.drawLine(QPointF(10, 5), QPointF(10, 19));
        p.drawLine(QPointF(10, 5), QPointF(7.5, 5));
        p.drawLine(QPointF(10, 19), QPointF(7.5, 19));
        p.drawLine(QPointF(14, 5), QPointF(14, 19));
        p.drawLine(QPointF(14, 5), QPointF(16.5, 5));
        p.drawLine(QPointF(14, 19), QPointF(16.5, 19));
        p.drawLine(QPointF(2.5, 12), QPointF(6.5, 12));
        p.drawLine(QPointF(2.5, 12), QPointF(4.5, 10));
        p.drawLine(QPointF(2.5, 12), QPointF(4.5, 14));
        p.drawLine(QPointF(17.5, 12), QPointF(21.5, 12));
        p.drawLine(QPointF(21.5, 12), QPointF(19.5, 10));
        p.drawLine(QPointF(21.5, 12), QPointF(19.5, 14));
        break;
    case Id::Razor: {
        QPainterPath blade;
        blade.moveTo(4, 20);
        blade.lineTo(15.5, 8.5);
        blade.lineTo(19.5, 4.5);
        blade.lineTo(19.5, 8.5);
        blade.lineTo(8, 20);
        blade.closeSubpath();
        p.setBrush(c);
        p.drawPath(blade);
        p.setBrush(Qt::NoBrush);
        p.drawLine(QPointF(13, 8), QPointF(16, 11));
        break;
    }
    case Id::Slip:
        p.drawLine(QPointF(4, 5), QPointF(4, 19));
        p.drawLine(QPointF(20, 5), QPointF(20, 19));
        p.drawLine(QPointF(7.5, 12), QPointF(16.5, 12));
        p.drawLine(QPointF(7.5, 12), QPointF(10, 9.5)); p.drawLine(QPointF(7.5, 12), QPointF(10, 14.5));
        p.drawLine(QPointF(16.5, 12), QPointF(14, 9.5)); p.drawLine(QPointF(16.5, 12), QPointF(14, 14.5));
        break;
    case Id::Hand: {
        QPainterPath hand;
        hand.moveTo(7, 13);
        hand.lineTo(7, 7.5);
        hand.moveTo(10, 12);
        hand.lineTo(10, 4.5);
        hand.moveTo(13, 12);
        hand.lineTo(13, 5);
        hand.moveTo(16, 12.5);
        hand.lineTo(16, 7);
        p.drawPath(hand);
        QPainterPath palm;
        palm.moveTo(7, 12);
        palm.lineTo(7, 15);
        palm.cubicTo(7, 19, 9.5, 21, 12.5, 21);
        palm.cubicTo(16, 21, 18.5, 18.5, 18.5, 15);
        palm.lineTo(18.5, 11);
        palm.moveTo(7, 13);
        palm.lineTo(4.5, 11);
        p.drawPath(palm);
        break;
    }
    case Id::ZoomTool: magnifier(); p.drawLine(QPointF(8, 10.5), QPointF(13, 10.5)); p.drawLine(QPointF(10.5, 8), QPointF(10.5, 13)); break;
    case Id::RateStretch:
        p.drawLine(QPointF(12, 5), QPointF(12, 19));
        p.drawLine(QPointF(3, 12), QPointF(9.5, 12)); p.drawLine(QPointF(3, 12), QPointF(5.5, 9.5)); p.drawLine(QPointF(3, 12), QPointF(5.5, 14.5));
        p.drawLine(QPointF(14.5, 12), QPointF(21, 12)); p.drawLine(QPointF(21, 12), QPointF(18.5, 9.5)); p.drawLine(QPointF(21, 12), QPointF(18.5, 14.5));
        break;
    case Id::Pen: {
        QPainterPath nib;
        nib.moveTo(12, 3.5);
        nib.lineTo(18, 13);
        nib.lineTo(14.5, 20);
        nib.lineTo(9.5, 20);
        nib.lineTo(6, 13);
        nib.closeSubpath();
        p.drawPath(nib);
        p.drawLine(QPointF(12, 3.5), QPointF(12, 12));
        p.drawEllipse(QPointF(12, 13.5), 1.4, 1.4);
        break;
    }
    case Id::Type:
        p.drawLine(QPointF(5, 5), QPointF(19, 5));
        p.drawLine(QPointF(5, 5), QPointF(5, 7.5));
        p.drawLine(QPointF(19, 5), QPointF(19, 7.5));
        p.drawLine(QPointF(12, 5), QPointF(12, 19.5));
        p.drawLine(QPointF(9, 19.5), QPointF(15, 19.5));
        break;
    case Id::Lock:
    case Id::Unlock:
        p.drawRoundedRect(QRectF(6, 11, 12, 9), 1.5, 1.5);
        if (id == Id::Lock) {
            QPainterPath shackle;
            shackle.moveTo(8.5, 11);
            shackle.lineTo(8.5, 8);
            shackle.arcTo(QRectF(8.5, 4.5, 7, 7), 180, -180);
            shackle.lineTo(15.5, 11);
            p.drawPath(shackle);
        } else {
            QPainterPath shackle;
            shackle.moveTo(8.5, 11);
            shackle.lineTo(8.5, 8);
            shackle.arcTo(QRectF(8.5, 4.5, 7, 7), 180, -180);
            shackle.lineTo(15.5, 9);
            p.save();
            p.translate(3.5, -1.5);
            p.drawPath(shackle);
            p.restore();
        }
        break;
    case Id::Eye:
    case Id::EyeOff: {
        QPainterPath eye;
        eye.moveTo(3, 12);
        eye.cubicTo(7, 6, 17, 6, 21, 12);
        eye.cubicTo(17, 18, 7, 18, 3, 12);
        p.drawPath(eye);
        p.drawEllipse(QPointF(12, 12), 2.8, 2.8);
        if (id == Id::EyeOff)
            p.drawLine(QPointF(5, 20), QPointF(19, 4));
        break;
    }
    case Id::Magnet: {
        QPainterPath u;
        u.moveTo(6, 4);
        u.lineTo(6, 12);
        u.cubicTo(6, 20.5, 18, 20.5, 18, 12);
        u.lineTo(18, 4);
        p.setPen(QPen(c, 3.2, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
        p.drawPath(u);
        // Gaps that mark the pole tips, cut out of the shape.
        p.setCompositionMode(QPainter::CompositionMode_Clear);
        p.setPen(QPen(Qt::black, 1.4));
        p.drawLine(QPointF(4, 8), QPointF(8, 8));
        p.drawLine(QPointF(16, 8), QPointF(20, 8));
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        break;
    }
    case Id::Split:
        p.drawLine(QPointF(12, 3), QPointF(12, 21));
        p.drawRoundedRect(QRectF(3, 7, 7, 10), 1.5, 1.5);
        p.drawRoundedRect(QRectF(14, 7, 7, 10), 1.5, 1.5);
        break;
    case Id::Plus:
        p.drawLine(QPointF(12, 5), QPointF(12, 19));
        p.drawLine(QPointF(5, 12), QPointF(19, 12));
        break;
    case Id::Link:
    case Id::Unlink: {
        // Two chain links; Unlink pulls them apart with a break mark.
        const double gap = id == Id::Unlink ? 2.5 : 0;
        p.save();
        p.translate(12, 12);
        p.rotate(-45);
        p.drawRoundedRect(QRectF(-10 - gap, -3.5, 10, 7), 3.5, 3.5);
        p.drawRoundedRect(QRectF(0 + gap, -3.5, 10, 7), 3.5, 3.5);
        if (id == Id::Link)
            p.drawLine(QPointF(-4, 0), QPointF(4, 0));
        p.restore();
        if (id == Id::Unlink) {
            p.drawLine(QPointF(16.5, 6), QPointF(18.5, 3.5));
            p.drawLine(QPointF(5.5, 20.5), QPointF(7.5, 18));
        }
        break;
    }
    }
}

QPixmap render(Id id, QColor color, int size)
{
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 24.0, size / 24.0);
    draw(p, id, color);
    return pm;
}

} // namespace

QIcon get(Id id, QColor color)
{
    QIcon icon;
    for (int size : {16, 20, 24, 32, 48})
        icon.addPixmap(render(id, color, size), QIcon::Normal);
    QColor disabled = color;
    disabled.setAlpha(80);
    for (int size : {16, 20, 24, 32, 48})
        icon.addPixmap(render(id, disabled, size), QIcon::Disabled);
    return icon;
}

QCursor cursor(Id id, int hotX, int hotY)
{
    // White icon with a dark outline so it reads on any clip colour.
    constexpr int size = 32;
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    for (const QPointF off : {QPointF(-1, 0), QPointF(1, 0), QPointF(0, -1), QPointF(0, 1)}) {
        p.save();
        p.translate(off);
        p.scale(size / 24.0, size / 24.0);
        draw(p, id, QColor(0, 0, 0, 200));
        p.restore();
    }
    p.scale(size / 24.0, size / 24.0);
    draw(p, id, Qt::white);
    p.end();
    return QCursor(pm, hotX * size / 24, hotY * size / 24);
}

QIcon appIcon()
{
    QIcon icon;
    for (int size : {16, 24, 32, 48, 64, 128, 256}) {
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(size / 64.0, size / 64.0);
        QLinearGradient g(0, 0, 64, 64);
        g.setColorAt(0, QColor(0x4c, 0x8d, 0xff));
        g.setColorAt(1, QColor(0x8a, 0x4d, 0xff));
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        // A lens: outer ring, aperture blades, bright centre.
        p.setPen(QPen(Qt::white, 4));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(32, 32), 19, 19);
        p.setPen(QPen(QColor(255, 255, 255, 170), 2.2));
        for (int i = 0; i < 6; ++i) {
            const double a = i * std::numbers::pi / 3;
            p.drawLine(QPointF(32 + 7 * std::cos(a), 32 + 7 * std::sin(a)),
                       QPointF(32 + 17 * std::cos(a + 0.9), 32 + 17 * std::sin(a + 0.9)));
        }
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(32, 32), 5.5, 5.5);
        p.end();
        icon.addPixmap(pm);
    }
    return icon;
}

} // namespace icons
