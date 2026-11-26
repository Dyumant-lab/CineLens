#include "MainWindow.h"

#include "AudioMeter.h"
#include "ClipInspector.h"
#include "ExportDialog.h"
#include "Icons.h"
#include "MediaBin.h"
#include "MediaInfoPanel.h"
#include "NewProjectDialog.h"
#include "PlaybackEngine.h"
#include "ProjectFile.h"
#include "ScopesWidget.h"
#include "SpeedDialog.h"
#include "Theme.h"
#include "TimelineWidget.h"
#include "ViewerWidget.h"
#include "WaveformCache.h"
#include "engine/Captions.h"
#include "engine/Editing.h"
#include "engine/HardwareDevice.h"
#include "engine/MediaProbe.h"
#include "engine/Proxy.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLineEdit>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

constexpr size_t kUndoLimit = 200;

QToolButton* toolButton(QAction* action, int iconSize = 18)
{
    auto* b = new QToolButton;
    b->setDefaultAction(action);
    b->setIconSize(QSize(iconSize, iconSize));
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus); // keep Space/arrows for the transport shortcuts
    return b;
}

QToolButton* iconButton(icons::Id icon, const QString& tip, int iconSize = 20)
{
    auto* b = new QToolButton;
    b->setIcon(icons::get(icon));
    b->setIconSize(QSize(iconSize, iconSize));
    b->setToolTip(tip);
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}

// The tools column: one column when there is room, wrapping into more columns when the
// timeline panel is short (like Premiere's tools panel), so it never forces a minimum height.
class ToolPalette : public QWidget {
public:
    explicit ToolPalette(const QList<QAction*>& actions)
    {
        setStyleSheet("background: #1a1c20;");
        setMinimumHeight(4 * kStep + 12);
        for (QAction* a : actions) {
            auto* b = new QToolButton(this);
            b->setDefaultAction(a);
            b->setIconSize(QSize(18, 18));
            b->setFixedSize(32, 32);
            b->setAutoRaise(true);
            b->setFocusPolicy(Qt::NoFocus);
            b->setStyleSheet("QToolButton:checked { background: #4c8dff; }");
            buttons_.push_back(b);
        }
        setFixedWidth(kStep + 8);
    }

protected:
    void resizeEvent(QResizeEvent*) override
    {
        const int n = int(buttons_.size());
        const int rows = std::max(1, (height() - 12) / kStep);
        const int cols = (n + rows - 1) / rows;
        const int w = cols * kStep + 8;
        if (width() != w)
            setFixedWidth(w);
        for (int i = 0; i < n; ++i)
            buttons_[size_t(i)]->move(4 + (i / rows) * kStep, 8 + (i % rows) * kStep);
    }

private:
    static constexpr int kStep = 35;
    std::vector<QToolButton*> buttons_;
};

QWidget* separator()
{
    auto* s = new QWidget;
    s->setFixedSize(1, 18);
    s->setStyleSheet("background: #3a3e46;");
    return s;
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent)
{
    setWindowIcon(icons::appIcon());
    playback_ = new PlaybackEngine(this);
    waveforms_ = new WaveformCache(this);
    bin_ = new MediaBin;
    viewer_ = new ViewerWidget;
    viewer_->setPlaceholder("Import media, then drag it to the timeline");
    timeline_ = new TimelineWidget;
    timeline_->setSequence(&project_.sequence);
    timeline_->setThumbnailProvider([this](int id) { return bin_->thumbnail(id); });
    timeline_->setPeaksProvider([this](int id) { return waveforms_->peaks(id); });
    timeline_->setAssetProvider([this](int id) { return project_.findAsset(id); });

    buildActions();

    // Media panel with an Import button in its header.
    auto* importButton = new QToolButton;
    importButton->setDefaultAction(importAct_);
    importButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    importButton->setObjectName("textButton");
    importButton->setIconSize(QSize(16, 16));
    importButton->setFocusPolicy(Qt::NoFocus);

    auto* viewerArea = new QWidget;
    auto* va = new QVBoxLayout(viewerArea);
    va->setContentsMargins(0, 0, 0, 0);
    va->setSpacing(0);
    va->addWidget(viewer_, 1);
    va->addWidget(buildTransport());

    auto* exportButton = new QToolButton;
    exportButton->setDefaultAction(exportAct_);
    exportButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    exportButton->setObjectName("textButton");
    exportButton->setIconSize(QSize(16, 16));
    exportButton->setFocusPolicy(Qt::NoFocus);

    // Media panel: cards on the left, details of the selected clip on the right.
    info_ = new MediaInfoPanel;
    auto* mediaSplit = new QSplitter(Qt::Horizontal);
    mediaSplit->addWidget(bin_);
    mediaSplit->addWidget(info_);
    mediaSplit->setStretchFactor(0, 1);
    mediaSplit->setStretchFactor(1, 0);
    mediaSplit->setSizes({240, 260});
    mediaSplit->setChildrenCollapsible(false);

    auto* top = new QSplitter(Qt::Horizontal);
    // Left panel: Media and Effect Controls tabs, Import button in the corner.
    inspector_ = new ClipInspector;
    leftTabs_ = new QTabWidget;
    leftTabs_->setDocumentMode(true);
    leftTabs_->addTab(mediaSplit, "MEDIA");
    leftTabs_->addTab(inspector_, "EFFECT CONTROLS");
    leftTabs_->setCornerWidget(importButton, Qt::TopRightCorner);
    leftTabs_->setStyleSheet(
        "QTabWidget::pane { border: none; background: #1f2125; }"
        "QTabBar { background: #25282d; }"
        "QTabBar::tab { background: transparent; color: #8a8f99; padding: 8px 14px; font-size: 8pt; font-weight: 600;"
        "  letter-spacing: 1px; border: none; border-bottom: 2px solid transparent; }"
        "QTabBar::tab:selected { color: #f1f3f5; border-bottom: 2px solid #4c8dff; }"
        "QTabBar::tab:hover { color: #d7dae0; }");
    auto* left = new QWidget;
    left->setObjectName("panel");
    left->setAttribute(Qt::WA_StyledBackground);
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(leftTabs_);
    top->addWidget(left);
    top->addWidget(theme::panel("Viewer", viewerArea, exportButton));
    scopes_ = new ScopesWidget;
    scopesPanel_ = theme::panel("Scopes", scopes_);
    top->addWidget(scopesPanel_);
    scopesPanel_->hide(); // View > Scopes
    topSplit_ = top;
    top->setStretchFactor(0, 1);
    top->setStretchFactor(1, 2);
    top->setStretchFactor(2, 1);
    top->setSizes({560, 940, 0});

    auto* main = new QSplitter(Qt::Vertical);
    main->addWidget(top);
    auto* timelineArea = new QWidget;
    auto* ta = new QHBoxLayout(timelineArea);
    ta->setContentsMargins(0, 0, 0, 0);
    ta->setSpacing(0);
    ta->addWidget(buildToolPalette());
    ta->addWidget(timeline_, 1);
    ta->addWidget(new AudioMeter([this] { return playback_->takeAudioPeaks(); }));
    main->addWidget(theme::panel("Timeline", timelineArea, buildTimelineTools()));
    main->setStretchFactor(0, 3);
    main->setStretchFactor(1, 2);
    main->setChildrenCollapsible(false); // dragging the divider resizes, never snaps a panel shut
    top->setChildrenCollapsible(false);
    main->setSizes({600, 330});

    auto* central = new QWidget;
    auto* cl = new QVBoxLayout(central);
    cl->setContentsMargins(6, 4, 6, 0);
    cl->addWidget(main);
    setCentralWidget(central);

    sequenceInfo_ = new QLabel;
    decoderLabel_ = new QLabel;
    decoderLabel_->setToolTip("Which processor decodes video during playback (Playback > Use GPU Decoding).\n"
                              "Exports always decode on the CPU, which is bit-exact.");
    statusBar()->addPermanentWidget(sequenceInfo_);
    statusBar()->addPermanentWidget(decoderLabel_);
    statusBar()->setSizeGripEnabled(false);
    if (!playback_->audioAvailable())
        statusBar()->showMessage("No audio output device found - playback runs silently.", 8000);

    buildMenus();

    connect(viewer_, &ViewerWidget::viewportResized, playback_, &PlaybackEngine::setViewportSize);
    connect(playback_, &PlaybackEngine::frameReady, viewer_, &ViewerWidget::setFrame);
    connect(playback_, &PlaybackEngine::frameReady, scopes_, &ScopesWidget::setFrame);
    connect(playback_, &PlaybackEngine::positionChanged, this, [this](qint64 f) {
        timeline_->setPlayhead(f, playback_->isPlaying());
        updateTimecode();
        if (!playback_->isPlaying()) // keyframed values follow the playhead
            inspector_->setContext(&project_.sequence, timeline_->selectedClips(), f);
    });
    connect(playback_, &PlaybackEngine::playingChanged, this, [this](bool playing) {
        playButton_->setIcon(icons::get(playing ? icons::Id::Pause : icons::Id::Play, Qt::white));
    });
    connect(timeline_, &TimelineWidget::seekRequested, this, [this](qint64 f) { seek(f); });
    connect(timeline_, &TimelineWidget::selectionChanged, this, &MainWindow::updateActions);
    connect(timeline_, &TimelineWidget::markerEditRequested, this, &MainWindow::editMarker);
    connect(timeline_, &TimelineWidget::sequenceEdited, this, [this](const cl::Sequence& result, const QString& description) {
        edit(description, [&result](cl::Sequence& s) { s = result; });
    });
    connect(timeline_, &TimelineWidget::filesDropped, this,
            [this](const QStringList& paths, qint64 frame, int videoTrack, int audioTrack) {
                const std::vector<cl::AssetPtr> imported = importFiles(paths);
                if (imported.empty())
                    return;
                edit("Add Clip", [&](cl::Sequence& s) {
                    int64_t at = frame;
                    for (const cl::AssetPtr& a : imported) {
                        cl::edit::placeAsset(s, a, at, videoTrack, audioTrack);
                        at += cl::edit::defaultClipFrames(*a, s.fps);
                    }
                });
            });
    connect(bin_, &MediaBin::assetActivated, this, &MainWindow::appendToTimeline);
    connect(bin_, &MediaBin::assetSelected, this, [this](int id) { info_->showAsset(project_.findAsset(id), bin_->thumbnail(id)); });
    // Selecting a clip on the timeline opens Effect Controls and points the media panel at it.
    connect(timeline_, &TimelineWidget::selectionChanged, this, [this] {
        const std::vector<int> sel = timeline_->selectedClips();
        inspector_->setContext(&project_.sequence, sel, playback_->position());
        if (sel.empty())
            return;
        leftTabs_->setCurrentIndex(1);
        if (const cl::Clip* c = project_.sequence.findClip(sel.front())) {
            const QSignalBlocker block(bin_);
            bin_->selectAsset(c->asset->id);
            info_->showAsset(c->asset, bin_->thumbnail(c->asset->id));
        }
    });
    connect(inspector_, &ClipInspector::editRequested, this,
            [this](const QString& d, const std::function<void(cl::Sequence&)>& change, bool merge) { edit(d, change, merge); });
    connect(inspector_, &ClipInspector::speedRequested, this, &MainWindow::speedDialog);
    connect(inspector_, &ClipInspector::stabilizerReady, this, [this] { timelineChanged(); }); // draw the frame again
    connect(inspector_, &ClipInspector::seekRequested, this, [this](qint64 frame) { seek(frame); });
    connect(inspector_, &ClipInspector::pickPointRequested, this, [this](bool on) { viewer_->setPickMode(on); });
    connect(viewer_, &ViewerWidget::pointClicked, inspector_, &ClipInspector::pointPicked);
    connect(timeline_, &TimelineWidget::titleRequested, this, [this](qint64 f, int track) { addTitle(f, track); });
    connect(bin_, &MediaBin::itemClicked, this, [this] { leftTabs_->setCurrentIndex(0); });
    connect(bin_, &MediaBin::importRequested, this, &MainWindow::importDialog);
    connect(bin_, &MediaBin::filesDropped, this, [this](const QStringList& p) { importFiles(p); });
    connect(viewer_, &ViewerWidget::filesDropped, this, [this](const QStringList& p) { importFiles(p); });
    connect(waveforms_, &WaveformCache::ready, timeline_, [this] { timeline_->update(); });

    resize(1500, 920);
    timelineChanged();

    // Autosave every minute while there are unsaved changes; the lock file tells the next
    // start-up whether this session ended properly.
    autosaveTimer_ = new QTimer(this);
    connect(autosaveTimer_, &QTimer::timeout, this, &MainWindow::autosave);
    autosaveTimer_->start(60'000);
    QDir().mkpath(autosaveDir());
    QFile lock(autosaveDir() + "/session.lock");
    if (lock.open(QIODevice::WriteOnly))
        lock.write(QByteArray::number(QApplication::applicationPid()));
    updateTitle();
}

MainWindow::~MainWindow()
{
    proxyCancel_ = true; // a proxy still being made is abandoned (its temporary file is removed)
    if (proxyThread_.joinable())
        proxyThread_.join();
}

// ---------------------------------------------------------------- projects

QString MainWindow::autosaveDir() const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/Autosave";
}

