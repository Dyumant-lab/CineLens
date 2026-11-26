#include "SpeedDialog.h"

#include "engine/Editing.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#include <cmath>

SpeedDialog::SpeedDialog(const cl::Clip& clip, cl::Rational fps, QWidget* parent) : QDialog(parent), fps_(fps)
{
    setWindowTitle("Clip Speed / Duration");
    sourceFrames_ = double(clip.duration) * clip.speed;

    speed_ = new QDoubleSpinBox;
    speed_->setRange(cl::edit::kMinSpeed * 100, cl::edit::kMaxSpeed * 100);
    speed_->setDecimals(2);
    speed_->setSuffix(" %");
    speed_->setSingleStep(10);
    speed_->setValue(clip.speed * 100);
    speed_->setMinimumWidth(140);

    duration_ = new QLineEdit(QString::fromStdString(cl::formatTimecode(clip.duration, fps)));
    duration_->setToolTip("New length as hours:minutes:seconds:frames");
    duration_->setMaximumWidth(140);

    hint_ = new QLabel;
    hint_->setStyleSheet("color: #8a8f99;");

    QSettings settings;
    keepPitch_ = new QCheckBox("Maintain audio pitch");
    keepPitch_->setChecked(clip.keepPitch);
    keepPitch_->setToolTip("On: voices sound natural at any speed (time-stretch).\n"
                           "Off: pitch rises when faster and drops when slower, like a tape.");
    reverse_ = new QCheckBox("Reverse speed");
    reverse_->setChecked(clip.reverse);
    reverse_->setToolTip("Plays the clip backwards, picture and sound.");
    ripple_ = new QCheckBox("Ripple edit, shifting trailing clips");
    ripple_->setChecked(settings.value("speed/ripple", true).toBool());
    ripple_->setToolTip("On: later clips move so nothing is overwritten and no gap opens.\n"
                        "Off: a slower clip stops where the next clip begins.");

    auto* form = new QFormLayout;
    form->addRow("Speed", speed_);
    form->addRow("Duration", duration_);
    form->addRow("", hint_);
    form->addRow("", reverse_);
    form->addRow("", keepPitch_);
    form->addRow("", ripple_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        QSettings().setValue("speed/ripple", ripple_->isChecked());
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addSpacing(6);
    layout->addWidget(buttons);

    connect(speed_, &QDoubleSpinBox::valueChanged, this, &SpeedDialog::speedEdited);
    connect(duration_, &QLineEdit::editingFinished, this, &SpeedDialog::durationEdited);
    speedEdited();
}

void SpeedDialog::speedEdited()
{
    const int64_t frames = std::max<int64_t>(1, std::llround(sourceFrames_ / (speed_->value() / 100.0)));
    duration_->setText(QString::fromStdString(cl::formatTimecode(frames, fps_)));
    hint_->setText(speed_->value() > 100 ? "Faster - the clip gets shorter"
                   : speed_->value() < 100 ? "Slower - the clip gets longer" : "Normal speed");
}

void SpeedDialog::durationEdited()
{
    const int64_t frames = cl::parseTimecode(duration_->text().toStdString(), fps_);
    if (frames <= 0) {
        speedEdited(); // invalid text: show the current length again
        return;
    }
    const QSignalBlocker block(speed_);
    speed_->setValue(sourceFrames_ / double(frames) * 100.0);
    duration_->setText(QString::fromStdString(cl::formatTimecode(frames, fps_)));
}

double SpeedDialog::speed() const
{
    return speed_->value() / 100.0;
}

bool SpeedDialog::keepPitch() const
{
    return keepPitch_->isChecked();
}

bool SpeedDialog::reverse() const
{
    return reverse_->isChecked();
}

bool SpeedDialog::ripple() const
{
    return ripple_->isChecked();
}
