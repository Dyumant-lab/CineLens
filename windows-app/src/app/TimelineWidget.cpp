#include "TimelineWidget.h"

#include "Icons.h"
#include "MediaBin.h"
#include "Theme.h"
#include "WaveformCache.h"

#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QFontMetrics>
#include <QIcon>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

using cl::edit::Edge;
using cl::edit::TrimMode;

QColor markerColor(int index)
{
    static const QColor kColors[cl::kMarkerColors] = {QColor(0x4c, 0xc3, 0x6b), QColor(0xe5, 0x53, 0x4b), QColor(0xf0, 0x8c, 0x2e),
                                                      QColor(0xe8, 0xc5, 0x3a), QColor(0x4c, 0x8d, 0xff), QColor(0xa7, 0x6b, 0xe0)};
    return kColors[std::clamp(index, 0, cl::kMarkerColors - 1)];
}

const char* markerColorName(int index)
{
    static const char* kNames[cl::kMarkerColors] = {"Green", "Red", "Orange", "Yellow", "Blue", "Purple"};
    return kNames[std::clamp(index, 0, cl::kMarkerColors - 1)];
}

namespace {
constexpr int kHeaderW = 168;
constexpr int kRulerH = 30;
constexpr int kVideoH = 54; // full track heights; tracks shrink to fit a short panel
constexpr int kAudioH = 46;
constexpr int kMinVideoH = 30, kMinAudioH = 26;
constexpr int kGap = 2;
constexpr int kSectionGap = 10;
constexpr int kBottomPad = 12;
constexpr int kBarSize = 12;
constexpr double kEdgePx = 7;
constexpr double kSnapPx = 9;
constexpr double kMinPx = 0.02, kMaxPx = 60.0;

QString signedTimecode(int64_t frames, cl::Rational fps)
{
    return (frames < 0 ? "-" : "+") + QString::fromStdString(cl::formatTimecode(std::abs(frames), fps));
}

bool trackSilenced(const cl::Sequence& s, const cl::Track& t)
{
    if (t.type == cl::TrackType::Video)
        return t.hidden;
    return t.muted || (s.anySolo() && !t.solo);
}
} // namespace

TimelineWidget::TimelineWidget(QWidget* parent) : QWidget(parent)
{
    setAcceptDrops(true);
    setMouseTracking(true);
    setFocusPolicy(Qt::ClickFocus);
    setMinimumHeight(kRulerH + kMinVideoH + kMinAudioH + kSectionGap + kBarSize + 8);
    hbar_ = new QScrollBar(Qt::Horizontal, this);
    vbar_ = new QScrollBar(Qt::Vertical, this);
    connect(hbar_, &QScrollBar::valueChanged, this, [this](int v) {
        scrollFrames_ = v;
        update();
    });
    connect(vbar_, &QScrollBar::valueChanged, this, [this](int v) {
        scrollY_ = v;
        update();
    });
}

// ---------------------------------------------------------------- state

void TimelineWidget::setSequence(const cl::Sequence* seq)
{
    seq_ = seq;
    sequenceChanged();
}

