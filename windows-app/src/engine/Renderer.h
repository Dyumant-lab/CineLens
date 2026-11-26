#pragma once

#include "ColorPipeline.h"
#include "Lut.h"
#include "Model.h"
#include "OpticalFlow.h"
#include "Reframe.h"
#include "Stabilizer.h"
#include "Readers.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct AVFrame;
struct SwsContext;

namespace cl {

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
};

// Largest rectangle of the source's display aspect that fits (centered) inside dstW x dstH.
Rect fitRect(int srcDisplayW, int srcH, int dstW, int dstH);

// Where a clip's picture lands on a canvas (in canvas pixels): fitted to the frame, then
// scaled and moved by the clip's Motion settings. May extend beyond the canvas.
struct Placement {
    double x = 0, y = 0, w = 0, h = 0;
};
// `rel`: frames from the start of the clip (motion can be keyframed).
Placement placeClip(const Clip& clip, int srcDisplayW, int srcDisplayH, int canvasW, int canvasH, double rel = 0);

// Draws a title into a w x h image of premultiplied RGBA, 16 bits per channel (4 values per
// pixel, row after row). `scale` and the offsets (in output pixels) come from the clip's Motion
// settings. Installed by the application (text needs a font engine); without one, titles are
// left out.
using TitleRasterizer = std::function<bool(const TitleStyle& style, int w, int h, double scale, double offsetX,
                                           double offsetY, std::vector<uint16_t>& rgba)>;
void setTitleRasterizer(TitleRasterizer rasterizer);

// Blends a float layer (gbrpf32le or gbrapf32le, straight alpha) onto a float canvas at (x, y)
// with the given opacity and blend mode. Canvas with alpha (gbrapf32le) is composited with
// the W3C "source-over with blending" rules; an opaque canvas uses the same maths with
// backdrop alpha 1.
void compositeFloat(AVFrame* canvas, const AVFrame* layer, int x, int y, double opacity, BlendMode mode);

// Same blending for 8-bit RGBA buffers (the viewer). The destination stays opaque.
void compositeRgba8(uint8_t* dst, int dstStride, int dstW, int dstH, const uint8_t* layer, int layerStride, int layerW,
                    int layerH, int x, int y, double opacity, BlendMode mode);

// Renders timeline frames in the 32-bit float working space at full sequence resolution.
// This is the export path; quality over speed.
class FrameRenderer {
public:
    FrameRenderer();
    ~FrameRenderer();
    FrameRenderer(const FrameRenderer&) = delete;
    FrameRenderer& operator=(const FrameRenderer&) = delete;

    // Returns a new gbrpf32le (or gbrapf32le if `alpha`) frame the caller must free, or nullptr
    // and sets `error`. Areas without a clip are black (transparent when `alpha`).
    AVFrame* render(const Sequence& seq, int64_t frame, bool alpha, std::string& error);

    // When the frame is a single untouched source picture that already matches the output
    // (full frame, upright, Rec.709, limited range, no opacity/blend/motion), returns that decoded
    // frame so it can be converted straight to the output format with no RGB round trip,
    // exactly as a direct encode would. Otherwise nullptr (use render()). Owned by the renderer.
    const AVFrame* passthroughSource(const Sequence& seq, int64_t frame, bool alpha);

    // For an HDR export: HDR sources keep their highlights above 1.0 (no roll-off), so the exporter can encode them
    // as HDR. Off for SDR output (the default): highlights are rolled off to fit.
    void setHdrOutput(bool on) { hdrOutput_ = on; }

private:
    const AVFrame* titleLayer(const Clip& clip, int w, int h, double rel);
    bool hdrOutput_ = false;

    VideoReaderPool readers_;
    StabilizerRuntime stab_;
    ReframeRuntime reframe_;
    std::map<int, std::unique_ptr<FilterGraph>> graphs_;  // per clip
    std::map<int, std::unique_ptr<FilterGraph>> graphsB_; // per clip: the second frame of a blend
    struct FlowCache { // the optical flow of the last pair of frames of a clip: several in-between frames cost one estimate
        int64_t ptsA = -1, ptsB = -1;
        int w = 0, h = 0;
        FlowPair flow;
    };
    std::map<int, FlowCache> flows_;
    struct TitleCache {
        std::shared_ptr<const TitleStyle> style;
        double scale = 1, posX = 0, posY = 0;
        int w = 0, h = 0;
        AVFrame* frame = nullptr;
    };
    std::map<int, TitleCache> titles_; // per clip
};

// ---- GPU preview support: the preview can be drawn in two steps. PreviewRenderer::plan() does everything that needs the
// timeline and the decoder (which clips are visible, decoded frames, where they land, every effect setting) and records it
// as a list of layers; a GPU compositor then draws the layers. Anything the GPU path does not handle (HDR, optical flow,
// pictures with alpha, unusual pixel formats) is rendered on the CPU and handed over as a finished Image layer, so the
// result is always complete.
struct FrameDeleter {
    void operator()(AVFrame* f) const;
};
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;

struct PlanLayer {
    enum class Kind { Video, Image, Dip };
    Kind kind = Kind::Video;
    // Where the layer sits on the canvas (pixels, y down) before the clip's own rotation, which turns it about its centre.
    int x = 0, y = 0, w = 0, h = 0;
    double turn = 0;      // degrees clockwise
    int rx0 = 0, rx1 = 0; // canvas columns that may show this layer (wipe transitions)
    float opacity = 1;
    BlendMode blend = BlendMode::Normal;

