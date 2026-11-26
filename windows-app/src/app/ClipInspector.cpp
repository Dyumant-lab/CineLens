#include "ClipInspector.h"

#include "CurveEditor.h"
#include "EqEditor.h"
#include "engine/Curves.h"
#include "engine/Editing.h"
#include "engine/Lut.h"
#include "engine/PointTracker.h"
#include "engine/Renderer.h"
#include "engine/Reframe.h"
#include "engine/Stabilizer.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QSettings>
#include <QCheckBox>
#include <QColorDialog>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QEvent>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

constexpr double kVolumeMin = -60.0; // the spin box's lowest value means silence

QDoubleSpinBox* spin(double lo, double hi, int decimals, const QString& suffix, double step)
{
    auto* s = new QDoubleSpinBox;
    s->setRange(lo, hi);
    s->setDecimals(decimals);
    s->setSuffix(suffix);
    s->setSingleStep(step);
    s->setKeyboardTracking(false);
    s->setMinimumWidth(96);
    return s;
}

QPushButton* smallButton(const QString& text, const QString& tip)
{
    auto* b = new QPushButton(text);
    b->setToolTip(tip);
    b->setStyleSheet("padding: 3px 10px;");
    return b;
}

} // namespace

ClipInspector::ClipInspector(QWidget* parent) : QWidget(parent)
{
    auto* inner = new QWidget;
    auto* l = new QVBoxLayout(inner);
    l->setContentsMargins(12, 10, 12, 12);
    l->setSpacing(8);

    title_ = new QLabel;
    title_->setStyleSheet("font-weight: 600; font-size: 10pt; color: #f1f3f5;");
    title_->setWordWrap(true);
    empty_ = new QLabel("Click a clip on the timeline to adjust its\nposition, scale, opacity, blend mode and volume.");
    empty_->setAlignment(Qt::AlignCenter);
    empty_->setStyleSheet("color: #6e737d; padding-top: 30px;");
    l->addWidget(title_);
    l->addWidget(empty_);

    // ---- title text
    titleBox_ = new QWidget;
    auto* tl = new QVBoxLayout(titleBox_);
    tl->setContentsMargins(0, 0, 0, 0);
    buildTitleSection(tl);
    l->addWidget(titleBox_);

    // ---- video
    videoBox_ = new QWidget;
    auto* vl = new QVBoxLayout(videoBox_);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->addWidget(section("Motion"));
    auto* motion = new QFormLayout;
    posX_ = spin(-20000, 20000, 1, " px", 10);
    posY_ = spin(-20000, 20000, 1, " px", 10);
    scale_ = spin(1, 1000, 1, " %", 5);
    rotation_ = spin(-3600, 3600, 1, " deg", 1);
    rotation_->setToolTip("Turns the picture clockwise about its centre.");
    posAnim_ = new QCheckBox("Animate position");
    posAnim_->setToolTip("On: changes become keyframes at the playhead. Off: removes the keyframes.");
    scaleAnim_ = new QCheckBox("Animate");
    scaleAnim_->setToolTip(posAnim_->toolTip());
    rotAnim_ = new QCheckBox("Animate");
    rotAnim_->setToolTip(posAnim_->toolTip());
    auto* resetMotion = smallButton("Reset", "Back to centred, fitted to the frame");
    fit_ = new QComboBox;
    fit_->addItem("Fit - whole picture");
    fit_->addItem("Fill - cover the frame");
    fit_->setToolTip("For pictures whose shape differs from the frame: show everything (bars) or fill the frame (crop).");
    motion->addRow("Frame", fit_);
    motion->addRow("Position X", posX_);
    motion->addRow("Position Y", posY_);
    motion->addRow("", posAnim_);
    auto* scaleRow = new QHBoxLayout;
    scaleRow->addWidget(scale_, 1);
    scaleRow->addWidget(scaleAnim_);
    motion->addRow("Scale", scaleRow);
    auto* rotRow = new QHBoxLayout;
    rotRow->addWidget(rotation_, 1);
    rotRow->addWidget(rotAnim_);
    motion->addRow("Rotation", rotRow);
    // keyframe controls
    keyPrev_ = smallButton("<", "Previous keyframe");
    keyNext_ = smallButton(">", "Next keyframe");
    keyAdd_ = smallButton("+ Key", "Add a keyframe at the playhead for every animated property (keeps the value it has there)");
    keyDelete_ = smallButton("- Key", "Delete the keyframes at the playhead");
    keyEase_ = new QComboBox;
    for (cl::Ease e : {cl::Ease::Linear, cl::Ease::Smooth, cl::Ease::In, cl::Ease::Out, cl::Ease::Hold})
        keyEase_->addItem(cl::easeName(e), int(e));
    keyEase_->setToolTip("How the value travels from the keyframe at the playhead to the next one. Needs the playhead on a keyframe.");
    auto* keyRow = new QHBoxLayout;
    keyRow->addWidget(keyPrev_);
    keyRow->addWidget(keyAdd_);
    keyRow->addWidget(keyDelete_);
    keyRow->addWidget(keyNext_);
    keyRow->addStretch(1);
    motion->addRow("Keyframes", keyRow);
    motion->addRow("Interpolation", keyEase_);
    motion->addRow("", resetMotion);
    vl->addLayout(motion);

    vl->addWidget(section("Opacity"));
    auto* op = new QFormLayout;
    opacitySlider_ = new QSlider(Qt::Horizontal);
    opacitySlider_->setRange(0, 1000);
    opacity_ = spin(0, 100, 1, " %", 5);
    auto* opRow = new QHBoxLayout;
    opRow->addWidget(opacitySlider_, 1);
    opRow->addWidget(opacity_);
    opacityAnim_ = new QCheckBox("Animate (keyframes)");
    opacityAnim_->setToolTip("On: changes are keyframes at the playhead. Use the Pen tool (P) on the timeline to\n"
                             "drag keyframes. Off: removes the keyframes.");
    auto* opFades = new QHBoxLayout;
    auto* vFadeIn = smallButton("Fade In", "Fade the picture in over the first second");
    auto* vFadeOut = smallButton("Fade Out", "Fade the picture out over the last second");
    opFades->addWidget(vFadeIn);
    opFades->addWidget(vFadeOut);
    opFades->addStretch(1);
    blend_ = new QComboBox;
    for (cl::BlendMode m : cl::kBlendModes)
        blend_->addItem(cl::blendModeName(m), int(m));
    op->addRow("Opacity", opRow);
    op->addRow("", opacityAnim_);
    op->addRow("", opFades);
    op->addRow("Blend mode", blend_);
    vl->addLayout(op);

    // ---- stabiliser
    stabBox_ = new QWidget;
    auto* stl = new QVBoxLayout(stabBox_);
    stl->setContentsMargins(0, 0, 0, 0);
    stl->addWidget(section("Stabilizer"));
    {
        auto* form = new QFormLayout;
        stabOn_ = new QCheckBox("Stabilize");
        stabOn_->setToolTip("Steadies shaky footage. The camera motion of the file is analysed once (a bit faster than\n"
                            "playing it); after that the sliders work instantly. Turning it on starts the analysis.");
        stabStatus_ = new QLabel;
        stabStatus_->setWordWrap(true);
        stabStatus_->setStyleSheet("color: #8a8f99;");
        stabProgress_ = new QProgressBar;
        stabProgress_->setTextVisible(true);
        stabCancel_ = smallButton("Cancel", "Stop analysing");
        stabAnalyze_ = smallButton("Analyze", "Analyse the camera motion of this file");
        auto* progressRow = new QHBoxLayout;
        progressRow->addWidget(stabProgress_, 1);
        progressRow->addWidget(stabCancel_);
        progressRow->addWidget(stabAnalyze_);
        stabSmoothSlider_ = new QSlider(Qt::Horizontal);
        stabSmoothSlider_->setRange(0, 100);
        stabSmooth_ = spin(0, 100, 0, "", 5);
        stabSmooth_->setToolTip("How smooth the camera becomes. 50 averages about half a second of movement; 100 is\n"
                                "close to a tripod (a few seconds), low values only take out the fast shake.");
        auto* smoothRow = new QHBoxLayout;
        smoothRow->addWidget(stabSmoothSlider_, 1);
        smoothRow->addWidget(stabSmooth_);
        stabMethod_ = new QComboBox;
        stabMethod_->addItem("Position, rotation, scale");
        stabMethod_->addItem("Position only");
        stabMethod_->setToolTip("Position only is safer for gentle shake; the full method also levels the horizon and\n"
                                "evens out zoom wobble.");
        stabAuto_ = new QCheckBox("Auto-scale (zoom in to hide the borders)");
        stabAuto_->setToolTip("Zooms in just enough that no edge of the frame shows. Off: the edges are stretched.");
        form->addRow("", stabOn_);
        form->addRow("", stabStatus_);
        form->addRow("", progressRow);
        form->addRow("Smoothness", smoothRow);
        form->addRow("Method", stabMethod_);
        form->addRow("", stabAuto_);
        stl->addLayout(form);
        connect(stabOn_, &QCheckBox::toggled, this, [this](bool on) {
            if (updating_)
                return;
            applyToSelected(true, on ? "Stabilizer On" : "Stabilizer Off", [on](cl::Clip& c) { c.stab.enabled = on; }, false);
            if (on)
                startStabilizerAnalysis();
        });
        connect(stabAnalyze_, &QPushButton::clicked, this, [this] { startStabilizerAnalysis(); });
        connect(stabCancel_, &QPushButton::clicked, this, [this] { stabCancelFlag_ = true; });
        connect(stabSmoothSlider_, &QSlider::valueChanged, this, [this](int v) { stabSmooth_->setValue(v); });
        connect(stabSmooth_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
            {
                const QSignalBlocker block(stabSmoothSlider_);
                stabSmoothSlider_->setValue(int(std::lround(v)));
            }
            if (!updating_)
                applyToSelected(true, "Stabilizer", [v](cl::Clip& c) { c.stab.smoothness = v; }, true);
        });
        connect(stabMethod_, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (!updating_)
                applyToSelected(true, "Stabilizer", [i](cl::Clip& c) { c.stab.positionOnly = i == 1; }, false);
        });
        connect(stabAuto_, &QCheckBox::toggled, this, [this](bool on) {
            if (!updating_)
                applyToSelected(true, "Stabilizer", [on](cl::Clip& c) { c.stab.autoScale = on; }, false);
        });
    }

    // ---- auto reframe
    reframeBox_ = new QWidget;
    auto* rfl = new QVBoxLayout(reframeBox_);
    rfl->setContentsMargins(0, 0, 0, 0);
    rfl->addWidget(section("Auto Reframe"));
    {
        auto* form = new QFormLayout;
        reframeOn_ = new QCheckBox("Follow the subject");
        reframeOn_->setToolTip("For landscape footage in a vertical or square frame: the picture fills the frame and slides to keep\n"
                               "the subject in view. The subject is whatever moves and stands out (there is no face or object\n"
                               "recognition). Turning it on analyses the file once.");
        reframeStatus_ = new QLabel;
        reframeStatus_->setWordWrap(true);
        reframeStatus_->setStyleSheet("color: #8a8f99;");
        reframeProgress_ = new QProgressBar;
        reframeCancel_ = smallButton("Cancel", "Stop analysing");
        reframeAnalyze_ = smallButton("Analyze", "Look for the subject in this file");
        auto* progressRow = new QHBoxLayout;
        progressRow->addWidget(reframeProgress_, 1);
        progressRow->addWidget(reframeCancel_);
        progressRow->addWidget(reframeAnalyze_);
        reframeSpeed_ = new QComboBox;
        reframeSpeed_->addItem("Steady (slow, holds still)");
        reframeSpeed_->addItem("Normal");
        reframeSpeed_->addItem("Quick (follows closely)");
        reframeSpeed_->setCurrentIndex(1);
        reframeSpeed_->setToolTip("How closely the frame follows the subject. The frame holds still until the subject has moved a real\n"
                                  "distance, then eases after it, like a camera operator.");
        form->addRow("", reframeOn_);
        form->addRow("", reframeStatus_);
        form->addRow("", progressRow);
        form->addRow("Motion", reframeSpeed_);
        rfl->addLayout(form);
        connect(reframeOn_, &QCheckBox::toggled, this, [this](bool on) {
            if (updating_)
                return;
            applyToSelected(true, on ? "Auto Reframe On" : "Auto Reframe Off", [on](cl::Clip& c) { c.reframe.enabled = on; }, false);
            if (on)
                startReframeAnalysis();
        });
        connect(reframeAnalyze_, &QPushButton::clicked, this, [this] { startReframeAnalysis(); });
        connect(reframeCancel_, &QPushButton::clicked, this, [this] { reframeCancelFlag_ = true; });
        connect(reframeSpeed_, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (!updating_)
                applyToSelected(true, "Auto Reframe", [i](cl::Clip& c) { c.reframe.speed = i; }, false);
        });
    }

    // ---- motion tracking
    trackBox_ = new QWidget;
    auto* tkl = new QVBoxLayout(trackBox_);
    tkl->setContentsMargins(0, 0, 0, 0);
    tkl->addWidget(section("Motion Tracking"));
    {
        auto* form = new QFormLayout;
        trackPick_ = smallButton("Track a point...", "Click a spot on the picture in the viewer (at the frame where it is clearest); it is followed\n"
                                                    "through the whole clip. Works best on a corner or a patch with some texture.");
        trackAttach_ = smallButton("Attach to tracked point", "Makes the selected clip (a title, a picture) follow the tracked point: its Position gets keyframes\n"
                                                              "that keep it where it is now, relative to the point, at the playhead. The keyframes can be edited afterwards.");
        trackStatus_ = new QLabel;
        trackStatus_->setWordWrap(true);
        trackStatus_->setStyleSheet("color: #8a8f99;");
        trackProgress_ = new QProgressBar;
        trackCancel_ = smallButton("Cancel", "Stop tracking");
        auto* progressRow = new QHBoxLayout;
        progressRow->addWidget(trackProgress_, 1);
        progressRow->addWidget(trackCancel_);
        auto* buttons = new QHBoxLayout;
        buttons->addWidget(trackPick_);
        buttons->addWidget(trackAttach_);
        buttons->addStretch(1);
        form->addRow("", buttons);
        form->addRow("", trackStatus_);
        form->addRow("", progressRow);
        tkl->addLayout(form);
        connect(trackPick_, &QPushButton::clicked, this, [this] {
            picking_ = !picking_;
            emit pickPointRequested(picking_);
            refresh();
        });
        connect(trackCancel_, &QPushButton::clicked, this, [this] { trackCancelFlag_ = true; });
        connect(trackAttach_, &QPushButton::clicked, this, [this] {
            if (!track_ || !seq_)
                return;
            std::vector<int> ids;
            for (int id : selected_)
                if (id != trackClipId_ && seq_->findClip(id) && seq_->trackOf(id).type == cl::TrackType::Video)
                    ids.push_back(id);
            if (ids.empty())
                return;
            const auto track = track_;
            const int footId = trackClipId_;
            const int64_t anchor = playhead_;
            emit editRequested("Attach to Tracked Point", [ids, track, footId, anchor](cl::Sequence& s) {
                const cl::Clip* foot = s.findClip(footId);
                if (!foot)
                    return;
                const cl::Clip footage = *foot; // a copy: the target may be on the same track
                for (int id : ids)
                    if (cl::Clip* target = s.findClip(id))
                        cl::attachToTrack(s, footage, *track, *target, anchor);
            }, false);
        });
    }

    // ---- colour
    colorBox_ = new QWidget;
    auto* cbl = new QVBoxLayout(colorBox_);
    cbl->setContentsMargins(0, 0, 0, 0);
    cbl->addWidget(section("Colour"));
    auto* colorForm = new QFormLayout;
    struct Def {
        const char* label;
        double cl::ColorGrade::*member;
        double lo, hi;
        const char* suffix;
        const char* tip;
    };
    const Def defs[] = {
        {"Exposure", &cl::ColorGrade::exposure, -4, 4, " stops", "Brighter or darker, in photographic stops (applied in linear light)."},
        {"Contrast", &cl::ColorGrade::contrast, -100, 100, "", "Spreads or squeezes tones around mid grey."},
        {"Saturation", &cl::ColorGrade::saturation, 0, 200, " %", "0 % is black and white, 100 % unchanged."},
        {"Temperature", &cl::ColorGrade::temperature, -100, 100, "", "Negative is cooler (bluer), positive is warmer (redder)."},
        {"Tint", &cl::ColorGrade::tint, -100, 100, "", "Negative is greener, positive is more magenta."},
    };
    for (const Def& d : defs) {
        auto* slider = new QSlider(Qt::Horizontal);
        slider->setRange(int(d.lo * 10), int(d.hi * 10));
        auto* sp = spin(d.lo, d.hi, 1, d.suffix, 1);
        sp->setToolTip(d.tip);
        auto* row = new QHBoxLayout;
        row->addWidget(slider, 1);
        row->addWidget(sp);
        colorForm->addRow(d.label, row);
        colorRows_.push_back({d.member, slider, sp});
        connect(slider, &QSlider::valueChanged, this, [sp](int v) { sp->setValue(v / 10.0); });
        connect(sp, &QDoubleSpinBox::valueChanged, this, [this, slider, member = d.member](double v) {
            {
                const QSignalBlocker block(slider);
                slider->setValue(int(std::lround(v * 10)));
            }
            if (!updating_)
                applyToSelected(true, "Colour", [member, v](cl::Clip& c) { c.color.*member = v; }, true);
        });
    }
    auto* resetColor = smallButton("Reset", "Back to the original colours");
    colorForm->addRow("", resetColor);
    cbl->addLayout(colorForm);
    connect(resetColor, &QPushButton::clicked, this,
            [this] { applyToSelected(true, "Reset Colour", [](cl::Clip& c) { c.color = cl::ColorGrade{}; }, false); });

    // ---- curves
    curvesBox_ = new QWidget;
    auto* cvl = new QVBoxLayout(curvesBox_);
    cvl->setContentsMargins(0, 0, 0, 0);
    cvl->addWidget(section("Curves"));
    auto* channelRow = new QHBoxLayout;
    struct Channel {
        const char* name;
        QColor color;
    };
    const Channel channels[] = {{"Master", QColor(0xd7, 0xda, 0xe0)}, {"Red", QColor(0xff, 0x6b, 0x6b)},
                                {"Green", QColor(0x5f, 0xc8, 0x8c)}, {"Blue", QColor(0x4c, 0x8d, 0xff)}};
    for (int i = 0; i < 4; ++i) {
        auto* b = new QPushButton(channels[i].name);
        b->setCheckable(true);
        b->setStyleSheet(QString("QPushButton { padding: 3px 8px; border-bottom: 2px solid %1; }"
                                 "QPushButton:checked { background: #34373e; }").arg(channels[i].color.name()));
        curveButtons_.push_back(b);
        channelRow->addWidget(b);
    }
    curveButtons_[0]->setChecked(true);
    cvl->addLayout(channelRow);
    curveEditor_ = new CurveEditor;
    cvl->addWidget(curveEditor_, 0, Qt::AlignHCenter);
    auto* curveReset = smallButton("Reset this curve", "Back to a straight line");
    auto* curveResetAll = smallButton("Reset all", "Straighten all four curves");
    auto* curveButtonsRow = new QHBoxLayout;
    curveButtonsRow->addWidget(curveReset);
    curveButtonsRow->addWidget(curveResetAll);
    curveButtonsRow->addStretch(1);
    cvl->addLayout(curveButtonsRow);
    auto curveMember = [](cl::Clip& c, int channel) -> cl::Curve& {
        return channel == 1 ? c.curves.red : channel == 2 ? c.curves.green : channel == 3 ? c.curves.blue : c.curves.master;
    };
    for (int i = 0; i < 4; ++i)
        connect(curveButtons_[size_t(i)], &QPushButton::clicked, this, [this, i, channels = std::vector<QColor>{channels[0].color, channels[1].color, channels[2].color, channels[3].color}] {
            curveChannel_ = i;
            for (int k = 0; k < 4; ++k)
                curveButtons_[size_t(k)]->setChecked(k == i);
            curveEditor_->setColor(channels[size_t(i)]);
            refresh();
        });
    connect(curveEditor_, &CurveEditor::curveChanged, this, [this, curveMember](const cl::Curve& curve) {
        if (updating_)
            return;
        const int channel = curveChannel_;
        applyToSelected(true, "Curves", [curve, channel, curveMember](cl::Clip& c) { curveMember(c, channel) = curve; }, true);
    });
    connect(curveReset, &QPushButton::clicked, this, [this, curveMember] {
        const int channel = curveChannel_;
        applyToSelected(true, "Reset Curve", [channel, curveMember](cl::Clip& c) { curveMember(c, channel) = cl::Curve{}; }, false);
    });
    connect(curveResetAll, &QPushButton::clicked, this,
            [this] { applyToSelected(true, "Reset Curves", [](cl::Clip& c) { c.curves = cl::CurveSet{}; }, false); });

    // ---- LUT
    lutBox_ = new QWidget;
    auto* lbl = new QVBoxLayout(lutBox_);
    lbl->setContentsMargins(0, 0, 0, 0);
    lbl->addWidget(section("LUT"));
    auto* lutForm = new QFormLayout;
    auto* lutLoad = smallButton("Load .cube...", "Choose a LUT file (.cube, 1D or 3D)");
    auto* lutRemove = smallButton("Remove", "Take the LUT off this clip");
    lutName_ = new QLabel("None");
    lutName_->setWordWrap(true);
    lutNote_ = new QLabel;
    lutNote_->setWordWrap(true);
    lutNote_->setStyleSheet("color: #ff9a6b;");
    auto* lutButtons = new QHBoxLayout;
    lutButtons->addWidget(lutLoad);
    lutButtons->addWidget(lutRemove);
    lutButtons->addStretch(1);
    lutIntensity_ = spin(0, 100, 0, " %", 5);
    lutIntensity_->setToolTip("0 % leaves the picture alone, 100 % applies the LUT fully.");
    lutPosition_ = new QComboBox;
    lutPosition_->addItem("Before the colour correction  (camera log -> Rec.709 LUTs)", false);
    lutPosition_->addItem("After the colour correction  (creative looks)", true);
    lutForm->addRow("File", lutName_);
    lutForm->addRow("", lutButtons);
    lutForm->addRow("", lutNote_);
    lutForm->addRow("Intensity", lutIntensity_);
    lutForm->addRow("Applied", lutPosition_);
    lbl->addLayout(lutForm);
    connect(lutLoad, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(this, "Choose a LUT", QSettings().value("lut/lastDir").toString(),
                                                          "LUT files (*.cube);;All files (*)");
        if (file.isEmpty())
            return;
        QSettings().setValue("lut/lastDir", QFileInfo(file).absolutePath());
        std::string error;
        if (!cl::loadLut(file.toStdString(), error)) {
            QMessageBox::warning(this, "LUT", "That LUT cannot be used: " + QString::fromStdString(error));
            return;
        }
        applyToSelected(true, "Load LUT", [path = file.toStdString()](cl::Clip& c) {
            c.lut.path = path;
            if (c.lut.intensity <= 0)
                c.lut.intensity = 100;
        }, false);
    });
    connect(lutRemove, &QPushButton::clicked, this,
            [this] { applyToSelected(true, "Remove LUT", [](cl::Clip& c) { c.lut = cl::LutRef{}; }, false); });
    connect(lutIntensity_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_)
            applyToSelected(true, "LUT Intensity", [v](cl::Clip& c) { c.lut.intensity = v; }, true);
    });
    connect(lutPosition_, &QComboBox::currentIndexChanged, this, [this] {
        if (!updating_)
            applyToSelected(true, "LUT Position", [after = lutPosition_->currentData().toBool()](cl::Clip& c) { c.lut.afterGrade = after; }, false);
    });

    // ---- chroma key
    keyBox_ = new QWidget;
    auto* kbl = new QVBoxLayout(keyBox_);
    kbl->setContentsMargins(0, 0, 0, 0);
    kbl->addWidget(section("Chroma Key"));
    auto* keyForm = new QFormLayout;
    keyOn_ = new QCheckBox("Remove the background colour");
    keyColor_ = new QPushButton;
    keyColor_->setFixedSize(46, 24);
    keyColor_->setToolTip("Key colour: click to choose, or use the Green / Blue buttons");
    auto* keyGreen = smallButton("Green", "Key out a green screen");
    auto* keyBlue = smallButton("Blue", "Key out a blue screen");
    auto* keyColorRow = new QHBoxLayout;
    keyColorRow->addWidget(keyColor_);
    keyColorRow->addWidget(keyGreen);
    keyColorRow->addWidget(keyBlue);
    keyColorRow->addStretch(1);
    keySim_ = spin(0, 100, 0, "", 1);
    keySim_->setToolTip("How far from the key colour a pixel can be and still disappear.");
    keySmooth_ = spin(0, 100, 0, "", 1);
    keySmooth_->setToolTip("Width of the soft edge between removed and kept.");
    keySpill_ = spin(0, 100, 0, " %", 5);
    keySpill_->setToolTip("Removes the key colour's tint from the edges of the subject.");
    keyForm->addRow("", keyOn_);
    keyForm->addRow("Colour", keyColorRow);
    keyForm->addRow("Similarity", keySim_);
    keyForm->addRow("Smoothness", keySmooth_);
    keyForm->addRow("Spill removal", keySpill_);
    kbl->addLayout(keyForm);
    auto keyEdit = [this](const QString& what, std::function<void(cl::ChromaKey&)> f, bool merge) {
        if (!updating_)
            applyToSelected(true, what, [f](cl::Clip& c) { f(c.key); }, merge);
    };
    connect(keyOn_, &QCheckBox::toggled, this, [keyEdit](bool on) { keyEdit(on ? "Chroma Key On" : "Chroma Key Off", [on](cl::ChromaKey& k) { k.enabled = on; }, false); });
    connect(keySim_, &QDoubleSpinBox::valueChanged, this, [keyEdit](double v) { keyEdit("Key Similarity", [v](cl::ChromaKey& k) { k.similarity = v; }, true); });
    connect(keySmooth_, &QDoubleSpinBox::valueChanged, this, [keyEdit](double v) { keyEdit("Key Smoothness", [v](cl::ChromaKey& k) { k.smoothness = v; }, true); });
    connect(keySpill_, &QDoubleSpinBox::valueChanged, this, [keyEdit](double v) { keyEdit("Key Spill", [v](cl::ChromaKey& k) { k.spill = v; }, true); });
    connect(keyGreen, &QPushButton::clicked, this, [keyEdit] { keyEdit("Key Colour", [](cl::ChromaKey& k) { k.color = 0xFF00FF00; }, false); });
    connect(keyBlue, &QPushButton::clicked, this, [keyEdit] { keyEdit("Key Colour", [](cl::ChromaKey& k) { k.color = 0xFF0000FF; }, false); });
    connect(keyColor_, &QPushButton::clicked, this, [this, keyEdit] {
        const cl::Clip* c = nullptr;
        for (int id : selected_)
            if (const cl::Clip* x = seq_->findClip(id); x && seq_->trackOf(id).type == cl::TrackType::Video)
                c = x;
        if (!c)
            return;
        const QColor chosen = QColorDialog::getColor(QColor::fromRgba(c->key.color), this, "Key colour");
        if (chosen.isValid())
            keyEdit("Key Colour", [v = chosen.rgba()](cl::ChromaKey& k) { k.color = v; }, false);
    });

    // ---- transition at the start of the clip
    transitionBox_ = new QWidget;
    auto* trl = new QVBoxLayout(transitionBox_);
    trl->setContentsMargins(0, 0, 0, 0);
    trl->addWidget(section("Transition (at the cut before this clip)"));
    auto* trf = new QFormLayout;
    transType_ = new QComboBox;
    transType_->addItem("None", int(cl::TransitionType::None));
    for (cl::TransitionType t : cl::kTransitionTypes)
        transType_->addItem(cl::transitionName(t), int(t));
    transLength_ = spin(0.1, 10, 2, " s", 0.25);
    transNote_ = new QLabel;
    transNote_->setWordWrap(true);
    transNote_->setStyleSheet("color: #8a8f99;");
    trf->addRow("Type", transType_);
    trf->addRow("Length", transLength_);
    trf->addRow("", transNote_);
    trl->addLayout(trf);

    // ---- audio
    audioBox_ = new QWidget;
    auto* al = new QVBoxLayout(audioBox_);
    al->setContentsMargins(0, 0, 0, 0);
    al->addWidget(section("Volume"));
    auto* vol = new QFormLayout;
    volumeSlider_ = new QSlider(Qt::Horizontal);
    volumeSlider_->setRange(int(kVolumeMin * 10), 150);
    volume_ = spin(kVolumeMin, 15, 1, " dB", 1);
    volume_->setSpecialValueText("Silent");
    auto* volRow = new QHBoxLayout;
    volRow->addWidget(volumeSlider_, 1);
    volRow->addWidget(volume_);
    volumeAnim_ = new QCheckBox("Animate (keyframes)");
    volumeAnim_->setToolTip(opacityAnim_->toolTip());
    auto* aFades = new QHBoxLayout;
    auto* aFadeIn = smallButton("Fade In", "Fade the sound in over the first second");
    auto* aFadeOut = smallButton("Fade Out", "Fade the sound out over the last second");
    aFades->addWidget(aFadeIn);
    aFades->addWidget(aFadeOut);
    aFades->addStretch(1);
    vol->addRow("Level", volRow);
    vol->addRow("", volumeAnim_);
    vol->addRow("", aFades);
    al->addLayout(vol);

    // ---- noise reduction
    al->addWidget(section("Noise Reduction"));
    {
        auto* form = new QFormLayout;
        nrOn_ = new QCheckBox("On");
        nrOn_->setToolTip("Turns down steady noise: hiss, hum, fans, air conditioning, room tone.\n"
                          "The noise is learned from the quietest moments of the clip, so it works best when the\n"
                          "clip has a few quiet gaps. Non-stop tones (a held note, a hum under everything) count as noise.");
        nrAmount_ = spin(0, 40, 1, " dB", 1);
        nrAmount_->setToolTip("How far steady noise is turned down. 10-15 dB sounds natural; more can make voices thin.");
        nrAmountSlider_ = new QSlider(Qt::Horizontal);
        nrAmountSlider_->setRange(0, 400);
        nrSensitivity_ = spin(-10, 10, 1, " dB", 1);
        nrSensitivity_->setToolTip("Negative: keep more of the sound (safer). Positive: treat more of it as noise\n"
                                   "(removes more, but can eat quiet detail).");
        auto* row = new QHBoxLayout;
        row->addWidget(nrAmountSlider_, 1);
        row->addWidget(nrAmount_);
        form->addRow("", nrOn_);
        form->addRow("Reduction", row);
        form->addRow("Sensitivity", nrSensitivity_);
        al->addLayout(form);
        connect(nrOn_, &QCheckBox::toggled, this, [this](bool on) {
            if (!updating_)
                applyToSelected(false, "Noise Reduction", [on](cl::Clip& c) { c.nr.enabled = on; }, false);
        });
        connect(nrAmountSlider_, &QSlider::valueChanged, this, [this](int v) { nrAmount_->setValue(v / 10.0); });
        connect(nrAmount_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
            {
                const QSignalBlocker block(nrAmountSlider_);
                nrAmountSlider_->setValue(int(std::lround(v * 10)));
            }
            if (!updating_)
                applyToSelected(false, "Noise Reduction", [v](cl::Clip& c) { c.nr.reductionDb = v; }, true);
        });
        connect(nrSensitivity_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
            if (!updating_)
                applyToSelected(false, "Noise Reduction", [v](cl::Clip& c) { c.nr.sensitivity = v; }, true);
        });
    }

    // ---- equaliser
    al->addWidget(section("Equalizer"));
    eqEditor_ = new EqEditor;
    al->addWidget(eqEditor_);
    {
        const char* const names[cl::kEqBands] = {"High-pass", "Low shelf", "Bell 1", "Bell 2", "High shelf", "Low-pass"};
        auto* grid = new QGridLayout;
        grid->setHorizontalSpacing(6);
        for (int i = 0; i < cl::kEqBands; ++i) {
            EqRow row;
            row.on = new QCheckBox(names[i]);
            row.freq = spin(20, 20000, 0, " Hz", 10);
            row.freq->setMinimumWidth(78);
            row.gain = spin(-cl::kEqMaxGainDb, cl::kEqMaxGainDb, 1, " dB", 0.5);
            row.gain->setMinimumWidth(70);
            row.q = spin(0.1, 10, 2, "", 0.1);
            row.q->setMinimumWidth(56);
            row.q->setPrefix("Q ");
            const cl::EqKind kind = cl::eqKindOf(i);
            if (kind == cl::EqKind::HighPass || kind == cl::EqKind::LowPass) {
                row.gain->setEnabled(false); // the filters have no gain
            }
            grid->addWidget(row.on, i, 0);
            grid->addWidget(row.freq, i, 1);
            grid->addWidget(row.gain, i, 2);
            grid->addWidget(row.q, i, 3);
            eqRows_.push_back(row);
            auto editBand = [this, i](double cl::EqBand::*member) {
                return [this, i, member](double v) {
                    if (!updating_)
                        applyToSelected(false, "Equalizer", [i, member, v](cl::Clip& c) { c.eq.bands[i].*member = v; }, true);
                };
            };
            connect(row.on, &QCheckBox::toggled, this, [this, i](bool v) {
                if (!updating_)
                    applyToSelected(false, "Equalizer", [i, v](cl::Clip& c) { c.eq.bands[i].enabled = v; }, false);
            });
            connect(row.freq, &QDoubleSpinBox::valueChanged, this, editBand(&cl::EqBand::freq));
            connect(row.gain, &QDoubleSpinBox::valueChanged, this, editBand(&cl::EqBand::gainDb));
            connect(row.q, &QDoubleSpinBox::valueChanged, this, editBand(&cl::EqBand::q));
        }
        al->addLayout(grid);
        auto* eqReset = smallButton("Reset", "Switch every band off and put them back where they started");
        auto* eqRow = new QHBoxLayout;
        eqRow->addWidget(eqReset);
        eqRow->addStretch(1);
        al->addLayout(eqRow);
        connect(eqReset, &QPushButton::clicked, this,
                [this] { applyToSelected(false, "Reset Equalizer", [](cl::Clip& c) { c.eq = cl::AudioEq{}; }, false); });
        connect(eqEditor_, &EqEditor::eqChanged, this, [this](const cl::AudioEq& eq) {
            if (!updating_)
                applyToSelected(false, "Equalizer", [eq](cl::Clip& c) { c.eq = eq; }, true);
        });
    }

    // ---- speed
    speedBox_ = new QWidget;
    auto* sl = new QVBoxLayout(speedBox_);
    sl->setContentsMargins(0, 0, 0, 0);
    sl->addWidget(section("Speed"));
    auto* sp = new QHBoxLayout;
    speedLabel_ = new QLabel;
    auto* speedButton = smallButton("Change...", "Clip Speed / Duration (Ctrl+R)");
    sp->addWidget(speedLabel_, 1);
    sp->addWidget(speedButton);
    sl->addLayout(sp);
    rampSpin_ = spin(5, 1000, 0, " %", 10);
    rampSpin_->setToolTip("A multiplier on the clip's speed at the playhead: 100 % is the speed set above. Animate it to ramp\n"
                          "the speed up and down within the clip (the picture follows the curve exactly; with Between frames\n"
                          "set to Optical flow the slow parts stay smooth). The sound keeps its speed.");
    rampAnim_ = new QCheckBox("Animate");
    rampAnim_->setToolTip("On: changes become keyframes at the playhead. Off: removes the keyframes. Use + Key / - Key and the\n"
                          "Interpolation choice in Motion to shape the ramp.");
    rampBox_ = new QWidget;
    auto* rampRow = new QHBoxLayout(rampBox_);
    rampRow->setContentsMargins(0, 0, 0, 0);
    rampRow->addWidget(new QLabel("Speed ramp"));
    rampRow->addWidget(rampSpin_, 1);
    rampRow->addWidget(rampAnim_);
    sl->addWidget(rampBox_);
    connect(rampSpin_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_)
            setMotion(&cl::Clip::speedRamp, "Speed Ramp", v / 100.0, true);
    });
    connect(rampAnim_, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_)
            animateMotion({&cl::Clip::speedRamp}, on);
    });
    blendMode_ = new QComboBox;
    blendMode_->addItem("Frame sampling (nearest frame)");
    blendMode_->addItem("Frame blending");
    blendMode_->addItem("Optical flow");
    blendMode_->setToolTip("What to show between two source frames (slow motion, frame-rate conversion):\n"
                           "Frame sampling repeats the nearest frame (fast, stutters in slow motion).\n"
                           "Frame blending mixes the two neighbouring frames (smooth, ghosts on fast action).\n"
                           "Optical flow rebuilds the picture from the motion between the frames (smoothest, can warp\n"
                           "fine detail where things are hidden or revealed; slower).");
    auto* blendRow = new QHBoxLayout;
    blendRow->addWidget(new QLabel("Between frames"));
    blendRow->addWidget(blendMode_, 1);
    blendBox_ = new QWidget;
    blendBox_->setLayout(blendRow);
    blendRow->setContentsMargins(0, 0, 0, 0);
    sl->addWidget(blendBox_);
    connect(blendMode_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (!updating_)
            applyToSelected(true, "Frame Mode", [i](cl::Clip& c) { c.frameMode = i == 2 ? cl::FrameMode::OpticalFlow : i == 1 ? cl::FrameMode::Blend : cl::FrameMode::Sample; }, false);
    });

    l->addWidget(videoBox_);
    l->addWidget(transitionBox_);   // only shown at a cut, so keep it up top where it is easy to find
    l->addWidget(stabBox_);
    l->addWidget(reframeBox_);
    l->addWidget(trackBox_);
    l->addWidget(colorBox_);
    l->addWidget(lutBox_);
    l->addWidget(curvesBox_);
    l->addWidget(keyBox_);
    l->addWidget(audioBox_);
    l->addWidget(speedBox_);
    l->addStretch(1);

    auto* scroll = new QScrollArea;
    scroll->setWidget(inner);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet("QScrollArea { background: #1f2125; } QScrollArea > QWidget > QWidget { background: #1f2125; }");
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(scroll);

    // The wheel scrolls the panel; it only changes a field that has been clicked into.
    struct WheelGuard : QObject {
        using QObject::QObject;
        bool eventFilter(QObject* o, QEvent* e) override {
            if (e->type() != QEvent::Wheel)
                return false;
            auto* w = qobject_cast<QWidget*>(o);
            if (!w || w->hasFocus())
                return false;
            e->ignore();   // let the scroll area have it
            return true;
        }
    };
    auto* wheelGuard = new WheelGuard(this);
    for (auto* w : inner->findChildren<QWidget*>()) {
        if (qobject_cast<QAbstractSpinBox*>(w) || qobject_cast<QSlider*>(w) || qobject_cast<QComboBox*>(w)) {
            w->setFocusPolicy(Qt::StrongFocus);
            w->installEventFilter(wheelGuard);
        }
    }

    // ---- wiring
    auto motionEdit = [this](const QString& what, auto setter) {
        return [this, what, setter](double v) {
            if (!updating_)
                applyToSelected(true, what, [setter, v](cl::Clip& c) { setter(c, v); }, true);
        };
    };
    (void)motionEdit;
    connect(posX_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_)
            setMotion(&cl::Clip::posX, "Position", v, true);
    });
    connect(posY_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_)
            setMotion(&cl::Clip::posY, "Position", v, true);
    });
    connect(scale_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_)
            setMotion(&cl::Clip::scale, "Scale", v / 100.0, true);
    });
    connect(rotation_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_)
            setMotion(&cl::Clip::rotation, "Rotation", v, true);
    });
    connect(posAnim_, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_)
            animateMotion({&cl::Clip::posX, &cl::Clip::posY}, on);
    });
    connect(scaleAnim_, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_)
            animateMotion({&cl::Clip::scale}, on);
    });
    connect(rotAnim_, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_)
            animateMotion({&cl::Clip::rotation}, on);
    });
    // keyframe navigation and editing, on the first selected video clip
    auto firstVideo = [this]() -> const cl::Clip* {
        if (seq_)
            for (int id : selected_)
                if (const cl::Clip* c = seq_->findClip(id); c && seq_->trackOf(id).type == cl::TrackType::Video)
                    return c;
        return nullptr;
    };
    auto jump = [this, firstVideo](bool forward) {
        const cl::Clip* c = firstVideo();
        if (!c)
            return;
        const double rel = double(playhead_ - c->start);
        double best = forward ? 1e18 : -1e18;
        bool found = false;
        for (const cl::Param* p : {&c->posX, &c->posY, &c->scale, &c->rotation, &c->speedRamp})
            for (const cl::Keyframe& k : p->keys)
                if (forward ? (k.frame > rel + 0.5 && k.frame < best) : (k.frame < rel - 0.5 && k.frame > best)) {
                    best = k.frame;
                    found = true;
                }
        if (found)
            emit seekRequested(c->start + int64_t(std::llround(best)));
    };
    connect(keyPrev_, &QPushButton::clicked, this, [jump] { jump(false); });
    connect(keyNext_, &QPushButton::clicked, this, [jump] { jump(true); });
    connect(keyAdd_, &QPushButton::clicked, this, [this] {
        const int64_t playhead = playhead_;
        applyToSelected(true, "Add Keyframe", [playhead](cl::Clip& c) {
            const double rel = double(std::clamp<int64_t>(playhead - c.start, 0, c.duration));
            for (cl::Param* p : {&c.posX, &c.posY, &c.scale, &c.rotation, &c.speedRamp})
                if (p->animated())
                    p->setKey(rel, p->at(rel));
        }, false);
    });
    connect(keyDelete_, &QPushButton::clicked, this, [this] {
        const int64_t playhead = playhead_;
        applyToSelected(true, "Delete Keyframe", [playhead](cl::Clip& c) {
            const double rel = double(std::clamp<int64_t>(playhead - c.start, 0, c.duration));
            for (cl::Param* p : {&c.posX, &c.posY, &c.scale, &c.rotation, &c.speedRamp})
                for (size_t i = 0; i < p->keys.size(); ++i)
                    if (std::abs(p->keys[i].frame - rel) < 0.5) {
                        p->removeKey(i);
                        break;
                    }
        }, false);
    });
    connect(keyEase_, &QComboBox::currentIndexChanged, this, [this] {
        if (updating_)
            return;
        const auto ease = cl::Ease(keyEase_->currentData().toInt());
        const int64_t playhead = playhead_;
        applyToSelected(true, "Keyframe Interpolation", [ease, playhead](cl::Clip& c) {
            const double rel = double(std::clamp<int64_t>(playhead - c.start, 0, c.duration));
            for (cl::Param* p : {&c.posX, &c.posY, &c.scale, &c.rotation, &c.speedRamp})
                if (cl::Keyframe* k = p->keyAt(rel))
                    k->ease = ease;
        }, false);
    });
    connect(fit_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (!updating_)
            applyToSelected(true, i == 1 ? "Fill Frame" : "Fit Frame",
                            [i](cl::Clip& c) { c.fit = i == 1 ? cl::FitMode::Fill : cl::FitMode::Fit; }, false);
    });
    connect(resetMotion, &QPushButton::clicked, this, [this] {
        applyToSelected(true, "Reset Motion", [](cl::Clip& c) {
            c.posX = cl::Param{0.0};
            c.posY = cl::Param{0.0};
            c.scale = cl::Param{1.0};
            c.rotation = cl::Param{0.0};
        }, false);
    });

    connect(opacitySlider_, &QSlider::valueChanged, this, [this](int v) {
        if (!updating_)
            setParam(true, "Opacity", v / 1000.0, true);
    });
    connect(opacity_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_)
            setParam(true, "Opacity", v / 100.0, true);
    });
    connect(opacityAnim_, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_)
            setAnimated(true, on);
    });
    connect(blend_, &QComboBox::currentIndexChanged, this, [this] {
        if (updating_)
            return;
        const auto mode = cl::BlendMode(blend_->currentData().toInt());
        applyToSelected(true, "Blend Mode", [mode](cl::Clip& c) { c.blend = mode; }, false);
    });

    connect(transType_, &QComboBox::currentIndexChanged, this, [this] {
        if (updating_ || !seq_)
            return;
        const auto type = cl::TransitionType(transType_->currentData().toInt());
        const int64_t frames = std::max<int64_t>(2, std::llround(transLength_->value() * seq_->fps.toDouble()));
        std::vector<int> ids;
        for (int id : selected_)
            if (seq_->findClip(id) && seq_->trackOf(id).type == cl::TrackType::Video) {
                ids.push_back(id);
                break; // the transition shown belongs to the first selected video clip
            }
        if (ids.empty())
            return;
        emit editRequested(type == cl::TransitionType::None ? "Remove Transition" : QString("Add ") + cl::transitionName(type),
                           [ids, type, frames](cl::Sequence& s) { cl::edit::setTransition(s, ids, type, frames); }, false);
    });
    connect(transLength_, &QDoubleSpinBox::valueChanged, this, [this](double seconds) {
        if (updating_ || !seq_)
            return;
        const int64_t frames = std::max<int64_t>(2, std::llround(seconds * seq_->fps.toDouble()));
        std::vector<int> ids;
        for (int id : selected_)
            if (seq_->findClip(id) && seq_->trackOf(id).type == cl::TrackType::Video) {
                ids.push_back(id);
                break;
            }
        emit editRequested("Transition Length", [ids, frames](cl::Sequence& s) {
            for (int id : ids)
                if (cl::Clip* c = s.findClip(id); c && c->transition.type != cl::TransitionType::None)
                    c->transition.frames = frames;
        }, true);
    });

    connect(volumeSlider_, &QSlider::valueChanged, this, [this](int v) {
        if (!updating_)
            setParam(false, "Volume", v <= kVolumeMin * 10 ? cl::kSilenceDb : v / 10.0, true);
    });
    connect(volume_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_)
            setParam(false, "Volume", v <= kVolumeMin ? cl::kSilenceDb : v, true);
    });
    connect(volumeAnim_, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_)
            setAnimated(false, on);
    });

    auto fade = [this](bool video, bool in) {
        return [this, video, in] {
            std::vector<int> ids;
            for (int id : selected_)
                if (seq_->findClip(id) && (seq_->trackOf(id).type == cl::TrackType::Video) == video)
                    ids.push_back(id);
            const int64_t second = std::llround(seq_->fps.toDouble());
            emit editRequested(in ? "Fade In" : "Fade Out",
                               [ids, in, second](cl::Sequence& s) { cl::edit::fade(s, ids, in, second); }, false);
        };
    };
    connect(vFadeIn, &QPushButton::clicked, this, fade(true, true));
    connect(vFadeOut, &QPushButton::clicked, this, fade(true, false));
    connect(aFadeIn, &QPushButton::clicked, this, fade(false, true));
    connect(aFadeOut, &QPushButton::clicked, this, fade(false, false));
    connect(speedButton, &QPushButton::clicked, this, &ClipInspector::speedRequested);

    refresh();
}

