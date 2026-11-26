#include "Model.h"

#include "Editing.h"

#include <algorithm>
#include <cmath>

namespace cl {

static int squareWidth(const MediaAsset& a)
{
    return a.sampleAspect.valid() ? int(std::lround(double(a.width) * a.sampleAspect.toDouble())) : a.width;
}

int MediaAsset::displayWidth() const
{
    return (rotation == 90 || rotation == 270) ? height : squareWidth(*this);
}

int MediaAsset::displayHeight() const
{
    return (rotation == 90 || rotation == 270) ? squareWidth(*this) : height;
}

const char* blendModeName(BlendMode mode)
{
    switch (mode) {
    case BlendMode::Normal: return "Normal";
    case BlendMode::Multiply: return "Multiply";
    case BlendMode::Screen: return "Screen";
    case BlendMode::Overlay: return "Overlay";
    case BlendMode::SoftLight: return "Soft Light";
    case BlendMode::Add: return "Add (Linear Dodge)";
    case BlendMode::Darken: return "Darken";
    case BlendMode::Lighten: return "Lighten";
    case BlendMode::Difference: return "Difference";
    }
    return "Normal";
}

double dbToGain(double db)
{
    return db <= kSilenceDb ? 0.0 : std::pow(10.0, db / 20.0);
}

const char* easeName(Ease e)
{
    switch (e) {
    case Ease::Hold: return "Hold";
    case Ease::Smooth: return "Ease in and out";
    case Ease::In: return "Ease in";
    case Ease::Out: return "Ease out";
    default: return "Linear";
    }
}

double Param::at(double frame) const
{
    if (keys.empty())
        return value;
    if (frame <= keys.front().frame)
        return keys.front().value;
    if (frame >= keys.back().frame)
        return keys.back().value;
    auto hi = std::upper_bound(keys.begin(), keys.end(), frame, [](double f, const Keyframe& k) { return f < k.frame; });
    auto lo = hi - 1;
    double t = (frame - lo->frame) / (hi->frame - lo->frame);
    switch (lo->ease) {
    case Ease::Hold: t = 0; break;
    case Ease::Smooth: t = t * t * (3 - 2 * t); break;
    case Ease::In: t = t * t; break;
    case Ease::Out: t = 1 - (1 - t) * (1 - t); break;
    default: break;
    }
    return lo->value + (hi->value - lo->value) * t;
}

Keyframe* Param::keyAt(double frame)
{
    for (Keyframe& k : keys)
        if (std::abs(k.frame - frame) < 0.5)
            return &k;
    return nullptr;
}

const Keyframe* Param::keyAt(double frame) const
{
    for (const Keyframe& k : keys)
        if (std::abs(k.frame - frame) < 0.5)
            return &k;
    return nullptr;
}

double Param::integral(double from, double to) const
{
    if (from > to)
        return -integral(to, from);
    if (keys.empty() || to - from < 1e-12)
        return value * (to - from);
    std::vector<double> points{from};
    for (const Keyframe& k : keys)
        if (k.frame > from && k.frame < to)
            points.push_back(k.frame);
    points.push_back(to);
    double total = 0;
    for (size_t i = 0; i + 1 < points.size(); ++i) {
        const double p = points[i], q = points[i + 1];
        constexpr int n = 32; // Simpson: exact for straight lines, very close for the eased curves; a hair inside the ends so a hold counts
        const double eps = 1e-9 * (q - p), h = (q - p - 2 * eps) / n;
        double sum = at(p + eps) + at(q - eps);
        for (int j = 1; j < n; ++j)
            sum += (j % 2 ? 4.0 : 2.0) * at(p + eps + h * j);
        total += (q - p) * (sum / (3.0 * n)) ;
    }
    return total;
}

void Param::multiply(double factor)
{
    value *= factor;
    for (Keyframe& k : keys)
        k.value *= factor;
}

void Param::setKey(double frame, double v)
{
    for (Keyframe& k : keys)
        if (std::abs(k.frame - frame) < 0.5) {
            k.value = v;
            return;
        }
    keys.push_back({frame, v, Ease::Linear});
    std::sort(keys.begin(), keys.end(), [](const Keyframe& a, const Keyframe& b) { return a.frame < b.frame; });
}

void Param::removeKey(size_t index)
{
    if (index < keys.size()) {
        if (keys.size() == 1)
            value = keys[0].value; // the last key's value becomes the constant
        keys.erase(keys.begin() + std::ptrdiff_t(index));
    }
}

void Param::shift(double frames)
{
    for (Keyframe& k : keys)
        k.frame += frames;
}

void Param::scale(double factor)
{
    for (Keyframe& k : keys)
        k.frame *= factor;
}

bool Clip::untouchedVideo() const
{
    return !opacity.animated() && opacity.value >= 1.0 && blend == BlendMode::Normal && !speedRamp.animated() && speedRamp.value == 1.0 && !scale.animated() && scale.value == 1.0
           && !posX.animated() && posX.value == 0 && !posY.animated() && posY.value == 0 && !rotation.animated() && rotation.value == 0 && color.neutral() && !key.enabled && !lut.active() && curves.neutral() && stab.neutral() && reframe.neutral() && frameMode == FrameMode::Sample;
}

int64_t Clip::headroom(Rational fps) const
{
    const double step = std::abs(secondsPerFrame(fps)) * std::max(0.01, speedRamp.at(0)); // (a ramp: judged by its first speed)
    if (reverse) // later frames than the first one shown: sourceIn + step, + 2 step ... while inside the file
        return std::max<int64_t>(0, int64_t(std::ceil((asset->duration - sourceIn) / step - 1e-6)) - 1);
    return std::max<int64_t>(0, int64_t(std::floor(sourceIn / step + 1e-6)));
}

int64_t Clip::tailroom(Rational fps) const
{
    const double step = std::abs(secondsPerFrame(fps)) * std::max(0.01, speedRamp.at(double(duration))); // (a ramp: by its last speed)
    const double sourceOut = sourceIn + sourceAdvance(double(duration), fps);
    if (reverse) // the next frame would be at sourceOut, which must not be before the start of the file
        return sourceOut < -1e-9 ? 0 : int64_t(std::floor(sourceOut / step + 1e-6)) + 1;
    return std::max<int64_t>(0, int64_t(std::floor((asset->duration - sourceOut) / step + 1e-6)));
}

const Clip* Track::clipAt(int64_t frame) const
{
    for (const Clip& c : clips)
        if (frame >= c.start && frame < c.end())
            return &c;
    return nullptr;
}

const char* transitionName(TransitionType type)
{
    switch (type) {
    case TransitionType::CrossDissolve: return "Cross Dissolve";
    case TransitionType::DipToBlack: return "Dip to Black";
    case TransitionType::DipToWhite: return "Dip to White";
    case TransitionType::WipeRight: return "Wipe (left to right)";
    case TransitionType::WipeLeft: return "Wipe (right to left)";
    default: return "None";
    }
}

void Track::transitionSpan(const Clip& to, Rational fps, int64_t& before, int64_t& after, const Clip** from) const
{
    before = after = 0;
    if (from)
        *from = nullptr;
    if (to.transition.type == TransitionType::None || to.transition.frames < 2)
        return;
    const Clip* prev = nullptr;
    for (const Clip& c : clips)
        if (c.end() == to.start) {
            prev = &c;
            break;
        }
    if (!prev)
        return;
    const int64_t wantBefore = to.transition.frames / 2, wantAfter = to.transition.frames - wantBefore;
    before = std::min(wantBefore, to.headroom(fps));
    after = std::min(wantAfter, prev->tailroom(fps));
    // Never longer than either clip, so windows of neighbouring transitions cannot swallow a clip.
    before = std::min(before, to.duration / 2);
    after = std::min(after, prev->duration / 2);
    if (before + after < 2) {
        before = after = 0;
        return;
    }
    if (from)
        *from = prev;
}

bool Track::transitionAt(int64_t frame, Rational fps, ActiveTransition& out) const
{
    for (const Clip& to : clips) {
        if (to.transition.type == TransitionType::None)
            continue;
        if (frame < to.start - to.transition.frames || frame >= to.start + to.transition.frames)
            continue;
        int64_t before, after;
        const Clip* from;
        transitionSpan(to, fps, before, after, &from);
        if (!from || frame < to.start - before || frame >= to.start + after)
            continue;
        out.from = from;
        out.to = &to;
        out.type = to.transition.type;
        out.progress = (double(frame - (to.start - before)) + 0.5) / double(before + after);
        return true;
    }
    return false;
}

int64_t Track::end() const
{
    return clips.empty() ? 0 : clips.back().end();
}

void Track::sort()
{
    std::sort(clips.begin(), clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
}

int64_t Sequence::duration() const
{
    int64_t d = 0;
    for (const Track& t : videoTracks)
        d = std::max(d, t.end());
    for (const Track& t : audioTracks)
        d = std::max(d, t.end());
    return d;
}

void Sequence::workArea(int64_t& from, int64_t& to) const
{
    const int64_t total = duration();
    from = markIn >= 0 ? std::min(markIn, total) : 0;
    to = markOut >= 0 ? std::min(markOut, total) : total;
    if (to <= from) { // marks crossed or outside the timeline: use everything
        from = 0;
        to = total;
    }
}

bool Sequence::hasWorkArea() const
{
    int64_t from, to;
    workArea(from, to);
    return (markIn >= 0 || markOut >= 0) && (from > 0 || to < duration());
}

int Sequence::addMarker(int64_t frame, const std::string& name, int color)
{
    frame = std::max<int64_t>(0, frame);
    color = std::clamp(color, 0, kMarkerColors - 1);
    auto it = std::lower_bound(markers.begin(), markers.end(), frame, [](const Marker& m, int64_t f) { return m.frame < f; });
    if (it != markers.end() && it->frame == frame) {
        it->name = name;
        it->color = color;
        return it->id;
    }
    Marker m;
    m.id = nextMarkerId++;
    m.frame = frame;
    m.name = name;
    m.color = color;
    return markers.insert(it, std::move(m))->id;
}

void Sequence::removeMarker(int id)
{
    std::erase_if(markers, [id](const Marker& m) { return m.id == id; });
}

const Marker* Sequence::findMarker(int id) const
{
    for (const Marker& m : markers)
        if (m.id == id)
            return &m;
    return nullptr;
}

const Marker* Sequence::markerAfter(int64_t frame) const
{
    for (const Marker& m : markers)
        if (m.frame > frame)
            return &m;
    return nullptr;
}

const Marker* Sequence::markerBefore(int64_t frame) const
{
    const Marker* found = nullptr;
    for (const Marker& m : markers)
        if (m.frame < frame)
            found = &m;
    return found;
}

void Sequence::changeFrameRate(Rational newFps)
{
    if (!newFps.valid() || newFps == fps)
        return;
    const double k = newFps.toDouble() / fps.toDouble();
    for (Marker& m : markers)
        m.frame = std::llround(double(m.frame) * k);
    // Two markers can round onto one frame: keep the first.
    markers.erase(std::unique(markers.begin(), markers.end(), [](const Marker& a, const Marker& b) { return a.frame == b.frame; }),
                  markers.end());
    if (markIn >= 0)
        markIn = std::llround(double(markIn) * k);
    if (markOut >= 0)
        markOut = std::llround(double(markOut) * k);
    for (auto* list : {&videoTracks, &audioTracks})
        for (Track& t : *list)
            for (Clip& c : t.clips) {
                // Round both edges so touching clips stay touching.
                const int64_t s = std::llround(double(c.start) * k), e = std::llround(double(c.end()) * k);
                c.start = s;
                c.duration = std::max<int64_t>(1, e - s);
                c.opacity.scale(k);
                c.volume.scale(k);
                for (Param* p : {&c.scale, &c.posX, &c.posY, &c.rotation, &c.speedRamp})
                    p->scale(k);
            }
    fps = newFps;
}

void Sequence::changeSize(int newWidth, int newHeight)
{
    if (newWidth <= 0 || newHeight <= 0)
        return;
    const double kx = double(newWidth) / width, ky = double(newHeight) / height;
    for (Track& t : videoTracks)
        for (Clip& c : t.clips) {
            c.posX.multiply(kx);
            c.posY.multiply(ky);
        }
    width = newWidth;
    height = newHeight;
}

bool Sequence::hasAudioClips() const
{
    for (const Track& t : audioTracks)
        if (!t.clips.empty())
            return true;
    return false;
}

Track* Sequence::track(TrackRef ref)
{
    auto& list = tracks(ref.type);
    return ref.index >= 0 && ref.index < int(list.size()) ? &list[size_t(ref.index)] : nullptr;
}

const Track* Sequence::track(TrackRef ref) const
{
    const auto& list = tracks(ref.type);
    return ref.index >= 0 && ref.index < int(list.size()) ? &list[size_t(ref.index)] : nullptr;
}

const Clip* Sequence::findClip(int clipId) const
{
    for (const auto* list : {&videoTracks, &audioTracks})
        for (const Track& t : *list)
            for (const Clip& c : t.clips)
                if (c.id == clipId)
                    return &c;
    return nullptr;
}

Clip* Sequence::findClip(int clipId)
{
    return const_cast<Clip*>(static_cast<const Sequence*>(this)->findClip(clipId));
}

TrackRef Sequence::trackOf(int clipId) const
{
    for (TrackType type : {TrackType::Video, TrackType::Audio}) {
        const auto& list = tracks(type);
        for (size_t i = 0; i < list.size(); ++i)
            for (const Clip& c : list[i].clips)
                if (c.id == clipId)
                    return {type, int(i)};
    }
    return {};
}

std::vector<int> Sequence::linkedClips(int clipId) const
{
    const Clip* clip = findClip(clipId);
    if (!clip)
        return {};
    if (!clip->linkId)
        return {clipId};
    std::vector<int> ids;
    for (const auto* list : {&videoTracks, &audioTracks})
        for (const Track& t : *list)
            for (const Clip& c : t.clips)
                if (c.linkId == clip->linkId)
                    ids.push_back(c.id);
    return ids;
}

bool Sequence::anySolo() const
{
    for (const Track& t : audioTracks)
        if (t.solo)
            return true;
    return false;
}

void Sequence::setLinked(const std::vector<int>& clipIds, bool link)
{
    if (link) {
        const int group = nextLinkId++;
        for (int id : clipIds)
            if (Clip* c = findClip(id))
                c->linkId = group;
        return;
    }
    std::vector<int> groups;
    for (int id : clipIds)
        if (const Clip* c = findClip(id); c && c->linkId)
            groups.push_back(c->linkId);
    for (auto* list : {&videoTracks, &audioTracks})
        for (Track& t : *list)
            for (Clip& c : t.clips)
                if (std::find(groups.begin(), groups.end(), c.linkId) != groups.end())
                    c.linkId = 0;
}

void Sequence::addTrack(TrackType type)
{
    auto& list = tracks(type);
    Track t;
    t.type = type;
    t.name = (type == TrackType::Video ? "V" : "A") + std::to_string(list.size() + 1);
    list.push_back(std::move(t));
}

void Sequence::removeTrack(TrackRef ref)
{
    auto& list = tracks(ref.type);
    if (list.size() <= 1 || ref.index < 0 || ref.index >= int(list.size()))
        return;
    list.erase(list.begin() + ref.index);
    for (size_t i = 0; i < list.size(); ++i)
        list[i].name = (ref.type == TrackType::Video ? "V" : "A") + std::to_string(i + 1);
}

static int even(int v)
{
    return std::max(2, v & ~1);
}

void Sequence::configureFrom(const MediaAsset& asset)
{
    if (configured)
        return;
    if (asset.hasVideo) {
        width = even(asset.displayWidth());
        height = even(asset.displayHeight());
        if (!asset.isStill) // a picture says nothing about the frame rate: keep the default
            fps = asset.frameRate;
    }
    configured = true;
}

int Sequence::removeClips(const std::vector<int>& clipIds, bool ripple)
{
    std::vector<std::pair<int64_t, int64_t>> gaps;
    for (auto* list : {&videoTracks, &audioTracks}) {
        for (Track& t : *list) {
            if (t.locked)
                continue;
            auto& clips = t.clips;
            for (auto it = clips.begin(); it != clips.end();) {
                if (std::find(clipIds.begin(), clipIds.end(), it->id) != clipIds.end()) {
                    gaps.emplace_back(it->start, it->end());
                    it = clips.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }
    if (!ripple || gaps.empty())
        return 0;

    // Merge overlapping gaps, then close them from the last to the first.
    std::sort(gaps.begin(), gaps.end());
    std::vector<std::pair<int64_t, int64_t>> merged;
    for (const auto& g : gaps) {
        if (!merged.empty() && g.first <= merged.back().second)
            merged.back().second = std::max(merged.back().second, g.second);
        else
            merged.push_back(g);
    }
    int kept = 0;
    for (auto g = merged.rbegin(); g != merged.rend(); ++g) {
        const auto [from, to] = *g;
        bool covered = false;
        for (const auto* list : {&videoTracks, &audioTracks})
            for (const Track& t : *list)
                for (const Clip& c : t.clips)
                    covered |= c.start < to && c.end() > from;
        if (!covered)
            edit::shiftFrom(*this, to, -(to - from));
        else
            ++kept;
    }
    return kept;
}

AssetPtr Project::addAsset(std::shared_ptr<MediaAsset> asset)
{
    asset->id = nextAssetId++;
    assets.push_back(asset);
    return asset;
}

AssetPtr Project::findAsset(int id) const
{
    for (const AssetPtr& a : assets)
        if (a->id == id)
            return a;
    return nullptr;
}

void Project::appendToTimeline(const AssetPtr& asset)
{
    const int64_t end = std::max(sequence.videoTracks[0].end(), sequence.audioTracks[0].end());
    edit::placeAsset(sequence, asset, end, 0, 0);
}

} // namespace cl
