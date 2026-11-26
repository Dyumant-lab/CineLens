#pragma once

#include <cstdint>
#include <vector>

struct AVFrame;

namespace cl {

// Optical-flow frame interpolation: the picture BETWEEN two source frames (slow motion, frame-rate conversion).
//
// 1. A dense motion field is estimated from frame A to frame B and from B to A (pyramidal Lucas-Kanade with iterative
//    warping, symmetric gradients, a regularised solve and a median filter after every iteration, on luma reduced to at
//    most `kFlowWidth` pixels wide).
// 2. The motion is carried to the in-between time w (both fields are splatted to where the moving pixels will be, the
//    faster pixel wins a collision, holes take the average of the two fields).
// 3. Both frames are warped to time w with bicubic resampling and mixed with the weights (1 - w) and w.
// 4. Where the two warped pictures disagree (something is revealed or hidden, or the flow was wrong) the result falls back
//    to the frame nearest in time instead of showing a ghost.

constexpr int kFlowWidth = 960; // flow is estimated on a picture no wider than this

struct GrayPlane {
    int w = 0, h = 0;
    std::vector<float> v; // 0..1
};

struct FlowField {
    int w = 0, h = 0;
    std::vector<float> u, v; // pixels of this field's size
    bool valid() const { return w > 0 && h > 0; }
};

// Where every pixel of `a` went in `b` (same size).
FlowField estimateFlow(const GrayPlane& a, const GrayPlane& b);

// Luma (Rec.709 weights) of a gbrpf32le / gbrapf32le frame reduced by the smallest whole factor that makes it at most
// `maxWidth` wide; `factor` receives that factor.
GrayPlane lumaOf(const AVFrame* frame, int maxWidth, int& factor);
// The same for RGBA8888.
GrayPlane lumaOfRgba8(const uint8_t* px, int stride, int w, int h, int maxWidth, int& factor);

// The flow in both directions between two frames, kept so that several in-between frames of the same pair (slow motion
// below 50 %) cost one estimate.
struct FlowPair {
    FlowField ab, ba;
    int factor = 1; // picture pixels per flow pixel
    bool valid() const { return ab.valid() && ba.valid(); }
};
FlowPair estimateFlowPair(const GrayPlane& a, const GrayPlane& b, int factor);

// The picture at time w (0 = A, 1 = B). `out` must be allocated like A (gbrpf32le / gbrapf32le); A and B the same size.
void interpolateFrames(const AVFrame* A, const AVFrame* B, const FlowPair& flow, double w, AVFrame* out);
// RGBA8888 version (the viewer): `out` may be the same buffer as `a`.
void interpolateRgba8(const uint8_t* a, const uint8_t* b, int stride, int w, int h, const FlowPair& flow, double t, uint8_t* out);

} // namespace cl
