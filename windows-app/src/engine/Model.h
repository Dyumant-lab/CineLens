#pragma once

#include "Time.h"

#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace cl {

// Colour tags use FFmpeg's numeric AVColor* values (2 = unspecified).
struct MediaAsset {
    int id = 0;
    std::string path; // UTF-8
    std::string name;
    double duration = 0;  // seconds
    double startTime = 0; // container timestamp treated as source time 0 (keeps A/V in sync)

    bool hasVideo = false;
    int width = 0, height = 0;
    Rational sampleAspect{1, 1};
    Rational frameRate{30, 1}; // editing rate; snapped when the source is variable-frame-rate
    double measuredFps = 0;
    bool variableFrameRate = false;
    std::string videoCodec, pixelFormat;
    int bitDepth = 8;
    int colorPrimaries = 2, colorTransfer = 2, colorSpace = 2, colorRange = 0;

    bool hasAudio = false;
    int audioSampleRate = 0, audioChannels = 0;
    std::string audioCodec;
    std::string audioLayout;       // "stereo", "5.1", ...
    int64_t audioBitRate = 0;

    // Extra details for the media info panel.
    std::string container;         // "QuickTime / MOV"
    int64_t fileSize = 0;          // bytes
    int64_t bitRate = 0;           // overall, bits/s
    int64_t videoBitRate = 0;
    std::string videoProfile;      // "High", "Main 10"
    std::string colorDescription;  // "BT.709, limited range"
    int rotation = 0;              // 0/90/180/270: turn the picture this far clockwise to show it upright (phones)
    std::string creationTime;      // as stored in the file
    std::string device;            // camera / phone model when the file records it
    bool offline = false;          // file not found when the project was opened
    bool isStill = false;          // a picture (PNG, JPG...): one frame held for as long as the clip lasts

    // Size as shown: pixel aspect applied and rotation taken into account.
    int displayWidth() const;
    int displayHeight() const;
};
using AssetPtr = std::shared_ptr<const MediaAsset>;

// A still picture has no real length: its asset lasts an hour, so a clip can be stretched freely,
// and a clip placed from the media bin is 5 seconds long.
inline constexpr double kStillSourceSeconds = 3600.0;
inline constexpr double kStillClipSeconds = 5.0;

enum class TrackType { Video, Audio };

// What a clip shows at a time that falls between two of its source frames.
enum class FrameMode { Sample, Blend, OpticalFlow };

// How a picture whose shape differs from the frame is placed: Fit shows all of it (black
// bars), Fill covers the whole frame (crops the overflow), e.g. landscape footage in a Reel.
enum class FitMode { Fit, Fill };

// How a video clip combines with the layers below it (W3C/Photoshop definitions, computed in the
// float working space).
enum class BlendMode { Normal, Multiply, Screen, Overlay, SoftLight, Add, Darken, Lighten, Difference };
inline constexpr BlendMode kBlendModes[] = {BlendMode::Normal, BlendMode::Multiply, BlendMode::Screen,
                                            BlendMode::Overlay, BlendMode::SoftLight, BlendMode::Add,
                                            BlendMode::Darken, BlendMode::Lighten, BlendMode::Difference};
const char* blendModeName(BlendMode mode);

// A value that is either constant or animated by keyframes. Keyframe times are timeline frames
// counted from the clip's start (fractions allowed); between keys the value is interpolated
// linearly, before the first / after the last it holds.
// How a value travels from one keyframe to the next.
enum class Ease { Linear, Hold, Smooth, In, Out };
const char* easeName(Ease e);

struct Keyframe {
    double frame = 0;
    double value = 0;
    Ease ease = Ease::Linear; // the way from this key to the next one
    bool operator==(const Keyframe&) const = default;
};
struct Param {
    double value = 0;
    std::vector<Keyframe> keys; // sorted by frame

    double at(double frame) const;
    bool animated() const { return !keys.empty(); }
    void setKey(double frame, double value); // adds, or replaces a key within half a frame
    void removeKey(size_t index);
    void shift(double frames);   // content moved within the clip (trims)
    void scale(double factor);   // clip played faster/slower
    void multiply(double factor); // every value (and the constant) times `factor` (a changed frame size)
    double integral(double from, double to) const; // area under the curve between two frames (exact for linear, Simpson otherwise)
    // The key at (within half a frame of) `frame`, or null.
    Keyframe* keyAt(double frame);
    const Keyframe* keyAt(double frame) const;
    bool operator==(const Param&) const = default;
};

