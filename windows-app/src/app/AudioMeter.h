#pragma once

#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <utility>

// Stereo peak meter, -60..0 dBFS: green / yellow (above -12) / red (above -3), a peak-hold
// tick per channel, and clip lights that stay on until clicked.
class AudioMeter : public QWidget {
    Q_OBJECT
public:
    using PeakSource = std::function<std::pair<float, float>()>; // linear peaks since last call

    explicit AudioMeter(PeakSource source, QWidget* parent = nullptr);
    QSize sizeHint() const override { return {64, 200}; }

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;

private:
    void tick();
    double dbToY(double db, const QRect& bar) const;

    PeakSource source_;
    QTimer timer_;
    QElapsedTimer clock_;
    qint64 lastTick_ = 0;
    double level_[2] = {-90, -90}; // dB shown (falls back smoothly)
    double hold_[2] = {-90, -90};  // peak-hold dB
    qint64 holdAt_[2] = {0, 0};
    bool clipped_[2] = {false, false};
};