void TimelineWidget::sequenceChanged()
{
    bool changed = false;
    for (auto it = selection_.begin(); it != selection_.end();) {
        if (!seq_->findClip(*it)) {
            it = selection_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (fitOnNextChange_ && seq_->duration() > 0) {
        fitOnNextChange_ = false;
        zoomToFit();
    }
    if (seq_->duration() == 0)
        fitOnNextChange_ = true;
    updateScrollBars();
    update();
    if (changed)
        emit selectionChanged();
}

void TimelineWidget::setTool(Tool tool)
{
    tool_ = tool;
    razorRef_.reset();
    updateHoverCursor(mousePos_, Qt::NoModifier);
    update();
}

void TimelineWidget::clearSelection()
{
    if (selection_.empty())
        return;
    selection_.clear();
    update();
    emit selectionChanged();
}

void TimelineWidget::selectAll()
{
    for (const auto* list : {&seq_->videoTracks, &seq_->audioTracks})
        for (const cl::Track& t : *list)
            if (!t.locked)
                for (const cl::Clip& c : t.clips)
                    selection_.insert(c.id);
    update();
    emit selectionChanged();
}

void TimelineWidget::selectGroup(int clipId, bool additive, bool singleOnly)
{
    const std::vector<int> group = singleOnly ? std::vector<int>{clipId} : seq_->linkedClips(clipId);
    if (additive) {
        const bool on = !selection_.count(clipId);
        for (int id : group)
            on ? (void)selection_.insert(id) : (void)selection_.erase(id);
    } else if (!selection_.count(clipId)) {
        selection_.clear();
        selection_.insert(group.begin(), group.end());
    }
    update();
    emit selectionChanged();
}

void TimelineWidget::selectClips(const std::vector<int>& ids)
{
    selection_.clear();
    selection_.insert(ids.begin(), ids.end());
    update();
    emit selectionChanged();
}

void TimelineWidget::setPlayhead(int64_t frame, bool follow)
{
    playhead_ = frame;
    if (follow) {
        const double x = frameToX(double(frame));
        if (x > width() - 60 || x < kHeaderW)
            hbar_->setValue(int(std::max(0.0, frame - 0.1 * lanesWidth() / pxPerFrame_)));
    }
    update();
}

// ---------------------------------------------------------------- geometry

int TimelineWidget::lanesWidth() const
{
    return std::max(1, width() - kHeaderW - (vbar_->isVisible() ? kBarSize : 0));
}

double TimelineWidget::frameToX(double frame) const
{
    return kHeaderW + (frame - scrollFrames_) * pxPerFrame_;
}

double TimelineWidget::xToFrameF(double x) const
{
    return (x - kHeaderW) / pxPerFrame_ + scrollFrames_;
}

int64_t TimelineWidget::xToFrame(double x) const
{
    return std::max<int64_t>(0, int64_t(std::floor(xToFrameF(x))));
}

std::vector<TimelineWidget::Lane> TimelineWidget::lanes() const
{
    std::vector<Lane> out;
    const cl::Sequence& s = shown();
    int y = kRulerH + 4 - scrollY_;
    for (int i = int(s.videoTracks.size()) - 1; i >= 0; --i) { // V1 sits just above the audio
        out.push_back({{cl::TrackType::Video, i}, y, videoH_});
        y += videoH_ + kGap;
    }
    y += kSectionGap;
    for (int i = 0; i < int(s.audioTracks.size()); ++i) {
        out.push_back({{cl::TrackType::Audio, i}, y, audioH_});
        y += audioH_ + kGap;
    }
    return out;
}

int TimelineWidget::contentHeight() const
{
    const cl::Sequence& s = shown();
    return 4 + int(s.videoTracks.size()) * (videoH_ + kGap) + kSectionGap + int(s.audioTracks.size()) * (audioH_ + kGap) + kBottomPad;
}

void TimelineWidget::fitTrackHeights()
{
    // Shrink tracks (never below a compact minimum) so they all fit the panel; scroll beyond that.
    if (!seq_)
        return;
    const cl::Sequence& s = shown();
    const int nv = int(s.videoTracks.size()), na = int(s.audioTracks.size());
    const int available = height() - kRulerH - kBarSize - 4 - kSectionGap - kBottomPad - (nv + na) * kGap;
    const int full = nv * kVideoH + na * kAudioH;
    const double scale = full > 0 ? std::clamp(double(available) / full, 0.0, 1.0) : 1.0;
    videoH_ = std::max(kMinVideoH, int(kVideoH * scale));
    audioH_ = std::max(kMinAudioH, int(kAudioH * scale));
}

std::optional<TimelineWidget::Lane> TimelineWidget::laneAt(double y) const
{
    if (y < kRulerH)
        return std::nullopt;
    for (const Lane& l : lanes())
        if (y >= l.y && y < l.y + l.h)
            return l;
    return std::nullopt;
}

const cl::Clip* TimelineWidget::clipAt(QPointF pos) const
{
    const auto lane = laneAt(pos.y());
    if (!lane || pos.x() < kHeaderW)
        return nullptr;
    return shown().track(lane->ref)->clipAt(xToFrame(pos.x()));
}

std::optional<TimelineWidget::EdgeHit> TimelineWidget::edgeAt(QPointF pos) const
{
    const auto lane = laneAt(pos.y());
    if (!lane || pos.x() < kHeaderW)
        return std::nullopt;
    std::optional<EdgeHit> best;
    double bestDist = 1e9;
    for (const cl::Clip& c : shown().track(lane->ref)->clips) {
        const double xs = frameToX(double(c.start)), xe = frameToX(double(c.end()));
        const double zone = std::min(kEdgePx, std::max(2.0, (xe - xs) / 3));
        if (pos.x() >= xs - 3 && pos.x() <= xs + zone && std::abs(pos.x() - xs) < bestDist) {
            bestDist = std::abs(pos.x() - xs);
            best = EdgeHit{c.id, Edge::Start, c.start};
        }
        if (pos.x() >= xe - zone && pos.x() <= xe + 3 && std::abs(pos.x() - xe) < bestDist) {
            bestDist = std::abs(pos.x() - xe);
            best = EdgeHit{c.id, Edge::End, c.end()};
        }
    }
    return best;
}

std::optional<TimelineWidget::EdgeHit> TimelineWidget::editPointAt(QPointF pos) const
{
    const auto lane = laneAt(pos.y());
    if (!lane || pos.x() < kHeaderW)
        return std::nullopt;
    const auto& clips = shown().track(lane->ref)->clips;
    for (size_t i = 0; i + 1 < clips.size(); ++i)
        if (clips[i].end() == clips[i + 1].start && std::abs(pos.x() - frameToX(double(clips[i].end()))) <= kEdgePx)
            return EdgeHit{clips[i].id, Edge::End, clips[i].end()};
    return std::nullopt;
}

std::vector<std::pair<TimelineWidget::HeaderButton, QRect>> TimelineWidget::headerButtons(const Lane& lane) const
{
    std::vector<HeaderButton> kinds = lane.ref.type == cl::TrackType::Video
                                          ? std::vector<HeaderButton>{HeaderButton::Lock, HeaderButton::Eye}
                                          : std::vector<HeaderButton>{HeaderButton::Lock, HeaderButton::Mute, HeaderButton::Solo};
    std::vector<std::pair<HeaderButton, QRect>> out;
    int x = kHeaderW - 10 - int(kinds.size()) * 26;
    const int y = lane.y + (lane.h - 22) / 2;
    for (HeaderButton k : kinds) {
        out.emplace_back(k, QRect(x, y, 22, 22));
        x += 26;
    }
    return out;
}

TimelineWidget::HeaderButton TimelineWidget::headerButtonAt(QPointF pos, cl::TrackRef& ref) const
{
    if (pos.x() >= kHeaderW)
        return HeaderButton::None;
    const auto lane = laneAt(pos.y());
    if (!lane)
        return HeaderButton::None;
    ref = lane->ref;
    for (const auto& [kind, rect] : headerButtons(*lane))
        if (rect.adjusted(-2, -2, 2, 2).contains(pos.toPoint()))
            return kind;
    return HeaderButton::None;
}

// ---------------------------------------------------------------- zoom & scroll

void TimelineWidget::setZoom(double pxPerFrame, double anchorX)
{
    const double anchorFrame = xToFrameF(anchorX);
    pxPerFrame_ = std::clamp(pxPerFrame, kMinPx, kMaxPx);
    scrollFrames_ = std::max(0.0, anchorFrame - (anchorX - kHeaderW) / pxPerFrame_);
    updateScrollBars();
    update();
}

void TimelineWidget::zoomIn() { setZoom(pxPerFrame_ * 1.5, std::clamp(frameToX(double(playhead_)), double(kHeaderW), double(width()))); }
void TimelineWidget::zoomOut() { setZoom(pxPerFrame_ / 1.5, std::clamp(frameToX(double(playhead_)), double(kHeaderW), double(width()))); }

void TimelineWidget::zoomToFit()
{
    const int64_t dur = seq_ ? seq_->duration() : 0;
    if (dur <= 0)
        return;
    pxPerFrame_ = std::clamp(lanesWidth() * 0.95 / double(dur), kMinPx, kMaxPx);
    scrollFrames_ = 0;
    updateScrollBars();
    update();
}

void TimelineWidget::updateScrollBars()
{
    fitTrackHeights();
    const int visibleH = height() - kRulerH - kBarSize;
    const int extraY = std::max(0, contentHeight() - visibleH);
    vbar_->setVisible(extraY > 0);
    {
        const QSignalBlocker block(vbar_);
        vbar_->setRange(0, extraY);
        vbar_->setPageStep(std::max(1, visibleH));
        vbar_->setSingleStep(20);
        vbar_->setValue(std::min(scrollY_, extraY));
        scrollY_ = vbar_->value();
    }
    const int64_t dur = seq_ ? seq_->duration() : 0;
    const int visible = int(lanesWidth() / pxPerFrame_);
    const QSignalBlocker block(hbar_);
    hbar_->setRange(0, int(std::max<int64_t>(0, dur + visible / 3 - visible)));
    hbar_->setPageStep(std::max(1, visible));
    hbar_->setSingleStep(std::max(1, visible / 20));
    hbar_->setValue(int(scrollFrames_));
    scrollFrames_ = hbar_->value();
}

void TimelineWidget::resizeEvent(QResizeEvent*)
{
    hbar_->setGeometry(kHeaderW, height() - kBarSize, width() - kHeaderW - kBarSize, kBarSize);
    vbar_->setGeometry(width() - kBarSize, kRulerH, kBarSize, height() - kRulerH - kBarSize);
    updateScrollBars();
}

// ---------------------------------------------------------------- snapping

std::vector<int64_t> TimelineWidget::snapPoints(const std::vector<int>& exclude) const
{
    std::vector<int64_t> pts{0, playhead_};
    for (const cl::Marker& m : seq_->markers)
        pts.push_back(m.frame);
    for (const auto* list : {&seq_->videoTracks, &seq_->audioTracks})
        for (const cl::Track& t : *list)
            for (const cl::Clip& c : t.clips)
                if (std::find(exclude.begin(), exclude.end(), c.id) == exclude.end()) {
                    pts.push_back(c.start);
                    pts.push_back(c.end());
                }
    return pts;
}

int64_t TimelineWidget::snapFrame(int64_t frame, const std::vector<int64_t>& points)
{
    snapLine_.reset();
    if (!snapping_)
        return frame;
    int64_t best = frame;
    double bestPx = kSnapPx;
    for (int64_t p : points) {
        const double d = std::abs(double(p - frame)) * pxPerFrame_;
        if (d <= bestPx) {
            bestPx = d;
            best = p;
            snapLine_ = p;
        }
    }
    return best;
}

int64_t TimelineWidget::snapDelta(const std::vector<int64_t>& edges, int64_t delta, const std::vector<int64_t>& points)
{
    snapLine_.reset();
    if (!snapping_)
        return delta;
    int64_t bestAdjust = 0;
    double bestPx = kSnapPx;
    for (int64_t e : edges)
        for (int64_t p : points) {
            const int64_t adjust = p - (e + delta);
            const double d = std::abs(double(adjust)) * pxPerFrame_;
            if (d <= bestPx) {
                bestPx = d;
                bestAdjust = adjust;
                snapLine_ = p;
            }
        }
    return delta + bestAdjust;
}

// ---------------------------------------------------------------- painting

void TimelineWidget::paintRuler(QPainter& p)
{
    p.fillRect(0, 0, width(), kRulerH, QColor(theme::kRuler));
    p.fillRect(0, kRulerH - 1, width(), 1, QColor(theme::kWindow));
    const cl::Rational fps = shown().fps;
    const double framesPerSec = fps.toDouble();
    static const double kSteps[] = {1, 2, 5, 10, -1, -2, -5, -10, -15, -30, -60, -120, -300, -600, -1800, -3600};
    double step = 1;
    for (double s : kSteps) {
        step = s > 0 ? s : -s * framesPerSec; // negative entries are seconds
        if (step * pxPerFrame_ >= 100)
            break;
    }
    p.save();
    p.setClipRect(kHeaderW, 0, width() - kHeaderW, kRulerH);
    // Work area: the part between the In and Out marks is tinted, the marks are small flags.
    {
        const cl::Sequence& s = shown();
        if (s.markIn >= 0 || s.markOut >= 0) {
            const double x0 = s.markIn >= 0 ? frameToX(double(s.markIn)) : double(kHeaderW);
            const double x1 = s.markOut >= 0 ? frameToX(double(s.markOut)) : double(width());
            p.fillRect(QRectF(std::min(x0, x1), 0, std::abs(x1 - x0), kRulerH - 1), QColor(0x4c, 0x8d, 0xff, 55));
            p.setPen(QPen(QColor(0x4c, 0x8d, 0xff), 2));
            if (s.markIn >= 0) {
                p.drawLine(QPointF(x0, 0), QPointF(x0, kRulerH - 1));
                p.drawLine(QPointF(x0, 1), QPointF(x0 + 6, 1));
            }
            if (s.markOut >= 0) {
                p.drawLine(QPointF(x1, 0), QPointF(x1, kRulerH - 1));
                p.drawLine(QPointF(x1 - 6, 1), QPointF(x1, 1));
            }
        }
    }
    p.setFont(QFont("Consolas", 8));
    const double first = std::floor(scrollFrames_ / step) * step;
    for (double fr = first; frameToX(fr) < width(); fr += step) {
        p.setPen(QColor(0x4a, 0x4e, 0x56));
        for (int i = 1; i < 10; ++i) {
            const double mx = frameToX(fr + step * i / 10);
            p.drawLine(QPointF(mx, kRulerH - (i == 5 ? 8 : 5)), QPointF(mx, kRulerH - 1));
        }
        const double x = frameToX(fr);
        p.setPen(QColor(0x6e, 0x73, 0x7d));
        p.drawLine(QPointF(x, 6), QPointF(x, kRulerH - 1));
        p.setPen(QColor(theme::kTextDim));
        p.drawText(QPointF(x + 5, 15), QString::fromStdString(cl::formatTimecode(int64_t(std::llround(fr)), fps)));
    }
    // Markers: a coloured flag under the timecode, with its name beside it when there is room before the next flag.
    {
        const auto& markers = shown().markers;
        QFont small = font();
        small.setPointSizeF(std::max(7.0, small.pointSizeF() - 1.5));
        for (size_t i = 0; i < markers.size(); ++i) {
            const double x = frameToX(double(markers[i].frame));
            if (x < kHeaderW - 8 || x > width() + 8)
                continue;
            const QColor c = markerColor(markers[i].color);
            QPainterPath flag;
            flag.moveTo(x, kRulerH - 2);
            flag.lineTo(x - 5, kRulerH - 8);
            flag.lineTo(x - 5, kRulerH - 15);
            flag.lineTo(x + 5, kRulerH - 15);
            flag.lineTo(x + 5, kRulerH - 8);
            flag.closeSubpath();
            p.setPen(QPen(c.darker(150), 1));
            p.setBrush(c);
            p.drawPath(flag);
            p.setBrush(Qt::NoBrush);
            if (!markers[i].name.empty()) {
                const double nextX = i + 1 < markers.size() ? frameToX(double(markers[i + 1].frame)) : double(width());
                p.setFont(small);
                p.setPen(QColor(theme::kText));
                const QRectF room(x + 8, kRulerH - 16, std::max(0.0, nextX - x - 12), 14);
                p.drawText(room, Qt::AlignVCenter | Qt::AlignLeft,
                           QFontMetrics(small).elidedText(QString::fromStdString(markers[i].name), Qt::ElideRight, int(room.width())));
            }
        }
    }
    p.restore();
    p.fillRect(0, 0, kHeaderW, kRulerH - 1, QColor(theme::kPanelHeader));
    p.setPen(QColor(theme::kTextDim));
    p.setFont(font());
    static const char* kToolNames[] = {"Selection", "Track Select", "Ripple Edit", "Rolling Edit", "Razor", "Slip", "Hand", "Zoom", "Rate Stretch", "Pen", "Type"};
    p.drawText(QRect(12, 0, kHeaderW - 16, kRulerH - 1), Qt::AlignVCenter | Qt::AlignLeft,
               QString("%1%2").arg(kToolNames[int(tool_)]).arg(snapping_ ? QString("  %1  snap").arg(QChar(0x00B7)) : QString()));
}

void TimelineWidget::paintHeader(QPainter& p, const Lane& lane)
{
    const cl::Track& t = *shown().track(lane.ref);
    const bool video = t.type == cl::TrackType::Video;
    p.fillRect(0, lane.y, kHeaderW, lane.h, QColor(theme::kTrackHeader));
    p.fillRect(0, lane.y, 3, lane.h, QColor(video ? theme::kVideoClip : theme::kAudioClip).lighter(130));
    QFont name = font();
    name.setBold(true);
    name.setPointSizeF(10);
    p.setFont(name);
    p.setPen(QColor(theme::kText));
    p.drawText(QRect(14, lane.y, 50, lane.h), Qt::AlignVCenter | Qt::AlignLeft, QString::fromStdString(t.name));

    for (const auto& [kind, r] : headerButtons(lane)) {
        bool on = false;
        QColor activeBg;
        switch (kind) {
        case HeaderButton::Lock: on = t.locked; activeBg = QColor(0xc4, 0x6a, 0x2f); break;
        case HeaderButton::Eye: on = t.hidden; activeBg = QColor(0x5a, 0x5e, 0x66); break;
        case HeaderButton::Mute: on = t.muted; activeBg = QColor(0xe0, 0xa8, 0x00); break;
        case HeaderButton::Solo: on = t.solo; activeBg = QColor(0x2f, 0xb3, 0x6b); break;
        default: break;
        }
        p.setPen(Qt::NoPen);
        p.setBrush(on ? activeBg : QColor(0x30, 0x33, 0x3a));
        p.drawRoundedRect(r, 4, 4);
        if (kind == HeaderButton::Mute || kind == HeaderButton::Solo) {
            QFont f = font();
            f.setBold(true);
            p.setFont(f);
            p.setPen(on ? QColor(0x15, 0x16, 0x18) : QColor(theme::kText));
            p.drawText(r, Qt::AlignCenter, kind == HeaderButton::Mute ? "M" : "S");
        } else {
            const icons::Id id = kind == HeaderButton::Lock ? (on ? icons::Id::Lock : icons::Id::Unlock)
                                                            : (on ? icons::Id::EyeOff : icons::Id::Eye);
            icons::get(id, on ? QColor(Qt::white) : QColor(theme::kTextDim)).paint(&p, r.adjusted(3, 3, -3, -3));
        }
    }
}

void TimelineWidget::paintWaveform(QPainter& p, const cl::Clip& clip, const QRectF& r)
{
    const std::vector<float>* peaks = peaks_ ? peaks_(clip.asset->id) : nullptr;
    const double mid = r.center().y();
    const double half = r.height() / 2 - 2;
    p.setPen(QColor(0x8f, 0xe3, 0xb4, 210));
    if (!peaks || peaks->empty()) {
        p.drawLine(QPointF(r.left(), mid), QPointF(r.right(), mid));
        return;
    }
    const double fps = shown().fps.toDouble();
    const double x0 = std::max(r.left(), double(kHeaderW)), x1 = std::min(r.right(), double(width()));
    for (double x = std::floor(x0); x < x1; x += 1.0) {
        const double fA = xToFrameF(x), fB = fA + 1.0 / pxPerFrame_;
        const double dir = clip.reverse ? -1.0 : 1.0;
        const double tA = clip.sourceIn + dir * (fA - clip.start) * clip.speed / fps;
        const double tB = clip.sourceIn + dir * (fB - clip.start) * clip.speed / fps;
        int iA = int(std::min(tA, tB) * WaveformCache::kPeaksPerSecond), iB = int(std::ceil(std::max(tA, tB) * WaveformCache::kPeaksPerSecond));
        iA = std::clamp(iA, 0, int(peaks->size()) - 1);
        iB = std::clamp(iB, iA + 1, int(peaks->size()));
        float peak = 0;
        for (int i = iA; i < iB; ++i)
            peak = std::max(peak, (*peaks)[size_t(i)]);
        const double h = std::max(0.5, std::sqrt(peak) * half); // sqrt keeps quiet passages visible
        p.drawLine(QPointF(x + 0.5, mid - h), QPointF(x + 0.5, mid + h));
    }
}

QRectF TimelineWidget::clipBody(const cl::Clip& c, const Lane& lane) const
{
    const double x0 = frameToX(double(c.start)), x1 = frameToX(double(c.end()));
    const QRectF r(x0 + 1, lane.y + 2, std::max(2.0, x1 - x0 - 2), lane.h - 4);
    return r.adjusted(0, 17, 0, 0);
}

double TimelineWidget::valueToY(bool video, double value, const QRectF& body) const
{
    // Video: opacity 0..1. Audio: -60..+15 dB (0 dB at 80% height); silence at the bottom.
    const double norm = video ? std::clamp(value, 0.0, 1.0) : std::clamp((value + 60.0) / 75.0, 0.0, 1.0);
    return body.bottom() - 2 - norm * (body.height() - 4);
}

double TimelineWidget::yToValue(bool video, double y, const QRectF& body) const
{
    const double norm = std::clamp((body.bottom() - 2 - y) / std::max(1.0, body.height() - 4), 0.0, 1.0);
    if (video)
        return norm;
    const double db = -60.0 + norm * 75.0;
    return db <= -59.5 ? cl::kSilenceDb : std::round(db * 10) / 10;
}

int TimelineWidget::keyAt(const cl::Clip& c, bool video, const QRectF& body, QPointF pos) const
{
    const cl::Param& prm = video ? c.opacity : c.volume;
    for (size_t i = 0; i < prm.keys.size(); ++i) {
        const QPointF k(frameToX(double(c.start) + prm.keys[i].frame), valueToY(video, prm.keys[i].value, body));
        if (std::abs(k.x() - pos.x()) <= 6 && std::abs(k.y() - pos.y()) <= 6)
            return int(i);
    }
    return -1;
}

void TimelineWidget::paintRubberBand(QPainter& p, const cl::Clip& c, const QRectF& body, bool video)
{
    if (body.height() < 6)
        return;
    const cl::Param& prm = video ? c.opacity : c.volume;
    const QColor line = video ? QColor(0xff, 0xd8, 0x6b) : QColor(0xff, 0xd8, 0x6b);
    p.save();
    p.setClipRect(body.intersected(QRectF(kHeaderW, 0, width() - kHeaderW, height())));
    QPainterPath path;
    const double xa = std::max(body.left(), double(kHeaderW)), xb = std::min(body.right(), double(width()));
    bool first = true;
    for (double x = xa; x <= xb + 2; x += 3) {
        const double rel = xToFrameF(std::min(x, xb)) - double(c.start);
        const QPointF pt(std::min(x, xb), valueToY(video, prm.at(rel), body));
        first ? path.moveTo(pt) : path.lineTo(pt);
        first = false;
    }
    p.setPen(QPen(line, 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    for (const cl::Keyframe& k : prm.keys) {
        const QPointF pt(frameToX(double(c.start) + k.frame), valueToY(video, k.value, body));
        QPolygonF diamond;
        diamond << pt + QPointF(0, -4.5) << pt + QPointF(4.5, 0) << pt + QPointF(0, 4.5) << pt + QPointF(-4.5, 0);
        p.setPen(QPen(QColor(0x20, 0x22, 0x26), 1));
        p.setBrush(line);
        p.drawPolygon(diamond);
    }
    p.restore();
}

void TimelineWidget::paintClip(QPainter& p, const cl::Clip& c, const Lane& lane, bool dim)
{
    const bool video = lane.ref.type == cl::TrackType::Video;
    const double x0 = frameToX(double(c.start)), x1 = frameToX(double(c.end()));
    if (x1 < kHeaderW || x0 > width())
        return;
    const QRectF r(x0 + 1, lane.y + 2, std::max(2.0, x1 - x0 - 2), lane.h - 4);
    const bool selected = selection_.count(c.id);
    QColor base(c.title ? 0x6f4bc4 : (video ? theme::kVideoClip : theme::kAudioClip));
    if (selected)
        base = base.lighter(125);
    else if (hoverClip_ == c.id)
        base = base.lighter(110);

    p.save();
    if (dim)
        p.setOpacity(0.35);
    QPainterPath shape;
    shape.addRoundedRect(r, 4, 4);
    p.setClipPath(shape, Qt::IntersectClip);
    p.fillRect(r, base);
    const QRectF body = r.adjusted(0, 17, 0, 0);
    if (c.title) {
        p.fillRect(body, base.darker(150));
        QFont tf = font();
        tf.setPointSizeF(std::clamp(body.height() * 0.45, 6.0, 11.0));
        tf.setBold(true);
        p.setFont(tf);
        p.setPen(QColor(0xe8, 0xe0, 0xff));
        const QString first = QString::fromStdString(c.title->text).section(QChar(10), 0, 0);
        p.drawText(body.adjusted(8, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   QFontMetrics(tf).elidedText(first, Qt::ElideRight, int(body.width() - 14)));
    } else if (video) {
        p.fillRect(body, base.darker(135));
        const QPixmap thumb = thumbnails_ ? thumbnails_(c.asset->id) : QPixmap();
        if (!thumb.isNull() && body.height() > 4) {
            const double th = body.height(), tw = th * thumb.width() / thumb.height();
            for (double x = r.left(); x < std::min(r.right(), double(width())); x += tw)
                if (x + tw > kHeaderW)
                    p.drawPixmap(QRectF(x, body.top(), tw, th), thumb, thumb.rect());
            p.fillRect(body, QColor(0, 0, 0, 40));
        }
    } else {
        p.fillRect(body, base.darker(140));
        paintWaveform(p, c, body);
    }
    if (r.width() > 24) {
        QFont f = font();
        f.setPointSizeF(8.5);
        f.setBold(selected);
        p.setFont(f);
        p.setPen(Qt::white);
        QString label = c.title ? QString("T  Title") : QString::fromStdString(c.asset->name);
        if (c.linkId)
            label = QString(QChar(0x26AD)) + " " + label; // link mark
        if (std::abs(c.speed - 1.0) > 1e-6 || c.reverse)
            label = QString("[%1%2%] ").arg(c.reverse ? "-" : "").arg(c.speed * 100, 0, 'g', 4) + label;
        p.drawText(QRectF(r.left() + 6, r.top() + 1, r.width() - 12, 16), Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetrics(f).elidedText(label, Qt::ElideRight, int(r.width() - 12)));
    }
    p.restore();

    p.save();
    if (dim)
        p.setOpacity(0.35);
    p.setBrush(Qt::NoBrush);
    if (selected) {
        p.setPen(QPen(QColor(theme::kSelection), 2));
        p.drawRoundedRect(r.adjusted(1, 1, -1, -1), 4, 4);
    } else {
        p.setPen(QPen(base.lighter(150), 1));
        p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
    }
    p.restore();

    // Keyframe line: always with the Pen tool, otherwise only on clips that have keyframes.
    {
        const cl::Param& prm = video ? c.opacity : c.volume;
        if (tool_ == Tool::Pen || prm.animated())
            paintRubberBand(p, c, r.adjusted(0, 17, 0, 0), video);
    }

    // Trim handle highlight under the mouse.
    if (hoverEdge_ && hoverEdge_->clipId == c.id && drag_ == Drag::None) {
        const double ex = hoverEdge_->edge == Edge::Start ? r.left() : r.right();
        const QColor handle = tool_ == Tool::Ripple ? QColor(0xff, 0xc8, 0x57) : QColor(0xff, 0x5a, 0x5f);
        p.fillRect(QRectF(hoverEdge_->edge == Edge::Start ? ex : ex - 4, r.top(), 4, r.height()), handle);
    }
}

void TimelineWidget::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), QColor(theme::kPanel));
    if (!seq_)
        return;
    const cl::Sequence& s = shown();
    const std::vector<Lane> all = lanes();

    p.save();
    p.setClipRect(0, kRulerH, width(), height() - kRulerH - kBarSize);
    bool alt = false;
    int lastVideoBottom = kRulerH;
    for (const Lane& lane : all) {
        const cl::Track& t = *s.track(lane.ref);
        p.fillRect(kHeaderW, lane.y, width() - kHeaderW, lane.h, QColor(alt ? theme::kTrackLaneAlt : theme::kTrackLane));
        alt = !alt;
        if (lane.ref.type == cl::TrackType::Video)
            lastVideoBottom = lane.y + lane.h;
        p.save();
        p.setClipRect(QRect(kHeaderW, lane.y, width() - kHeaderW, lane.h).intersected(QRect(0, kRulerH, width(), height())));
        const bool dim = trackSilenced(s, t);
        for (const cl::Clip& c : t.clips)
            paintClip(p, c, lane, dim);
        if (lane.ref.type == cl::TrackType::Video)
            for (const cl::Clip& c : t.clips) {
                int64_t before, after;
                const cl::Clip* from;
                t.transitionSpan(c, s.fps, before, after, &from);
                if (!from)
                    continue;
                const QRectF tr(frameToX(double(c.start - before)), lane.y + 3, frameToX(double(c.start + after)) - frameToX(double(c.start - before)), lane.h - 6);
                p.setPen(QPen(QColor(255, 255, 255, 200), 1));
                p.setBrush(QColor(255, 255, 255, 70));
                p.drawRoundedRect(tr, 3, 3);
                p.drawLine(tr.bottomLeft(), tr.topRight()); // the mix symbol
                if (tr.width() > 60) {
                    p.setPen(Qt::white);
                    p.drawText(tr.adjusted(4, 2, -4, 0), Qt::AlignTop | Qt::AlignLeft,
                               QFontMetrics(font()).elidedText(cl::transitionName(c.transition.type), Qt::ElideRight, int(tr.width() - 8)));
                }
            }
        if (t.locked)
            p.fillRect(QRect(kHeaderW, lane.y, width() - kHeaderW, lane.h), QBrush(QColor(255, 255, 255, 22), Qt::BDiagPattern));
        if (razorFrame_ && razorRef_ && (razorAll_ || *razorRef_ == lane.ref) && !t.locked) {
            const double x = frameToX(double(*razorFrame_));
            p.setPen(QPen(QColor(0xff, 0x5a, 0x5f), 1.5, Qt::DashLine));
            p.drawLine(QPointF(x, lane.y), QPointF(x, lane.y + lane.h));
        }
        p.restore();
        paintHeader(p, lane);
    }
    // Divider between the video and audio sections.
    p.fillRect(0, lastVideoBottom + kSectionGap / 2 - 1, width(), 2, QColor(theme::kWindow));

    if (s.duration() == 0 && !preview_) {
        p.setPen(QColor(theme::kTextDim));
        p.drawText(QRect(kHeaderW, kRulerH, width() - kHeaderW, std::min(height(), contentHeight()) - kRulerH), Qt::AlignCenter,
                   "Drag clips here from the Media panel, or double-click them");
    }
    if (drag_ == Drag::Marquee && dragActive_) {
        p.setPen(QPen(QColor(theme::kAccent), 1));
        p.setBrush(QColor(76, 141, 255, 30));
        p.drawRect(marquee_);
    }
    if (snapLine_) {
        const double x = frameToX(double(*snapLine_));
        p.setPen(QPen(QColor(theme::kSelection), 1, Qt::DashLine));
        p.drawLine(QPointF(x, kRulerH), QPointF(x, height()));
    }
    p.restore();

    paintRuler(p);

    const double x = frameToX(double(playhead_));
    if (x >= kHeaderW) {
        p.setPen(QPen(QColor(theme::kPlayhead), 1.5));
        p.drawLine(QPointF(x, kRulerH - 6), QPointF(x, height() - kBarSize));
        QPainterPath head;
        head.addRoundedRect(QRectF(x - 6, 3, 12, 12), 3, 3);
        head.moveTo(x - 6, 12);
        head.lineTo(x, kRulerH - 6);
        head.lineTo(x + 6, 12);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(theme::kPlayhead));
        p.drawPath(head.simplified());
    }

    if (!dragLabel_.isEmpty() && dragActive_) {
        QFont f("Consolas", 9);
        p.setFont(f);
        const QFontMetrics fm(f);
        QRectF box(mousePos_.x() + 14, mousePos_.y() + 14, fm.horizontalAdvance(dragLabel_) + 14, fm.height() + 8);
        if (box.right() > width())
            box.moveRight(mousePos_.x() - 10);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x10, 0x11, 0x13, 230));
        p.drawRoundedRect(box, 4, 4);
        p.setPen(QColor(0xf1, 0xf3, 0xf5));
        p.drawText(box, Qt::AlignCenter, dragLabel_);
    }
}

