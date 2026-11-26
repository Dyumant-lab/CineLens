#include "NewProjectDialog.h"

#include "Icons.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <numeric>

namespace {

struct Preset {
    const char* name;
    const char* use;
    int w, h; // 0 = match the first clip
};
const Preset kPresets[] = {
    {"YouTube 4K", "16:9 landscape  3840 x 2160", 3840, 2160},
    {"YouTube HD", "16:9 landscape  1920 x 1080", 1920, 1080},
    {"Reels / Shorts", "9:16 vertical  1080 x 1920", 1080, 1920},
    {"Instagram Square", "1:1  1080 x 1080", 1080, 1080},
    {"Instagram Portrait", "4:5  1080 x 1350", 1080, 1350},
    {"Cinema", "2.39:1 widescreen  3840 x 1608", 3840, 1608},
    {"Match First Clip", "takes size and frame rate from the first clip", 0, 0},
    {"Custom", "any size", -1, -1},
};

struct Rate {
    const char* label;
    cl::Rational fps;
};
const Rate kRates[] = {{"23.976", {24000, 1001}}, {"24", {24, 1}}, {"25", {25, 1}}, {"29.97", {30000, 1001}},
                       {"30", {30, 1}}, {"50", {50, 1}}, {"59.94", {60000, 1001}}, {"60", {60, 1}}};

// A frame-shape thumbnail: the aspect ratio drawn as a rectangle.
QIcon shapeIcon(int w, int h)
{
    QPixmap pm(72, 56);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    QRectF r(8, 6, 56, 44);
    if (w > 0 && h > 0) {
        const double a = double(w) / h;
        if (a >= 56.0 / 44.0)
            r.setHeight(56 / a);
        else
            r.setWidth(44 * a);
        r.moveCenter(QPointF(36, 28));
        p.setPen(QPen(QColor(0x4c, 0x8d, 0xff), 2));
        p.setBrush(QColor(76, 141, 255, 40));
        p.drawRoundedRect(r, 3, 3);
    } else {
        p.setPen(QPen(QColor(0x8a, 0x8f, 0x99), 2, Qt::DashLine));
        p.drawRoundedRect(r.adjusted(6, 4, -6, -4), 3, 3);
        p.setPen(QColor(0xd7, 0xda, 0xe0));
        p.drawText(r, Qt::AlignCenter, w == 0 ? "auto" : "...");
    }
    return QIcon(pm);
}

QString defaultFolder()
{
    QSettings settings;
    QString dir = settings.value("project/lastDir").toString();
    if (dir.isEmpty() || !QDir(dir).exists())
        dir = QDir("D:/CineLens-Media").exists() ? QString("D:/CineLens-Media/Projects")
                                                  : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + "/CineLens";
    return dir;
}

} // namespace

