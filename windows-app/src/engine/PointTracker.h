#pragma once

#include "Model.h"
#include "Stabilizer.h"

#include <vector>

namespace cl {

// Motion tracking of one point (a spot on a face, a sign, a hand) through a clip, to attach a title or picture to it.
//
// The point is followed frame to frame with a pyramidal Lucas-Kanade tracker on a 31 px window and every step is checked by
// tracking back. To stop small errors adding up, each position is then refined against the picture of the point as it
// looked at the start (the "anchor"); if the point's look has changed too much for that, the anchor is replaced by the
// current look. If the point is lost (hidden, left the frame, blurred) the position is held and the confidence is 0, and the
// tracker keeps looking for it by comparing against the anchor.

struct TrackPath {
    double fps = 25;
    int first = 0;             // source frame index of x[0]
    std::vector<float> x, y;   // where the point is, 0..1 across the upright picture
    std::vector<float> confidence; // 1 = followed, 0 = lost (held)
    int frames() const { return int(x.size()); }
    // The position at a (fractional) source frame, clamped to the tracked range; false when there is nothing.
    bool at(double sourceFrame, double& px, double& py, double& conf) const;
    // Share of frames that were followed rather than held.
    double followedShare() const;
};

// Tracks the point (x0, y0) (0..1 of the upright picture) that is at source frame `anchor` through frames first..last
// (first <= anchor <= last). `frame(i, out)` gives the grey frame i (use a size of about 960 px wide for precision).
TrackPath trackPoint(const GrayFrameFn& frame, int first, int last, int anchor, double x0, double y0, double fps,
                     const AnalysisProgress& progress = nullptr);

// Writes position keyframes into `target` so that its centre follows the tracked point of `footage` from the timeline frame
// `anchorFrame` on (and before it): the target keeps the offset it has from the point at `anchorFrame`. The footage is placed
// as the renderer places it (fit / fill, scale, position). Keys are thinned to within `tolerancePx`. Returns false when the
// two clips never overlap or there is no track.
bool attachToTrack(const Sequence& seq, const Clip& footage, const TrackPath& track, Clip& target, int64_t anchorFrame, double tolerancePx = 0.25);

} // namespace cl