// ---------------------------------------------------------------- mouse

void TimelineWidget::beginDrag(Drag kind, QMouseEvent* e)
{
    drag_ = kind;
    pressPos_ = e->position();
    dragActive_ = kind == Drag::Scrub || kind == Drag::Pan;
    origin_ = *seq_;
    pressScrollX_ = scrollFrames_;
    pressScrollY_ = scrollY_;
    dragLabel_.clear();
    std::vector<int> exclude = dragIds_;
    if (kind == Drag::Trim || kind == Drag::Roll || kind == Drag::Stretch)
        exclude = seq_->linkedClips(dragEdge_.clipId);
    dragSnapPoints_ = snapPoints(exclude);
}

void TimelineWidget::mousePressEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton || !seq_)
        return;
    const QPointF pos = e->position();
    mousePos_ = pos;
    const bool ctrl = e->modifiers() & Qt::ControlModifier;
    const bool shift = e->modifiers() & Qt::ShiftModifier;
    const bool alt = e->modifiers() & Qt::AltModifier;

    if (tool_ == Tool::Hand) {
        setCursor(Qt::ClosedHandCursor);
        beginDrag(Drag::Pan, e);
        return;
    }
    if (pos.y() < kRulerH) {
        if (pos.x() >= kHeaderW) {
            beginDrag(Drag::Scrub, e);
            emit seekRequested(xToFrame(pos.x()));
        }
        return;
    }
    if (pos.x() < kHeaderW) {
        cl::TrackRef ref;
        const HeaderButton b = headerButtonAt(pos, ref);
        if (b == HeaderButton::None)
            return;
        cl::Sequence s = *seq_;
        cl::Track& t = *s.track(ref);
        QString what;
        switch (b) {
        case HeaderButton::Lock: t.locked = !t.locked; what = t.locked ? "Lock" : "Unlock"; break;
        case HeaderButton::Eye: t.hidden = !t.hidden; what = t.hidden ? "Hide" : "Show"; break;
        case HeaderButton::Mute: t.muted = !t.muted; what = t.muted ? "Mute" : "Unmute"; break;
        case HeaderButton::Solo: t.solo = !t.solo; what = t.solo ? "Solo" : "Unsolo"; break;
        default: return;
        }
        emit sequenceEdited(s, what + " " + QString::fromStdString(t.name));
        return;
    }

    const auto lane = laneAt(pos.y());
    const cl::Track* track = lane ? seq_->track(lane->ref) : nullptr;
    const cl::Clip* clip = clipAt(pos);

    switch (tool_) {
    case Tool::Zoom:
        setZoom(alt ? pxPerFrame_ / 1.6 : pxPerFrame_ * 1.6, pos.x());
        return;
    case Tool::Razor:
        if (clip && razorFrame_ && !track->locked) {
            cl::Sequence s = *seq_;
            const int n = shift ? cl::edit::splitAt(s, *razorFrame_) : cl::edit::splitAt(s, *razorFrame_, seq_->linkedClips(clip->id));
            if (n)
                emit sequenceEdited(s, "Razor");
        }
        return;
    case Tool::Slip:
        if (clip && !track->locked) {
            selectGroup(clip->id, false, false);
            dragIds_ = {clip->id};
            beginDrag(Drag::Slip, e);
        }
        return;
    case Tool::Rolling:
        if (const auto hit = editPointAt(pos); hit && !track->locked) {
            dragEdge_ = *hit;
            dragRef_ = lane->ref;
            beginDrag(Drag::Roll, e);
        } else if (clip) {
            selectGroup(clip->id, ctrl, alt);
        }
        return;
    case Tool::Type:
        if (lane && lane->ref.type == cl::TrackType::Video && !track->locked)
            emit titleRequested(xToFrame(pos.x()), lane->ref.index);
        return;
    case Tool::Pen: {
        if (!clip || track->locked)
            return;
        const bool video = lane->ref.type == cl::TrackType::Video;
        const QRectF body = clipBody(*clip, *lane);
        cl::Sequence s = *seq_;
        cl::Clip& c = *s.findClip(clip->id);
        cl::Param& prm = video ? c.opacity : c.volume;
        keyClip_ = clip->id;
        keyVideo_ = video;
        keyBody_ = body;
        keyIndex_ = keyAt(*clip, video, body, pos);
        if (keyIndex_ >= 0 && alt) { // Alt+click deletes a keyframe
            prm.removeKey(size_t(keyIndex_));
            emit sequenceEdited(s, "Delete Keyframe");
            return;
        }
        if (keyIndex_ < 0 && (prm.animated() || ctrl)) { // add a keyframe on the line and drag it
            const double rel = std::clamp(xToFrameF(pos.x()) - double(clip->start), 0.0, double(clip->duration));
            prm.setKey(rel, ctrl ? yToValue(video, pos.y(), body) : prm.at(rel));
            for (size_t i = 0; i < prm.keys.size(); ++i)
                if (std::abs(prm.keys[i].frame - rel) < 0.5)
                    keyIndex_ = int(i);
        }
        beginDrag(keyIndex_ >= 0 ? Drag::Key : Drag::Level, e);
        origin_ = s; // includes a just-added keyframe
        preview_ = s;
        dragActive_ = true;
        update();
        return;
    }
    case Tool::RateStretch:
        if (const auto hit = edgeAt(pos); hit && !track->locked) {
            dragEdge_ = *hit;
            beginDrag(Drag::Stretch, e);
        } else if (clip) {
            selectGroup(clip->id, ctrl, alt);
        }
        return;
    case Tool::Ripple:
        if (const auto hit = edgeAt(pos); hit && !track->locked) {
            dragEdge_ = *hit;
            beginDrag(Drag::Trim, e);
        } else if (clip) {
            selectGroup(clip->id, ctrl, alt);
        }
        return;
    case Tool::TrackForward: {
        if (!lane)
            return;
        const int64_t frame = xToFrame(pos.x());
        if (!ctrl)
            selection_.clear();
        for (const auto* list : {&seq_->videoTracks, &seq_->audioTracks})
            for (const cl::Track& t : *list) {
                if (t.locked || (shift && &t != track))
                    continue;
                for (const cl::Clip& c : t.clips)
                    if (c.end() > frame)
                        selection_.insert(c.id);
            }
        emit selectionChanged();
        update();
        dragIds_.assign(selection_.begin(), selection_.end());
        dragRef_ = lane->ref;
        if (!dragIds_.empty())
            beginDrag(Drag::Move, e);
        return;
    }
    case Tool::Select:
    case Tool::Hand:
        break;
    }

    // Selection tool.
    if (const auto hit = edgeAt(pos); hit && track && !track->locked) {
        dragEdge_ = *hit;
        beginDrag(Drag::Trim, e);
        return;
    }
    if (clip && !track->locked) {
        selectGroup(clip->id, ctrl, alt);
        if (!selection_.count(clip->id))
            return; // ctrl-click just deselected it
        dragIds_.clear();
        for (int id : selection_)
            if (!seq_->track(seq_->trackOf(id))->locked)
                dragIds_.push_back(id);
        dragRef_ = lane->ref;
        beginDrag(Drag::Move, e);
        return;
    }
    if (!ctrl)
        clearSelection();
    beginDrag(Drag::Marquee, e);
}

