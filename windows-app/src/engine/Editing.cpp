#include "Editing.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>

namespace cl::edit {

namespace {

constexpr int64_t kInf = std::numeric_limits<int64_t>::max() / 4;

bool contains(const std::vector<int>& v, int id)
{
    return std::find(v.begin(), v.end(), id) != v.end();
}

// Shortens a clip from the front by `frames` (negative lengthens it), keeping the content
// under every remaining frame where it was.
void trimFront(Clip& c, int64_t frames, Rational fps)
{
    c.start += frames;
    c.duration -= frames;
    c.sourceIn += c.sourceAdvance(double(frames), fps); // (before the keys move: a speed ramp carries on where it was)
    c.opacity.shift(-double(frames)); // keyframes stay on the same picture/sound
    c.volume.shift(-double(frames));
    for (Param* p : {&c.scale, &c.posX, &c.posY, &c.rotation, &c.speedRamp})
        p->shift(-double(frames));
}

// Clip plays `factor` times longer (speed divided by factor): keyframes stretch with it.
void stretchKeys(Clip& c, double factor)
{
    c.opacity.scale(factor);
    c.volume.scale(factor);
    for (Param* p : {&c.scale, &c.posX, &c.posY, &c.rotation, &c.speedRamp})
        p->scale(factor);
}

template <typename F>
void forEachTrack(Sequence& seq, F f)
{
    for (TrackType type : {TrackType::Video, TrackType::Audio}) {
        auto& list = seq.tracks(type);
        for (size_t i = 0; i < list.size(); ++i)
            f(list[i], TrackRef{type, int(i)});
    }
}

// Smallest (most negative) delta by which everything at/after `at` can move left on every
// unlocked track without colliding with clips that stay put. `moving` clips are ignored.
int64_t rippleLimit(const Sequence& seq, int64_t at, const std::vector<int>& moving)
{
    int64_t limit = -kInf;
    for (const auto* list : {&seq.videoTracks, &seq.audioTracks}) {
        for (const Track& t : *list) {
            if (t.locked)
                continue;
            int64_t staticEnd = -1, firstShifted = kInf;
            for (const Clip& c : t.clips) {
                if (contains(moving, c.id))
                    continue;
                if (c.start < at)
                    staticEnd = std::max(staticEnd, c.end());
                else
                    firstShifted = std::min(firstShifted, c.start);
            }
            if (firstShifted != kInf)
                limit = std::max(limit, std::max<int64_t>(staticEnd, 0) - firstShifted);
        }
    }
    return limit;
}

} // namespace

void clearRange(Sequence& seq, Track& track, int64_t from, int64_t to)
{
    if (from >= to)
        return;
    std::vector<Clip> out;
    for (Clip& c : track.clips) {
        if (c.end() <= from || c.start >= to) {
            out.push_back(c);
        } else if (c.start < from && c.end() > to) { // covers the range: keep both sides
            Clip right = c;
            right.id = seq.nextClipId++;
            trimFront(right, to - c.start, seq.fps);
            right.transition = {};
            c.duration = from - c.start;
            out.push_back(c);
            out.push_back(right);
        } else if (c.start < from) {
            c.duration = from - c.start;
            out.push_back(c);
        } else if (c.end() > to) {
            trimFront(c, to - c.start, seq.fps);
            c.transition = {};
            out.push_back(c);
        } // else fully covered: removed
    }
    track.clips = std::move(out);
    track.sort();
}

void overwrite(Sequence& seq, TrackRef ref, Clip clip)
{
    Track* t = seq.track(ref);
    if (!t || t->locked)
        return;
    clearRange(seq, *t, clip.start, clip.end());
    t->clips.push_back(std::move(clip));
    t->sort();
}

void shiftFrom(Sequence& seq, int64_t at, int64_t delta, const std::vector<int>& except)
{
    forEachTrack(seq, [&](Track& t, TrackRef) {
        if (t.locked)
            return;
        for (Clip& c : t.clips)
            if (c.start >= at && !contains(except, c.id))
                c.start += delta;
        t.sort();
    });
}

int64_t defaultClipFrames(const MediaAsset& asset, Rational fps)
{
    const double seconds = asset.isStill ? kStillClipSeconds : asset.duration;
    return std::max<int64_t>(1, int64_t(std::floor(seconds * fps.toDouble() + 1e-6)));
}

std::vector<int> placeAsset(Sequence& seq, const AssetPtr& asset, int64_t frame, int videoTrack, int audioTrack)
{
    seq.configureFrom(*asset);
    const int64_t duration = defaultClipFrames(*asset, seq.fps);
    const int link = (asset->hasVideo && asset->hasAudio) ? seq.nextLinkId++ : 0;
    frame = std::max<int64_t>(0, frame);
    std::vector<int> ids;
    if (asset->hasVideo) {
        const int v = std::clamp(videoTrack, 0, int(seq.videoTracks.size()) - 1);
        // A picture starts in the middle of its hour, so its edges can be trimmed out in either
        // direction and transitions always have spare material.
        Clip c{seq.nextClipId++, asset, frame, duration, asset->isStill ? kStillSourceSeconds / 2 : 0.0, 1.0, link};
        c.fit = seq.defaultFit;
        ids.push_back(c.id);
        overwrite(seq, {TrackType::Video, v}, c);
    }
    if (asset->hasAudio) {
        const int a = std::clamp(audioTrack, 0, int(seq.audioTracks.size()) - 1);
        Clip c{seq.nextClipId++, asset, frame, duration, 0.0, 1.0, link};
        ids.push_back(c.id);
        overwrite(seq, {TrackType::Audio, a}, c);
    }
    return ids;
}

std::vector<int> insertAsset(Sequence& seq, const AssetPtr& asset, int64_t frame, int videoTrack, int audioTrack)
{
    seq.configureFrom(*asset);
    frame = std::max<int64_t>(0, frame);
    const int64_t length = defaultClipFrames(*asset, seq.fps);
    // An unlocked track that does not reach the playhead has nothing to push; splitAt only cuts what spans `frame`.
    splitAt(seq, frame);
    shiftFrom(seq, frame, length);
    for (Marker& m : seq.markers)
        if (m.frame >= frame)
            m.frame += length;
    return placeAsset(seq, asset, frame, videoTrack, audioTrack);
}

int64_t lift(Sequence& seq, int64_t from, int64_t to)
{
    from = std::max<int64_t>(0, from);
    if (to <= from)
        return 0;
    forEachTrack(seq, [&](Track& t, TrackRef) {
        if (!t.locked)
            clearRange(seq, t, from, to);
    });
    return to - from;
}

int64_t extract(Sequence& seq, int64_t from, int64_t to)
{
    const int64_t removed = lift(seq, from, to);
    if (removed == 0)
        return 0;
    from = std::max<int64_t>(0, from);
    shiftFrom(seq, to, -removed);
    std::erase_if(seq.markers, [&](const Marker& m) { return m.frame >= from && m.frame < to; });
    for (Marker& m : seq.markers)
        if (m.frame >= to)
            m.frame -= removed;
    return removed;
}

int splitAt(Sequence& seq, int64_t frame, const std::vector<int>& only)
{
    std::map<int, int> newLinks; // old linkId -> linkId of the right-hand halves
    int count = 0;
    forEachTrack(seq, [&](Track& t, TrackRef) {
        if (t.locked)
            return;
        std::vector<Clip> added;
        for (Clip& c : t.clips) {
            if (frame <= c.start || frame >= c.end() || (!only.empty() && !contains(only, c.id)))
                continue;
            Clip right = c;
            right.id = seq.nextClipId++;
            trimFront(right, frame - c.start, seq.fps);
            right.transition = {};
            if (c.linkId) {
                auto [it, inserted] = newLinks.try_emplace(c.linkId, 0);
                if (inserted)
                    it->second = seq.nextLinkId++;
                right.linkId = it->second;
            }
            c.duration = frame - c.start;
            added.push_back(right);
            ++count;
        }
        t.clips.insert(t.clips.end(), added.begin(), added.end());
        t.sort();
    });
    return count;
}

bool moveClips(Sequence& seq, const std::vector<int>& ids, int64_t deltaFrames, TrackType verticalType, int trackDelta)
{
    Sequence out = seq;
    struct Moving {
        Clip clip;
        TrackRef dest;
    };
    std::vector<Moving> moving;
    for (int id : ids) {
        const Clip* c = seq.findClip(id);
        if (!c)
            continue;
        TrackRef ref = seq.trackOf(id);
        if (seq.track(ref)->locked)
            continue;
        Moving m{*c, ref};
        m.clip.start += deltaFrames;
        if (ref.type == verticalType)
            m.dest.index += trackDelta;
        const Track* dest = seq.track(m.dest);
        if (!dest || dest->locked || m.clip.start < 0)
            return false;
        moving.push_back(m);
    }
    std::vector<int> movingIds;
    for (const Moving& m : moving)
        movingIds.push_back(m.clip.id);
    forEachTrack(out, [&](Track& t, TrackRef) {
        std::erase_if(t.clips, [&](const Clip& c) { return contains(movingIds, c.id); });
    });
    for (const Moving& m : moving)
        overwrite(out, m.dest, m.clip);
    seq = std::move(out);
    return true;
}

int64_t trimEdge(Sequence& seq, int clipId, Edge edge, int64_t delta, TrimMode mode)
{
    const Clip* anchor = seq.findClip(clipId);
    if (!anchor || delta == 0)
        return 0;
    const int64_t edgeFrame = edge == Edge::Start ? anchor->start : anchor->end();

    // The clip and any linked partner whose same edge sits on the same frame.
    std::vector<int> group;
    for (int id : seq.linkedClips(clipId)) {
        const Clip* c = seq.findClip(id);
        if (seq.track(seq.trackOf(id))->locked)
            continue;
        if ((edge == Edge::Start ? c->start : c->end()) == edgeFrame)
            group.push_back(id);
    }
    if (group.empty())
        return 0;

    // Allowed range for delta, intersected over the group.
    int64_t lo = -kInf, hi = kInf;
    for (int id : group) {
        const Clip& c = *seq.findClip(id);
        const Track& t = *seq.track(seq.trackOf(id));
        if (edge == Edge::End) {
            lo = std::max(lo, 1 - c.duration);
            hi = std::min(hi, c.tailroom(seq.fps));
            if (mode == TrimMode::Normal)
                for (const Clip& o : t.clips)
                    if (o.id != c.id && o.start >= c.end())
                        hi = std::min(hi, o.start - c.end());
        } else {
            hi = std::min(hi, c.duration - 1);
            lo = std::max(lo, -c.headroom(seq.fps));
            if (mode == TrimMode::Normal)
                lo = std::max(lo, -c.start); // never before the start of the timeline
            if (mode == TrimMode::Normal)
                for (const Clip& o : t.clips)
                    if (o.id != c.id && o.end() <= c.start)
                        lo = std::max(lo, o.end() - c.start);
        }
    }
    if (mode == TrimMode::Ripple) {
        // Later material shifts by +delta (End) or -delta (Start); shrinking must not collide.
        const int64_t oldEnd = seq.findClip(group.front())->end();
        const int64_t limit = rippleLimit(seq, oldEnd, group);
        if (edge == Edge::End)
            lo = std::max(lo, limit);
        else
            hi = std::min(hi, -limit);
    }
    delta = std::clamp(delta, lo, hi);
    if (delta == 0 || lo > hi)
        return 0;

    if (mode == TrimMode::Ripple) {
        const int64_t oldEnd = seq.findClip(group.front())->end();
        shiftFrom(seq, oldEnd, edge == Edge::End ? delta : -delta, group);
    }
    for (int id : group) {
        Clip& c = *seq.findClip(id);
        if (edge == Edge::End) {
            c.duration += delta;
        } else if (mode == TrimMode::Normal) {
            trimFront(c, delta, seq.fps);
        } else { // ripple start: content changes, position stays
            c.sourceIn += c.sourceAdvance(double(delta), seq.fps);
            c.duration -= delta;
            c.opacity.shift(-double(delta));
            c.volume.shift(-double(delta));
            for (Param* p : {&c.scale, &c.posX, &c.posY, &c.rotation, &c.speedRamp})
                p->shift(-double(delta));
        }
    }
    forEachTrack(seq, [](Track& t, TrackRef) { t.sort(); });
    return delta;
}

int64_t rollEdit(Sequence& seq, TrackRef ref, int64_t editFrame, int64_t delta)
{
    const Track* track = seq.track(ref);
    if (!track || track->locked || delta == 0)
        return 0;
    // The cut on this track plus the same cut on linked partners' tracks.
    std::vector<std::pair<int, int>> cuts; // (left clip, right clip)
    std::set<int> seen;
    auto addCut = [&](const Track& t) {
        const Clip *l = nullptr, *r = nullptr;
        for (const Clip& c : t.clips) {
            if (c.end() == editFrame) l = &c;
            if (c.start == editFrame) r = &c;
        }
        if (l && r && !seen.count(l->id)) {
            cuts.emplace_back(l->id, r->id);
            seen.insert(l->id);
        }
    };
    addCut(*track);
    if (cuts.empty())
        return 0;
    for (int side : {cuts[0].first, cuts[0].second})
        for (int id : seq.linkedClips(side)) {
            const Track* t = seq.track(seq.trackOf(id));
            if (!t->locked)
                addCut(*t);
        }

    int64_t lo = -kInf, hi = kInf;
    for (auto [l, r] : cuts) {
        const Clip& L = *seq.findClip(l);
        const Clip& R = *seq.findClip(r);
        lo = std::max({lo, 1 - L.duration, -R.headroom(seq.fps)});
        hi = std::min({hi, R.duration - 1, L.tailroom(seq.fps)});
    }
    delta = std::clamp(delta, lo, hi);
    if (delta == 0 || lo > hi)
        return 0;
    for (auto [l, r] : cuts) {
        seq.findClip(l)->duration += delta;
        trimFront(*seq.findClip(r), delta, seq.fps);
    }
    return delta;
}

void setSpeed(Sequence& seq, const std::vector<int>& ids, double speed, bool keepPitch, bool ripple, bool reverse)
{
    speed = std::clamp(speed, kMinSpeed, kMaxSpeed);
    // Work on sets of clips that share the same start and end (a clip and its linked partner),
    // from the last to the first so ripple shifts never move a set before it is processed.
    std::set<int> all;
    for (int id : ids)
        for (int linked : seq.linkedClips(id))
            if (!seq.track(seq.trackOf(linked))->locked)
                all.insert(linked);
    std::map<std::pair<int64_t, int64_t>, std::vector<int>> sets;
    for (int id : all) {
        const Clip& c = *seq.findClip(id);
        sets[{c.start, c.end()}].push_back(id);
    }
    for (auto it = sets.rbegin(); it != sets.rend(); ++it) {
        const auto& members = it->second;
        const Clip& first = *seq.findClip(members.front());
        const int64_t oldEnd = first.end();
        int64_t newDur = std::max<int64_t>(1, std::llround(double(first.duration) * first.speed / speed));
        if (!ripple) {
            for (int id : members) {
                const Clip& c = *seq.findClip(id);
                for (const Clip& o : seq.track(seq.trackOf(id))->clips)
                    if (o.id != id && o.start >= c.end())
                        newDur = std::min(newDur, o.start - c.start);
            }
        } else if (newDur < first.duration) {
            // Closing up must not collide with clips that stay put on other tracks.
            const int64_t limit = rippleLimit(seq, oldEnd, members);
            newDur = std::max(newDur, first.duration + limit);
        }
        for (int id : members) {
            Clip& c = *seq.findClip(id);
            if (c.reverse != reverse) {
                // Same material, other direction: start from the last frame it shows now.
                c.sourceIn += c.sourceAdvance(double(c.duration - 1), seq.fps);
            }
            stretchKeys(c, c.speed / speed);
            c.speed = speed;
            c.keepPitch = keepPitch;
            c.reverse = reverse;
        }
        const int64_t delta = newDur - first.duration;
        if (ripple && delta)
            shiftFrom(seq, oldEnd, delta, members);
        for (int id : members)
            seq.findClip(id)->duration = newDur;
    }
    forEachTrack(seq, [](Track& t, TrackRef) { t.sort(); });
}

int64_t rateStretch(Sequence& seq, int clipId, Edge edge, int64_t delta)
{
    const Clip* anchor = seq.findClip(clipId);
    if (!anchor || delta == 0)
        return 0;
    const int64_t edgeFrame = edge == Edge::Start ? anchor->start : anchor->end();
    std::vector<int> group;
    for (int id : seq.linkedClips(clipId)) {
        const Clip* c = seq.findClip(id);
        if (!seq.track(seq.trackOf(id))->locked && (edge == Edge::Start ? c->start : c->end()) == edgeFrame)
            group.push_back(id);
    }
    int64_t lo = -kInf, hi = kInf;
    for (int id : group) {
        const Clip& c = *seq.findClip(id);
        const double sourceFrames = double(c.duration) * c.speed; // source material, in timeline frames at 100%
        // New length must keep the speed within range: length = sourceFrames / speed.
        const int64_t minLen = std::max<int64_t>(1, int64_t(std::ceil(sourceFrames / kMaxSpeed)));
        const int64_t maxLen = int64_t(std::floor(sourceFrames / kMinSpeed));
        const Track& t = *seq.track(seq.trackOf(id));
        if (edge == Edge::End) {
            lo = std::max(lo, minLen - c.duration);
            hi = std::min(hi, maxLen - c.duration);
            for (const Clip& o : t.clips)
                if (o.id != id && o.start >= c.end())
                    hi = std::min(hi, o.start - c.end());
        } else {
            hi = std::min(hi, c.duration - minLen);
            lo = std::max(lo, c.duration - maxLen);
            lo = std::max(lo, -c.start);
            for (const Clip& o : t.clips)
                if (o.id != id && o.end() <= c.start)
                    lo = std::max(lo, o.end() - c.start);
        }
    }
    delta = std::clamp(delta, lo, hi);
    if (delta == 0 || lo > hi)
        return 0;
    for (int id : group) {
        Clip& c = *seq.findClip(id);
        const int64_t newDur = edge == Edge::End ? c.duration + delta : c.duration - delta;
        stretchKeys(c, double(newDur) / double(c.duration));
        c.speed = c.speed * double(c.duration) / double(newDur);
        if (edge == Edge::Start)
            c.start += delta; // the in point in the source stays the same
        c.duration = newDur;
    }
    forEachTrack(seq, [](Track& t, TrackRef) { t.sort(); });
    return delta;
}

AssetPtr titleAsset()
{
    // A title has no file. Its placeholder asset is an hour long and title clips start in the
    // middle, so their edges can be trimmed out in either direction like any other clip.
    static const AssetPtr placeholder = [] {
        auto a = std::make_shared<MediaAsset>();
        a->id = -1;
        a->name = "Title";
        a->hasVideo = true;
        a->duration = 3600.0;
        a->width = 1920;
        a->height = 1080;
        return AssetPtr(a);
    }();
    return placeholder;
}

int placeTitle(Sequence& seq, const TitleStyle& style, int64_t frame, int64_t frames, int videoTrack)
{
    seq.configured = true;
    Clip c{seq.nextClipId++, titleAsset(), std::max<int64_t>(0, frame), std::max<int64_t>(1, frames), 1800.0, 1.0, 0};
    c.title = std::make_shared<TitleStyle>(style);
    const int id = c.id;
    overwrite(seq, {TrackType::Video, std::clamp(videoTrack, 0, int(seq.videoTracks.size()) - 1)}, std::move(c));
    return id;
}

int setTransition(Sequence& seq, const std::vector<int>& ids, TransitionType type, int64_t frames)
{
    std::vector<int> targets; // clips whose start edge gets the transition
    for (int id : ids) {
        const Clip* c = seq.findClip(id);
        if (!c)
            continue;
        const TrackRef ref = seq.trackOf(id);
        if (ref.type != TrackType::Video || seq.track(ref)->locked)
            continue;
        const Track& t = *seq.track(ref);
        int target = 0;
        for (const Clip& o : t.clips) {
            if (o.end() == c->start)
                target = c->id; // something touches the start
            else if (!target && o.start == c->end())
                target = o.id; // else the cut after it
        }
        if (target && !contains(targets, target))
            targets.push_back(target);
    }
    for (int id : targets) {
        Clip* c = seq.findClip(id);
        c->transition = type == TransitionType::None ? Transition{} : Transition{type, std::max<int64_t>(2, frames)};
    }
    return int(targets.size());
}

void fade(Sequence& seq, const std::vector<int>& ids, bool fadeIn, int64_t frames)
{
    for (int id : ids) {
        Clip* c = seq.findClip(id);
        if (!c || seq.track(seq.trackOf(id))->locked)
            continue;
        const bool video = seq.trackOf(id).type == TrackType::Video;
        Param& p = video ? c->opacity : c->volume;
        const double silent = video ? 0.0 : kSilenceDb;
        const int64_t n = std::clamp<int64_t>(frames, 1, c->duration);
        if (fadeIn) {
            const double full = p.at(double(n));
            p.setKey(0, silent);
            p.setKey(double(n), full);
        } else {
            const double full = p.at(double(c->duration - n));
            p.setKey(double(c->duration - n), full);
            p.setKey(double(c->duration), silent);
        }
    }
}

int64_t slip(Sequence& seq, const std::vector<int>& ids, int64_t delta)
{
    std::set<int> all;
    for (int id : ids)
        for (int linked : seq.linkedClips(id))
            if (!seq.track(seq.trackOf(linked))->locked)
                all.insert(linked);
    if (all.empty() || delta == 0)
        return 0;
    int64_t lo = -kInf, hi = kInf;
    for (int id : all) {
        const Clip& c = *seq.findClip(id);
        lo = std::max(lo, -c.headroom(seq.fps));
        hi = std::min(hi, c.tailroom(seq.fps));
    }
    delta = std::clamp(delta, lo, hi);
    if (lo > hi)
        return 0;
    for (int id : all) {
        Clip& c = *seq.findClip(id);
        c.sourceIn += double(delta) * c.secondsPerFrame(seq.fps);
    }
    return delta;
}

} // namespace cl::edit
