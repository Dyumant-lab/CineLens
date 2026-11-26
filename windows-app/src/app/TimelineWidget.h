#pragma once

#include "engine/Editing.h"
#include "engine/Model.h"

#include <QList>
#include <QPixmap>
#include <QWidget>

#include <functional>
#include <optional>
#include <set>
#include <vector>

class QAction;
class QColor;
class QScrollBar;

// Marker colours (Marker::color is an index into these).
QColor markerColor(int index);
const char* markerColorName(int index);

// The sequence timeline: ruler, video tracks (V1 at the bottom of the video section),
// audio tracks, track headers (lock / hide / mute / solo), clips, playhead and the editing
// tools. Edits are previewed live while dragging and committed on release through
// sequenceEdited(); the owner records undo and applies them.
class TimelineWidget : public QWidget {
    Q_OBJECT
public:
    enum class Tool { Select, TrackForward, Ripple, Rolling, Razor, Slip, Hand, Zoom, RateStretch, Pen, Type };

    explicit TimelineWidget(QWidget* parent = nullptr);

    void setSequence(const cl::Sequence* seq); // not owned; read on the UI thread only
    void sequenceChanged();
    void setPlayhead(int64_t frame, bool follow);

    void setTool(Tool tool);
    Tool tool() const { return tool_; }
    void setSnapping(bool on) { snapping_ = on; }

    std::vector<int> selectedClips() const { return {selection_.begin(), selection_.end()}; }
    void clearSelection();
    void selectAll();
    void selectClips(const std::vector<int>& ids);
    void setContextActions(const QList<QAction*>& actions) { contextActions_ = actions; }

    using AssetProvider = std::function<cl::AssetPtr(int assetId)>;
    using ThumbnailProvider = std::function<QPixmap(int assetId)>;
    using PeaksProvider = std::function<const std::vector<float>*(int assetId)>;
    void setAssetProvider(AssetProvider f) { assets_ = std::move(f); }
    void setThumbnailProvider(ThumbnailProvider f) { thumbnails_ = std::move(f); }
    void setPeaksProvider(PeaksProvider f) { peaks_ = std::move(f); }

    void zoomIn();
    void zoomOut();
    void zoomToFit();

signals:
    void seekRequested(qint64 frame);
    void selectionChanged();
    void sequenceEdited(const cl::Sequence& result, const QString& description);
    void filesDropped(const QStringList& paths, qint64 frame, int videoTrack, int audioTrack);
    void titleRequested(qint64 frame, int videoTrack); // Type tool click
    void markerEditRequested(int markerId);            // double-click on a marker flag, or "Edit Marker..." in its menu

protected:
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragMoveEvent(QDragMoveEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    struct Lane {
        cl::TrackRef ref;
        int y = 0, h = 0;
    };
    enum class HeaderButton { None, Lock, Eye, Mute, Solo };
    enum class Drag { None, Scrub, Marquee, Move, Trim, Roll, Slip, Pan, Stretch, Key, Level };
    struct EdgeHit {
        int clipId = 0;
        cl::edit::Edge edge = cl::edit::Edge::Start;
        int64_t frame = 0;
    };

    const cl::Sequence& shown() const { return preview_ ? *preview_ : *seq_; }
    std::vector<Lane> lanes() const;
    std::optional<Lane> laneAt(double y) const;
    int contentHeight() const;
    void fitTrackHeights();
    const cl::Clip* clipAt(QPointF pos) const;
    std::optional<EdgeHit> edgeAt(QPointF pos) const;
    std::optional<EdgeHit> editPointAt(QPointF pos) const; // between two touching clips
    std::vector<std::pair<HeaderButton, QRect>> headerButtons(const Lane& lane) const;
    HeaderButton headerButtonAt(QPointF pos, cl::TrackRef& ref) const;

    double frameToX(double frame) const;
    double xToFrameF(double x) const;
    int64_t xToFrame(double x) const;
    int lanesWidth() const;
    void setZoom(double pxPerFrame, double anchorX);
    void updateScrollBars();

    // Snapping: the nearest snap point within a few pixels of `frame`, else `frame`.
    std::vector<int64_t> snapPoints(const std::vector<int>& exclude) const;
    int64_t snapFrame(int64_t frame, const std::vector<int64_t>& points);
    int64_t snapDelta(const std::vector<int64_t>& edges, int64_t delta, const std::vector<int64_t>& points);

    void selectGroup(int clipId, bool additive, bool singleOnly);
    void beginDrag(Drag kind, QMouseEvent* e);
    void updateDrag(QMouseEvent* e);
    void commit(const QString& description);
    void updateHoverCursor(QPointF pos, Qt::KeyboardModifiers mods);
    void trackMenu(const Lane& lane, const QPoint& globalPos);
    const cl::Marker* markerAt(QPointF pos) const; // the flag under a point on the ruler, or null
    void markerMenu(QPointF pos, const QPoint& globalPos);

    void paintRuler(QPainter& p);
    void paintHeader(QPainter& p, const Lane& lane);
    void paintClip(QPainter& p, const cl::Clip& clip, const Lane& lane, bool dim);
    void paintWaveform(QPainter& p, const cl::Clip& clip, const QRectF& r);
    void paintRubberBand(QPainter& p, const cl::Clip& clip, const QRectF& body, bool video);
    // Opacity (video, 0..1) or volume (audio, dB) curve mapped into a clip's body.
    QRectF clipBody(const cl::Clip& clip, const Lane& lane) const;
    double valueToY(bool video, double value, const QRectF& body) const;
    double yToValue(bool video, double y, const QRectF& body) const;
    int keyAt(const cl::Clip& clip, bool video, const QRectF& body, QPointF pos) const;

    const cl::Sequence* seq_ = nullptr;
    std::optional<cl::Sequence> preview_; // live result of the edit being dragged
    QScrollBar* hbar_ = nullptr;
    QScrollBar* vbar_ = nullptr;
    double pxPerFrame_ = 4.0;
    double scrollFrames_ = 0;
    int scrollY_ = 0;
    int videoH_ = 54, audioH_ = 46; // current track heights (see fitTrackHeights)
    int64_t playhead_ = 0;
    bool fitOnNextChange_ = true;

    Tool tool_ = Tool::Select;
    bool snapping_ = true;
    std::set<int> selection_;

    // Drag in progress.
    Drag drag_ = Drag::None;
    QPointF pressPos_;
    bool dragActive_ = false; // past the click threshold
    cl::Sequence origin_;     // timeline at drag start
    std::vector<int> dragIds_;
    EdgeHit dragEdge_;
    cl::TrackRef dragRef_;
    double pressScrollX_ = 0;
    int pressScrollY_ = 0;
    std::vector<int64_t> dragSnapPoints_;
    std::optional<int64_t> snapLine_;
    QString dragLabel_;
    QRectF marquee_;
    int keyClip_ = 0;  // Pen tool: clip and keyframe being dragged
    int keyIndex_ = -1;
    bool keyVideo_ = true;
    QRectF keyBody_;

    // Hover feedback.
    QPointF mousePos_;
    int hoverClip_ = 0;
    std::optional<EdgeHit> hoverEdge_;
    std::optional<int64_t> razorFrame_;
    std::optional<cl::TrackRef> razorRef_; // lane the razor line is drawn on (all lanes with Shift)
    bool razorAll_ = false;
    // Drop target while media is dragged over the timeline.
    int64_t dropFrame_ = 0;
    int dropVideo_ = 0, dropAudio_ = 0;

    QList<QAction*> contextActions_;
    AssetProvider assets_;
    ThumbnailProvider thumbnails_;
    PeaksProvider peaks_;
};