QPushButton* ClipInspector::colorButton(const QString& tip, uint32_t cl::TitleStyle::*member)
{
    auto* b = new QPushButton;
    b->setToolTip(tip);
    b->setFixedSize(46, 24);
    connect(b, &QPushButton::clicked, this, [this, tip, member] {
        const cl::Clip* c = nullptr;
        for (int id : selected_)
            if (const cl::Clip* x = seq_->findClip(id); x && x->title)
                c = x;
        if (!c)
            return;
        const QColor chosen =
            QColorDialog::getColor(QColor::fromRgba((*c->title).*member), this, tip, QColorDialog::ShowAlphaChannel);
        if (chosen.isValid())
            editTitle(tip, [member, v = chosen.rgba()](cl::TitleStyle& s) { s.*member = v; }, false);
    });
    colorButtons_.emplace_back(b, member);
    return b;
}

void ClipInspector::buildTitleSection(QVBoxLayout* layout)
{
    layout->addWidget(section("Text"));
    text_ = new QPlainTextEdit;
    text_->setFixedHeight(64);
    text_->setPlaceholderText("Type your title (Enter for a new line)");
    layout->addWidget(text_);

    auto* form = new QFormLayout;
    font_ = new QFontComboBox;
    textSize_ = spin(1, 50, 1, " %", 0.5);
    textSize_->setToolTip("Text height as a percentage of the frame height");
    bold_ = new QCheckBox("Bold");
    italic_ = new QCheckBox("Italic");
    auto* styleRow = new QHBoxLayout;
    styleRow->addWidget(bold_);
    styleRow->addWidget(italic_);
    styleRow->addWidget(colorButton("Text colour", &cl::TitleStyle::color));
    styleRow->addStretch(1);
    outline_ = spin(0, 30, 1, " %", 1);
    outline_->setToolTip("Outline thickness as a percentage of the text size");
    auto* outlineRow = new QHBoxLayout;
    outlineRow->addWidget(outline_);
    outlineRow->addWidget(colorButton("Outline colour", &cl::TitleStyle::outlineColor));
    outlineRow->addStretch(1);
    shadow_ = new QCheckBox("Drop shadow");
    auto* shadowRow = new QHBoxLayout;
    shadowRow->addWidget(shadow_);
    shadowRow->addWidget(colorButton("Shadow colour", &cl::TitleStyle::shadowColor));
    shadowRow->addStretch(1);
    textBox_ = new QCheckBox("Background box");
    auto* boxRow = new QHBoxLayout;
    boxRow->addWidget(textBox_);
    boxRow->addWidget(colorButton("Box colour", &cl::TitleStyle::boxColor));
    boxRow->addStretch(1);
    align_ = new QComboBox;
    align_->addItems({"Left", "Centre", "Right"});
    textX_ = spin(-50, 150, 1, " %", 1);
    textY_ = spin(-50, 150, 1, " %", 1);
    auto* presets = new QHBoxLayout;
    auto* centre = smallButton("Centre", "Middle of the frame");
    auto* lower = smallButton("Lower third", "Name / caption position");
    auto* topButton = smallButton("Top", "Near the top edge");
    presets->addWidget(centre);
    presets->addWidget(lower);
    presets->addWidget(topButton);
    presets->addStretch(1);

    form->addRow("Font", font_);
    form->addRow("Size", textSize_);
    form->addRow("Style", styleRow);
    form->addRow("Outline", outlineRow);
    form->addRow("", shadowRow);
    form->addRow("", boxRow);
    form->addRow("Align", align_);
    form->addRow("Centre X", textX_);
    form->addRow("Centre Y", textY_);
    form->addRow("Place", presets);
    layout->addLayout(form);

    connect(text_, &QPlainTextEdit::textChanged, this, [this] {
        if (!updating_)
            editTitle("Edit Text", [t = text_->toPlainText().toStdString()](cl::TitleStyle& s) { s.text = t; }, true);
    });
    connect(font_, &QFontComboBox::currentFontChanged, this, [this](const QFont& f) {
        if (!updating_)
            editTitle("Font", [name = f.family().toStdString()](cl::TitleStyle& s) { s.font = name; }, false);
    });
    connect(textSize_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_)
            editTitle("Text Size", [v](cl::TitleStyle& s) { s.size = v / 100.0; }, true);
    });
    connect(bold_, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_)
            editTitle("Bold", [on](cl::TitleStyle& s) { s.bold = on; }, false);
    });
    connect(italic_, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_)
            editTitle("Italic", [on](cl::TitleStyle& s) { s.italic = on; }, false);
    });
    connect(outline_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_)
            editTitle("Outline", [v](cl::TitleStyle& s) { s.outline = v / 100.0; }, true);
    });
    connect(shadow_, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_)
            editTitle("Shadow", [on](cl::TitleStyle& s) { s.shadow = on; }, false);
    });
    connect(textBox_, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_)
            editTitle("Background Box", [on](cl::TitleStyle& s) { s.box = on; }, false);
    });
    connect(align_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (!updating_)
            editTitle("Align", [i](cl::TitleStyle& s) { s.align = i; }, false);
    });
    connect(textX_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_)
            editTitle("Text Position", [v](cl::TitleStyle& s) { s.x = v / 100.0; }, true);
    });
    connect(textY_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_)
            editTitle("Text Position", [v](cl::TitleStyle& s) { s.y = v / 100.0; }, true);
    });
    auto place = [this](double x, double y, int align) {
        return [this, x, y, align] {
            editTitle("Place Title", [x, y, align](cl::TitleStyle& s) {
                s.x = x;
                s.y = y;
                s.align = align;
            }, false);
        };
    };
    connect(centre, &QPushButton::clicked, this, place(0.5, 0.5, 1));
    connect(lower, &QPushButton::clicked, this, place(0.3, 0.8, 0));
    connect(topButton, &QPushButton::clicked, this, place(0.5, 0.12, 1));
}