NewProjectDialog::NewProjectDialog(Mode mode, const cl::Sequence* current, QWidget* parent) : QDialog(parent), mode_(mode)
{
    setWindowTitle(mode == Mode::NewProject ? "CineLens - New Project" : "Sequence Settings");
    setMinimumWidth(mode == Mode::NewProject ? 860 : 620);

    auto* columns = new QHBoxLayout(this);
    columns->setSpacing(18);

    // ---- left: recent projects (start screen only)
    if (mode == Mode::NewProject) {
        auto* left = new QVBoxLayout;
        auto* logo = new QLabel;
        logo->setPixmap(icons::appIcon().pixmap(48, 48));
        auto* brand = new QLabel("<span style='font-size:15pt; font-weight:600;'>CineLens</span><br>"
                                 "<span style='color:#8a8f99;'>Dyumant Labs</span>");
        auto* brandRow = new QHBoxLayout;
        brandRow->addWidget(logo);
        brandRow->addWidget(brand, 1);
        left->addLayout(brandRow);
        left->addSpacing(14);
        auto* recentTitle = new QLabel("RECENT PROJECTS");
        recentTitle->setStyleSheet("color:#8a8f99; font-weight:600; font-size:8pt;");
        left->addWidget(recentTitle);
        auto* recent = new QListWidget;
        recent->setMinimumWidth(240);
        for (const QString& path : QSettings().value("project/recent").toStringList()) {
            if (!QFileInfo::exists(path))
                continue;
            auto* item = new QListWidgetItem(QFileInfo(path).completeBaseName(), recent);
            item->setToolTip(QDir::toNativeSeparators(path));
            item->setData(Qt::UserRole, path);
        }
        if (recent->count() == 0) {
            auto* none = new QListWidgetItem("No recent projects yet", recent);
            none->setFlags(Qt::NoItemFlags);
        }
        connect(recent, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
            openPath_ = item->data(Qt::UserRole).toString();
            if (!openPath_.isEmpty())
                accept();
        });
        connect(recent, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
            openPath_ = item->data(Qt::UserRole).toString();
            if (!openPath_.isEmpty())
                accept();
        });
        left->addWidget(recent, 1);
        auto* openButton = new QPushButton("Open Project...");
        connect(openButton, &QPushButton::clicked, this, [this] {
            const QString path = QFileDialog::getOpenFileName(this, "Open Project", defaultFolder(), "CineLens projects (*.cinelens)");
            if (!path.isEmpty()) {
                openPath_ = path;
                accept();
            }
        });
        left->addWidget(openButton);
        columns->addLayout(left);
    }

    // ---- right: settings
    auto* right = new QVBoxLayout;
    if (mode == Mode::NewProject) {
        auto* heading = new QLabel("<span style='font-size:12pt; font-weight:600;'>New Project</span>");
        right->addWidget(heading);
        auto* form = new QFormLayout;
        name_ = new QLineEdit("My Video");
        name_->selectAll();
        folder_ = new QLineEdit(defaultFolder());
        auto* browse = new QPushButton("Browse...");
        connect(browse, &QPushButton::clicked, this, [this] {
            const QString dir = QFileDialog::getExistingDirectory(this, "Save projects in", folder_->text());
            if (!dir.isEmpty())
                folder_->setText(dir);
        });
        auto* folderRow = new QHBoxLayout;
        folderRow->addWidget(folder_, 1);
        folderRow->addWidget(browse);
        form->addRow("Project name", name_);
        form->addRow("Save in", folderRow);
        right->addLayout(form);
        right->addSpacing(6);
    }

    auto* formatTitle = new QLabel("FORMAT");
    formatTitle->setStyleSheet("color:#8a8f99; font-weight:600; font-size:8pt;");
    right->addWidget(formatTitle);
    presets_ = new QListWidget;
    presets_->setViewMode(QListView::IconMode);
    presets_->setIconSize(QSize(72, 56));
    presets_->setGridSize(QSize(128, 108));
    presets_->setMovement(QListView::Static);
    presets_->setResizeMode(QListView::Adjust);
    presets_->setWordWrap(true);
    presets_->setMinimumHeight(232);
    for (const Preset& p : kPresets) {
        if (mode == Mode::Settings && p.w == 0)
            continue; // "match first clip" only makes sense for a new project
        auto* item = new QListWidgetItem(shapeIcon(p.w, p.h), p.name, presets_);
        item->setToolTip(p.use);
        item->setData(Qt::UserRole, p.w);
        item->setData(Qt::UserRole + 1, p.h);
    }
    right->addWidget(presets_);

    auto* form = new QFormLayout;
    width_ = new QSpinBox;
    height_ = new QSpinBox;
    for (QSpinBox* s : {width_, height_}) {
        s->setRange(16, 16384);
        s->setSingleStep(2);
        s->setSuffix(" px");
    }
    auto* sizeRow = new QHBoxLayout;
    sizeRow->addWidget(width_);
    sizeRow->addWidget(new QLabel("x"));
    sizeRow->addWidget(height_);
    sizeRow->addStretch(1);
    fps_ = new QComboBox;
    for (const Rate& r : kRates)
        fps_->addItem(QString("%1 fps").arg(r.label));
    fit_ = new QComboBox;
    fit_->addItem("Fit - show the whole picture (black bars)");
    fit_->addItem("Fill - cover the frame (crop the edges)");
    fit_->setToolTip("What happens when a clip's shape differs from the frame, e.g. landscape footage in a Reel.\n"
                     "Each clip can be changed later in Effect Controls.");
    summary_ = new QLabel;
    summary_->setStyleSheet("color:#8a8f99;");
    form->addRow("Frame size", sizeRow);
    form->addRow("Frame rate", fps_);
    form->addRow("Clips that don't match", fit_);
    if (mode == Mode::Settings) {
        linear_ = new QCheckBox("Blend layers in linear light");
        linear_->setToolTip("Mixes opacity, dissolves and blend modes on light itself instead of on gamma-encoded numbers.\n"
                            "A 50 % dissolve of white over black is then half the light (looks brighter), the physically\n"
                            "correct result; edges and glows blend more naturally. Off matches most editors' default look.\n"
                            "Opaque clips are not affected.");
        linear_->setChecked(current && current->linearBlend);
        form->addRow("", linear_);
        hdrWhite_ = new QCheckBox("HDR clips: reference white at 100 %");
        hdrWhite_->setToolTip("iPhone / camera HDR (HLG, PQ) footage in this SDR timeline. Off (default): the highlights are\n"
                              "rolled off smoothly so clouds and lights keep their detail, and diffuse white sits at about\n"
                              "92 % signal. On: diffuse white lands exactly at 100 % and everything brighter is clipped.");
        hdrWhite_->setChecked(current && current->hdrReferenceWhite);
        form->addRow("", hdrWhite_);
    }
    form->addRow("", summary_);
    right->addLayout(form);
    right->addStretch(1);

    auto* buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto* cancel = new QPushButton(mode == Mode::NewProject ? "Skip" : "Cancel");
    cancel->setToolTip(mode == Mode::NewProject ? "Start without choosing: the first clip sets the format" : QString());
    auto* ok = new QPushButton(mode == Mode::NewProject ? "Create Project" : "Apply");
    ok->setDefault(true);
    buttons->addWidget(cancel);
    buttons->addWidget(ok);
    right->addLayout(buttons);
    columns->addLayout(right, 1);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(ok, &QPushButton::clicked, this, [this] {
        if (mode_ == Mode::NewProject && name_->text().trimmed().isEmpty()) {
            name_->setFocus();
            return;
        }
        accept();
    });
    connect(presets_, &QListWidget::currentRowChanged, this, &NewProjectDialog::presetChosen);
    for (QSpinBox* s : {width_, height_})
        connect(s, &QSpinBox::valueChanged, this, &NewProjectDialog::updateSummary);
    connect(fps_, &QComboBox::currentIndexChanged, this, &NewProjectDialog::updateSummary);

    // Starting values: the current sequence, or the last choices.
    QSettings settings;
    int w = current ? current->width : settings.value("newProject/width", 1920).toInt();
    int h = current ? current->height : settings.value("newProject/height", 1080).toInt();
    width_->setValue(w);
    height_->setValue(h);
    QString rateLabel = settings.value("newProject/fps", "30").toString();
    if (current)
        for (const Rate& r : kRates)
            if (r.fps == current->fps)
                rateLabel = r.label;
    for (int i = 0; i < fps_->count(); ++i)
        if (fps_->itemText(i).startsWith(rateLabel + " "))
            fps_->setCurrentIndex(i);
    fit_->setCurrentIndex(current ? int(current->defaultFit) : settings.value("newProject/fit", 0).toInt());
    int row = presets_->count() - 1; // Custom unless a preset matches
    for (int i = 0; i < presets_->count(); ++i)
        if (presets_->item(i)->data(Qt::UserRole).toInt() == w && presets_->item(i)->data(Qt::UserRole + 1).toInt() == h)
            row = i;
    presets_->setCurrentRow(row);
    updateSummary();
}