    // Video: the decoded frame(s) as they came from the decoder (frame `b` only when blending between two frames).
    FramePtr a, b;
    float weight = 0;     // how far between a and b
    int rotation = 0;     // the file's rotation (phone footage), degrees clockwise
    bool hasStab = false;
    StabTransform stab;
    double stabZoom = 1;
    bool keyOn = false;
    float keyCb0 = 0, keyCr0 = 0, keySimilarity = 0, keySmoothness = 1e-4f, keySpill = 0;
    int keyDominant = 1;
    std::shared_ptr<const Lut> lutBefore, lutAfter; // before / after the colour correction
    float lutMix = 1;
    bool grade = false;
    float gain[3] = {1, 1, 1}, contrast = 1, saturation = 1;
    bool curves = false;
    uint8_t curveLut[3][256] = {};

    // Image: straight-alpha RGBA8888, w x h. Either owned (`pixels`) or a cache entry the renderer keeps until the next call
    // (`cached`, identified by cacheId + cacheVersion so the GPU side can keep its texture while it is unchanged).
    std::vector<uint32_t> pixels;
    const uint32_t* cached = nullptr;
    int cacheId = 0;
    uint64_t cacheVersion = 0;

    // Dip: mix `level` (0 black .. 1 white) over everything below by `amount`.
    float level = 0, amount = 0;
};

struct PreviewPlan {
    int w = 0, h = 0;
    bool linearBlend = false;
    std::vector<PlanLayer> layers; // bottom to top

    // True when drawing this on the graphics card should beat the CPU: several layers, colour work, keying, blend modes,
    // frame blending, stabilising, rotating, or pictures the CPU already had to process. A single plain clip is faster
    // on the CPU (nothing to upload or read back).
    bool heavy() const
    {
        int video = 0;
        for (const PlanLayer& L : layers) {
            if (L.kind == PlanLayer::Kind::Image && !L.pixels.empty())
                return true;
            if (L.kind != PlanLayer::Kind::Video)
                continue;
            ++video;
            if (L.b || L.hasStab || L.keyOn || L.lutBefore || L.lutAfter || L.grade || L.curves || L.turn != 0 || L.blend != BlendMode::Normal
                || L.opacity < 1.0f)
                return true;
        }
        return video >= 2;
    }
};

// Fast 8-bit RGBA renderer for the viewer.
class PreviewRenderer {
public:
    // `hardwareDecoding` decodes on the GPU and copies frames back. On fast CPUs this is
    // slower than CPU decoding (measured 86 vs 194 fps for 4K H.264), so it is opt-in.
    explicit PreviewRenderer(bool hardwareDecoding = false) : hardware_(hardwareDecoding) {}
    ~PreviewRenderer();
    PreviewRenderer(const PreviewRenderer&) = delete;
    PreviewRenderer& operator=(const PreviewRenderer&) = delete;

    // Proxies to read instead of the original files (asset id -> proxy file). Only the preview uses
    // them; the export renderer always reads the originals. Pass the same pointer to keep the
    // readers open; a different map reopens only the assets whose proxy changed.
    using ProxyMap = std::map<int, std::string>;
    void setProxies(std::shared_ptr<const ProxyMap> proxies);

    // Renders timeline frame `frame` scaled to w x h into an RGBA8888 buffer.
    void render(const Sequence& seq, int64_t frame, int w, int h, uint8_t* rgba, int stride);

    // The same frame as a list of layers for a GPU compositor (see PreviewPlan). Valid until the next call.
    void plan(const Sequence& seq, int64_t frame, int w, int h, PreviewPlan& out);

    // Draws one source frame of `asset` (at `seconds`) fitted into w x h, upright. Returns
    // false if the asset has no decodable picture.
    static bool renderAssetFrame(const MediaAsset& asset, double seconds, int w, int h, uint8_t* rgba, int stride);

private:
    void renderImpl(const Sequence& seq, int64_t frame, int w, int h, uint8_t* rgba, int stride);
    const std::vector<uint32_t>* titleLayer(const Clip& clip, int w, int h, double sx, double sy, double rel);
    const MediaAsset& sourceFor(const Clip& clip); // the clip's asset, or its proxy
    PreviewPlan* plan_ = nullptr; // set while plan() runs: layers are recorded instead of drawn
    uint64_t titleVersion_ = 0;

    VideoReaderPool readers_;
    StabilizerRuntime stab_;
    ReframeRuntime reframe_;
    std::shared_ptr<const ProxyMap> proxies_;
    std::map<int, std::shared_ptr<MediaAsset>> proxyAssets_; // by original asset id
    SwsContext* sws_ = nullptr;
    SwsContext* swsB_ = nullptr; // the second frame of a blend
    struct FlowCache {
        int64_t ptsA = -1, ptsB = -1;
        int w = 0, h = 0;
        FlowPair flow;
    };
    std::map<int, FlowCache> flows_;
    std::vector<uint32_t> rotated_, layer_, layerB_, layerUp_;
    bool hardware_ = false;
    struct TitleCache {
        std::shared_ptr<const TitleStyle> style;
        double scale = 1, posX = 0, posY = 0;
        int w = 0, h = 0;
        std::vector<uint32_t> rgba; // straight alpha RGBA8888
        uint64_t version = 0;       // changes whenever the picture is redrawn
    };
    std::map<int, TitleCache> titles_;
};

} // namespace cl