void ClipInspector::focusTitleText()
{
    text_->setFocus();
    text_->selectAll();
}

void ClipInspector::editTitle(const QString& what, const std::function<void(cl::TitleStyle&)>& f, bool merge)
{
    applyToSelected(true, what, [f](cl::Clip& c) {
        if (!c.title)
            return;
        auto style = std::make_shared<cl::TitleStyle>(*c.title);
        f(*style);
        c.title = style;
    }, merge);
}

QWidget* ClipInspector::section(const QString& title)
{
    auto* label = new QLabel(title.toUpper());
    label->setStyleSheet("color: #4c8dff; font-weight: 600; padding-top: 10px; padding-bottom: 2px;");
    return label;
}

void ClipInspector::setContext(const cl::Sequence* seq, const std::vector<int>& selected, int64_t playhead)
{
    seq_ = seq;
    selected_ = selected;
    playhead_ = playhead;
    refresh();
}

void ClipInspector::applyToSelected(bool video, const QString& what, const std::function<void(cl::Clip&)>& f, bool merge)
{
    std::vector<int> ids;
    for (int id : selected_)
        if (seq_->findClip(id) && (seq_->trackOf(id).type == cl::TrackType::Video) == video
            && !seq_->track(seq_->trackOf(id))->locked)
            ids.push_back(id);
    if (ids.empty())
        return;
    emit editRequested(what, [ids, f](cl::Sequence& s) {
        for (int id : ids)
            if (cl::Clip* c = s.findClip(id))
                f(*c);
    }, merge);
}

