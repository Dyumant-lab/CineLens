#pragma once

#include "engine/Model.h"

#include <QElapsedTimer>
#include <QMainWindow>

#include <atomic>
#include <functional>
#include <thread>
#include <vector>

class ClipInspector;
class MediaBin;
class QTabWidget;
class MediaInfoPanel;
class PlaybackEngine;
class QAction;
class QCloseEvent;
class QLabel;
class QMenu;
class QTimer;
class QToolButton;
class TimelineWidget;
class ViewerWidget;
class WaveformCache;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    // Imports files into the media bin; returns the imported assets.
    std::vector<cl::AssetPtr> importFiles(const QStringList& paths, bool addToTimeline = false);
    void appendToTimeline(int assetId);
    void seek(int64_t frame);
    PlaybackEngine* playback() const { return playback_; }
    // Developer check: builds a small multi-track edit from the imported media.
    void buildDemoEdit();
    void buildDemoEffects(const QString& lutPath); // developer check: heavy effects on every video clip
    // Developer check: selects the first video clip, which opens Effect Controls.
    void devSelectFirstClip();
    // Developer check: shows the scopes panel in the given mode (0 waveform, 1 parade, 2 vectorscope, 3 histogram).
    void devShowScopes(int mode);
    // Developer check: sets the timeline format as the start screen would.
    void devSetFormat(int w, int h, bool fill);
    void devShotExportDialog(const QString& png); // dev: picture of the Export dialog, then of its size estimate

    // Projects. Each returns false if the user cancelled or it failed (already reported).
    bool openProject(const QString& path);
    bool saveProjectTo(const QString& path);
    // At start-up: offers to recover work if CineLens did not close properly last time.
    // Returns true if work was recovered.
    bool checkRecovery();
    // The start screen: new project (name, format, frame rate) or a recent one.
    void startScreen(bool atLaunch);

protected:
    void closeEvent(QCloseEvent* e) override;

private:
    void newProject();
    void resetToEmpty();
    void sequenceSettings();
    void openDialog();
    bool save();
    bool saveAs();
    bool maybeSave(); // asks about unsaved changes; false = cancel
    void setDirty(bool dirty);
    void updateTitle();
    void autosave();
    void rememberRecent(const QString& path);
    void rebuildRecentMenu();
    void resetUndo();
    QString autosaveDir() const;
    void buildActions();
    void buildMenus();
    QWidget* buildTransport();
    QWidget* buildTimelineTools();
    QWidget* buildToolPalette();
    void splitAtPlayhead();
    void addMarkerAtPlayhead();
    void editMarker(int markerId);
    void gotoMarker(bool next);
    void placeSelectedAsset(bool insert); // Insert (,) or Overwrite (.) the media bin's selection at the playhead
    void removeRange(bool extract);       // Lift (;) or Extract (') the part between the In and Out marks
    void addTrack(cl::TrackType type);
    void toggleLink();
    void speedDialog();
    void importDialog();
    void importCaptions();
    void exportDialog();

    // Proxies: small copies of big clips for smooth editing. Export always uses the originals.
    QString proxyFileFor(const cl::MediaAsset& asset) const;
    bool needsProxy(const cl::MediaAsset& asset) const;
    void refreshProxies(); // tells the viewer which proxy files exist (when "Use Proxies" is on)
    void createProxies();

    // Every timeline change goes through edit(), which records an undo step.
    void edit(const QString& description, const std::function<void(cl::Sequence&)>& change, bool merge = false);
    void fadeSelection(bool fadeIn);
    void applyTransition(cl::TransitionType type);
    void addTitle(int64_t frame, int videoTrack); // videoTrack -1: first free track above V1
    void undo();
    void redo();
    void deleteSelection(bool ripple);
    void timelineChanged();
    void updateActions();
    void updateTimecode();

    cl::Project project_;
    std::vector<std::pair<QString, cl::Sequence>> undo_, redo_;
    QString projectPath_; // empty until saved
    bool dirty_ = false;
    QTimer* autosaveTimer_ = nullptr;
    QMenu* recentMenu_ = nullptr;

    PlaybackEngine* playback_ = nullptr;
    WaveformCache* waveforms_ = nullptr;
    MediaBin* bin_ = nullptr;
    MediaInfoPanel* info_ = nullptr;
    ClipInspector* inspector_ = nullptr;
    QTabWidget* leftTabs_ = nullptr;
    QElapsedTimer mergeClock_;
    bool lastMergeable_ = false;
    ViewerWidget* viewer_ = nullptr;
    class ScopesWidget* scopes_ = nullptr;
    QWidget* scopesPanel_ = nullptr;
    class QSplitter* topSplit_ = nullptr;
    TimelineWidget* timeline_ = nullptr;
    QLabel* timecode_ = nullptr;
    QLabel* durationLabel_ = nullptr;
    QLabel* sequenceInfo_ = nullptr;
    QLabel* decoderLabel_ = nullptr;
    QToolButton* playButton_ = nullptr;

    QAction* importAct_ = nullptr;
    QAction* exportAct_ = nullptr;
    QAction* undoAct_ = nullptr;
    QAction* redoAct_ = nullptr;
    QAction* deleteAct_ = nullptr;
    QAction* rippleDeleteAct_ = nullptr;
    QAction* zoomInAct_ = nullptr;
    QAction* zoomOutAct_ = nullptr;
    QAction* zoomFitAct_ = nullptr;
    QAction* snapAct_ = nullptr;
    QAction* splitAct_ = nullptr;
    QAction* linkAct_ = nullptr;
    QAction* speedAct_ = nullptr;
    QAction* fadeInAct_ = nullptr;
    QAction* fadeOutAct_ = nullptr;
    QMenu* transitionMenu_ = nullptr;
    QAction* titleAct_ = nullptr;
    QList<QAction*> toolActs_;

    QAction* useProxiesAct_ = nullptr;
    std::thread proxyThread_;
    std::atomic<bool> proxyCancel_{false};
    std::atomic<bool> proxyRunning_{false};
};
