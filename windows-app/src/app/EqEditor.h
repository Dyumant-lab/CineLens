#pragma once

#include "engine/Model.h"

#include <QWidget>

// Response graph of an audio equaliser, with one handle per band. Drag a handle sideways to change its
// frequency and up / down to change its gain (the two filters only move sideways). Scroll over a handle
// to change its Q. Right-click a handle to switch the band off / on.
class EqEditor : public QWidget {
    Q_OBJECT
public:
    explicit EqEditor(QWidget* parent = nullptr);

    void setEq(const cl::AudioEq& eq); // does not emit eqChanged
    const cl::AudioEq& eq() const { return eq_; }

signals:
    void eqChanged(const cl::AudioEq& eq);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;

private:
    QRectF plot() const;
    double xOf(double freq) const;
    double freqAt(double x) const;
    double yOf(double db) const;
    double dbAt(double y) const;
    QPointF handle(int band) const;
    int bandAt(QPointF pos) const; // -1 if none close enough

    cl::AudioEq eq_;
    int dragging_ = -1;
    int hovered_ = -1;
};