void TimelineWidget::updateDrag(QMouseEvent* e)
{
    const QPointF pos = e->position();
    if (!dragActive_) {
        if ((pos - pressPos_).manhattanLength() < 4)
            return;
        dragActive_ = true;
    }
    const int64_t dx = std::llround((pos.x() - pressPos_.x()) / pxPerFrame_);
    const cl::Rational fps = origin_.fps;

    switch (drag_) {
    case Drag::Scrub:
        emit seekRequested(xToFrame(std::max<double>(kHeaderW, pos.x())));
        return;
    case Drag::Pan:
        hbar_->setValue(int(pressScrollX_ - (pos.x() - pressPos_.x()) / pxPerFrame_));
        vbar_->setValue(pressScrollY_ - int(pos.y() - pressPos_.y()));
        return;
    case Drag::Marquee: {
        marquee_ = QRectF(pressPos_, pos).normalized();
        std::set<int> hit;
        for (const Lane& lane : lanes()) {
            const cl::Track& t = *seq_->track(lane.ref);
            if (t.locked)
                continue;
            for (const cl::Clip& c : t.clips) {
                const QRectF r(frameToX(double(c.start)), lane.y, (c.end() - c.start) * pxPerFrame_, lane.h);
                if (r.intersects(marquee_))
                    for (int id : seq_->linkedClips(c.id))
                        hit.insert(id);
            }
        }
        if (hit != selection_) {
            selection_ = hit;
            emit selectionChanged();
        }
        update();
        return;
    }
    case Drag::Move: {
        int trackDelta = 0;
        if (const auto lane = laneAt(pos.y()); lane && lane->ref.type == dragRef_.type)
            trackDelta = lane->ref.index - dragRef_.index;
        std::vector<int64_t> edges;
        int64_t minStart = INT64_MAX;
        for (int id : dragIds_)
            if (const cl::Clip* c = origin_.findClip(id)) {
                edges.push_back(c->start);
                edges.push_back(c->end());
                minStart = std::min(minStart, c->start);
            }
        int64_t delta = std::max(-minStart, snapDelta(edges, dx, dragSnapPoints_));
        cl::Sequence s = origin_;
        if (!cl::edit::moveClips(s, dragIds_, delta, dragRef_.type, trackDelta)) {
            s = origin_;
            trackDelta = 0;
            cl::edit::moveClips(s, dragIds_, delta, dragRef_.type, 0);
        }
        preview_ = std::move(s);
        dragLabel_ = signedTimecode(delta, fps);
        if (trackDelta)
            dragLabel_ += QString("   track %1%2").arg(trackDelta > 0 ? "+" : "").arg(trackDelta);
        break;
    }
    case Drag::Trim: {
        const TrimMode mode = tool_ == Tool::Ripple ? TrimMode::Ripple : TrimMode::Normal;
        const int64_t target = snapFrame(dragEdge_.frame + dx, dragSnapPoints_);
        cl::Sequence s = origin_;
        const int64_t applied = cl::edit::trimEdge(s, dragEdge_.clipId, dragEdge_.edge, target - dragEdge_.frame, mode);
        preview_ = std::move(s);
        dragLabel_ = QString(mode == TrimMode::Ripple ? "Ripple " : "Trim ") + signedTimecode(applied, fps);
        break;
    }
    case Drag::Key:
    case Drag::Level: {
        cl::Sequence s = origin_;
        cl::Clip* c = s.findClip(keyClip_);
        if (!c)
            return;
        cl::Param& prm = keyVideo_ ? c->opacity : c->volume;
        const double value = yToValue(keyVideo_, pos.y(), keyBody_);
        if (drag_ == Drag::Level) {
            prm.value = value;
        } else if (keyIndex_ >= 0 && keyIndex_ < int(prm.keys.size())) {
            // Keep keys in order: a key moves between its neighbours.
            const double lo = keyIndex_ > 0 ? prm.keys[size_t(keyIndex_) - 1].frame + 0.5 : 0.0;
            const double hi = keyIndex_ + 1 < int(prm.keys.size()) ? prm.keys[size_t(keyIndex_) + 1].frame - 0.5 : double(c->duration);
            const double rel = std::round(xToFrameF(pos.x()) - double(c->start));
            prm.keys[size_t(keyIndex_)] = {std::clamp(rel, std::min(lo, hi), std::max(lo, hi)), value};
        }
        dragLabel_ = keyVideo_ ? QString("Opacity %1%").arg(value * 100, 0, 'f', 0)
                               : (value <= cl::kSilenceDb ? QString("Silent") : QString("Volume %1 dB").arg(value, 0, 'f', 1));
        preview_ = std::move(s);
        break;
    }
    case Drag::Stretch: {
        const int64_t target = snapFrame(dragEdge_.frame + dx, dragSnapPoints_);
        cl::Sequence s = origin_;
        cl::edit::rateStretch(s, dragEdge_.clipId, dragEdge_.edge, target - dragEdge_.frame);
        const cl::Clip* c = s.findClip(dragEdge_.clipId);
        dragLabel_ = QString("Speed %1%   length %2").arg(c->speed * 100, 0, 'f', 1)
                         .arg(QString::fromStdString(cl::formatTimecode(c->duration, fps)));
        preview_ = std::move(s);
        break;
    }
    case Drag::Roll: {
        const int64_t target = snapFrame(dragEdge_.frame + dx, dragSnapPoints_);
        cl::Sequence s = origin_;
        const int64_t applied = cl::edit::rollEdit(s, dragRef_, dragEdge_.frame, target - dragEdge_.frame);
        preview_ = std::move(s);
        dragLabel_ = "Roll " + signedTimecode(applied, fps);
        break;
    }
    case Drag::Slip: {
        cl::Sequence s = origin_;
        const int64_t applied = cl::edit::slip(s, dragIds_, -dx); // drag right = earlier material
        preview_ = std::move(s);
        const cl::Clip* c = preview_->findClip(dragIds_.front());
        dragLabel_ = QString("Slip %1   in %2").arg(signedTimecode(-applied, fps))
                         .arg(QString::fromStdString(cl::formatTimecode(std::llround(c->sourceIn * fps.toDouble()), fps)));
        break;
    }
    case Drag::None:
        return;
    }
    update();
}