void ClipInspector::setParam(bool video, const QString& what, double value, bool merge)
{
    const int64_t playhead = playhead_;
    applyToSelected(video, what, [video, value, playhead](cl::Clip& c) {
        cl::Param& p = video ? c.opacity : c.volume;
        if (p.animated())
            p.setKey(double(std::clamp<int64_t>(playhead - c.start, 0, c.duration)), value);
        else
            p.value = value;
    }, merge);
}

void ClipInspector::setMotion(cl::Param cl::Clip::* member, const QString& what, double value, bool merge)
{
    const int64_t playhead = playhead_;
    applyToSelected(true, what, [member, value, playhead](cl::Clip& c) {
        cl::Param& p = c.*member;
        if (p.animated())
            p.setKey(double(std::clamp<int64_t>(playhead - c.start, 0, c.duration)), value);
        else
            p.value = value;
    }, merge);
}

void ClipInspector::animateMotion(const std::vector<cl::Param cl::Clip::*>& members, bool on)
{
    const int64_t playhead = playhead_;
    applyToSelected(true, on ? "Animate" : "Remove Keyframes", [members, on, playhead](cl::Clip& c) {
        const double rel = double(std::clamp<int64_t>(playhead - c.start, 0, c.duration));
        for (auto member : members) {
            cl::Param& p = c.*member;
            if (on) {
                if (!p.animated())
                    p.setKey(rel, p.value);
            } else {
                p.value = p.at(rel); // keep what you see now
                p.keys.clear();
            }
        }
    }, false);
}

