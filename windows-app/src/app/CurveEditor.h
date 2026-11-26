#pragma once

#include "engine/Model.h"

#include <QColor>
#include <QWidget>

// Draws and edits one tone curve. Click on empty space to add a point, drag a point to move it,
// double-click or right-click a point to remove it, arrow keys nudge the selected point.
// The first and last points only move up and down.
class CurveEditor : public QWidget {
    Q_OBJECT
public:
    explicit CurveEditor(QWidget* parent = nullptr);

    void setCurve(const cl::Curve& curve); // does not emit curveChanged
    const cl::Curve& curve() const { return curve_; }
    void setColor(const QColor& color);


signals:
    void curveChanged(const cl::Curve& curve);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

private:
    QRectF plot() const;
    QPointF toWidget(const cl::CurvePoint& p) const;
    cl::CurvePoint fromWidget(QPointF p) const;
    int pointAt(QPointF pos) const; // -1 if none close enough
    void movePoint(int index, double x, double y);
    void removePoint(int index);

    cl::Curve curve_;
    QColor color_{0xd7, 0xda, 0xe0};
    int selected_ = -1;
    bool dragging_ = false;
};
