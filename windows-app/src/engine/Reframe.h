#pragma once

#include "Model.h"
#include "Stabilizer.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace cl {

// Auto reframe: keeps the subject in frame when a picture is cropped to another shape (landscape footage in a vertical
// Reel, a wide shot in a square post).
//
// 1. ANALYSIS (once per source file, cached on disk): every frame is reduced to a small grid and scored for "where
//    is the subject": local contrast (centre-surround difference of two blurs) plus motion (the change from the
//    previous frame, with the average change removed so a camera pan does not light up everything), with a gentle bias
//    towards the middle. The strongest blob's centre of mass is the subject, with a confidence.
//    There is NO face or object recognition (no models are bundled): it follows what moves and what stands out.
// 2. PATH (per clip, instant): frames with a doubtful subject keep the last good position, outliers are removed
//    by a median filter, the path is smoothed, and a dead zone makes the frame hold still until the subject has moved
//    a real distance, then ease after it, like a camera operator.
// 3. The renderers place the picture so the subject sits at the centre of the frame (never showing beyond the edge of
//    the picture).

struct SubjectPath {
    double fps = 25;
    std::vector<float> cx, cy;   // subject centre, 0..1 across the upright picture
    std::vector<float> confidence; // 0..1
    int frames() const { return int(cx.size()); }
};

// Analyses `frames` grey frames. Empty path when cancelled.
SubjectPath analyzeSubject(int frames, double fps, const GrayFrameFn& frame, const AnalysisProgress& progress = nullptr);

struct ReframePath {
    int first = 0;
    std::vector<float> cx, cy; // where to centre the frame, for frames first .. first + size - 1
    bool at(int frame, double& x, double& y) const
    {
        const int i = frame - first;
        if (i < 0 || i >= int(cx.size()))
            return false;
        x = cx[size_t(i)];
        y = cy[size_t(i)];
        return true;
    }
};

// Smooths frames first..last (settings.speed 0 slow, 1 normal, 2 fast).
ReframePath buildReframePath(const SubjectPath& subject, const AutoReframe& settings, int first, int last);

// Where the picture goes in the frame: the layer (width layerW, height layerH, already scaled so it covers the canvas) is
// shifted so the subject (cx, cy as fractions of the layer) sits at the canvas centre, but never so far that the layer's
// edge shows inside the canvas. Returns the top-left of the layer.
void placeReframed(double cx, double cy, double layerW, double layerH, int canvasW, int canvasH, double offsetX, double offsetY, double& x, double& y);

class ReframeStore {
public:
    static int generation();
    static std::shared_ptr<const SubjectPath> find(const MediaAsset& asset);
    static std::shared_ptr<const SubjectPath> analyze(const MediaAsset& asset, const AnalysisProgress& progress, std::string& error);
};

class ReframeRuntime {
public:
    // The subject position for this timeline frame (fractions of the picture), or false (off, not analysed, out of range).
    bool lookup(const Clip& clip, int64_t timelineFrame, Rational fps, double& cx, double& cy);

private:
    struct Entry {
        std::shared_ptr<const SubjectPath> subject;
        AutoReframe settings;
        double sourceIn = 0, speed = 0;
        int64_t duration = 0;
        bool reverse = false;
        ReframePath path;
        bool looked = false;
        int lookedGeneration = -1;
    };
    std::map<int, Entry> entries_;
};

} // namespace cl