void ClipInspector::setAnimated(bool video, bool on)
{
    const int64_t playhead = playhead_;
    applyToSelected(video, on ? "Animate" : "Remove Keyframes", [video, on, playhead](cl::Clip& c) {
        cl::Param& p = video ? c.opacity : c.volume;
        const double rel = double(std::clamp<int64_t>(playhead - c.start, 0, c.duration));
        if (on) {
            if (!p.animated())
                p.setKey(rel, p.value);
        } else {
            p.value = p.at(rel); // keep what you see now
            p.keys.clear();
        }
    }, false);
}

ClipInspector::~ClipInspector()
{
    stabCancelFlag_ = true;
    reframeCancelFlag_ = true;
    trackCancelFlag_ = true;
    if (trackThread_.joinable())
        trackThread_.join();
    if (stabThread_.joinable())
        stabThread_.join();
    if (reframeThread_.joinable())
        reframeThread_.join();
}

void ClipInspector::pointPicked(double nx, double ny)
{
    picking_ = false;
    if (!seq_ || trackBusy_) {
        refresh();
        return;
    }
    const cl::Clip* clip = nullptr;
    for (int id : selected_)
        if (const cl::Clip* c = seq_->findClip(id); c && seq_->trackOf(id).type == cl::TrackType::Video && c->asset && !c->title && !c->asset->isStill) {
            clip = c;
            break;
        }
    if (!clip) {
        refresh();
        return;
    }
    // where the click is on the picture itself
    const double rel = double(std::clamp<int64_t>(playhead_ - clip->start, 0, clip->duration));
    const cl::Placement pl = cl::placeClip(*clip, clip->asset->displayWidth(), clip->asset->displayHeight(), seq_->width, seq_->height, rel);
    const double px = (nx * seq_->width - pl.x) / pl.w, py = (ny * seq_->height - pl.y) / pl.h;
    if (px < 0 || px > 1 || py < 0 || py > 1) {
        QMessageBox::information(this, "Motion Tracking", "Click on the picture of the selected clip.");
        refresh();
        return;
    }
    const double fps = clip->asset->frameRate.toDouble();
    const double t0 = clip->sourceTimeAt(clip->start, seq_->fps), t1 = clip->sourceTimeAt(clip->start + std::max<int64_t>(clip->duration - 1, 0), seq_->fps);
    const int first = int(std::lround(std::min(t0, t1) * fps)), last = int(std::lround(std::max(t0, t1) * fps));
    const int anchor = std::clamp(int(std::lround(clip->sourceTimeAt(std::clamp<int64_t>(playhead_, clip->start, clip->end() - 1), seq_->fps) * fps)), first, last);
    const cl::AssetPtr asset = clip->asset;
    const int clipId = clip->id;
    if (trackThread_.joinable())
        trackThread_.join();
    trackBusy_ = true;
    trackCancelFlag_ = false;
    trackProgress_->setRange(0, 100);
    trackProgress_->setValue(0);
    refresh();
    trackThread_ = std::thread([this, asset, first, last, anchor, px, py, fps, clipId] {
        std::shared_ptr<cl::TrackPath> result;
        std::string error;
        try {
            cl::UprightGrayReader gray(*asset, 960);
            cl::TrackPath path = cl::trackPoint([&](int i, cl::GrayImage& g) { return gray.frame(i, g); }, first, last, anchor, px, py, fps,
                                                [this](int done, int total) {
                                                    QMetaObject::invokeMethod(this, [this, done, total] { trackProgress_->setValue(int(100.0 * done / std::max(1, total))); },
                                                                              Qt::QueuedConnection);
                                                    return !trackCancelFlag_.load();
                                                });
            if (path.frames() > 0)
                result = std::make_shared<cl::TrackPath>(std::move(path));
        } catch (const std::exception& e) {
            error = e.what();
        }
        QMetaObject::invokeMethod(this, [this, result, error, clipId] {
            trackBusy_ = false;
            if (result) {
                track_ = result;
                trackClipId_ = clipId;
            } else if (!error.empty()) {
                QMessageBox::warning(this, "Motion Tracking", QString::fromStdString(error));
            }
            refresh();
        }, Qt::QueuedConnection);
    });
}

