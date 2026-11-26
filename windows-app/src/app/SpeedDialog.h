#pragma once

#include "engine/Model.h"

#include <QDialog>

class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;

// Clip Speed / Duration, as in Premiere: speed in percent or the new length, kept in step.
class SpeedDialog : public QDialog {
    Q_OBJECT
public:
    SpeedDialog(const cl::Clip& clip, cl::Rational fps, QWidget* parent = nullptr);

    double speed() const;
    bool keepPitch() const;
    bool reverse() const;
    bool ripple() const;

private:
    void speedEdited();
    void durationEdited();

    cl::Rational fps_;
    double sourceFrames_ = 0; // the clip's material, in timeline frames at 100%
    QDoubleSpinBox* speed_ = nullptr;
    QLineEdit* duration_ = nullptr;
    QLabel* hint_ = nullptr;
    QCheckBox* keepPitch_ = nullptr;
    QCheckBox* reverse_ = nullptr;
    QCheckBox* ripple_ = nullptr;
};