void TimelineWidget::commit(const QString& description)
{
    if (!preview_)
        return;
    cl::Sequence result = std::move(*preview_);
    preview_.reset();
    emit sequenceEdited(result, description);
}

void TimelineWidget::mouseMoveEvent(QMouseEvent* e)
{
    mousePos_ = e->position();
    if (drag_ != Drag::None && (e->buttons() & Qt::LeftButton)) {
        updateDrag(e);
        return;
    }
    updateHoverCursor(e->position(), e->modifiers());
}

void TimelineWidget::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton)
        return;
    const Drag finished = drag_;
    const bool active = dragActive_;
    drag_ = Drag::None;
    dragActive_ = false;
    snapLine_.reset();
    dragLabel_.clear();
    if (active) {
        switch (finished) {
        case Drag::Move: commit("Move"); break;
        case Drag::Trim: commit(tool_ == Tool::Ripple ? "Ripple Trim" : "Trim"); break;
        case Drag::Roll: commit("Rolling Edit"); break;
        case Drag::Stretch: commit("Rate Stretch"); break;
        case Drag::Key: commit("Keyframe"); break;
        case Drag::Level: commit(keyVideo_ ? "Opacity" : "Volume"); break;
        case Drag::Slip: commit("Slip"); break;
        default: break;
        }
    }
    preview_.reset();
    updateHoverCursor(e->position(), e->modifiers());
    update();
}