void ClipInspector::startReframeAnalysis()
{
    if (reframeBusy_ || !seq_)
        return;
    cl::AssetPtr asset;
    for (int id : selected_)
        if (const cl::Clip* c = seq_->findClip(id); c && seq_->trackOf(id).type == cl::TrackType::Video && c->asset && !c->title) {
            asset = c->asset;
            break;
        }
    if (!asset || asset->isStill || cl::ReframeStore::find(*asset))
        return;
    if (reframeThread_.joinable())
        reframeThread_.join();
    reframeBusy_ = true;
    reframeCancelFlag_ = false;
    reframeProgress_->setRange(0, 100);
    reframeProgress_->setValue(0);
    refresh();
    reframeThread_ = std::thread([this, asset] {
        std::string error;
        const auto result = cl::ReframeStore::analyze(*asset, [this](int done, int total) {
            QMetaObject::invokeMethod(this, [this, done, total] { reframeProgress_->setValue(int(100.0 * done / std::max(1, total))); },
                                      Qt::QueuedConnection);
            return !reframeCancelFlag_.load();
        }, error);
        QMetaObject::invokeMethod(this, [this, ok = bool(result), error] {
            reframeBusy_ = false;
            if (!ok && !error.empty())
                QMessageBox::warning(this, "Auto Reframe", QString::fromStdString(error));
            refresh();
            emit stabilizerReady(); // the viewer draws the frame again
        }, Qt::QueuedConnection);
    });
}

