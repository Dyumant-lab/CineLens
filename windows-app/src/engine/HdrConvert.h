#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

struct AVFrame;

namespace cl {

// HDR -> SDR for the Rec.709 working space.
//
// PQ (SMPTE ST 2084) and HLG (ARIB STD-B67 / BT.2100) sources arrive as RGB still in their own transfer curve and
// primaries (zimg does the YUV -> RGB step). This turns them into the gamma-encoded Rec.709 values the rest of the
// pipeline uses, following ITU-R BT.2408:
//   1. exact EOTF to display light (PQ: absolute nits; HLG: inverse OETF and the BT.2100 system gamma 1.2 for a
//      1000 nit display);
//   2. scaled so reference white (203 nits = HLG 75 % = PQ 58 %) is 1.0, the level of SDR white;
//   3. primaries matrix to Rec.709; colours outside the Rec.709 gamut are desaturated towards their own luminance
//      (hue kept) rather than clipped per channel;
//   4. highlights above 70 % are rolled off smoothly (continuous slope at the knee) so that up to 1000 nits fit
//      under 1.0 instead of clipping; everything below the knee is untouched;
//   5. the Rec.709 transfer function.
class HdrToSdr {
public:
    // AVCOL_TRC_SMPTE2084 / AVCOL_TRC_ARIB_STD_B67; BT.2020 / P3-D65 / BT.709.
    // `keepHighlights` is for HDR export: no roll-off and no clipping, so highlights above SDR white stay above 1.0
    // in the (extended) working space and SdrToHdr can put them back.
    // `referenceWhite`: instead of rolling the highlights off, put reference white exactly at 100 % and clip what is
    // above (hue kept: a very bright colour desaturates towards white). Brighter midtones, no headroom.
    HdrToSdr(int transfer, int primaries, bool keepHighlights = false, bool referenceWhite = false);

    // One pixel, in place: encoded source RGB (0..1) in, gamma-encoded Rec.709 RGB (0..1) out.
    void map(float& r, float& g, float& b) const;

    void convertFrame(AVFrame* gbrpf32) const;                               // gbrpf32le / gbrapf32le, in place
    void convertRgba8(uint8_t* px, int stride, int width, int height) const; // RGBA8888, in place (the viewer)

    // The roll-off on its own (display light in SDR-white units -> same, at most 1): used by the tests.
    static double rollOff(double x);

private:
    bool hlg_;
    bool keep_;
    bool clip_;
    float matrix_[9];
    float lumaWeights_[3];
    std::vector<float> eotf_;     // encoded 0..1 -> display light (SDR-white units for PQ, scene light for HLG)
    std::vector<float> oetf_;     // linear 0..1 -> Rec.709 encoded
    std::vector<float> ootfGain_; // HLG: scene luminance 0..1 -> gain (Ys^0.2 * 1000 / 203)
};

// The other way, for HDR export: working-space RGB (gamma-encoded Rec.709, SDR white = 1.0, values above 1 allowed for
// HDR highlights) to PQ or HLG encoded BT.2020 RGB, following BT.2408: SDR white becomes 203 nits (PQ 58 %, HLG 75 %),
// Rec.709 primaries are converted to BT.2020, HLG goes through the inverse of the BT.2100 system gamma (1000 nit
// display). zimg then only does matrix, range, depth and dithering.
class SdrToHdr {
public:
    explicit SdrToHdr(int transfer); // AVCOL_TRC_SMPTE2084 or AVCOL_TRC_ARIB_STD_B67

    void map(float& r, float& g, float& b) const;
    void convertFrame(AVFrame* gbrpf32) const; // gbrpf32le, in place, on all cores

private:
    bool hlg_;
    std::vector<float> invOetf709_; // encoded Rec.709 0..1 -> linear
    std::vector<float> encode_;     // PQ: indexed by (nits / 10000)^(1/4); HLG: by sqrt(scene light)
};

bool isHdrTransfer(int avColorTrc);
// The converter for a frame's tags (cached; safe to call from any thread). Null when the frame is not HDR.
const HdrToSdr* hdrConverterFor(const AVFrame* frame, bool keepHighlights = false, bool referenceWhite = false);

} // namespace cl