// Text drawn by a title clip. Colours are 0xAARRGGBB; sizes and positions are fractions of the
// frame so a title looks the same at any resolution.
struct TitleStyle {
    std::string text = "Your Title";
    std::string font = "Segoe UI";
    double size = 0.08; // text height as a fraction of the frame height
    bool bold = true, italic = false;
    uint32_t color = 0xFFFFFFFF;
    double outline = 0.0; // outline width as a fraction of the text size (0 = none)
    uint32_t outlineColor = 0xFF000000;
    bool shadow = true;
    uint32_t shadowColor = 0xA0000000;
    bool box = false; // background box behind the text
    uint32_t boxColor = 0x99000000;
    int align = 1;           // 0 left, 1 centre, 2 right
    double x = 0.5, y = 0.5; // centre of the text block, as fractions of the frame
    bool operator==(const TitleStyle&) const = default;
};

// A transition sits on the start edge of the later clip of two clips that touch on a video track
// and is centred on the cut. It needs spare source material (handles) on both sides; if the clips
// stop touching or the handles are too short it shrinks or is ignored when drawing.
enum class TransitionType { None, CrossDissolve, DipToBlack, DipToWhite, WipeRight, WipeLeft };
inline constexpr TransitionType kTransitionTypes[] = {TransitionType::CrossDissolve, TransitionType::DipToBlack,
                                                      TransitionType::DipToWhite, TransitionType::WipeRight,
                                                      TransitionType::WipeLeft};
const char* transitionName(TransitionType type);
struct Transition {
    TransitionType type = TransitionType::None;
    int64_t frames = 0; // total length, split evenly around the cut
    bool operator==(const Transition&) const = default;
};

// Basic colour correction of a video clip, applied to the picture before it is composited.
// Exposure and white balance act as gains in linear light, contrast pivots on mid grey, and
// saturation moves colours towards or away from their luma.
struct ColorGrade {
    double exposure = 0;     // stops, -4 .. +4
    double contrast = 0;     // -100 .. +100
    double saturation = 100; // percent, 0 .. 200
    double temperature = 0;  // -100 (cooler, bluer) .. +100 (warmer, redder)
    double tint = 0;         // -100 (greener) .. +100 (more magenta)
    bool neutral() const { return *this == ColorGrade{}; }
    bool operator==(const ColorGrade&) const = default;
};

// A tone curve: input 0..1 on the x axis, output on the y axis, through control points joined by a
// smooth curve that never overshoots between them (monotone cubic). The default is the straight
// line from (0,0) to (1,1). The first and last points sit at x = 0 and x = 1.
struct CurvePoint {
    double x = 0, y = 0;
    bool operator==(const CurvePoint&) const = default;
};
struct Curve {
    std::vector<CurvePoint> points{{0, 0}, {1, 1}};
    bool identity() const { return points.size() == 2 && points[0] == CurvePoint{0, 0} && points[1] == CurvePoint{1, 1}; }
    bool operator==(const Curve&) const = default;
};
// Master (all channels together) plus red, green and blue curves. Channel curves run first.
struct CurveSet {
    Curve master, red, green, blue;
    bool neutral() const { return master.identity() && red.identity() && green.identity() && blue.identity(); }
    bool operator==(const CurveSet&) const = default;
};

// A colour LUT (.cube file) applied to a video clip. `afterGrade` false: before the colour correction,
// the place for a camera log -> Rec.709 LUT; true: after it, the place for a creative look.
struct LutRef {
    std::string path; // empty = no LUT
    double intensity = 100; // percent: 0 = picture unchanged, 100 = fully through the LUT
    bool afterGrade = false;
    bool active() const { return !path.empty() && intensity > 0; }
    bool operator==(const LutRef&) const = default;
};

// Chroma key (green / blue screen): pixels whose colour is close to `color` become transparent.
// Applied before the colour correction.
struct ChromaKey {
    bool enabled = false;
    uint32_t color = 0xFF00FF00; // 0xAARRGGBB key colour (default green)
    double similarity = 40;      // 0 .. 100: how far from the key colour still counts as background
    double smoothness = 10;      // 0 .. 100: width of the soft edge
    double spill = 50;           // 0 .. 100: removes the key colour's tint from the edges of the subject
    bool operator==(const ChromaKey&) const = default;
};