void TimelineWidget::updateHoverCursor(QPointF pos, Qt::KeyboardModifiers mods)
{
    if (!seq_)
        return;
    const cl::Clip* clip = clipAt(pos);
    const int id = clip ? clip->id : 0;
    std::optional<EdgeHit> edge;
    if (tool_ == Tool::Select || tool_ == Tool::Ripple || tool_ == Tool::RateStretch)
        edge = edgeAt(pos);
    else if (tool_ == Tool::Rolling)
        edge = editPointAt(pos);
    const auto lane = laneAt(pos.y());
    if (edge && lane && seq_->track(lane->ref)->locked)
        edge.reset();

    std::optional<int64_t> razor;
    if (tool_ == Tool::Razor && clip && lane) {
        razor = xToFrame(pos.x());
        if (snapping_) {
            const double px = std::abs(double(playhead_ - *razor)) * pxPerFrame_;
            if (px <= kSnapPx)
                razor = playhead_;
        }
        razorRef_ = lane->ref;
        razorAll_ = mods & Qt::ShiftModifier;
    } else {
        razorRef_.reset();
    }

    const bool changed = id != hoverClip_ || razor != razorFrame_ || (edge.has_value() != hoverEdge_.has_value())
                         || (edge && hoverEdge_ && (edge->clipId != hoverEdge_->clipId || edge->edge != hoverEdge_->edge));
    hoverClip_ = id;
    hoverEdge_ = edge;
    razorFrame_ = razor;

    QCursor cursor(Qt::ArrowCursor);
    cl::TrackRef ref;
    if (pos.x() < kHeaderW) {
        if (headerButtonAt(pos, ref) != HeaderButton::None)
            cursor = Qt::PointingHandCursor;
    } else if (pos.y() >= kRulerH) {
        switch (tool_) {
        case Tool::Select:
            if (edge)
                cursor = Qt::SplitHCursor;
            break;
        case Tool::TrackForward: cursor = icons::cursor(icons::Id::TrackForward, 3, 12); break;
        case Tool::Ripple: cursor = edge ? icons::cursor(icons::Id::Ripple, 10, 12) : QCursor(Qt::ForbiddenCursor); break;
        case Tool::Rolling: cursor = edge ? icons::cursor(icons::Id::Rolling, 12, 12) : QCursor(Qt::ForbiddenCursor); break;
        case Tool::Razor: cursor = icons::cursor(icons::Id::Razor, 4, 20); break;
        case Tool::Slip: cursor = icons::cursor(icons::Id::Slip, 12, 12); break;
        case Tool::Hand: cursor = Qt::OpenHandCursor; break;
        case Tool::Zoom: cursor = icons::cursor(icons::Id::ZoomTool, 10, 10); break;
        case Tool::RateStretch: cursor = edge ? icons::cursor(icons::Id::RateStretch, 12, 12) : QCursor(Qt::ForbiddenCursor); break;
        case Tool::Pen: cursor = clip ? icons::cursor(icons::Id::Pen, 12, 21) : QCursor(Qt::ArrowCursor); break;
        case Tool::Type: cursor = lane && lane->ref.type == cl::TrackType::Video ? icons::cursor(icons::Id::Type, 12, 12) : QCursor(Qt::ForbiddenCursor); break;
        }
    } else if (tool_ == Tool::Hand) {
        cursor = Qt::OpenHandCursor;
    }
    setCursor(cursor);
    if (changed)
        update();
}

