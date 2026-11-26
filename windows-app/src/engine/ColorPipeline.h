#pragma once

#include <string>

struct AVFilterGraph;
struct AVFilterContext;
struct AVFrame;

namespace cl {

// Untagged video is Rec.709 when it looks like HD and Rec.601 when it looks like SD. Same rule as mpv / VLC: by
// height alone, a cinema-crop picture (1280x534, 1920x800) would be taken for SD and get the wrong colours.
inline bool looksHd(int width, int height) { return width >= 1280 || height > 576; }

// The working space every frame is composited in: 32-bit float RGB, Rec.709 primaries,
// Rec.709 gamma-encoded, full range, values outside 0..1 preserved.
//
// Conversions use zimg (zscale) with exact transfer functions. Chroma is upsampled with
// spline36; for 4:2:2/4:4:4 outputs it is decimated at the co-sited positions, which makes
// the YUV -> float RGB -> YUV round trip bit-exact (verified: identical PSNR to a direct
// re-encode). 4:2:0 outputs use spline36 because their chroma is not co-sited vertically.

// Filter chain that converts a decoded source frame to the working space at outW x outH.
// `picture`: the source is a still image, whose untagged colours are sRGB / Rec.709 primaries.
std::string sourceToWorkingFilter(const AVFrame* src, int outW, int outH, bool keepAlpha, bool picture = false);

// Filter chain that converts a working-space frame to an encoder pixel format.
std::string workingToOutputFilter(const std::string& pixFmt);

// Filter chain that turns PQ / HLG encoded BT.2020 RGB (already converted by SdrToHdr) into the encoder pixel format:
// matrix, range, depth and dithering only. `trc` is AVCOL_TRC_SMPTE2084 or AVCOL_TRC_ARIB_STD_B67.
std::string hdrToOutputFilter(const std::string& pixFmt, int trc);

// Filter chain for untouched Rec.709 YUV source frames: straight to the encoder pixel
// format (bit depth and chroma subsampling only), never through RGB.
std::string passthroughToOutputFilter(const AVFrame* src, const std::string& pixFmt);

// A one-input, one-output libavfilter graph that rebuilds itself when the input frame's
// format or the filter chain changes.
class FilterGraph {
public:
    FilterGraph() = default;
    ~FilterGraph();
    FilterGraph(const FilterGraph&) = delete;
    FilterGraph& operator=(const FilterGraph&) = delete;

    // Returns the converted frame (owned by the graph, valid until the next call) or nullptr
    // and sets `error`.
    AVFrame* run(const AVFrame* in, const std::string& filters, std::string& error);

private:
    bool configure(const AVFrame* in, const std::string& filters, std::string& error);
    void reset();

    AVFilterGraph* graph_ = nullptr;
    AVFilterContext* src_ = nullptr;
    AVFilterContext* sink_ = nullptr;
    AVFrame* out_ = nullptr;
    std::string key_;
};

} // namespace cl