void ClipInspector::startStabilizerAnalysis()
{
    if (stabBusy_ || !seq_)
        return;
    cl::AssetPtr asset;
    for (int id : selected_)
        if (const cl::Clip* c = seq_->findClip(id); c && seq_->trackOf(id).type == cl::TrackType::Video && c->asset && !c->title) {
            asset = c->asset;
            break;
        }
    if (!asset || asset->isStill || cl::StabilizerStore::find(*asset))
        return;
    if (stabThread_.joinable())
        stabThread_.join();
    stabBusy_ = true;
    stabCancelFlag_ = false;
    stabProgress_->setRange(0, 100);
    stabProgress_->setValue(0);
    refresh();
    stabThread_ = std::thread([this, asset] {
        std::string error;
        const auto result = cl::StabilizerStore::analyze(*asset, [this](int done, int total) {
            QMetaObject::invokeMethod(this, [this, done, total] { stabProgress_->setValue(int(100.0 * done / std::max(1, total))); },
                                      Qt::QueuedConnection);
            return !stabCancelFlag_.load();
        }, error);
        QMetaObject::invokeMethod(this, [this, ok = bool(result), error] {
            stabBusy_ = false;
            if (!ok && !error.empty())
                QMessageBox::warning(this, "Stabilizer", QString::fromStdString(error));
            refresh();
            emit stabilizerReady();
        }, Qt::QueuedConnection);
    });
}

