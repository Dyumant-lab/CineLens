#pragma once

#include "engine/Model.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QSpinBox;

// Start screen / New Project (name, folder, format, frame rate, how clips fit) and, in
// Settings mode, Sequence Settings for the open project.
class NewProjectDialog : public QDialog {
    Q_OBJECT
public:
    enum class Mode { NewProject, Settings };
    NewProjectDialog(Mode mode, const cl::Sequence* current = nullptr, QWidget* parent = nullptr);

    QString projectName() const;
    QString projectFile() const; // folder + name + .cinelens
    bool matchFirstClip() const;
    int frameWidth() const;
    int frameHeight() const;
    cl::Rational frameRate() const;
    cl::FitMode fit() const;
    bool linearBlend() const; // Settings mode: blend layers in linear light
    bool hdrReferenceWhite() const; // Settings mode: HDR clips with reference white at 100 %
    // Set when the user picked a recent project or "Open..." instead of creating one.
    QString openPath() const { return openPath_; }

private:
    void presetChosen();
    void updateSummary();

    Mode mode_;
    QLineEdit* name_ = nullptr;
    QLineEdit* folder_ = nullptr;
    QListWidget* presets_ = nullptr;
    QSpinBox* width_ = nullptr;
    QSpinBox* height_ = nullptr;
    QComboBox* fps_ = nullptr;
    QComboBox* fit_ = nullptr;
    QCheckBox* linear_ = nullptr;
    QCheckBox* hdrWhite_ = nullptr;
    QLabel* summary_ = nullptr;
    QString openPath_;
};