void MainWindow::setDirty(bool dirty)
{
    if (dirty_ != dirty) {
        dirty_ = dirty;
        updateTitle();
    }
}

void MainWindow::updateTitle()
{
    const QString name = projectPath_.isEmpty() ? QString("Untitled") : QFileInfo(projectPath_).completeBaseName();
    setWindowTitle(QString("%1%2 - CineLens 0.1").arg(name, dirty_ ? QString(" %1").arg(QChar(0x25CF)) : QString()));
    setWindowModified(dirty_);
}

void MainWindow::resetUndo()
{
    undo_.clear();
    redo_.clear();
    lastMergeable_ = false;
}

bool MainWindow::maybeSave()
{
    if (!dirty_)
        return true;
    const auto answer = QMessageBox::question(
        this, "Unsaved changes",
        QString("Save changes to %1 before closing it?")
            .arg(projectPath_.isEmpty() ? QString("this project") : QFileInfo(projectPath_).fileName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Save)
        return save();
    return answer == QMessageBox::Discard;
}

void MainWindow::resetToEmpty()
{
    playback_->pause();
    project_ = cl::Project();
    projectPath_.clear();
    bin_->clearAll();
    info_->showAsset(nullptr, {});
    timeline_->clearSelection();
    resetUndo();
    refreshProxies();
    timelineChanged();
    seek(0);
    setDirty(false);
}

void MainWindow::newProject()
{
    if (!maybeSave())
        return;
    startScreen(false);
}

void MainWindow::startScreen(bool atLaunch)
{
    NewProjectDialog dlg(NewProjectDialog::Mode::NewProject, nullptr, this);
    if (dlg.exec() != QDialog::Accepted) {
        if (!atLaunch)
            resetToEmpty(); // "Skip": an untitled project whose first clip sets the format
        return;
    }
    if (!dlg.openPath().isEmpty()) {
        openProject(dlg.openPath());
        return;
    }
    resetToEmpty();
    project_.name = dlg.projectName().toStdString();
    cl::Sequence& s = project_.sequence;
    if (!dlg.matchFirstClip()) {
        s.configured = true;
        s.width = dlg.frameWidth();
        s.height = dlg.frameHeight();
        s.fps = dlg.frameRate();
    }
    s.defaultFit = dlg.fit();
    QSettings settings; // next time the dialog starts from these choices
    settings.setValue("newProject/width", s.width);
    settings.setValue("newProject/height", s.height);
    settings.setValue("newProject/fps", QString::fromStdString(cl::formatFrameRate(s.fps)));
    settings.setValue("newProject/fit", int(s.defaultFit));
    timelineChanged();

    // Save straight away so autosave and Ctrl+S work from the first minute. Never overwrite
    // an existing project with a new one of the same name.
    QString path = dlg.projectFile();
    QDir().mkpath(QFileInfo(path).absolutePath());
    for (int n = 2; QFileInfo::exists(path); ++n)
        path = QFileInfo(dlg.projectFile()).absolutePath() + "/" + QFileInfo(dlg.projectFile()).completeBaseName()
               + QString(" %1.cinelens").arg(n);
    saveProjectTo(path);
    statusBar()->showMessage(QString("New project \"%1\" - %2 x %3, %4 fps. Import media with Ctrl+I.")
                                 .arg(dlg.projectName()).arg(s.width).arg(s.height)
                                 .arg(QString::fromStdString(cl::formatFrameRate(s.fps))), 8000);
}

void MainWindow::devSetFormat(int w, int h, bool fill)
{
    cl::Sequence& s = project_.sequence;
    s.configured = true;
    s.width = w;
    s.height = h;
    s.defaultFit = fill ? cl::FitMode::Fill : cl::FitMode::Fit;
    timelineChanged();
}

void MainWindow::sequenceSettings()
{
    NewProjectDialog dlg(NewProjectDialog::Mode::Settings, &project_.sequence, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const int w = dlg.frameWidth(), h = dlg.frameHeight();
    const cl::Rational fps = dlg.frameRate();
    const cl::FitMode fit = dlg.fit();
    const bool linear = dlg.linearBlend(), hdrWhite = dlg.hdrReferenceWhite();
    edit("Sequence Settings", [&](cl::Sequence& s) {
        s.hdrReferenceWhite = hdrWhite;
        s.changeFrameRate(fps);
        s.changeSize(w, h);
        s.defaultFit = fit;
        s.linearBlend = linear;
        s.configured = true;
    });
    timeline_->zoomToFit();
}

void MainWindow::openDialog()
{
    if (!maybeSave())
        return;
    QSettings settings;
    const QString path = QFileDialog::getOpenFileName(this, "Open Project", settings.value("project/lastDir").toString(),
                                                      "CineLens projects (*.cinelens)");
    if (!path.isEmpty())
        openProject(path);
}

bool MainWindow::openProject(const QString& path)
{
    playback_->pause();
    projectfile::Loaded loaded;
    QString error;
    auto locate = [this](const QString& missing) {
        const auto answer = QMessageBox::question(
            this, "Media not found",
            QString("This file is missing or has moved:\n\n%1\n\nDo you want to find it?").arg(QDir::toNativeSeparators(missing)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (answer != QMessageBox::Yes)
            return QString();
        return QFileDialog::getOpenFileName(this, "Locate " + QFileInfo(missing).fileName(), QFileInfo(missing).absolutePath(),
                                            QFileInfo(missing).fileName() + ";;All files (*)");
    };
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = projectfile::load(path, loaded, error, locate);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        QMessageBox::critical(this, "Open Project", QString("Could not open %1:\n\n%2").arg(QFileInfo(path).fileName(), error));
        return false;
    }

    project_ = std::move(loaded.project);
    // An autosave keeps the path of the project it belongs to (empty if it was never saved).
    const bool recovered = QFileInfo(path).absolutePath() == QFileInfo(autosaveDir()).absoluteFilePath();
    projectPath_ = recovered ? loaded.originalPath : QFileInfo(path).absoluteFilePath();
    bin_->clearAll();
    for (const cl::AssetPtr& a : project_.assets) {
        bin_->addAsset(a);
        waveforms_->request(a);
    }
    info_->showAsset(nullptr, {});
    timeline_->clearSelection();
    resetUndo();
    refreshProxies();
    timelineChanged();
    timeline_->zoomToFit();
    seek(loaded.playhead);
    setDirty(recovered);
    updateTitle();
    if (!recovered) {
        rememberRecent(projectPath_);
        QSettings().setValue("project/lastDir", QFileInfo(projectPath_).absolutePath());
    }
    if (!loaded.offline.isEmpty())
        QMessageBox::warning(this, "Offline media",
                             QString("%1 file%2 could not be found. Their clips stay on the timeline, shown as offline "
                                     "(black / silent), until the files are back:\n\n%3")
                                 .arg(loaded.offline.size()).arg(loaded.offline.size() == 1 ? "" : "s")
                                 .arg(loaded.offline.join('\n')));
    statusBar()->showMessage(recovered ? QString("Recovered your unsaved work - save it with Ctrl+S")
                                       : "Opened " + QFileInfo(projectPath_).fileName(), 6000);
    return true;
}

bool MainWindow::saveProjectTo(const QString& path)
{
    QString error;
    if (!projectfile::save(path, project_, playback_->position(), error)) {
        QMessageBox::critical(this, "Save Project", QString("Could not save %1:\n\n%2").arg(QFileInfo(path).fileName(), error));
        return false;
    }
    projectPath_ = QFileInfo(path).absoluteFilePath();
    setDirty(false);
    updateTitle();
    rememberRecent(projectPath_);
    QSettings().setValue("project/lastDir", QFileInfo(projectPath_).absolutePath());
    QFile::remove(autosaveDir() + "/autosave.cinelens"); // saved for real: nothing to recover
    statusBar()->showMessage("Saved " + QFileInfo(path).fileName(), 3000);
    return true;
}

bool MainWindow::save()
{
    return projectPath_.isEmpty() ? saveAs() : saveProjectTo(projectPath_);
}

bool MainWindow::saveAs()
{
    QSettings settings;
    QString dir = settings.value("project/lastDir").toString();
    if (dir.isEmpty() || !QDir(dir).exists()) {
        dir = QDir("D:/CineLens-Media").exists() ? QString("D:/CineLens-Media/Projects")
                                                  : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        QDir().mkpath(dir);
    }
    QString suggested = projectPath_.isEmpty() ? QString("Untitled.cinelens") : QFileInfo(projectPath_).fileName();
    if (projectPath_.isEmpty() && !project_.sequence.videoTracks[0].clips.empty())
        suggested = QFileInfo(QString::fromStdString(project_.sequence.videoTracks[0].clips.front().asset->name)).completeBaseName() + ".cinelens";
    QString path = QFileDialog::getSaveFileName(this, "Save Project", QDir(dir).filePath(suggested), "CineLens projects (*.cinelens)");
    if (path.isEmpty())
        return false;
    if (!path.endsWith(".cinelens", Qt::CaseInsensitive))
        path += ".cinelens";
    return saveProjectTo(path);
}

void MainWindow::autosave()
{
    if (!dirty_)
        return;
    QString error;
    projectfile::save(autosaveDir() + "/autosave.cinelens", project_, playback_->position(), error,
                      projectPath_.isEmpty() ? QString("") : projectPath_);
}

bool MainWindow::checkRecovery()
{
    const QString lock = autosaveDir() + "/session.lock.previous";
    const QString file = autosaveDir() + "/autosave.cinelens";
    if (!QFileInfo::exists(lock) || !QFileInfo::exists(file)) {
        QFile::remove(lock);
        return false;
    }
    QFile::remove(lock);
    const auto answer = QMessageBox::question(
        this, "Recover unsaved work",
        QString("CineLens did not close properly last time (saved automatically at %1).\n\nRecover that work?")
            .arg(QFileInfo(file).lastModified().toString("d MMM, h:mm AP")),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (answer == QMessageBox::Yes)
        return openProject(file);
    QFile::remove(file);
    return false;
}

void MainWindow::closeEvent(QCloseEvent* e)
{
    if (!maybeSave()) {
        e->ignore();
        return;
    }
    playback_->pause();
    // A clean exit: nothing to recover next time.
    QFile::remove(autosaveDir() + "/autosave.cinelens");
    QFile::remove(autosaveDir() + "/session.lock");
    e->accept();
}

void MainWindow::rememberRecent(const QString& path)
{
    QSettings settings;
    QStringList recent = settings.value("project/recent").toStringList();
    recent.removeAll(path);
    recent.prepend(path);
    while (recent.size() > 8)
        recent.removeLast();
    settings.setValue("project/recent", recent);
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu()
{
    if (!recentMenu_)
        return;
    recentMenu_->clear();
    const QStringList recent = QSettings().value("project/recent").toStringList();
    for (const QString& path : recent) {
        QAction* a = recentMenu_->addAction(QFileInfo(path).fileName(), this, [this, path] {
            if (maybeSave())
                openProject(path);
        });
        a->setToolTip(QDir::toNativeSeparators(path));
        a->setEnabled(QFileInfo::exists(path));
    }
    if (recent.isEmpty())
        recentMenu_->addAction("No recent projects")->setEnabled(false);
}

// ---------------------------------------------------------------- UI construction

void MainWindow::buildActions()
{
    auto make = [this](icons::Id icon, const QString& text, const QKeySequence& key, auto slot) {
        auto* a = new QAction(icons::get(icon), text, this);
        if (!key.isEmpty()) {
            a->setShortcut(key);
            a->setToolTip(QString("%1  (%2)").arg(text, key.toString(QKeySequence::NativeText)));
        }
        connect(a, &QAction::triggered, this, slot);
        return a;
    };
    importAct_ = make(icons::Id::Import, "Import", QKeySequence("Ctrl+I"), [this] { importDialog(); });
    exportAct_ = make(icons::Id::Export, "Export", QKeySequence("Ctrl+E"), [this] { exportDialog(); });
    undoAct_ = make(icons::Id::Undo, "Undo", QKeySequence::Undo, [this] { undo(); });
    redoAct_ = make(icons::Id::Redo, "Redo", QKeySequence("Ctrl+Y"), [this] { redo(); });
    redoAct_->setShortcuts({QKeySequence("Ctrl+Y"), QKeySequence("Ctrl+Shift+Z")});
    deleteAct_ = make(icons::Id::Delete, "Delete", QKeySequence(Qt::Key_Delete), [this] { deleteSelection(false); });
    deleteAct_->setShortcuts({QKeySequence(Qt::Key_Delete), QKeySequence(Qt::Key_Backspace)});
    rippleDeleteAct_ = make(icons::Id::RippleDelete, "Ripple Delete (close the gap)", QKeySequence(Qt::SHIFT | Qt::Key_Delete),
                            [this] { deleteSelection(true); });
    zoomInAct_ = make(icons::Id::ZoomIn, "Zoom In", QKeySequence(Qt::Key_Equal), [this] { timeline_->zoomIn(); });
    zoomOutAct_ = make(icons::Id::ZoomOut, "Zoom Out", QKeySequence(Qt::Key_Minus), [this] { timeline_->zoomOut(); });
    zoomFitAct_ = make(icons::Id::ZoomFit, "Zoom to Fit", QKeySequence(Qt::SHIFT | Qt::Key_Z), [this] { timeline_->zoomToFit(); });
    splitAct_ = make(icons::Id::Split, "Split at Playhead", QKeySequence("Ctrl+K"), [this] { splitAtPlayhead(); });
    linkAct_ = make(icons::Id::Unlink, "Unlink Audio and Video", QKeySequence("Ctrl+L"), [this] { toggleLink(); });
    speedAct_ = make(icons::Id::RateStretch, "Speed / Duration...", QKeySequence("Ctrl+R"), [this] { speedDialog(); });
    titleAct_ = make(icons::Id::Type, "New Title", QKeySequence("Ctrl+T"), [this] { addTitle(playback_->position(), -1); });
    fadeInAct_ = make(icons::Id::Pen, "Fade In (1 second)", QKeySequence(), [this] { fadeSelection(true); });
    fadeOutAct_ = make(icons::Id::Pen, "Fade Out (1 second)", QKeySequence(), [this] { fadeSelection(false); });
    snapAct_ = make(icons::Id::Magnet, "Snapping", QKeySequence(Qt::Key_S), [] {});
    snapAct_->setCheckable(true);
    snapAct_->setChecked(QSettings().value("timeline/snapping", true).toBool());
    timeline_->setSnapping(snapAct_->isChecked());
    connect(snapAct_, &QAction::toggled, this, [this](bool on) {
        timeline_->setSnapping(on);
        timeline_->update();
        QSettings().setValue("timeline/snapping", on);
    });

    // Editing tools, with Premiere's keyboard shortcuts.
    struct ToolDef {
        icons::Id icon;
        QString name, key, help;
        int tool; // TimelineWidget::Tool, or -1 for tools that arrive in later versions
    };
    const ToolDef defs[] = {
        {icons::Id::Select, "Selection Tool", "V", "Select, move and trim clips. Drag a clip edge to trim it.", int(TimelineWidget::Tool::Select)},
        {icons::Id::TrackForward, "Track Select Forward Tool", "A", "Selects every clip from the click onwards (Shift: this track only).", int(TimelineWidget::Tool::TrackForward)},
        {icons::Id::Ripple, "Ripple Edit Tool", "B", "Trims a clip edge and moves everything after it, so no gap opens.", int(TimelineWidget::Tool::Ripple)},
        {icons::Id::Rolling, "Rolling Edit Tool", "N", "Moves a cut between two clips: one gets longer, the other shorter.", int(TimelineWidget::Tool::Rolling)},
        {icons::Id::RateStretch, "Rate Stretch Tool", "R", "Drag a clip edge to change its speed: the same material fills the new length.", int(TimelineWidget::Tool::RateStretch)},
        {icons::Id::Razor, "Razor Tool", "C", "Click a clip to cut it in two (Shift: cut every track).", int(TimelineWidget::Tool::Razor)},
        {icons::Id::Slip, "Slip Tool", "Y", "Drag inside a clip to change which part of the source it shows.", int(TimelineWidget::Tool::Slip)},
        {icons::Id::Pen, "Pen Tool", "P", "Shows the opacity / volume line on clips. Drag the line up or down; click to add a "
                                          "keyframe, drag keyframes, Alt+click deletes one.", int(TimelineWidget::Tool::Pen)},
        {icons::Id::Hand, "Hand Tool", "H", "Drag to scroll the timeline.", int(TimelineWidget::Tool::Hand)},
        {icons::Id::ZoomTool, "Zoom Tool", "Z", "Click to zoom in, Alt+click to zoom out.", int(TimelineWidget::Tool::Zoom)},
        {icons::Id::Type, "Type Tool", "T", "Click on a video track to add a title there. Edit the text in Effect Controls.", int(TimelineWidget::Tool::Type)},
    };
    auto* group = new QActionGroup(this);
    group->setExclusive(true);
    for (const ToolDef& d : defs) {
        auto* a = new QAction(icons::get(d.icon), d.name, this);
        a->setToolTip(QString("<b>%1</b> (%2)<br>%3").arg(d.name, d.key, d.help));
        if (d.tool < 0) {
            a->setEnabled(false);
        } else {
            a->setCheckable(true);
            a->setShortcut(QKeySequence(d.key));
            a->setData(d.tool);
            group->addAction(a);
            connect(a, &QAction::triggered, this, [this, tool = d.tool] { timeline_->setTool(TimelineWidget::Tool(tool)); });
        }
        toolActs_ << a;
    }
    toolActs_.first()->setChecked(true);

    timeline_->setContextActions({speedAct_, fadeInAct_, fadeOutAct_, linkAct_, splitAct_, deleteAct_, rippleDeleteAct_});
}

void MainWindow::speedDialog()
{
    const std::vector<int> sel = timeline_->selectedClips();
    const cl::Clip* clip = sel.empty() ? nullptr : project_.sequence.findClip(sel.front());
    if (!clip) {
        statusBar()->showMessage("Select a clip first, then use Speed / Duration (Ctrl+R).", 4000);
        return;
    }
    SpeedDialog dlg(*clip, project_.sequence.fps, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const double speed = dlg.speed();
    const bool keepPitch = dlg.keepPitch(), ripple = dlg.ripple(), reverse = dlg.reverse();
    edit(QString("Speed %1%%2").arg(speed * 100, 0, 'g', 4).arg(reverse ? " (reverse)" : ""),
         [&](cl::Sequence& s) { cl::edit::setSpeed(s, sel, speed, keepPitch, ripple, reverse); });
}

void MainWindow::addTitle(int64_t frame, int videoTrack)
{
    const int64_t length = std::llround(5 * project_.sequence.fps.toDouble()); // 5 seconds
    int id = 0;
    edit("New Title", [&](cl::Sequence& s) {
        int track = videoTrack;
        if (track < 0) { // first unlocked track above V1 that is free here; add one if none is
            for (int i = 1; i < int(s.videoTracks.size()) && track < 0; ++i) {
                const cl::Track& t = s.videoTracks[size_t(i)];
                bool free = !t.locked;
                for (const cl::Clip& c : t.clips)
                    free = free && (c.end() <= frame || c.start >= frame + length);
                if (free)
                    track = i;
            }
            if (track < 0) {
                s.addTrack(cl::TrackType::Video);
                track = int(s.videoTracks.size()) - 1;
            }
        }
        id = cl::edit::placeTitle(s, cl::TitleStyle{}, frame, length, track);
    });
    timeline_->selectClips({id});
    leftTabs_->setCurrentIndex(1);
    inspector_->focusTitleText();
    statusBar()->showMessage("Title added - type your text in Effect Controls. Drag its edges on the timeline to change how long it shows.", 6000);
}

void MainWindow::fadeSelection(bool fadeIn)
{
    const std::vector<int> sel = timeline_->selectedClips();
    if (sel.empty())
        return;
    const int64_t second = std::llround(project_.sequence.fps.toDouble());
    edit(fadeIn ? "Fade In" : "Fade Out", [&](cl::Sequence& s) { cl::edit::fade(s, sel, fadeIn, second); });
}

void MainWindow::applyTransition(cl::TransitionType type)
{
    const std::vector<int> sel = timeline_->selectedClips();
    int changed = 0;
    const int64_t frames = std::llround(project_.sequence.fps.toDouble()); // one second
    edit(type == cl::TransitionType::None ? "Remove Transition" : QString("Add ") + cl::transitionName(type),
         [&](cl::Sequence& s) { changed = cl::edit::setTransition(s, sel, type, frames); });
    if (type != cl::TransitionType::None)
        statusBar()->showMessage(changed ? "Transition added at the cut. It needs spare footage on both clips and is shortened if there is little."
                                         : "Select two video clips that touch (or one of them) to add a transition.", 6000);
}

void MainWindow::toggleLink()
{
    const std::vector<int> sel = timeline_->selectedClips();
    if (sel.empty())
        return;
    bool anyLinked = false;
    for (int id : sel)
        if (const cl::Clip* c = project_.sequence.findClip(id); c && c->linkId)
            anyLinked = true;
    if (anyLinked) {
        edit("Unlink", [&](cl::Sequence& s) { s.setLinked(sel, false); });
        statusBar()->showMessage("Unlinked: video and audio now move and trim separately. Ctrl+L links them again.", 5000);
    } else if (sel.size() >= 2) {
        edit("Link", [&](cl::Sequence& s) { s.setLinked(sel, true); });
    }
    updateActions();
}

QWidget* MainWindow::buildToolPalette()
{
    return new ToolPalette(toolActs_);
}

void MainWindow::splitAtPlayhead()
{
    const int64_t at = playback_->position();
    const std::vector<int> selected = timeline_->selectedClips();
    cl::Sequence s = project_.sequence;
    if (cl::edit::splitAt(s, at, selected) == 0 && !selected.empty())
        cl::edit::splitAt(s, at); // the selection is elsewhere: cut every track instead
    if (s.nextClipId != project_.sequence.nextClipId)
        edit("Split", [&](cl::Sequence& seq) { seq = s; });
    else
        statusBar()->showMessage("Nothing to split at the playhead.", 2500);
}

void MainWindow::addMarkerAtPlayhead()
{
    const int64_t at = playback_->position();
    // A second press on a marker opens it instead of adding another.
    for (const cl::Marker& m : project_.sequence.markers)
        if (m.frame == at) {
            editMarker(m.id);
            return;
        }
    edit("Add Marker", [at](cl::Sequence& s) { s.addMarker(at); });
    statusBar()->showMessage("Marker added. Press M again on it to name it; Shift+M / Ctrl+Shift+M jump to the next / previous marker.", 5000);
}

void MainWindow::editMarker(int markerId)
{
    const cl::Marker* marker = project_.sequence.findMarker(markerId);
    if (!marker)
        return;
    QDialog dlg(this);
    dlg.setWindowTitle(QString("Marker at %1").arg(QString::fromStdString(cl::formatTimecode(marker->frame, project_.sequence.fps))));
    auto* form = new QFormLayout(&dlg);
    auto* name = new QLineEdit(QString::fromStdString(marker->name));
    name->setPlaceholderText("Name (optional)");
    auto* colour = new QComboBox;
    for (int c = 0; c < cl::kMarkerColors; ++c) {
        QPixmap swatch(12, 12);
        swatch.fill(markerColor(c));
        colour->addItem(QIcon(swatch), markerColorName(c));
    }
    colour->setCurrentIndex(marker->color);
    form->addRow("Name", name);
    form->addRow("Colour", colour);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QPushButton* del = buttons->addButton("Delete Marker", QDialogButtonBox::DestructiveRole);
    form->addRow(buttons);
    bool deleted = false;
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(del, &QPushButton::clicked, &dlg, [&] {
        deleted = true;
        dlg.accept();
    });
    name->setFocus();
    name->selectAll();
    if (dlg.exec() != QDialog::Accepted)
        return;
    if (deleted) {
        edit("Delete Marker", [markerId](cl::Sequence& s) { s.removeMarker(markerId); });
        return;
    }
    const std::string newName = name->text().trimmed().toStdString();
    const int newColour = colour->currentIndex();
    edit("Edit Marker", [&](cl::Sequence& s) {
        for (cl::Marker& m : s.markers)
            if (m.id == markerId) {
                m.name = newName;
                m.color = newColour;
            }
    });
}

void MainWindow::gotoMarker(bool next)
{
    const int64_t at = playback_->position();
    const cl::Marker* m = next ? project_.sequence.markerAfter(at) : project_.sequence.markerBefore(at);
    if (!m) {
        statusBar()->showMessage(next ? "No marker after the playhead." : "No marker before the playhead.", 2500);
        return;
    }
    seek(m->frame);
    if (!m->name.empty())
        statusBar()->showMessage(QString::fromStdString(m->name), 3000);
}

void MainWindow::placeSelectedAsset(bool insert)
{
    const cl::AssetPtr asset = project_.findAsset(bin_->selectedAssetId());
    if (!asset) {
        statusBar()->showMessage(QString("Select a clip in the Media tab first, then press %1 to %2 it at the playhead.")
                                     .arg(insert ? "," : ".", insert ? "insert" : "overwrite"), 5000);
        return;
    }
    const int64_t at = playback_->position();
    std::vector<int> ids;
    edit(insert ? "Insert" : "Overwrite", [&](cl::Sequence& s) {
        // Picture goes to the lowest unlocked track of each kind; the clips are pushed (insert) or covered (overwrite).
        auto firstFree = [](const std::vector<cl::Track>& tracks) {
            for (size_t i = 0; i < tracks.size(); ++i)
                if (!tracks[i].locked)
                    return int(i);
            return 0;
        };
        const int v = firstFree(s.videoTracks), a = firstFree(s.audioTracks);
        ids = insert ? cl::edit::insertAsset(s, asset, at, v, a) : cl::edit::placeAsset(s, asset, at, v, a);
    });
    timeline_->selectClips(ids);
    if (const cl::Clip* c = ids.empty() ? nullptr : project_.sequence.findClip(ids.front()))
        seek(c->end()); // like Premiere: the playhead moves to the end of what was placed, ready for the next one
}

void MainWindow::removeRange(bool extract)
{
    int64_t from = 0, to = 0;
    const cl::Sequence& s = project_.sequence;
    if (!s.hasWorkArea()) {
        statusBar()->showMessage(QString("Set an In (I) and Out (O) mark around the part to remove, then press %1.")
                                     .arg(extract ? "'  (Extract)" : ";  (Lift)"), 6000);
        return;
    }
    s.workArea(from, to);
    int64_t removed = 0;
    edit(extract ? "Extract" : "Lift", [&](cl::Sequence& seq) {
        removed = extract ? cl::edit::extract(seq, from, to) : cl::edit::lift(seq, from, to);
        seq.markIn = seq.markOut = -1; // the marks pointed at what is gone
    });
    timeline_->clearSelection();
    if (extract)
        seek(from);
    statusBar()->showMessage(QString("%1 %2 frames (%3).").arg(extract ? "Extracted" : "Lifted").arg(removed)
                                 .arg(QString::fromStdString(cl::formatTimecode(removed, project_.sequence.fps))), 4000);
}

void MainWindow::buildDemoEdit()
{
    if (project_.assets.size() < 2)
        return;
    edit("Demo", [this](cl::Sequence& s) {
        s.addTrack(cl::TrackType::Video);
        s.addTrack(cl::TrackType::Audio);
        const int64_t mid = s.duration() / 3;
        cl::edit::placeAsset(s, project_.assets[1], mid, 1, 1);
        cl::edit::setSpeed(s, {s.videoTracks[1].clips[0].id}, 1.5, true, false);
        cl::Clip& pip = s.videoTracks[1].clips[0]; // picture-in-picture, fading in
        pip.scale.value = 0.4;
        pip.posX.value = s.width * 0.25;
        pip.posY.value = -s.height * 0.22;
        cl::edit::fade(s, {pip.id}, true, 30);
        cl::TitleStyle caption; // lower-third caption with a box, in English and Hindi
        caption.text = "Dyumant Labs\nसीनेलेंस वीडियो एडिटर";
        caption.size = 0.055;
        caption.x = 0.3;
        caption.y = 0.82;
        caption.align = 0;
        caption.box = true;
        cl::edit::placeTitle(s, caption, s.fps.num / s.fps.den * 9, std::llround(s.fps.toDouble() * 8), 2);
        cl::edit::splitAt(s, s.duration() / 6);
        s.audioTracks[1].muted = true;
        s.videoTracks[0].locked = false;
    });
    timeline_->zoomToFit();
    timeline_->selectAll();
}

void MainWindow::buildDemoEffects(const QString& lutPath)
{
    edit("Demo effects", [lutPath](cl::Sequence& s) {
        for (cl::Track& track : s.videoTracks)
            for (cl::Clip& c : track.clips) {
                if (c.title)
                    continue;
                c.color.exposure = 0.4;
                c.color.saturation = 125;
                c.color.contrast = 15;
                c.lut.path = lutPath.toStdString();
                c.lut.intensity = 70;
                c.curves.master.points = {{0, 0}, {0.3, 0.2}, {0.7, 0.8}, {1, 1}};
            }
        if (s.videoTracks.size() > 1 && !s.videoTracks[1].clips.empty())
            s.videoTracks[1].clips[0].blend = cl::BlendMode::Overlay;
        s.linearBlend = true;
    });
}

void MainWindow::addTrack(cl::TrackType type)
{
    edit(type == cl::TrackType::Video ? "Add Video Track" : "Add Audio Track", [type](cl::Sequence& s) { s.addTrack(type); });
}

QWidget* MainWindow::buildTimelineTools()
{
    auto* w = new QWidget;
    auto* l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(2);
    l->addWidget(toolButton(undoAct_));
    l->addWidget(toolButton(redoAct_));
    l->addSpacing(6);
    l->addWidget(separator());
    l->addSpacing(6);
    auto* addTrackButton = new QToolButton;
    addTrackButton->setIcon(icons::get(icons::Id::Plus));
    addTrackButton->setIconSize(QSize(18, 18));
    addTrackButton->setText("Track");
    addTrackButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    addTrackButton->setToolTip("Add a video or audio track");
    addTrackButton->setPopupMode(QToolButton::InstantPopup);
    addTrackButton->setFocusPolicy(Qt::NoFocus);
    addTrackButton->setStyleSheet("QToolButton::menu-indicator { image: none; }");
    auto* trackMenu = new QMenu(addTrackButton);
    trackMenu->addAction(icons::get(icons::Id::Film), "Add Video Track", this, [this] { addTrack(cl::TrackType::Video); });
    trackMenu->addAction(icons::get(icons::Id::Audio), "Add Audio Track", this, [this] { addTrack(cl::TrackType::Audio); });
    addTrackButton->setMenu(trackMenu);
    l->addWidget(addTrackButton);
    l->addSpacing(6);
    l->addWidget(separator());
    l->addSpacing(6);
    l->addWidget(toolButton(linkAct_));
    l->addWidget(toolButton(splitAct_));
    l->addWidget(toolButton(deleteAct_));
    l->addWidget(toolButton(rippleDeleteAct_));
    l->addSpacing(6);
    l->addWidget(separator());
    l->addSpacing(6);
    auto* snap = toolButton(snapAct_);
    snap->setStyleSheet("QToolButton:checked { background: #3d4350; }");
    l->addWidget(snap);
    l->addSpacing(6);
    l->addWidget(separator());
    l->addSpacing(6);
    l->addWidget(toolButton(zoomOutAct_));
    l->addWidget(toolButton(zoomInAct_));
    l->addWidget(toolButton(zoomFitAct_));
    return w;
}

QWidget* MainWindow::buildTransport()
{
    auto* bar = new QWidget;
    bar->setFixedHeight(56);
    bar->setStyleSheet("background: #1f2125;");
    auto* l = new QHBoxLayout(bar);
    l->setContentsMargins(14, 0, 14, 0);
    l->setSpacing(4);

    timecode_ = new QLabel("00:00:00:00");
    timecode_->setObjectName("timecode");
    timecode_->setToolTip("Playhead position (hours:minutes:seconds:frames)");
    durationLabel_ = new QLabel;
    durationLabel_->setObjectName("duration");
    durationLabel_->setToolTip("Timeline length");

    auto* start = iconButton(icons::Id::ToStart, "Go to start  (Home)");
    auto* back = iconButton(icons::Id::StepBack, "Previous frame  (Left)");
    playButton_ = iconButton(icons::Id::Play, "Play / Pause  (Space)", 22);
    playButton_->setIcon(icons::get(icons::Id::Play, Qt::white));
    playButton_->setObjectName("playButton");
    playButton_->setFixedSize(38, 38);
    auto* fwd = iconButton(icons::Id::StepForward, "Next frame  (Right)");
    auto* end = iconButton(icons::Id::ToEnd, "Go to end  (End)");

    connect(start, &QToolButton::clicked, this, [this] { seek(0); });
    connect(back, &QToolButton::clicked, this, [this] { playback_->step(-1); });
    connect(playButton_, &QToolButton::clicked, this, [this] { playback_->togglePlay(); });
    connect(fwd, &QToolButton::clicked, this, [this] { playback_->step(1); });
    connect(end, &QToolButton::clicked, this, [this] { seek(project_.sequence.duration() - 1); });

    auto* left = new QWidget;
    auto* ll = new QHBoxLayout(left);
    ll->setContentsMargins(0, 0, 0, 0);
    ll->addWidget(timecode_);
    ll->addStretch(1);
    auto* right = new QWidget;
    auto* rl = new QHBoxLayout(right);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->addStretch(1);
    rl->addWidget(durationLabel_);

    l->addWidget(left, 1);
    for (QToolButton* b : {start, back})
        l->addWidget(b);
    l->addSpacing(6);
    l->addWidget(playButton_);
    l->addSpacing(6);
    for (QToolButton* b : {fwd, end})
        l->addWidget(b);
    l->addWidget(right, 1);
    return bar;
}

void MainWindow::buildMenus()
{
    QMenu* file = menuBar()->addMenu("&File");
    file->addAction("&New Project", QKeySequence::New, this, &MainWindow::newProject);
    file->addAction("&Open Project...", QKeySequence::Open, this, &MainWindow::openDialog);
    recentMenu_ = file->addMenu("Open &Recent");
    rebuildRecentMenu();
    file->addSeparator();
    file->addAction("&Save Project", QKeySequence::Save, this, [this] { save(); });
    file->addAction("Save Project &As...", QKeySequence("Ctrl+Shift+S"), this, [this] { saveAs(); });
    file->addSeparator();
    file->addAction(importAct_);
    file->addAction("Import &Captions (SRT)...", this, &MainWindow::importCaptions);
    file->addAction(exportAct_);
    file->addSeparator();
    file->addAction("E&xit", QKeySequence::Quit, this, &QWidget::close);

    QMenu* editMenu = menuBar()->addMenu("&Edit");
    editMenu->addAction(undoAct_);
    editMenu->addAction(redoAct_);
    editMenu->addSeparator();
    editMenu->addAction(speedAct_);
    editMenu->addAction(fadeInAct_);
    editMenu->addAction(fadeOutAct_);
    transitionMenu_ = editMenu->addMenu("Add &Transition");
    for (cl::TransitionType t : cl::kTransitionTypes)
        transitionMenu_->addAction(cl::transitionName(t), this, [this, t] { applyTransition(t); });
    transitionMenu_->addSeparator();
    transitionMenu_->addAction("Remove Transition", this, [this] { applyTransition(cl::TransitionType::None); });
    editMenu->addAction(linkAct_);
    editMenu->addAction(deleteAct_);
    editMenu->addAction(rippleDeleteAct_);
    editMenu->addSeparator();
    editMenu->addAction("Select All Clips", QKeySequence::SelectAll, timeline_, &TimelineWidget::selectAll);
    editMenu->addAction("Deselect", QKeySequence(Qt::Key_Escape), timeline_, &TimelineWidget::clearSelection);

    QMenu* sequence = menuBar()->addMenu("&Sequence");
    sequence->addAction("Sequence &Settings...", this, &MainWindow::sequenceSettings);
    sequence->addSeparator();
    sequence->addAction(titleAct_);
    sequence->addSeparator();
    sequence->addAction(splitAct_);
    sequence->addAction(snapAct_);
    sequence->addSeparator();
    // In / Out marks choose the part of the timeline that Export renders.
    auto mark = [this](bool in) {
        const int64_t f = playback_->position();
        edit(in ? "Mark In" : "Mark Out", [f, in](cl::Sequence& s) {
            (in ? s.markIn : s.markOut) = f;
            if (s.markIn >= 0 && s.markOut >= 0 && s.markOut <= s.markIn) // keep In before Out
                (in ? s.markOut : s.markIn) = -1;
        });
    };
    sequence->addAction("Mark In", QKeySequence(Qt::Key_I), this, [mark] { mark(true); });
    sequence->addAction("Mark Out", QKeySequence(Qt::Key_O), this, [mark] { mark(false); });
    sequence->addAction("Clear In and Out", QKeySequence("Ctrl+Shift+X"), this, [this] {
        edit("Clear In and Out", [](cl::Sequence& s) { s.markIn = s.markOut = -1; });
    });
    sequence->addSeparator();
    // Three-point style editing from the Media tab: the selected clip goes in at the playhead.
    sequence->addAction("Insert", QKeySequence(Qt::Key_Comma), this, [this] { placeSelectedAsset(true); })
        ->setToolTip("Puts the selected media clip at the playhead and pushes everything after it later.");
    sequence->addAction("Overwrite", QKeySequence(Qt::Key_Period), this, [this] { placeSelectedAsset(false); })
        ->setToolTip("Puts the selected media clip at the playhead, covering what is there.");
    sequence->addAction("Lift (leave a gap)", QKeySequence(Qt::Key_Semicolon), this, [this] { removeRange(false); })
        ->setToolTip("Removes the part between the In and Out marks and leaves a gap.");
    sequence->addAction("Extract (close the gap)", QKeySequence(Qt::Key_Apostrophe), this, [this] { removeRange(true); })
        ->setToolTip("Removes the part between the In and Out marks and closes the gap on every unlocked track.");
    sequence->addSeparator();
    QMenu* markers = sequence->addMenu("Markers");
    markers->addAction("Add Marker", QKeySequence(Qt::Key_M), this, &MainWindow::addMarkerAtPlayhead);
    markers->addAction("Go to Next Marker", QKeySequence(Qt::SHIFT | Qt::Key_M), this, [this] { gotoMarker(true); });
    markers->addAction("Go to Previous Marker", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M), this, [this] { gotoMarker(false); });
    markers->addAction("Delete Marker at Playhead", QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_M), this, [this] {
        const int64_t at = playback_->position();
        for (const cl::Marker& m : project_.sequence.markers)
            if (m.frame == at) {
                const int id = m.id;
                edit("Delete Marker", [id](cl::Sequence& s) { s.removeMarker(id); });
                return;
            }
        statusBar()->showMessage("There is no marker at the playhead.", 2500);
    });
    markers->addAction("Delete All Markers", this, [this] {
        if (!project_.sequence.markers.empty())
            edit("Delete All Markers", [](cl::Sequence& s) { s.markers.clear(); });
    });
    sequence->addSeparator();
    sequence->addAction(icons::get(icons::Id::Plus), "Add Video Track", this, [this] { addTrack(cl::TrackType::Video); });
    sequence->addAction(icons::get(icons::Id::Plus), "Add Audio Track", this, [this] { addTrack(cl::TrackType::Audio); });
    sequence->addSeparator();
    QMenu* tools = sequence->addMenu("Tools");
    tools->addActions(toolActs_);

    QMenu* play = menuBar()->addMenu("&Playback");
    play->addAction("Play / Pause", QKeySequence(Qt::Key_Space), this, [this] { playback_->togglePlay(); });
    play->addAction("Play Backwards / Faster Backwards", QKeySequence(Qt::Key_J), this, [this] { playback_->shuttle(-1); })
        ->setToolTip("J: play backwards (no sound); press again for 2x, 4x, 8x.");
    play->addAction("Stop", QKeySequence(Qt::Key_K), this, [this] { playback_->shuttle(0); });
    play->addAction("Play Forwards / Faster Forwards", QKeySequence(Qt::Key_L), this, [this] { playback_->shuttle(1); })
        ->setToolTip("L: play; press again for 2x, 4x, 8x (no sound above 1x).");
    play->addAction("Previous Frame", QKeySequence(Qt::Key_Left), this, [this] { playback_->step(-1); });
    play->addAction("Next Frame", QKeySequence(Qt::Key_Right), this, [this] { playback_->step(1); });
    play->addAction("Back 1 Second", QKeySequence(Qt::SHIFT | Qt::Key_Left), this,
                    [this] { playback_->step(-std::llround(project_.sequence.fps.toDouble())); });
    play->addAction("Forward 1 Second", QKeySequence(Qt::SHIFT | Qt::Key_Right), this,
                    [this] { playback_->step(std::llround(project_.sequence.fps.toDouble())); });
    play->addAction("Go to Start", QKeySequence(Qt::Key_Home), this, [this] { seek(0); });
    play->addAction("Go to End", QKeySequence(Qt::Key_End), this, [this] { seek(project_.sequence.duration() - 1); });
    play->addSeparator();
    QAction* gpuDecode = play->addAction("Use GPU Decoding");
    gpuDecode->setCheckable(true);
    const std::string gpu = cl::hardwareDecodeAdapterName();
    if (gpu.empty()) {
        gpuDecode->setEnabled(false);
        gpuDecode->setText("Use GPU Decoding (no compatible GPU)");
    }
    auto applyDecoder = [this, gpu](bool on) {
        playback_->setHardwareDecoding(on);
        decoderLabel_->setText(on ? QString("Decoding: GPU (%1)").arg(QString::fromStdString(gpu)) : QString("Decoding: CPU"));
        QSettings().setValue("playback/gpuDecoding", on);
    };
    connect(gpuDecode, &QAction::toggled, this, applyDecoder);
    const bool gpuOn = !gpu.empty() && QSettings().value("playback/gpuDecoding", false).toBool();
    gpuDecode->setChecked(gpuOn);
    applyDecoder(gpuOn);

    QAction* gpuCompose = play->addAction("Use GPU Compositing");
    gpuCompose->setCheckable(true);
    gpuCompose->setToolTip("Draws colour, LUTs, keying, blend modes and layers on the graphics card during preview.\n"
                           "Plain clips stay on the CPU. Export is not affected and always gives the same picture.");
    connect(gpuCompose, &QAction::toggled, this, [this](bool on) {
        playback_->setGpuCompositing(on);
        QSettings().setValue("playback/gpuCompositing", on);
    });
    gpuCompose->setChecked(QSettings().value("playback/gpuCompositing", true).toBool());
    playback_->setGpuCompositing(gpuCompose->isChecked());

    useProxiesAct_ = play->addAction("Use Proxies");
    useProxiesAct_->setCheckable(true);
    useProxiesAct_->setToolTip("Plays and scrubs small copies of big clips (made with Create Proxies). Export always uses the originals.");
    useProxiesAct_->setChecked(QSettings().value("playback/proxies", true).toBool());
    connect(useProxiesAct_, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue("playback/proxies", on);
        refreshProxies();
    });
    play->addAction("Create Proxies for Large Clips...", this, &MainWindow::createProxies);

    QMenu* view = menuBar()->addMenu("&View");
    view->addAction(zoomInAct_);
    view->addAction(zoomOutAct_);
    view->addAction(zoomFitAct_);
    view->addSeparator();
    QAction* scopesAct = view->addAction("Scopes");
    scopesAct->setCheckable(true);
    scopesAct->setShortcut(QKeySequence("Ctrl+Alt+S"));
    scopesAct->setToolTip("Waveform, RGB parade, vectorscope and histogram of the picture in the viewer.");
    connect(scopesAct, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue("viewer/scopes", on);
        if (on) {
            QList<int> sizes = topSplit_->sizes();
            const int want = 360;
            if (sizes.size() == 3 && sizes[2] < want) {
                sizes[1] = std::max(300, sizes[1] - (want - sizes[2]));
                sizes[2] = want;
                topSplit_->setSizes(sizes);
            }
        }
        scopesPanel_->setVisible(on);
        if (on) {
            scopes_->setFrame(viewer_->frame());
            scopes_->setMode(scopes_->mode()); // measure the picture that is already showing
        }
    });
    scopesAct->setChecked(QSettings().value("viewer/scopes", false).toBool());
    QAction* guides = view->addAction("Safe Margins and Social Zones");
    guides->setCheckable(true);
    guides->setToolTip("Dashed lines: action safe (93 %) and title safe (90 %). Red areas on vertical video: where Reels / Shorts / TikTok put their own buttons and captions.");
    guides->setChecked(QSettings().value("viewer/guides", false).toBool());
    viewer_->setGuides(guides->isChecked());
    connect(guides, &QAction::toggled, this, [this](bool on) {
        viewer_->setGuides(on);
        QSettings().setValue("viewer/guides", on);
    });

    QMenu* help = menuBar()->addMenu("&Help");
    help->addAction("Keyboard Shortcuts", this, [this] {
        QMessageBox::information(this, "Keyboard Shortcuts",
            "<table cellpadding=3>"
            "<tr><td><b>Space</b></td><td>Play / Pause</td></tr>"
            "<tr><td><b>Left / Right</b></td><td>Previous / next frame</td></tr>"
            "<tr><td><b>Shift + Left / Right</b></td><td>Back / forward 1 second</td></tr>"
            "<tr><td><b>Home / End</b></td><td>Start / end of timeline</td></tr>"
            "<tr><td><b>V A B N R C Y H Z</b></td><td>Tools: Selection, Track Select Forward, Ripple, Rolling, Rate Stretch, Razor, Slip, Hand, Zoom</td></tr>"
            "<tr><td><b>Click clip</b></td><td>Select (Ctrl+click adds, Alt+click ignores the link)</td></tr>"
            "<tr><td><b>Drag clip / clip edge</b></td><td>Move (also to other tracks) / trim</td></tr>"
            "<tr><td><b>Drag empty space</b></td><td>Box-select clips</td></tr>"
            "<tr><td><b>Ctrl+K</b></td><td>Split at the playhead</td></tr>"
            "<tr><td><b>Ctrl+R / R</b></td><td>Speed / Duration dialog / Rate Stretch tool</td></tr>"
            "<tr><td><b>Ctrl+L</b></td><td>Unlink / link video and audio</td></tr>"
            "<tr><td><b>Ctrl+T / T</b></td><td>New title at the playhead / Type tool</td></tr>"
            "<tr><td><b>P</b></td><td>Pen tool: opacity and volume lines, keyframes</td></tr>"
            "<tr><td><b>S</b></td><td>Snapping on / off</td></tr>"
            "<tr><td><b>Ctrl+Alt+S</b></td><td>Show / hide the scopes (waveform, parade, vectorscope, histogram)</td></tr>"
            "<tr><td><b>I / O / Ctrl+Shift+X</b></td><td>Mark In / Mark Out / clear both (export renders only the marked part)</td></tr>"
            "<tr><td><b>Delete</b></td><td>Delete selected clips, leave a gap</td></tr>"
            "<tr><td><b>Shift + Delete</b></td><td>Delete and close the gap</td></tr>"
            "<tr><td><b>, (comma) / . (period)</b></td><td>Insert / Overwrite the clip selected in the Media tab at the playhead</td></tr>"
            "<tr><td><b>; / '</b></td><td>Lift / Extract the part between the In and Out marks</td></tr>"
            "<tr><td><b>J / K / L</b></td><td>Play backwards / stop / play forwards; press J or L again for 2x, 4x, 8x (no sound except at 1x forwards)</td></tr>"
            "<tr><td><b>M</b></td><td>Add a marker at the playhead (again on a marker: name it)</td></tr>"
            "<tr><td><b>Shift+M / Ctrl+Shift+M</b></td><td>Next / previous marker</td></tr>"
            "<tr><td><b>Right-click track header</b></td><td>Add / delete tracks</td></tr>"
            "<tr><td><b>Shift + mouse wheel</b></td><td>Scroll tracks up / down</td></tr>"
            "<tr><td><b>Ctrl+Z / Ctrl+Y</b></td><td>Undo / Redo</td></tr>"
            "<tr><td><b>Ctrl + mouse wheel</b></td><td>Zoom timeline</td></tr>"
            "<tr><td><b>= / - / Shift+Z</b></td><td>Zoom in / out / fit</td></tr>"
            "<tr><td><b>Ctrl+I / Ctrl+E</b></td><td>Import / Export</td></tr>"
            "</table>");
    });
    help->addAction("About CineLens", this, [this] {
        QMessageBox::about(this, "About CineLens",
                           QString("<b>CineLens %1</b><br>Open-source video editor by Dyumant Labs.<br><br>"
                                   "32-bit float processing, frame-accurate editing, mastering-grade export.<br>"
                                   "Licensed under the GNU GPL v3. Built with Qt and FFmpeg.<br><br>"
                                   "Third-party components and their licences are listed in THIRD-PARTY-NOTICES.txt.")
                               .arg(QApplication::applicationVersion()));
    });
}

// ---------------------------------------------------------------- media

void MainWindow::importDialog()
{
    QSettings settings;
    const QStringList files = QFileDialog::getOpenFileNames(
        this, "Import Media", settings.value("import/lastDir").toString(),
        "Media files (*.mp4 *.mov *.mkv *.mxf *.avi *.webm *.m4v *.mts *.m2ts *.ts *.wav *.mp3 *.aac *.m4a *.flac *.ogg *.opus *.png *.jpg *.jpeg *.bmp *.tif *.tiff *.webp);;All files (*)");
    if (files.isEmpty())
        return;
    settings.setValue("import/lastDir", QFileInfo(files.first()).absolutePath());
    importFiles(files);
}

// ---------------------------------------------------------------- proxies

QString MainWindow::proxyFileFor(const cl::MediaAsset& asset) const
{
    // Named after the file's identity (path, size, time), so a changed file gets a new proxy.
    const QFileInfo fi(QString::fromStdString(asset.path));
    const QByteArray key = (fi.absoluteFilePath() + "|" + QString::number(fi.size()) + "|"
                            + QString::number(fi.lastModified().toSecsSinceEpoch()) + "|540").toUtf8();
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/Proxies";
    return dir + "/" + QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex()) + ".mp4";
}

bool MainWindow::needsProxy(const cl::MediaAsset& asset) const
{
    return asset.hasVideo && !asset.isStill && !asset.offline && asset.height > 720;
}

void MainWindow::refreshProxies()
{
    auto map = std::make_shared<std::map<int, std::string>>();
    if (useProxiesAct_ && useProxiesAct_->isChecked())
        for (const cl::AssetPtr& a : project_.assets)
            if (needsProxy(*a)) {
                const QString file = proxyFileFor(*a);
                if (QFileInfo::exists(file))
                    (*map)[a->id] = file.toStdString();
            }
    const size_t count = map->size();
    playback_->setProxies(count ? std::shared_ptr<const std::map<int, std::string>>(map) : nullptr);
    if (count)
        statusBar()->showMessage(QString("Playing %1 proxy file%2 (export uses the originals).").arg(count).arg(count == 1 ? "" : "s"), 5000);
}

void MainWindow::createProxies()
{
    if (proxyRunning_) {
        statusBar()->showMessage("Proxies are already being made.", 4000);
        return;
    }
    struct Job {
        cl::AssetPtr asset;
        QString file;
    };
    std::vector<Job> jobs;
    for (const cl::AssetPtr& a : project_.assets)
        if (needsProxy(*a) && !QFileInfo::exists(proxyFileFor(*a)))
            jobs.push_back({a, proxyFileFor(*a)});
    if (jobs.empty()) {
        QMessageBox::information(this, "Create Proxies",
                                 "There is nothing to do: every clip taller than 720 pixels in this project already has a proxy "
                                 "(or there are no such clips).");
        useProxiesAct_->setChecked(true);
        refreshProxies();
        return;
    }
    if (proxyThread_.joinable())
        proxyThread_.join();
    proxyCancel_ = false;
    proxyRunning_ = true;
    statusBar()->showMessage(QString("Making proxies for %1 clip%2...").arg(jobs.size()).arg(jobs.size() == 1 ? "" : "s"));
    proxyThread_ = std::thread([this, jobs] {
        QStringList failures;
        int done = 0;
        for (const Job& job : jobs) {
            if (proxyCancel_)
                break;
            ++done;
            const QString name = QString::fromStdString(job.asset->name);
            std::string error;
            const bool ok = cl::createProxy(*job.asset, job.file.toStdString(), 540, [&, n = done](double fraction) {
                QMetaObject::invokeMethod(this, [this, n, total = int(jobs.size()), name, fraction] {
                    statusBar()->showMessage(QString("Making proxy %1 of %2: %3 (%4 %)").arg(n).arg(total).arg(name).arg(int(fraction * 100)));
                }, Qt::QueuedConnection);
                return !proxyCancel_.load();
            }, error);
            if (!ok && !error.empty())
                failures << name + ": " + QString::fromStdString(error);
            if (ok)
                QMetaObject::invokeMethod(this, [this] { refreshProxies(); }, Qt::QueuedConnection);
        }
        proxyRunning_ = false;
        if (!proxyCancel_)
            QMetaObject::invokeMethod(this, [this, failures] {
                useProxiesAct_->setChecked(true);
                refreshProxies();
                if (!failures.isEmpty())
                    QMessageBox::warning(this, "Create Proxies", "Some proxies could not be made:\n\n" + failures.join('\n'));
                else
                    statusBar()->showMessage("Proxies are ready. Playback and scrubbing use them; export still uses the originals.", 8000);
            }, Qt::QueuedConnection);
    });
}

void MainWindow::devSelectFirstClip()
{
    for (const cl::Track& t : project_.sequence.videoTracks)
        if (!t.clips.empty()) {
            timeline_->selectClips({t.clips.front().id});
            return;
        }
}

void MainWindow::devShowScopes(int mode)
{
    QList<int> sizes = topSplit_->sizes();
    if (sizes.size() == 3) {
        sizes[1] = std::max(300, sizes[1] - (380 - sizes[2]));
        sizes[2] = 380;
        topSplit_->setSizes(sizes);
    }
    scopesPanel_->show();
    scopes_->setMode(ScopesWidget::Mode(std::clamp(mode, 0, 3)));
}

void MainWindow::importCaptions()
{
    QSettings settings;
    const QString file = QFileDialog::getOpenFileName(this, "Import Captions", settings.value("import/lastDir").toString(),
                                                      "SubRip captions (*.srt);;All files (*)");
    if (file.isEmpty())
        return;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, "Import Captions", "Cannot open the file: " + f.errorString());
        return;
    }
    const QByteArray bytes = f.readAll();
    // SubRip files are UTF-8 nowadays; fall back to the system code page for old Latin-1 files.
    std::string text = bytes.toStdString();
    if (!QString::fromUtf8(bytes).isEmpty() && QString::fromUtf8(bytes).contains(QChar::ReplacementCharacter))
        text = QString::fromLocal8Bit(bytes).toUtf8().toStdString();
    const std::vector<cl::CaptionCue> cues = cl::parseSrt(text);
    if (cues.empty()) {
        QMessageBox::warning(this, "Import Captions", "No captions were found in that file.");
        return;
    }
    int placed = 0;
    edit("Import Captions", [&](cl::Sequence& s) { placed = cl::edit::placeCaptions(s, cues); });
    statusBar()->showMessage(QString("%1 captions added on a new track at the top. Click one to change the text or style.").arg(placed), 8000);
}