void ClipInspector::refresh()
{
    const cl::Clip* video = nullptr;
    const cl::Clip* audio = nullptr;
    if (seq_)
        for (int id : selected_)
            if (const cl::Clip* c = seq_->findClip(id)) {
                const bool isVideo = seq_->trackOf(id).type == cl::TrackType::Video;
                if (isVideo && !video)
                    video = c;
                if (!isVideo && !audio)
                    audio = c;
            }
    const cl::Clip* any = video ? video : audio;
    empty_->setVisible(!any);
    title_->setVisible(any);
    videoBox_->setVisible(video);
    stabBox_->setVisible(video && !video->title && !video->asset->isStill);
    reframeBox_->setVisible(video && !video->title && !video->asset->isStill);
    trackBox_->setVisible(video);
    colorBox_->setVisible(video && !video->title);
    keyBox_->setVisible(video && !video->title);
    lutBox_->setVisible(video && !video->title);
    curvesBox_->setVisible(video && !video->title);
    // The transition section appears when the clip has one, or follows a clip it touches.
    bool touchesBefore = false;
    if (video)
        for (const cl::Clip& o : seq_->track(seq_->trackOf(video->id))->clips)
            touchesBefore = touchesBefore || o.end() == video->start;
    transitionBox_->setVisible(video && (touchesBefore || video->transition.type != cl::TransitionType::None));
    titleBox_->setVisible(video && video->title);
    audioBox_->setVisible(audio);
    speedBox_->setVisible(any);
    blendBox_->setVisible(video && !video->title && !video->asset->isStill);
    rampBox_->setVisible(video && !video->title && !video->asset->isStill);
    if (!any)
        return;

    updating_ = true;
    const int count = int(selected_.size());
    const QString name = any->title ? QString("Title") : QString::fromStdString(any->asset->name);
    title_->setText(name + (count > 2 ? QString("  (+%1 more selected)").arg(count - 2) : QString()));
    if (video) {
        const double rel = double(std::clamp<int64_t>(playhead_ - video->start, 0, video->duration));
        fit_->setCurrentIndex(video->fit == cl::FitMode::Fill ? 1 : 0);
        posX_->setValue(video->posX.at(rel));
        posY_->setValue(video->posY.at(rel));
        scale_->setValue(video->scale.at(rel) * 100);
        rotation_->setValue(video->rotation.at(rel));
        rotation_->setEnabled(!video->title); // titles are not turned
        rotAnim_->setEnabled(!video->title);
        posAnim_->setChecked(video->posX.animated() || video->posY.animated());
        scaleAnim_->setChecked(video->scale.animated());
        rotAnim_->setChecked(video->rotation.animated());
        {
            const cl::Keyframe* here = nullptr;
            bool anyKeys = false;
            for (const cl::Param* p : {&video->posX, &video->posY, &video->scale, &video->rotation, &video->speedRamp}) {
                anyKeys = anyKeys || p->animated();
                if (!here)
                    here = p->keyAt(rel);
            }
            keyEase_->setEnabled(here != nullptr);
            if (here)
                keyEase_->setCurrentIndex(keyEase_->findData(int(here->ease)));
            keyAdd_->setEnabled(anyKeys);
            keyDelete_->setEnabled(here != nullptr);
            keyPrev_->setEnabled(anyKeys);
            keyNext_->setEnabled(anyKeys);
        }
        const double o = video->opacity.at(rel);
        opacity_->setValue(o * 100);
        opacitySlider_->setValue(int(std::lround(o * 1000)));
        opacityAnim_->setChecked(video->opacity.animated());
        blend_->setCurrentIndex(blend_->findData(int(video->blend)));

        {
            const cl::LutRef& lr = video->lut;
            std::string lutError;
            if (lr.path.empty()) {
                lutName_->setText("None");
                lutNote_->clear();
            } else {
                lutName_->setText(QFileInfo(QString::fromStdString(lr.path)).fileName());
                const auto loaded = cl::loadLut(lr.path, lutError);
                lutNote_->setText(loaded ? QString() : "Not applied: " + QString::fromStdString(lutError));
            }
            lutNote_->setVisible(!lutNote_->text().isEmpty());
            lutIntensity_->setValue(lr.intensity);
            lutPosition_->setCurrentIndex(lr.afterGrade ? 1 : 0);
        }
        {
            const cl::CurveSet& cs = video->curves;
            curveEditor_->setCurve(curveChannel_ == 1 ? cs.red : curveChannel_ == 2 ? cs.green : curveChannel_ == 3 ? cs.blue : cs.master);
        }
        if (!video->title && !video->asset->isStill) {
            const cl::Stabilizer& st = video->stab;
            stabOn_->setChecked(st.enabled);
            stabSmooth_->setValue(st.smoothness);
            stabSmoothSlider_->setValue(int(std::lround(st.smoothness)));
            stabMethod_->setCurrentIndex(st.positionOnly ? 1 : 0);
            stabAuto_->setChecked(st.autoScale);
            const auto motion = cl::StabilizerStore::find(*video->asset);
            QString text;
            if (stabBusy_) {
                text = "Analysing the camera motion...";
            } else if (!st.enabled) {
                text = "Steadies shaky footage. Turn it on to analyse the clip.";
            } else if (!motion) {
                text = "Not analysed yet.";
            } else {
                const double t0 = video->sourceTimeAt(video->start, seq_->fps),
                             t1 = video->sourceTimeAt(video->start + std::max<int64_t>(video->duration - 1, 0), seq_->fps);
                const cl::StabilizedPath sp = cl::buildStabilizedPath(*motion, st, int(std::lround(std::min(t0, t1) * motion->fps)),
                                                                      int(std::lround(std::max(t0, t1) * motion->fps)));
                text = QString("Analysed %1 frames. Largest correction %2 % of the width%3.")
                           .arg(motion->frames()).arg(sp.maxShift * 100, 0, 'f', 1)
                           .arg(st.autoScale ? QString(", zoom %1x").arg(sp.zoom, 0, 'f', 2) : QString());
            }
            stabStatus_->setText(text);
            stabProgress_->setVisible(stabBusy_);
            stabCancel_->setVisible(stabBusy_);
            stabAnalyze_->setVisible(!stabBusy_ && st.enabled && !motion);
            for (QWidget* w : {static_cast<QWidget*>(stabSmooth_), static_cast<QWidget*>(stabSmoothSlider_), static_cast<QWidget*>(stabMethod_), static_cast<QWidget*>(stabAuto_)})
                w->setEnabled(st.enabled);
        }
        if (!video->title && !video->asset->isStill) {
            const cl::AutoReframe& rf = video->reframe;
            reframeOn_->setChecked(rf.enabled);
            reframeSpeed_->setCurrentIndex(std::clamp(rf.speed, 0, 2));
            const auto subject = cl::ReframeStore::find(*video->asset);
            QString text;
            if (reframeBusy_)
                text = "Looking for the subject...";
            else if (!rf.enabled)
                text = "Keeps the subject in view when the clip is cropped (vertical, square).";
            else if (!subject)
                text = "Not analysed yet.";
            else
                text = QString("Analysed %1 frames. The picture fills the frame and follows what moves.").arg(subject->frames());
            reframeStatus_->setText(text);
            reframeProgress_->setVisible(reframeBusy_);
            reframeCancel_->setVisible(reframeBusy_);
            reframeAnalyze_->setVisible(!reframeBusy_ && rf.enabled && !subject);
            reframeSpeed_->setEnabled(rf.enabled);
        }
        {
            const bool footage = !video->title && !video->asset->isStill;
            bool anotherSelected = false;
            for (int id : selected_)
                anotherSelected = anotherSelected || (id != trackClipId_ && seq_->findClip(id) && seq_->trackOf(id).type == cl::TrackType::Video);
            trackPick_->setEnabled(footage && !trackBusy_);
            trackPick_->setText(picking_ ? "Click the picture..." : "Track a point...");
            trackAttach_->setEnabled(track_ && anotherSelected && !trackBusy_);
            QString text;
            if (trackBusy_)
                text = "Following the point...";
            else if (picking_)
                text = "Click the spot to follow in the viewer.";
            else if (track_)
                text = QString("A point is tracked over %1 frames (%2 % followed). Select a title or picture and press Attach.")
                           .arg(track_->frames()).arg(int(std::lround(track_->followedShare() * 100)));
            else
                text = "Track a spot on this clip, then attach a title or picture to it.";
            trackStatus_->setText(text);
            trackProgress_->setVisible(trackBusy_);
            trackCancel_->setVisible(trackBusy_);
        }
        keyOn_->setChecked(video->key.enabled);
        keySim_->setValue(video->key.similarity);
        keySmooth_->setValue(video->key.smoothness);
        keySpill_->setValue(video->key.spill);
        keyColor_->setStyleSheet(QString("background: %1; border: 1px solid #5a5e66; border-radius: 4px;")
                                     .arg(QColor::fromRgba(video->key.color).name()));
        for (const ColorRow& row : colorRows_)
            row.spin->setValue(video->color.*row.member);

        const cl::Transition& tr = video->transition;
        const bool has = tr.type != cl::TransitionType::None;
        transType_->setCurrentIndex(transType_->findData(int(tr.type)));
        transLength_->setValue(has ? double(tr.frames) / seq_->fps.toDouble() : 1.0);
        transLength_->setEnabled(has);
        QString note;
        if (has) {
            int64_t before, after;
            const cl::Clip* from;
            seq_->track(seq_->trackOf(video->id))->transitionSpan(*video, seq_->fps, before, after, &from);
            if (!from)
                note = "Not shown: the clips need spare footage beyond the cut (trim them shorter) and must touch.";
            else if (before + after < tr.frames)
                note = QString("Shortened to %1 s: that is all the spare footage the clips have.")
                           .arg(double(before + after) / seq_->fps.toDouble(), 0, 'f', 2);
        }
        transNote_->setText(note);
        transNote_->setVisible(!note.isEmpty());
    }
    if (video && video->title) {
        const cl::TitleStyle& s = *video->title;
        if (text_->toPlainText().toStdString() != s.text) // keep the cursor while typing
            text_->setPlainText(QString::fromStdString(s.text));
        font_->setCurrentFont(QFont(QString::fromStdString(s.font)));
        textSize_->setValue(s.size * 100);
        bold_->setChecked(s.bold);
        italic_->setChecked(s.italic);
        outline_->setValue(s.outline * 100);
        shadow_->setChecked(s.shadow);
        textBox_->setChecked(s.box);
        align_->setCurrentIndex(s.align);
        textX_->setValue(s.x * 100);
        textY_->setValue(s.y * 100);
        for (auto [button, member] : colorButtons_) {
            const QColor c = QColor::fromRgba(s.*member);
            button->setStyleSheet(QString("background: %1; border: 1px solid #5a5e66; border-radius: 4px;").arg(c.name(QColor::HexArgb)));
        }
    }
    if (audio) {
        const double rel = double(std::clamp<int64_t>(playhead_ - audio->start, 0, audio->duration));
        const double db = std::max(kVolumeMin, audio->volume.at(rel));
        volume_->setValue(db);
        volumeSlider_->setValue(int(std::lround(db * 10)));
        volumeAnim_->setChecked(audio->volume.animated());
        nrOn_->setChecked(audio->nr.enabled);
        nrAmount_->setValue(audio->nr.reductionDb);
        nrAmountSlider_->setValue(int(std::lround(audio->nr.reductionDb * 10)));
        nrSensitivity_->setValue(audio->nr.sensitivity);
        eqEditor_->setEq(audio->eq);
        for (int i = 0; i < cl::kEqBands; ++i) {
            const cl::EqBand& b = audio->eq.bands[i];
            eqRows_[size_t(i)].on->setChecked(b.enabled);
            eqRows_[size_t(i)].freq->setValue(b.freq);
            if (eqRows_[size_t(i)].gain->isEnabled())
                eqRows_[size_t(i)].gain->setValue(b.gainDb);
            eqRows_[size_t(i)].q->setValue(b.q);
        }
    }
    if (video) {
        const double rampRel = double(std::clamp<int64_t>(playhead_ - video->start, 0, video->duration));
        rampSpin_->setValue(video->speedRamp.at(rampRel) * 100.0);
        rampAnim_->setChecked(video->speedRamp.animated());
    }
    if (video)
        blendMode_->setCurrentIndex(video->frameMode == cl::FrameMode::OpticalFlow ? 2 : video->frameMode == cl::FrameMode::Blend ? 1 : 0);
    speedLabel_->setText(QString("%1%2%  %3").arg(any->reverse ? "-" : "").arg(any->speed * 100, 0, 'g', 4)
                             .arg(std::abs(any->speed - 1) < 1e-9 ? "" : (any->keepPitch ? "(pitch kept)" : "(tape)")));
    updating_ = false;
}