void TimelineWidget::leaveEvent(QEvent*)
{
    hoverClip_ = 0;
    hoverEdge_.reset();
    razorFrame_.reset();
    razorRef_.reset();
    update();
}

void TimelineWidget::trackMenu(const Lane& lane, const QPoint& globalPos)
{
    const cl::Track& t = *seq_->track(lane.ref);
    QMenu menu(this);
    menu.addAction(icons::get(icons::Id::Plus), "Add Video Track", this, [this] {
        cl::Sequence s = *seq_;
        s.addTrack(cl::TrackType::Video);
        emit sequenceEdited(s, "Add Video Track");
    });
    menu.addAction(icons::get(icons::Id::Plus), "Add Audio Track", this, [this] {
        cl::Sequence s = *seq_;
        s.addTrack(cl::TrackType::Audio);
        emit sequenceEdited(s, "Add Audio Track");
    });
    menu.addSeparator();
    QAction* del = menu.addAction(icons::get(icons::Id::Delete), QString("Delete Track %1").arg(QString::fromStdString(t.name)), this,
                                  [this, ref = lane.ref, name = QString::fromStdString(t.name)] {
                                      cl::Sequence s = *seq_;
                                      s.removeTrack(ref);
                                      emit sequenceEdited(s, "Delete Track " + name);
                                  });
    del->setEnabled(seq_->tracks(lane.ref.type).size() > 1);
    if (!t.clips.empty())
        del->setText(del->text() + QString("  (and its %1 clip%2)").arg(t.clips.size()).arg(t.clips.size() == 1 ? "" : "s"));
    menu.exec(globalPos);
}