std::vector<cl::AssetPtr> MainWindow::importFiles(const QStringList& paths, bool addToTimeline)
{
    // A project file dropped on the window opens it instead of importing it.
    for (const QString& path : paths)
        if (path.endsWith(".cinelens", Qt::CaseInsensitive)) {
            if (maybeSave())
                openProject(path);
            return {};
        }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QStringList failures;
    std::vector<cl::AssetPtr> imported;
    for (const QString& path : paths) {
        std::string error;
        auto asset = cl::probeMedia(QFileInfo(path).absoluteFilePath().toStdString(), error);
        if (!asset) {
            failures << QString("%1: %2").arg(QFileInfo(path).fileName(), QString::fromStdString(error));
            continue;
        }
        cl::AssetPtr a = project_.addAsset(asset);
        bin_->addAsset(a);
        waveforms_->request(a);
        imported.push_back(a);
        if (addToTimeline)
            appendToTimeline(a->id);
    }
    QApplication::restoreOverrideCursor();
    if (!imported.empty())
        refreshProxies(); // a clip imported before may already have a proxy from an earlier session
    if (!failures.isEmpty())
        QMessageBox::warning(this, "Import", "Some files could not be imported:\n\n" + failures.join('\n'));
    if (!imported.empty()) {
        setDirty(true);
        statusBar()->showMessage(QString("Imported %1 file%2").arg(imported.size()).arg(imported.size() == 1 ? "" : "s"), 4000);
    }
    return imported;
}