void NewProjectDialog::presetChosen()
{
    QListWidgetItem* item = presets_->currentItem();
    if (!item)
        return;
    const int w = item->data(Qt::UserRole).toInt(), h = item->data(Qt::UserRole + 1).toInt();
    const bool custom = w < 0, match = w == 0;
    width_->setEnabled(custom);
    height_->setEnabled(custom);
    fps_->setEnabled(!match);
    if (w > 0) {
        const QSignalBlocker b1(width_), b2(height_);
        width_->setValue(w);
        height_->setValue(h);
    }
    updateSummary();
}

void NewProjectDialog::updateSummary()
{
    if (matchFirstClip()) {
        summary_->setText("The timeline takes its size and frame rate from the first clip you add.");
        return;
    }
    const int w = width_->value(), h = height_->value();
    const int g = std::gcd(w, h);
    const QString shape = w > h ? "landscape" : (w < h ? "vertical" : "square");
    summary_->setText(QString("%1 x %2  (%3:%4, %5)  at %6").arg(w).arg(h).arg(w / g).arg(h / g).arg(shape).arg(fps_->currentText()));
}

bool NewProjectDialog::hdrReferenceWhite() const
{
    return hdrWhite_ && hdrWhite_->isChecked();
}

bool NewProjectDialog::linearBlend() const
{
    return linear_ && linear_->isChecked();
}

QString NewProjectDialog::projectName() const
{
    return name_ ? name_->text().trimmed() : QString();
}

QString NewProjectDialog::projectFile() const
{
    if (!name_)
        return {};
    QString safe = projectName();
    for (QChar bad : QString("\\/:*?\"<>|"))
        safe.replace(bad, '-');
    return QDir(folder_->text()).filePath(safe + ".cinelens");
}

bool NewProjectDialog::matchFirstClip() const
{
    const QListWidgetItem* item = presets_->currentItem();
    return item && item->data(Qt::UserRole).toInt() == 0;
}

int NewProjectDialog::frameWidth() const
{
    return std::max(2, width_->value() & ~1); // even sizes for 4:2:0 delivery codecs
}

int NewProjectDialog::frameHeight() const
{
    return std::max(2, height_->value() & ~1);
}

cl::Rational NewProjectDialog::frameRate() const
{
    return kRates[std::clamp(fps_->currentIndex(), 0, int(std::size(kRates)) - 1)].fps;
}

cl::FitMode NewProjectDialog::fit() const
{
    return fit_->currentIndex() == 1 ? cl::FitMode::Fill : cl::FitMode::Fit;
}