const cl::Marker* TimelineWidget::markerAt(QPointF pos) const
{
    if (!seq_ || pos.y() >= kRulerH || pos.x() < kHeaderW)
        return nullptr;
    const cl::Marker* best = nullptr;
    double bestDistance = 7.0;
    for (const cl::Marker& m : seq_->markers) {
        const double d = std::abs(frameToX(double(m.frame)) - pos.x());
        if (d <= bestDistance) {
            bestDistance = d;
            best = &m;
        }
    }
    return best;
}

void TimelineWidget::markerMenu(QPointF pos, const QPoint& globalPos)
{
    const cl::Marker* hit = markerAt(pos);
    const int64_t frame = std::max<int64_t>(0, xToFrame(pos.x()));
    QMenu menu(this);
    if (hit) {
        const int id = hit->id;
        menu.addAction("Edit Marker...", this, [this, id] { emit markerEditRequested(id); });
        QMenu* colors = menu.addMenu("Colour");
        for (int c = 0; c < cl::kMarkerColors; ++c) {
            QPixmap swatch(12, 12);
            swatch.fill(markerColor(c));
            colors->addAction(QIcon(swatch), markerColorName(c), this, [this, id, c] {
                cl::Sequence s = *seq_;
                for (cl::Marker& m : s.markers)
                    if (m.id == id)
                        m.color = c;
                emit sequenceEdited(s, "Marker Colour");
            });
        }
        menu.addAction("Delete Marker", this, [this, id] {
            cl::Sequence s = *seq_;
            s.removeMarker(id);
            emit sequenceEdited(s, "Delete Marker");
        });
    } else {
        menu.addAction("Add Marker Here", this, [this, frame] {
            cl::Sequence s = *seq_;
            s.addMarker(frame);
            emit sequenceEdited(s, "Add Marker");
        });
    }
    menu.addSeparator();
    QAction* clearAll = menu.addAction("Delete All Markers", this, [this] {
        cl::Sequence s = *seq_;
        s.markers.clear();
        emit sequenceEdited(s, "Delete All Markers");
    });
    clearAll->setEnabled(!seq_->markers.empty());
    menu.exec(globalPos);
}

void TimelineWidget::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton && seq_)
        if (const cl::Marker* m = markerAt(e->position())) {
            emit markerEditRequested(m->id);
            return;
        }
    QWidget::mouseDoubleClickEvent(e);
}

void TimelineWidget::contextMenuEvent(QContextMenuEvent* e)
{
    if (seq_ && e->pos().y() < kRulerH && e->pos().x() >= kHeaderW) {
        markerMenu(e->pos(), e->globalPos());
        return;
    }
    if (!seq_ || e->pos().y() < kRulerH)
        return;
    const auto lane = laneAt(e->pos().y());
    const cl::Clip* clip = clipAt(e->pos());
    if (clip && !seq_->track(lane->ref)->locked && !contextActions_.isEmpty()) {
        if (!selection_.count(clip->id))
            selectGroup(clip->id, false, false);
        QMenu menu(this);
        menu.addActions(contextActions_);
        menu.exec(e->globalPos());
        return;
    }
    if (lane)
        trackMenu(*lane, e->globalPos());
}

void TimelineWidget::wheelEvent(QWheelEvent* e)
{
    const double delta = e->angleDelta().y() != 0 ? e->angleDelta().y() : e->angleDelta().x();
    if (e->modifiers() & Qt::ControlModifier)
        setZoom(pxPerFrame_ * std::pow(1.0015, delta), e->position().x());
    else if (e->modifiers() & Qt::ShiftModifier)
        vbar_->setValue(vbar_->value() - int(delta / 2));
    else
        hbar_->setValue(hbar_->value() - int(delta / 120.0 * hbar_->singleStep() * 3));
    e->accept();
}

// ---------------------------------------------------------------- drag and drop from the media bin

void TimelineWidget::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasFormat(kAssetMimeType) || e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void TimelineWidget::dragMoveEvent(QDragMoveEvent* e)
{
    e->acceptProposedAction();
    const QPointF pos = e->position();
    mousePos_ = pos;
    dropVideo_ = dropAudio_ = 0;
    if (const auto lane = laneAt(pos.y())) {
        if (lane->ref.type == cl::TrackType::Video) {
            dropVideo_ = lane->ref.index;
            dropAudio_ = std::min(lane->ref.index, int(seq_->audioTracks.size()) - 1);
        } else {
            dropAudio_ = lane->ref.index;
            dropVideo_ = std::min(lane->ref.index, int(seq_->videoTracks.size()) - 1);
        }
    }
    dropFrame_ = seq_->duration() == 0 ? 0 : snapFrame(xToFrame(std::max<double>(kHeaderW, pos.x())), snapPoints({}));
    if (e->mimeData()->hasFormat(kAssetMimeType) && assets_) {
        if (const cl::AssetPtr asset = assets_(e->mimeData()->data(kAssetMimeType).toInt())) {
            preview_ = *seq_;
            cl::edit::placeAsset(*preview_, asset, dropFrame_, dropVideo_, dropAudio_);
        }
    } else {
        snapLine_ = dropFrame_;
    }
    update();
}

void TimelineWidget::dragLeaveEvent(QDragLeaveEvent*)
{
    preview_.reset();
    snapLine_.reset();
    update();
}

void TimelineWidget::dropEvent(QDropEvent* e)
{
    e->acceptProposedAction();
    snapLine_.reset();
    const QMimeData* md = e->mimeData();
    if (md->hasFormat(kAssetMimeType)) {
        commit("Add Clip");
    } else if (md->hasUrls()) {
        preview_.reset();
        QStringList paths;
        for (const QUrl& url : md->urls())
            if (url.isLocalFile())
                paths << url.toLocalFile();
        emit filesDropped(paths, dropFrame_, dropVideo_, dropAudio_);
    }
    update();
}