// A six-band parametric equaliser for an audio clip. The bands are fixed in kind: 0 high-pass (cuts rumble),
// 1 low shelf, 2 and 3 bells (peaking), 4 high shelf, 5 low-pass. A band does nothing until it is enabled;
// a shelf or bell with 0 dB of gain does nothing either.
inline constexpr int kEqBands = 6;
inline constexpr double kEqMaxGainDb = 18.0;
enum class EqKind { HighPass, LowShelf, Bell, HighShelf, LowPass };
inline constexpr EqKind eqKindOf(int band)
{
    return band == 0 ? EqKind::HighPass : band == 1 ? EqKind::LowShelf : band == 4 ? EqKind::HighShelf : band == 5 ? EqKind::LowPass : EqKind::Bell;
}
struct EqBand {
    bool enabled = false;
    double freq = 1000; // Hz
    double gainDb = 0;  // shelves and bells, -18 .. +18
    double q = 1.0;     // 0.1 .. 10; for the filters 0.707 is the flattest
    bool operator==(const EqBand&) const = default;
};
struct AudioEq {
    EqBand bands[kEqBands];
    AudioEq()
    {
        const double freq[kEqBands] = {80, 120, 500, 2500, 8000, 16000};
        const double q[kEqBands] = {0.707, 0.8, 1.0, 1.0, 0.8, 0.707};
        for (int i = 0; i < kEqBands; ++i) {
            bands[i].freq = freq[i];
            bands[i].q = q[i];
        }
    }
    // Whether band i changes the sound.
    bool bandActive(int i) const
    {
        const EqKind kind = eqKindOf(i);
        return bands[i].enabled && (kind == EqKind::HighPass || kind == EqKind::LowPass || std::abs(bands[i].gainDb) > 1e-9);
    }
    bool neutral() const
    {
        for (int i = 0; i < kEqBands; ++i)
            if (bandActive(i))
                return false;
        return true;
    }
    bool operator==(const AudioEq& o) const
    {
        for (int i = 0; i < kEqBands; ++i)
            if (!(bands[i] == o.bands[i]))
                return false;
        return true;
    }
};

// Video stabiliser (Effect Controls > Stabilizer). The camera motion of the source file is analysed once (the clip's
// settings below are only how that motion is smoothed), so changing a slider is instant.
struct Stabilizer {
    bool enabled = false;
    double smoothness = 50.0;   // 0 .. 100: how smooth the camera path becomes (50 is about half a second of averaging)
    bool positionOnly = false;  // false: also removes rotation and zoom wobble
    bool autoScale = true;      // zoom in just enough that no border shows
    bool neutral() const { return !enabled; }
    bool operator==(const Stabilizer&) const = default;
};

// Auto reframe (Effect Controls > Auto Reframe): the picture follows the subject (what moves and stands out) when the clip
// is cropped to another shape. Forces the clip to fill the frame. The subject is found once per source file.
struct AutoReframe {
    bool enabled = false;
    int speed = 1; // how closely the frame follows: 0 slow (steady), 1 normal, 2 fast
    bool neutral() const { return !enabled; }
    bool operator==(const AutoReframe&) const = default;
};

// Noise reduction for an audio clip (hiss, hum, fans, room noise). The noise is learned automatically from the
// quietest moments of the clip.
struct NoiseReduction {
    bool enabled = false;
    double reductionDb = 12.0; // 0 .. 40: how far steady noise is turned down
    double sensitivity = 0.0;  // -10 .. +10 dB: positive treats more of the sound as noise
    bool neutral() const { return !enabled || reductionDb < 0.05; }
    bool operator==(const NoiseReduction&) const = default;
};

// Volume of -96 dB or below is treated as silence.
inline constexpr double kSilenceDb = -96.0;
double dbToGain(double db);

struct Clip {
    int id = 0;
    AssetPtr asset;
    int64_t start = 0;    // timeline frame
    int64_t duration = 0; // frames
    double sourceIn = 0;  // seconds into the source: the source time of the clip's first frame
    double speed = 1.0;   // 2.0 = twice as fast (half as long); always positive, see `reverse`
    int linkId = 0;       // a video clip and its own audio share a linkId
    bool keepPitch = true; // audio at speed != 1: time-stretch (true) or tape-style varispeed
    bool reverse = false;  // plays backwards: source time falls from sourceIn as the clip plays
    // What to show between two source frames (slow motion, frame-rate conversion): the nearest frame (Sample, repeats
    // frames), a mix of both (Blend) or a picture rebuilt from the motion between them (OpticalFlow).
    FrameMode frameMode = FrameMode::Sample;

