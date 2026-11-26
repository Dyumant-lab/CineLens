#pragma once

#include "Model.h"

#include <cstdint>
#include <vector>

// Timeline edits. Each function changes a Sequence in place and never leaves overlapping
// clips; requests that would break that are clamped (the applied amount is returned).
// Locked tracks are never changed.
namespace cl::edit {

enum class Edge { Start, End };
enum class TrimMode { Normal, Ripple };

// Length in frames of a clip made from the whole asset (5 seconds for a still picture).
int64_t defaultClipFrames(const MediaAsset& asset, Rational fps);

// Places an asset at `frame` (overwrite): picture on video track `videoTrack`, sound on
// audio track `audioTrack`, linked. Configures the sequence from the first video asset.
// Returns the new clip ids.
std::vector<int> placeAsset(Sequence& seq, const AssetPtr& asset, int64_t frame, int videoTrack, int audioTrack);

// Insert edit: like placeAsset, but instead of covering what is at `frame`, everything from there on is pushed later by
// the length of the new clips. Clips that span `frame` are cut in two (on every unlocked track, so picture and sound stay
// in sync; the clips on locked tracks stay where they are). Markers after `frame` move with the footage.
// Returns the new clip ids.
std::vector<int> insertAsset(Sequence& seq, const AssetPtr& asset, int64_t frame, int videoTrack, int audioTrack);

// Lift: removes whatever is in [from, to) on every unlocked track and leaves a gap. Extract: the same, then closes the
// gap (everything after `to` moves left by to - from, on every unlocked track; markers inside are removed and later ones
// move too). Both return how many frames were removed (0 when the range is empty).
int64_t lift(Sequence& seq, int64_t from, int64_t to);
int64_t extract(Sequence& seq, int64_t from, int64_t to);

// Puts `clip` on the track, trimming, splitting or removing whatever it covers.
void overwrite(Sequence& seq, TrackRef ref, Clip clip);

// Makes [from, to) empty on one track.
void clearRange(Sequence& seq, Track& track, int64_t from, int64_t to);

// Moves every clip starting at or after `at` by `delta` frames on all unlocked tracks.
void shiftFrom(Sequence& seq, int64_t at, int64_t delta, const std::vector<int>& except = {});

// Razor: splits clips that span `frame`. With `only` non-empty, just those clips; otherwise
// every unlocked track. Linked pairs split together stay linked pairwise. Returns how many
// clips were split.
int splitAt(Sequence& seq, int64_t frame, const std::vector<int>& only = {});

// Moves clips by `deltaFrames`; clips of type `verticalType` also move `trackDelta` tracks
// (up = +1). The destination is overwritten. Returns false (and changes nothing) if a
// destination track is missing or locked.
bool moveClips(Sequence& seq, const std::vector<int>& ids, int64_t deltaFrames, TrackType verticalType, int trackDelta);

// Moves one edge of a clip (and the same edge of its linked partners) by `delta` frames.
// Normal: limited by neighbouring clips. Ripple: later clips on all tracks follow, so no
// gap opens or closes; for a Start edge the clip keeps its position and only its content
// changes. Returns the delta actually applied.
int64_t trimEdge(Sequence& seq, int clipId, Edge edge, int64_t delta, TrimMode mode);

// Rolling edit: moves the cut at `editFrame` on a track (and on linked partners' tracks that
// cut at the same frame) by `delta`, lengthening one side and shortening the other.
int64_t rollEdit(Sequence& seq, TrackRef ref, int64_t editFrame, int64_t delta);

inline constexpr double kMinSpeed = 0.01, kMaxSpeed = 100.0; // 1% .. 10000%

// Speed/Duration: plays the same source material at `speed` (and sets the pitch mode), for the
// clips and their linked partners. Faster clips get shorter, slower ones longer. Without
// `ripple` a longer clip stops where the next clip on its track begins; with `ripple` later
// clips on all tracks move to make room (or close up).
void setSpeed(Sequence& seq, const std::vector<int>& ids, double speed, bool keepPitch, bool ripple, bool reverse = false);

// The shared placeholder asset of title clips (no file).
AssetPtr titleAsset();

// Places a new title clip (`frames` long) on video track `videoTrack` at `frame`, overwriting
// what is there. Returns its clip id.
int placeTitle(Sequence& seq, const TitleStyle& style, int64_t frame, int64_t frames, int videoTrack);

// Sets (or, with TransitionType::None, removes) the transition at the cut before each selected
// video clip, or after it when nothing touches its start. `frames` is the total length. Returns
// how many cuts were changed.
int setTransition(Sequence& seq, const std::vector<int>& ids, TransitionType type, int64_t frames);

// Adds a fade over the first (or last) `frames` of each clip: opacity for video, volume for
// audio, as keyframes the Pen tool can adjust afterwards.
void fade(Sequence& seq, const std::vector<int>& ids, bool fadeIn, int64_t frames);

// Rate stretch: moves an edge of a clip (and of its linked partners) and changes the speed so
// the same source material fits the new length. Returns the delta applied.
int64_t rateStretch(Sequence& seq, int clipId, Edge edge, int64_t delta);

// Slip: changes which part of the source the clips show (and their linked partners), without
// moving them. Positive delta shows later source material. Returns the delta applied.
int64_t slip(Sequence& seq, const std::vector<int>& ids, int64_t delta);

} // namespace cl::edit
