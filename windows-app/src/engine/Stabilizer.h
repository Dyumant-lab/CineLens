#pragma once

#include "Model.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct AVFrame;
struct SwsContext;

namespace cl {

// Video stabiliser.
//
// 1. ANALYSIS (once per source file, cached on disk): every frame is compared with the one before. Corners are picked
//    on a grid (so the whole picture votes), tracked with a pyramidal Lucas-Kanade tracker, checked by tracking back,
//    and a similarity transform (shift, rotation, zoom) is fitted with RANSAC and refined on the inliers. The result
//    is the camera's motion between every pair of frames, independent of the clip's trims and speed.
// 2. SMOOTHING (per clip, instant): the motion is accumulated into a camera path; a Gaussian-smoothed copy of the
//    path is what the camera "should" have done. Each frame is moved by the difference. Optionally the picture is
//    zoomed in just enough that no border shows ("auto-scale").
// 3. WARP (per frame): bicubic resampling in the float pipeline (the 8-bit viewer uses bilinear).
//
// Units: translations are fractions of the frame WIDTH (both axes), measured from the frame centre.

struct GrayImage {
    int w = 0, h = 0;
    std::vector<uint8_t> px;
};

class VideoReader;

// Frames of a video file as small upright grey pictures (at most `maxWidth` wide, phone rotation applied), for the
// analysis passes (stabiliser, auto reframe). Frame i is the picture at time i / fps.
class UprightGrayReader {
public:
    explicit UprightGrayReader(const MediaAsset& asset, int maxWidth = 480); // throws std::runtime_error
    ~UprightGrayReader();
    UprightGrayReader(const UprightGrayReader&) = delete;
    UprightGrayReader& operator=(const UprightGrayReader&) = delete;
    bool frame(int index, GrayImage& out);
    double fps() const { return fps_; }
    int frames() const { return frames_; }

private:
    int rotation_ = 0, maxWidth_ = 480, frames_ = 0;
    double fps_ = 25;
    std::unique_ptr<VideoReader> reader_;
    SwsContext* sws_ = nullptr;
};

// The camera motion between consecutive frames of a source (frame k relative to frame k-1; frame 0 is identity).
struct MotionPath {
    double fps = 25;
    double aspect = 9.0 / 16.0; // height / width of the analysed picture (after rotation)
    std::vector<float> dx, dy, rot, logScale; // similarity: where the picture centre goes, its rotation, ln(zoom)
    std::vector<float> confidence;            // 0..1, share of tracked points that agreed (0: nothing found, held still)
    int frames() const { return int(dx.size()); }
};

// Returns frame `index` as grey (any size, the analysis is resolution independent) or false at the end.
using GrayFrameFn = std::function<bool(int index, GrayImage& out)>;
// Called after each frame with (done, total); return false to cancel.
using AnalysisProgress = std::function<bool(int done, int total)>;

// Analyses `frames` frames. Returns an empty path when cancelled.
MotionPath analyzeMotion(int frames, double fps, const GrayFrameFn& frame, const AnalysisProgress& progress = nullptr);

// How a frame is corrected: p' = scale * R(rot) * (p - centre) + centre + (tx, ty).
struct StabTransform {
    double tx = 0, ty = 0, rot = 0, scale = 1;
};

struct StabilizedPath {
    int first = 0;                    // frame index of corr[0]
    std::vector<StabTransform> corr;  // correction of every frame in the range
    double zoom = 1;                  // extra zoom that hides the borders (1 when auto-scale is off)
    double maxShift = 0;              // largest correction, fraction of the frame width
    const StabTransform* at(int frame) const
    {
        const int i = frame - first;
        return i >= 0 && i < int(corr.size()) ? &corr[size_t(i)] : nullptr;
    }
};

// Smooths frames first..last of `path` as set in `settings` (smoothness 0..100, position only or with rotation and
// zoom, auto-scale).
StabilizedPath buildStabilizedPath(const MotionPath& path, const Stabilizer& settings, int first, int last);

// In place on a gbrpf32le / gbrapf32le frame (bicubic, edges repeated). `zoom` is the extra auto-scale.
void warpFrameFloat(AVFrame* f, const StabTransform& t, double zoom);
// In place on RGBA8888 (the viewer; bilinear).
void warpRgba8(uint8_t* px, int stride, int w, int h, const StabTransform& t, double zoom);

// Motion paths of source files, in memory and on disk (the cache folder is per user; tests may move it).
class StabilizerStore {
public:
    static void setCacheDir(const std::string& dir); // default: %LOCALAPPDATA%/CineLens/stabilize
    static int generation();                         // changes whenever a new analysis has been stored
    static std::shared_ptr<const MotionPath> find(const MediaAsset& asset); // null until analysed
    // Analyses the whole file (blocking; run it on a worker thread). Null if cancelled or it failed.
    static std::shared_ptr<const MotionPath> analyze(const MediaAsset& asset, const AnalysisProgress& progress, std::string& error);
};

// What the renderers use: the correction of a clip's frame, with the per-clip smoothing cached.
class StabilizerRuntime {
public:
    // Returns the correction to apply to this timeline frame, or null (not stabilised, not analysed, out of range).
    const StabTransform* lookup(const Clip& clip, int64_t timelineFrame, Rational fps, double& zoom);

private:
    struct Entry {
        std::shared_ptr<const MotionPath> motion;
        Stabilizer settings;
        double sourceIn = 0, speed = 0;
        int64_t duration = 0;
        bool reverse = false;
        StabilizedPath path;
        bool looked = false;       // the store has been asked for this file's motion ...
        int lookedGeneration = -1; // ... when it had this generation (ask again only if it has changed since)
    };
    std::map<int, Entry> entries_; // by clip id
};

} // namespace cl