    // Video (Effect Controls > Opacity / Motion).
    Param opacity{1.0};        // 0..1
    BlendMode blend = BlendMode::Normal;
    FitMode fit = FitMode::Fit;
    Transition transition;     // at the start edge, with the clip before it
    ColorGrade color;          // Effect Controls > Colour
    ChromaKey key;             // Effect Controls > Chroma Key
    LutRef lut;                // Effect Controls > LUT
    CurveSet curves;           // Effect Controls > Curves, applied after the LUT and the colour correction
    Stabilizer stab;           // Effect Controls > Stabilizer, applied first (on the picture as it was shot)
    AutoReframe reframe;       // Effect Controls > Auto Reframe: where the picture sits in the frame
    // Motion (Effect Controls > Motion). All can be animated (keyframes are in frames from the start of the clip).
    Param scale{1.0};          // 1 = fitted (or filled) to the frame
    Param posX{0.0}, posY{0.0}; // centre offset from the frame centre, in sequence pixels
    Param rotation{0.0};       // degrees, clockwise, about the centre of the picture (video clips; titles ignore it)
    // Speed ramp (Effect Controls > Speed): a multiplier on `speed` over the clip (1 = as set), keyframed. The picture follows
    // the integral of it; the sound keeps its constant speed.
    Param speedRamp{1.0};
    // Audio (Effect Controls > Volume), in dB.
    Param volume{0.0};
    NoiseReduction nr;         // Effect Controls > Noise Reduction, runs before the equalizer
    AudioEq eq;                // Effect Controls > Equalizer
    // Title clips draw this text instead of decoding a file (their asset is a placeholder).
    std::shared_ptr<const TitleStyle> title;

    // True when the clip draws exactly as its source: full frame, opaque, Normal blend.
    bool untouchedVideo() const;

    int64_t end() const { return start + duration; }
    // Source seconds per timeline frame; negative when the clip plays backwards.
    double secondsPerFrame(Rational fps) const { return (reverse ? -speed : speed) * double(fps.den) / double(fps.num); }
    // How far the source moves (seconds, negative when reversed) over `frames` timeline frames, speed ramp included.
    double sourceAdvance(double frames, Rational fps) const { return secondsPerFrame(fps) * speedRamp.integral(0, frames); }
    double sourceTimeAt(int64_t frame, Rational fps) const { return sourceIn + sourceAdvance(double(frame - start), fps); }
    // Frames of unused source media available when the clip's start / end edge is moved outwards
    // (for a reversed clip the start edge reaches later source, the end edge earlier source).
    int64_t headroom(Rational fps) const;
    int64_t tailroom(Rational fps) const;
};

struct Track {
    TrackType type = TrackType::Video;
    std::string name;
    std::vector<Clip> clips; // sorted by start, never overlapping
    bool locked = false;     // no edits
    bool hidden = false;     // video: left out of preview and export
    bool muted = false;      // audio
    bool solo = false;       // audio: when any track is solo, only solo tracks play

    const Clip* clipAt(int64_t frame) const;
    int64_t end() const;
    // The transition being drawn at `frame`, if any.
    struct ActiveTransition {
        const Clip* from = nullptr; // outgoing clip
        const Clip* to = nullptr;   // incoming clip
        TransitionType type = TransitionType::None;
        double progress = 0;        // 0..1 across the transition
    };
    // Frames of the transition before / after the cut after limiting it to the clips' handles
    // (both 0 when the clip has none or its neighbour does not touch it).
    void transitionSpan(const Clip& to, Rational fps, int64_t& before, int64_t& after, const Clip** from) const;
    bool transitionAt(int64_t frame, Rational fps, ActiveTransition& out) const;
    void sort();
};

struct TrackRef {
    TrackType type = TrackType::Video;
    int index = 0;
    bool operator==(const TrackRef&) const = default;
};

// A flag on the timeline ruler (M key): a place to come back to, with a name. Markers sit at timeline frames
// and move with the edits that move the footage (insert, extract).
inline constexpr int kMarkerColors = 6; // Green, Red, Orange, Yellow, Blue, Purple
struct Marker {
    int id = 0;
    int64_t frame = 0;
    std::string name;
    int color = 0; // index into the marker colours
    bool operator==(const Marker&) const = default;
};

