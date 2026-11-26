#pragma once

#include "engine/Model.h"

#include <QWidget>

#include <atomic>
#include <memory>
#include <functional>
#include <thread>
#include <vector>

class QCheckBox;
namespace cl { struct TrackPath; }
class QFontComboBox;
class QPlainTextEdit;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QSlider;
class QVBoxLayout;

// Effect Controls: Motion (position, scale), Opacity (with keyframes, fades, blend mode),
// Volume (with keyframes, fades) and Speed for the clips selected on the timeline.
class ClipInspector : public QWidget {
    Q_OBJECT
public:
    explicit ClipInspector(QWidget* parent = nullptr);
    ~ClipInspector() override;

    // Shows the selection. Values are read from the first selected video / audio clip; changes
    // apply to every selected clip of that kind.
    void setContext(const cl::Sequence* seq, const std::vector<int>& selected, int64_t playhead);
    void focusTitleText(); // puts the cursor in the title text box, all text selected
    // The viewer was clicked while picking a point to track: fractions of the sequence frame.
    void pointPicked(double x, double y);

signals:
    // `merge`: continuous changes (dragging a slider) collapse into one undo step.
    void editRequested(const QString& description, const std::function<void(cl::Sequence&)>& change, bool merge);
    void speedRequested();
    void stabilizerReady(); // an analysis finished: the viewer should draw the frame again
    void seekRequested(int64_t frame); // jump the playhead (to a keyframe)
    void pickPointRequested(bool on);  // the viewer should (stop) wait(ing) for a click on the picture (motion tracking)

private:
    QWidget* section(const QString& title);
    void refresh();
    // Sets a parameter on the selected clips: at the playhead when it is animated.
    void setParam(bool video, const QString& what, double value, bool merge);
    void setAnimated(bool video, bool on);
    void applyToSelected(bool video, const QString& what, const std::function<void(cl::Clip&)>& f, bool merge);
    void editTitle(const QString& what, const std::function<void(cl::TitleStyle&)>& f, bool merge);
    QPushButton* colorButton(const QString& tip, uint32_t cl::TitleStyle::*member);
    void buildTitleSection(QVBoxLayout* layout);
    void startStabilizerAnalysis();
    // Motion (position, scale, rotation): a change is a keyframe at the playhead when the property is animated.
    void setMotion(cl::Param cl::Clip::* member, const QString& what, double value, bool merge);
    void animateMotion(const std::vector<cl::Param cl::Clip::*>& members, bool on);
    void startReframeAnalysis();

    const cl::Sequence* seq_ = nullptr;
    std::vector<int> selected_;
    int64_t playhead_ = 0;
    bool updating_ = false;