void MainWindow::appendToTimeline(int assetId)
{
    const cl::AssetPtr asset = project_.findAsset(assetId);
    if (!asset)
        return;
    const bool first = !project_.sequence.configured;
    edit("Add Clip", [this, asset](cl::Sequence&) { project_.appendToTimeline(asset); });
    if (first && asset->hasVideo)
        statusBar()->showMessage(QString("Timeline set to %1 x %2 at %3 fps from the first clip")
                                     .arg(project_.sequence.width).arg(project_.sequence.height)
                                     .arg(QString::fromStdString(cl::formatFrameRate(project_.sequence.fps))), 6000);
}

// ---------------------------------------------------------------- editing

void MainWindow::edit(const QString& description, const std::function<void(cl::Sequence&)>& change, bool merge)
{
    // Continuous changes (a slider being dragged) of the same kind within a moment of each
    // other become one undo step.
    const bool joins = merge && !undo_.empty() && undo_.back().first == description && lastMergeable_
                       && mergeClock_.isValid() && mergeClock_.elapsed() < 1500;
    if (!joins) {
        undo_.emplace_back(description, project_.sequence);
        if (undo_.size() > kUndoLimit)
            undo_.erase(undo_.begin());
    }
    lastMergeable_ = merge;
    mergeClock_.start();
    redo_.clear();
    change(project_.sequence);
    timelineChanged();
    setDirty(true);
}