struct Sequence {
    bool configured = false; // the first video clip sets resolution and frame rate
    int width = 1920, height = 1080;
    Rational fps{30, 1};
    int sampleRate = 48000;
    // Three of each to start, like Premiere. Index 0 = V1, the bottom video layer.
    std::vector<Track> videoTracks{{TrackType::Video, "V1", {}}, {TrackType::Video, "V2", {}}, {TrackType::Video, "V3", {}}};
    std::vector<Track> audioTracks{{TrackType::Audio, "A1", {}}, {TrackType::Audio, "A2", {}}, {TrackType::Audio, "A3", {}}};
    int nextClipId = 1, nextLinkId = 1;
    FitMode defaultFit = FitMode::Fit; // given to clips added to the timeline
    bool hdrReferenceWhite = false;    // HDR (PQ / HLG) clips in an SDR timeline: reference white at 100 %, highlights clipped (off: rolled off)
    bool linearBlend = false;          // mix layers (opacity, dissolves, blend modes) on light, not on gamma-encoded numbers
    // Work area (In / Out marks): frames [markIn, markOut). -1 = not set. Used to export part of the timeline.
    int64_t markIn = -1, markOut = -1;
    std::vector<Marker> markers; // sorted by frame; at most one per frame
    int nextMarkerId = 1;

    // Adds a marker at `frame` (or, if one is already there, renames / recolours it). Returns its id.
    int addMarker(int64_t frame, const std::string& name = {}, int color = 0);
    void removeMarker(int id);
    const Marker* findMarker(int id) const;
    // The nearest marker strictly after / before `frame`, or null.
    const Marker* markerAfter(int64_t frame) const;
    const Marker* markerBefore(int64_t frame) const;

    int64_t duration() const; // frames
    // The marked range clamped to the timeline, or the whole timeline when no usable marks are set.
    void workArea(int64_t& from, int64_t& to) const;
    bool hasWorkArea() const;
    // Sequence Settings. Clips keep their timing (and keyframes) in seconds when the frame
    // rate changes, and their Motion position scales with the frame size.
    void changeFrameRate(Rational newFps);
    void changeSize(int newWidth, int newHeight);
    bool hasAudioClips() const;
    double frameToSeconds(int64_t f) const { return double(f) * double(fps.den) / double(fps.num); }
    int64_t frameToSample(int64_t f) const { return f * sampleRate * fps.den / fps.num; }

    std::vector<Track>& tracks(TrackType t) { return t == TrackType::Video ? videoTracks : audioTracks; }
    const std::vector<Track>& tracks(TrackType t) const { return t == TrackType::Video ? videoTracks : audioTracks; }
    Track* track(TrackRef ref);
    const Track* track(TrackRef ref) const;

    const Clip* findClip(int clipId) const;
    Clip* findClip(int clipId);
    TrackRef trackOf(int clipId) const; // valid only if the clip exists
    // The clip plus every clip linked to it (its video or audio partner).
    std::vector<int> linkedClips(int clipId) const;
    bool anySolo() const;
    // Unlink: every clip in the ids' link groups becomes independent. Link: the clips become
    // one group that selects, moves and trims together.
    void setLinked(const std::vector<int>& clipIds, bool link);

    void addTrack(TrackType type);
    void removeTrack(TrackRef ref); // keeps at least one track of each kind
    // Picks resolution and frame rate from the first video asset placed on the timeline.
    void configureFrom(const MediaAsset& asset);

    // Removes clips. With `ripple`, the gaps they leave are closed by moving later clips left
    // on all tracks (keeping picture and sound in sync); a gap still covered by another clip
    // on some track is left open.
    // Returns how many gaps a ripple left open because another track still has a clip there.
    int removeClips(const std::vector<int>& clipIds, bool ripple);
};
using SequencePtr = std::shared_ptr<const Sequence>;

struct Project {
    std::string name; // shown in the start screen; the file name is the project's identity
    Sequence sequence;
    std::vector<AssetPtr> assets;
    int nextAssetId = 1;

    AssetPtr addAsset(std::shared_ptr<MediaAsset> asset);
    AssetPtr findAsset(int id) const;
    // Places the asset at the end of the timeline: picture on V1, sound on A1, linked.
    void appendToTimeline(const AssetPtr& asset);
};

} // namespace cl