    QLabel* title_ = nullptr;
    QLabel* empty_ = nullptr;
    QWidget* videoBox_ = nullptr;
    QWidget* titleBox_ = nullptr;
    QPlainTextEdit* text_ = nullptr;
    QFontComboBox* font_ = nullptr;
    QDoubleSpinBox* textSize_ = nullptr;
    QCheckBox* bold_ = nullptr;
    QCheckBox* italic_ = nullptr;
    QDoubleSpinBox* outline_ = nullptr;
    QCheckBox* shadow_ = nullptr;
    QCheckBox* textBox_ = nullptr;
    QComboBox* align_ = nullptr;
    QDoubleSpinBox* textX_ = nullptr;
    QDoubleSpinBox* textY_ = nullptr;
    std::vector<std::pair<QPushButton*, uint32_t cl::TitleStyle::*>> colorButtons_;
    QWidget* audioBox_ = nullptr;
    QWidget* speedBox_ = nullptr;
    QWidget* curvesBox_ = nullptr;
    class CurveEditor* curveEditor_ = nullptr;
    int curveChannel_ = 0; // 0 master, 1 red, 2 green, 3 blue
    std::vector<QPushButton*> curveButtons_;
    QWidget* lutBox_ = nullptr;
    QLabel* lutName_ = nullptr;
    QLabel* lutNote_ = nullptr;
    QDoubleSpinBox* lutIntensity_ = nullptr;
    QComboBox* lutPosition_ = nullptr;
    QWidget* keyBox_ = nullptr;
    QCheckBox* keyOn_ = nullptr;
    QPushButton* keyColor_ = nullptr;
    QDoubleSpinBox* keySim_ = nullptr;
    QDoubleSpinBox* keySmooth_ = nullptr;
    QDoubleSpinBox* keySpill_ = nullptr;
    QWidget* colorBox_ = nullptr;
    struct ColorRow {
        double cl::ColorGrade::*member;
        QSlider* slider;
        QDoubleSpinBox* spin;
    };
    std::vector<ColorRow> colorRows_;
    QWidget* transitionBox_ = nullptr;
    QComboBox* transType_ = nullptr;
    QDoubleSpinBox* transLength_ = nullptr;
    QLabel* transNote_ = nullptr;
    QComboBox* fit_ = nullptr;
    QDoubleSpinBox* posX_ = nullptr;
    QDoubleSpinBox* posY_ = nullptr;
    QDoubleSpinBox* scale_ = nullptr;
    QDoubleSpinBox* rotation_ = nullptr;
    QCheckBox* posAnim_ = nullptr;
    QCheckBox* scaleAnim_ = nullptr;
    QCheckBox* rotAnim_ = nullptr;
    QComboBox* keyEase_ = nullptr;
    QPushButton* keyPrev_ = nullptr;
    QPushButton* keyNext_ = nullptr;
    QPushButton* keyAdd_ = nullptr;
    QPushButton* keyDelete_ = nullptr;
    QSlider* opacitySlider_ = nullptr;
    QDoubleSpinBox* opacity_ = nullptr;
    QCheckBox* opacityAnim_ = nullptr;
    QComboBox* blend_ = nullptr;
    QSlider* volumeSlider_ = nullptr;
    QDoubleSpinBox* volume_ = nullptr;
    QCheckBox* volumeAnim_ = nullptr;
    QWidget* stabBox_ = nullptr;
    QCheckBox* stabOn_ = nullptr;
    QLabel* stabStatus_ = nullptr;
    QProgressBar* stabProgress_ = nullptr;
    QPushButton* stabCancel_ = nullptr;
    QPushButton* stabAnalyze_ = nullptr;
    QSlider* stabSmoothSlider_ = nullptr;
    QDoubleSpinBox* stabSmooth_ = nullptr;
    QComboBox* stabMethod_ = nullptr;
    QCheckBox* stabAuto_ = nullptr;
    QWidget* reframeBox_ = nullptr;
    QCheckBox* reframeOn_ = nullptr;
    QLabel* reframeStatus_ = nullptr;
    QProgressBar* reframeProgress_ = nullptr;
    QPushButton* reframeCancel_ = nullptr;
    QPushButton* reframeAnalyze_ = nullptr;
    QComboBox* reframeSpeed_ = nullptr;
    std::thread reframeThread_;
    std::atomic<bool> reframeCancelFlag_{false};
    bool reframeBusy_ = false;
    QWidget* trackBox_ = nullptr;
    QPushButton* trackPick_ = nullptr;
    QPushButton* trackAttach_ = nullptr;
    QLabel* trackStatus_ = nullptr;
    QProgressBar* trackProgress_ = nullptr;
    QPushButton* trackCancel_ = nullptr;
    std::shared_ptr<cl::TrackPath> track_; // the last tracked point (this session)
    int trackClipId_ = 0;                  // the clip it was tracked on
    std::thread trackThread_;
    std::atomic<bool> trackCancelFlag_{false};
    bool trackBusy_ = false;
    bool picking_ = false;
    std::thread stabThread_;
    std::atomic<bool> stabCancelFlag_{false};
    bool stabBusy_ = false;
    QCheckBox* nrOn_ = nullptr;
    QDoubleSpinBox* nrAmount_ = nullptr;
    QSlider* nrAmountSlider_ = nullptr;
    QDoubleSpinBox* nrSensitivity_ = nullptr;
    class EqEditor* eqEditor_ = nullptr;
    struct EqRow {
        QCheckBox* on;
        QDoubleSpinBox* freq;
        QDoubleSpinBox* gain;
        QDoubleSpinBox* q;
    };
    std::vector<EqRow> eqRows_;
    QWidget* blendBox_ = nullptr;
    QWidget* rampBox_ = nullptr;
    QDoubleSpinBox* rampSpin_ = nullptr;
    QCheckBox* rampAnim_ = nullptr;
    QComboBox* blendMode_ = nullptr;
    QLabel* speedLabel_ = nullptr;
};