void MainWindow::undo()
{
    if (undo_.empty())
        return;
    auto [description, before] = std::move(undo_.back());
    undo_.pop_back();
    redo_.emplace_back(description, project_.sequence);
    project_.sequence = std::move(before);
    timelineChanged();
    setDirty(true);
    statusBar()->showMessage("Undo: " + description, 2500);
}

void MainWindow::redo()
{
    if (redo_.empty())
        return;
    auto [description, after] = std::move(redo_.back());
    redo_.pop_back();
    undo_.emplace_back(description, project_.sequence);
    project_.sequence = std::move(after);
    timelineChanged();
    setDirty(true);
    statusBar()->showMessage("Redo: " + description, 2500);
}

void MainWindow::deleteSelection(bool ripple)
{
    const std::vector<int> ids = timeline_->selectedClips();
    if (ids.empty())
        return;
    int kept = 0;
    edit(ripple ? "Ripple Delete" : "Delete", [&](cl::Sequence& s) { kept = s.removeClips(ids, ripple); });
    timeline_->clearSelection();
    if (kept)
        statusBar()->showMessage("The gap stayed open: another track still has a clip there. "
                                 "Delete that clip too, or move it, and the gap can close.", 6000);
}

void MainWindow::timelineChanged()
{
    playback_->setSequence(std::make_shared<cl::Sequence>(project_.sequence));
    timeline_->sequenceChanged();
    const cl::Sequence& s = project_.sequence;
    viewer_->setPlaceholder(s.duration() ? QString() : "Import media, then drag it to the timeline");
    if (!s.duration())
        viewer_->setFrame(QImage());
    sequenceInfo_->setText(s.configured ? QString("%1 x %2   %3 fps   48 kHz   32-bit float")
                                              .arg(s.width).arg(s.height)
                                              .arg(QString::fromStdString(cl::formatFrameRate(s.fps)))
                                        : QString());
    updateTimecode();
    updateActions();
    inspector_->setContext(&project_.sequence, timeline_->selectedClips(), playback_->position());
}

