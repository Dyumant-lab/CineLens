#pragma once

#include "engine/Scopes.h"

#include <QElapsedTimer>
#include <QImage>
#include <QTimer>
#include <QWidget>

class QComboBox;

// Waveform, RGB parade, vectorscope and histogram of the picture shown in the viewer.
class ScopesWidget : public QWidget {
    Q_OBJECT
public:
    enum class Mode { Waveform, Parade, Vectorscope, Histogram };

    explicit ScopesWidget(QWidget* parent = nullptr);

    // The picture to measure (any QImage; it is converted to RGBA8888 when measured).
    void setFrame(const QImage& image);
    void setMode(Mode mode);
    Mode mode() const { return mode_; }

    // Draws the current scope (graticule and trace) into an image of the given size.
    QImage render(QSize size) const;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    void measure();

    QComboBox* combo_ = nullptr;
    Mode mode_ = Mode::Waveform;
    QImage image_;
    QElapsedTimer sinceMeasured_;
    QTimer retry_; // measures once more shortly after a burst of frames, so the last one is never skipped
    bool stale_ = false;

    cl::Waveform wave_[3]; // Waveform uses [0] (luma); Parade uses [0..2] (R, G, B)
    cl::Vectorscope vector_;
    cl::Histogram hist_;
    QSize measuredFrom_;
};