void MainWindow::updateActions()
{
    undoAct_->setEnabled(!undo_.empty());
    undoAct_->setText(undo_.empty() ? "Undo" : "Undo " + undo_.back().first);
    redoAct_->setEnabled(!redo_.empty());
    redoAct_->setText(redo_.empty() ? "Redo" : "Redo " + redo_.back().first);
    const std::vector<int> sel = timeline_->selectedClips();
    const bool selected = !sel.empty();
    bool anyLinked = false;
    for (int id : sel)
        if (const cl::Clip* c = project_.sequence.findClip(id); c && c->linkId)
            anyLinked = true;
    linkAct_->setEnabled(anyLinked || sel.size() >= 2);
    linkAct_->setIcon(icons::get(anyLinked || sel.size() < 2 ? icons::Id::Unlink : icons::Id::Link));
    linkAct_->setText(anyLinked || sel.size() < 2 ? "Unlink Audio and Video" : "Link Clips");
    linkAct_->setToolTip(linkAct_->text() + "  (Ctrl+L)");
    speedAct_->setEnabled(selected);
    fadeInAct_->setEnabled(selected);
    fadeOutAct_->setEnabled(selected);
    if (transitionMenu_)
        transitionMenu_->setEnabled(selected);
    deleteAct_->setEnabled(selected);
    rippleDeleteAct_->setEnabled(selected);
    exportAct_->setEnabled(project_.sequence.duration() > 0);
}

void MainWindow::seek(int64_t frame)
{
    playback_->seek(frame);
}

void MainWindow::updateTimecode()
{
    const cl::Sequence& s = project_.sequence;
    timecode_->setText(QString::fromStdString(cl::formatTimecode(playback_->position(), s.fps)));
    durationLabel_->setText("/ " + QString::fromStdString(cl::formatTimecode(s.duration(), s.fps)));
}

void MainWindow::devShotExportDialog(const QString& png)
{
    auto* dlg = new ExportDialog(std::make_shared<cl::Sequence>(project_.sequence), "CineLens Export", this);
    // Show H.264, the format that has the CPU / GPU choice (the first combo box is the format list).
    for (QComboBox* c : dlg->findChildren<QComboBox*>()) {
        if (const int i = c->findData("h264_high"); i >= 0) {
            c->setCurrentIndex(i);
            break;
        }
    }
    dlg->show();
    QTimer::singleShot(800, dlg, [dlg, png] {
        dlg->grab().save(png);
        // Press "Estimate size and time" and picture the result once it has run.
        for (QPushButton* b : dlg->findChildren<QPushButton*>())
            if (b->text().startsWith("Estimate"))
                b->click();
        QTimer::singleShot(30000, dlg, [dlg, png] {
            dlg->grab().save(png + ".estimate.png");
            QApplication::quit();
        });
    });
}

void MainWindow::exportDialog()
{
    if (project_.sequence.duration() == 0) {
        QMessageBox::information(this, "Export", "The timeline is empty. Add some clips first.");
        return;
    }
    playback_->pause();
    QString name = "CineLens Export";
    const auto& clips = project_.sequence.videoTracks[0].clips;
    if (!clips.empty())
        name = QFileInfo(QString::fromStdString(clips.front().asset->name)).completeBaseName() + " - CineLens";
    ExportDialog dlg(std::make_shared<cl::Sequence>(project_.sequence), name, this);
    dlg.exec();
}
