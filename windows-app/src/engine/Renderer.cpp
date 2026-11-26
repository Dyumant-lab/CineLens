#include "Renderer.h"

#include "Curves.h"
#include "FFmpeg.h"
#include "HdrConvert.h"
#include "LinearLight.h"
#include "Parallel.h"
#include "Reframe.h"
#include "Stabilizer.h"
#include "Lut.h"
#include "Proxy.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <set>
#include <thread>

namespace cl {

Rect fitRect(int srcDisplayW, int srcH, int dstW, int dstH)
{
    if (srcDisplayW <= 0 || srcH <= 0)
        return {0, 0, dstW, dstH};
    const double scale = std::min(double(dstW) / srcDisplayW, double(dstH) / srcH);
    Rect r;
    r.w = std::clamp(int(std::lround(srcDisplayW * scale)), 1, dstW);
    r.h = std::clamp(int(std::lround(srcH * scale)), 1, dstH);
    r.x = (dstW - r.w) / 2;
    r.y = (dstH - r.h) / 2;
    return r;
}

Placement placeClip(const Clip& clip, int srcDisplayW, int srcDisplayH, int canvasW, int canvasH, double rel)
{
    Placement p;
    if (srcDisplayW <= 0 || srcDisplayH <= 0)
        return p;
    const double sx = double(canvasW) / srcDisplayW, sy = double(canvasH) / srcDisplayH;
    const double fit = (clip.fit == FitMode::Fill ? std::max(sx, sy) : std::min(sx, sy)) * clip.scale.at(rel);
    p.w = srcDisplayW * fit;
    p.h = srcDisplayH * fit;
    p.x = (canvasW - p.w) / 2 + clip.posX.at(rel);
    p.y = (canvasH - p.h) / 2 + clip.posY.at(rel);
    return p;
}

// The clip filling the frame with the subject (cx, cy: fractions of the picture) at the centre where the picture allows.
static Placement placeReframedClip(const Clip& clip, int srcW, int srcH, int canvasW, int canvasH, double cx, double cy, double rel)
{
    Placement p;
    if (srcW <= 0 || srcH <= 0)
        return p;
    const double fit = std::max(double(canvasW) / srcW, double(canvasH) / srcH) * clip.scale.at(rel); // always fills
    p.w = srcW * fit;
    p.h = srcH * fit;
    placeReframed(cx, cy, p.w, p.h, canvasW, canvasH, clip.posX.at(rel), clip.posY.at(rel), p.x, p.y);
    return p;
}

namespace {

TitleRasterizer& titleRasterizer()
{
    static TitleRasterizer r;
    return r;
}

int frameDisplayWidth(const AVFrame* f)
{
    const AVRational sar = f->sample_aspect_ratio;
    if (sar.num > 0 && sar.den > 0)
        return int(std::lround(double(f->width) * sar.num / sar.den));
    return f->width;
}

// Display size of a decoded frame once the asset's rotation is applied.
void displaySize(const AVFrame* f, int rotation, int& w, int& h)
{
    w = frameDisplayWidth(f);
    h = f->height;
    if (rotation == 90 || rotation == 270)
        std::swap(w, h);
}

const char* rotationFilter(int rotation)
{
    switch (rotation) {
    case 90: return "transpose=clock,";
    case 270: return "transpose=cclock,";
    case 180: return "hflip,vflip,";
    default: return "";
    }
}

// ---- blend maths (straight colour values, may exceed 0..1 in the float working space)

template <BlendMode M>
inline float blendChannel(float b, float s)
{
    if constexpr (M == BlendMode::Normal) return s;
    else if constexpr (M == BlendMode::Multiply) return b * s;
    else if constexpr (M == BlendMode::Screen) return b + s - b * s;
    else if constexpr (M == BlendMode::Overlay) return b <= 0.5f ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
    else if constexpr (M == BlendMode::SoftLight) {
        if (s <= 0.5f)
            return b - (1 - 2 * s) * b * (1 - b);
        const float d = b <= 0.25f ? ((16 * b - 12) * b + 4) * b : std::sqrt(std::max(b, 0.0f));
        return b + (2 * s - 1) * (d - b);
    }
    else if constexpr (M == BlendMode::Add) return b + s;
    else if constexpr (M == BlendMode::Darken) return std::min(b, s);
    else if constexpr (M == BlendMode::Lighten) return std::max(b, s);
    else return std::abs(b - s); // Difference
}

// One pixel: backdrop (b, ab) and source (s, as), W3C compositing with blending.
template <BlendMode M>
inline void blendPixel(float* bc[3], float* ba, const float sc[3], float as)
{
    if (!ba) { // opaque backdrop
        for (int c = 0; c < 3; ++c) {
            const float b = *bc[c];
            *bc[c] = b + (blendChannel<M>(b, sc[c]) - b) * as;
        }
        return;
    }
    const float ab = *ba;
    const float ao = as + ab * (1 - as);
    for (int c = 0; c < 3; ++c) {
        const float b = *bc[c];
        const float mixed = (1 - ab) * sc[c] + ab * blendChannel<M>(b, sc[c]);
        const float co = as * mixed + ab * (1 - as) * b;
        *bc[c] = ao > 0 ? co / ao : 0.0f;
    }
    *ba = ao;
}

template <BlendMode M>
void compositeFloatT(AVFrame* canvas, const AVFrame* layer, int x, int y, float opacity)
{
    const bool canvasAlpha = canvas->format == AV_PIX_FMT_GBRAPF32LE;
    const bool layerAlpha = layer->format == AV_PIX_FMT_GBRAPF32LE;
    const int y0 = std::max(0, -y), y1 = std::min(layer->height, canvas->height - y);
    const int x0 = std::max(0, -x), x1 = std::min(layer->width, canvas->width - x);
    if (x0 >= x1 || y0 >= y1)
        return;
    // Planes are G, B, R (, A).
    static const int order[3] = {2, 0, 1}; // R, G, B -> plane index
    for (int ly = y0; ly < y1; ++ly) {
        float* crow[4];
        const float* lrow[4];
        for (int p = 0; p < 4; ++p) {
            crow[p] = (p < 3 || canvasAlpha) ? reinterpret_cast<float*>(canvas->data[p] + size_t(y + ly) * canvas->linesize[p]) + x : nullptr;
            lrow[p] = (p < 3 || layerAlpha) ? reinterpret_cast<const float*>(layer->data[p] + size_t(ly) * layer->linesize[p]) : nullptr;
        }
        // Fast exact path: opaque Normal layer replaces the canvas row.
        if (M == BlendMode::Normal && opacity >= 1.0f && !layerAlpha) {
            for (int p = 0; p < 3; ++p)
                std::memcpy(crow[p] + x0, lrow[p] + x0, sizeof(float) * size_t(x1 - x0));
            if (canvasAlpha)
                std::fill(crow[3] + x0, crow[3] + x1, 1.0f);
            continue;
        }
        for (int lx = x0; lx < x1; ++lx) {
            const float as = (layerAlpha ? lrow[3][lx] : 1.0f) * opacity;
            if (as <= 0)
                continue;
            float* bc[3] = {crow[order[0]] + lx, crow[order[1]] + lx, crow[order[2]] + lx};
            const float sc[3] = {lrow[order[0]][lx], lrow[order[1]][lx], lrow[order[2]][lx]};
            blendPixel<M>(bc, canvasAlpha ? crow[3] + lx : nullptr, sc, as);
        }
    }
}

// The viewer's blend reads this (set at the start of every PreviewRenderer::render): mix in linear light.
thread_local bool tlLinearBlend = false;

template <BlendMode M>
void compositeRgba8T(uint8_t* dst, int dstStride, int dstW, int dstH, const uint8_t* layer, int layerStride, int layerW,
                     int layerH, int x, int y, float opacity)
{
    const int y0 = std::max(0, -y), y1 = std::min(layerH, dstH - y);
    const int x0 = std::max(0, -x), x1 = std::min(layerW, dstW - x);
    constexpr float k = 1.0f / 255.0f;
    const bool linearBlend = tlLinearBlend; // thread_local: the bands run on other threads
    parallelRows(y1 - y0, [&](int b0, int b1) {
    for (int ly = y0 + b0; ly < y0 + b1; ++ly) {
        uint8_t* d = dst + size_t(y + ly) * dstStride + size_t(x + x0) * 4;
        const uint8_t* s = layer + size_t(ly) * layerStride + size_t(x0) * 4;
        for (int lx = x0; lx < x1; ++lx, d += 4, s += 4) {
            const float as = s[3] * k * opacity;
            if (as <= 0)
                continue;
            if (linearBlend) {
                const float* lin = linearFrom8bit();
                for (int c = 0; c < 3; ++c) {
                    const float b = lin[d[c]], sv = lin[s[c]];
                    const float v = b + (blendChannel<M>(b, sv) - b) * as;
                    d[c] = uint8_t(std::clamp(linearToGamma(v) * 255.0f + 0.5f, 0.0f, 255.0f));
                }
                continue;
            }
            for (int c = 0; c < 3; ++c) {
                const float b = d[c] * k, sv = s[c] * k;
                const float v = b + (blendChannel<M>(b, sv) - b) * as;
                d[c] = uint8_t(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f));
            }
        }
    }
    });
}

// Scales a frame into an RGBA8888 region with the source colour matrix honoured.
// `fast` (bilinear) is for playback; thumbnails use accurate bicubic.
void scaleToRgba(SwsContext*& sws, const AVFrame* src, uint8_t* dst, int dstStride, int w, int h, bool fast)
{
    const int flags = fast ? SWS_BILINEAR : (SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT);
    sws = sws_getCachedContext(sws, src->width, src->height, AVPixelFormat(src->format), w, h, AV_PIX_FMT_RGBA, flags,
                               nullptr, nullptr, nullptr);
    if (!sws)
        return;
    int spc = src->colorspace;
    if (spc == AVCOL_SPC_UNSPECIFIED || spc == AVCOL_SPC_RESERVED)
        spc = looksHd(src->width, src->height) ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
    const int srcFull = (src->color_range == AVCOL_RANGE_JPEG || src->format == AV_PIX_FMT_YUVJ420P
                         || src->format == AV_PIX_FMT_YUVJ422P || src->format == AV_PIX_FMT_YUVJ444P) ? 1 : 0;
    sws_setColorspaceDetails(sws, sws_getCoefficients(spc), srcFull, sws_getCoefficients(SWS_CS_ITU709), 1, 0, 1 << 16,
                             1 << 16);
    uint8_t* dstData[4] = {dst, nullptr, nullptr, nullptr};
    int dstLines[4] = {dstStride, 0, 0, 0};
    sws_scale(sws, src->data, src->linesize, 0, src->height, dstData, dstLines);
}

// As scaleToRgba, then turned clockwise by `rotation` degrees. w x h is the final (upright) size.
void scaleRotated(SwsContext*& sws, const AVFrame* src, int rotation, uint8_t* dst, int dstStride, int w, int h,
                  bool fast, std::vector<uint32_t>& tmp)
{
    if (rotation == 0) {
        scaleToRgba(sws, src, dst, dstStride, w, h, fast);
        return;
    }
    const bool quarter = rotation == 90 || rotation == 270;
    const int sw = quarter ? h : w, sh = quarter ? w : h; // size before turning
    tmp.resize(size_t(sw) * size_t(sh));
    scaleToRgba(sws, src, reinterpret_cast<uint8_t*>(tmp.data()), sw * 4, sw, sh, fast);
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            uint32_t* row = reinterpret_cast<uint32_t*>(dst + size_t(y) * dstStride);
            for (int x = 0; x < w; ++x) {
                int sx, sy;
                if (rotation == 90) { sx = y; sy = sh - 1 - x; }
                else if (rotation == 270) { sx = sw - 1 - y; sy = x; }
                else { sx = sw - 1 - x; sy = sh - 1 - y; }
                row[x] = tmp[size_t(sy) * size_t(sw) + size_t(sx)];
            }
        }
    });
}

// Pixel formats and colour tags the GPU compositor converts itself (planar YUV, 8 or 10 bit, with a matrix it knows).
bool gpuFrameSupported(const AVFrame* f)
{
    if (!f || f->width < 2 || f->height < 2)
        return false;
    switch (AVPixelFormat(f->format)) {
    case AV_PIX_FMT_YUV420P: case AV_PIX_FMT_YUVJ420P: case AV_PIX_FMT_YUV422P: case AV_PIX_FMT_YUVJ422P:
    case AV_PIX_FMT_YUV444P: case AV_PIX_FMT_YUVJ444P: case AV_PIX_FMT_YUV420P10LE: case AV_PIX_FMT_YUV422P10LE:
    case AV_PIX_FMT_YUV444P10LE:
        break;
    default:
        return false;
    }
    switch (f->colorspace) {
    case AVCOL_SPC_UNSPECIFIED: case AVCOL_SPC_BT709: case AVCOL_SPC_SMPTE170M: case AVCOL_SPC_BT470BG: case AVCOL_SPC_BT2020_NCL:
        return true;
    default:
        return false;
    }
}

// Bilinear enlargement of an RGBA8888 picture (tightly packed), spread over the cores. 8.8 fixed point.
void upscaleRgba8(const uint8_t* src, int sw, int sh, uint8_t* dst, int dw, int dh)
{
    std::vector<int> xi(static_cast<size_t>(dw), 0), xf(static_cast<size_t>(dw), 0);
    for (int x = 0; x < dw; ++x) {
        const float fx = std::clamp((x + 0.5f) * float(sw) / float(dw) - 0.5f, 0.0f, float(sw - 1));
        xi[size_t(x)] = std::min(int(fx), std::max(0, sw - 2));
        xf[size_t(x)] = int((fx - float(xi[size_t(x)])) * 256.0f);
    }
    parallelRows(dh, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const float fy = std::clamp((y + 0.5f) * float(sh) / float(dh) - 0.5f, 0.0f, float(sh - 1));
            const int iy = std::min(int(fy), std::max(0, sh - 2));
            const int wy = int((fy - float(iy)) * 256.0f);
            const uint8_t* r0 = src + size_t(iy) * size_t(sw) * 4;
            const uint8_t* r1 = src + size_t(std::min(iy + 1, sh - 1)) * size_t(sw) * 4;
            uint8_t* out = dst + size_t(y) * size_t(dw) * 4;
            for (int x = 0; x < dw; ++x, out += 4) {
                const int i0 = xi[size_t(x)] * 4, i1 = std::min(xi[size_t(x)] + 1, sw - 1) * 4, wx = xf[size_t(x)];
                for (int c = 0; c < 4; ++c) {
                    const int top = r0[i0 + c] * (256 - wx) + r0[i1 + c] * wx;
                    const int bot = r1[i0 + c] * (256 - wx) + r1[i1 + c] * wx;
                    out[c] = uint8_t((top * (256 - wy) + bot * wy + 32768) >> 16);
                }
            }
        }
    });
}

// True for pictures with transparency (PNG with alpha, ProRes 4444...): they must be blended,
// never copied over what is below.
bool frameHasAlpha(const AVFrame* f)
{
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(f->format));
    return d && ((d->flags & AV_PIX_FMT_FLAG_ALPHA) || f->format == AV_PIX_FMT_PAL8);
}

// Colour correction. Gains for exposure and white balance are applied in linear light; with a
// gamma-encoded working space (about a 2.4 power) a linear gain g is a plain gain of g^(1/2.4).
struct GradeCoef {
    float gain[3];     // R, G, B
    float contrast;
    float saturation;
};

GradeCoef gradeCoef(const ColorGrade& g)
{
    const double e = std::pow(2.0, g.exposure);
    const double t = g.temperature / 100.0, n = g.tint / 100.0;
    const double lin[3] = {e * std::pow(2.0, 0.4 * t + 0.15 * n), e * std::pow(2.0, -0.3 * n),
                           e * std::pow(2.0, -0.4 * t + 0.15 * n)};
    GradeCoef c;
    for (int i = 0; i < 3; ++i)
        c.gain[i] = float(std::pow(lin[i], 1.0 / 2.4));
    c.contrast = float(std::max(0.0, 1.0 + g.contrast / 100.0));
    c.saturation = float(std::max(0.0, g.saturation / 100.0));
    return c;
}

inline void gradePixel(const GradeCoef& c, float& r, float& g, float& b)
{
    r = (r * c.gain[0] - 0.5f) * c.contrast + 0.5f;
    g = (g * c.gain[1] - 0.5f) * c.contrast + 0.5f;
    b = (b * c.gain[2] - 0.5f) * c.contrast + 0.5f;
    const float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    r = std::max(0.0f, y + (r - y) * c.saturation);
    g = std::max(0.0f, y + (g - y) * c.saturation);
    b = std::max(0.0f, y + (b - y) * c.saturation);
}

// In place on a gbrpf32le / gbrapf32le layer (planes G, B, R, A).
void applyGradeFloat(AVFrame* f, const ColorGrade& grade)
{
    const GradeCoef c = gradeCoef(grade);
    for (int y = 0; y < f->height; ++y) {
        float* g = reinterpret_cast<float*>(f->data[0] + size_t(y) * f->linesize[0]);
        float* b = reinterpret_cast<float*>(f->data[1] + size_t(y) * f->linesize[1]);
        float* r = reinterpret_cast<float*>(f->data[2] + size_t(y) * f->linesize[2]);
        for (int x = 0; x < f->width; ++x)
            gradePixel(c, r[x], g[x], b[x]);
    }
}

// In place on straight-alpha RGBA8888 (the viewer).
void applyGradeRgba8(uint8_t* px, int stride, int w, int h, const ColorGrade& grade)
{
    const GradeCoef c = gradeCoef(grade);
    constexpr float k = 1.0f / 255.0f;
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            uint8_t* p = px + size_t(y) * stride;
            for (int x = 0; x < w; ++x, p += 4) {
                float r = p[0] * k, g = p[1] * k, b = p[2] * k;
                gradePixel(c, r, g, b);
                p[0] = uint8_t(std::clamp(r * 255.0f + 0.5f, 0.0f, 255.0f));
                p[1] = uint8_t(std::clamp(g * 255.0f + 0.5f, 0.0f, 255.0f));
                p[2] = uint8_t(std::clamp(b * 255.0f + 0.5f, 0.0f, 255.0f));
            }
        }
    });
}

// LUT. Intensity mixes the result with the original colour.
void applyLutFloat(AVFrame* f, const Lut& lut, double intensity)
{
    const float mix = float(std::clamp(intensity / 100.0, 0.0, 1.0));
    for (int y = 0; y < f->height; ++y) {
        float* g = reinterpret_cast<float*>(f->data[0] + size_t(y) * f->linesize[0]);
        float* b = reinterpret_cast<float*>(f->data[1] + size_t(y) * f->linesize[1]);
        float* r = reinterpret_cast<float*>(f->data[2] + size_t(y) * f->linesize[2]);
        for (int x = 0; x < f->width; ++x) {
            float lr = r[x], lg = g[x], lb = b[x];
            lut.apply(lr, lg, lb);
            r[x] += (lr - r[x]) * mix;
            g[x] += (lg - g[x]) * mix;
            b[x] += (lb - b[x]) * mix;
        }
    }
}

void applyLutRgba8(uint8_t* px, int stride, int w, int h, const Lut& lut, double intensity)
{
    const float mix = float(std::clamp(intensity / 100.0, 0.0, 1.0));
    constexpr float k = 1.0f / 255.0f;
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            uint8_t* p = px + size_t(y) * stride;
            for (int x = 0; x < w; ++x, p += 4) {
                const float r = p[0] * k, g = p[1] * k, b = p[2] * k;
                float lr = r, lg = g, lb = b;
                lut.apply(lr, lg, lb);
                p[0] = uint8_t(std::clamp((r + (lr - r) * mix) * 255.0f + 0.5f, 0.0f, 255.0f));
                p[1] = uint8_t(std::clamp((g + (lg - g) * mix) * 255.0f + 0.5f, 0.0f, 255.0f));
                p[2] = uint8_t(std::clamp((b + (lb - b) * mix) * 255.0f + 0.5f, 0.0f, 255.0f));
            }
        }
    });
}

// Curves: the red / green / blue curves first, then the master curve, all through 4097-entry tables.
struct CurveTables {
    std::vector<float> master, red, green, blue;
    explicit CurveTables(const CurveSet& s)
        : master(buildCurveTable(s.master)), red(buildCurveTable(s.red)), green(buildCurveTable(s.green)), blue(buildCurveTable(s.blue))
    {
    }
};

void applyCurvesFloat(AVFrame* f, const CurveSet& set)
{
    const CurveTables t(set);
    for (int y = 0; y < f->height; ++y) {
        float* g = reinterpret_cast<float*>(f->data[0] + size_t(y) * f->linesize[0]);
        float* b = reinterpret_cast<float*>(f->data[1] + size_t(y) * f->linesize[1]);
        float* r = reinterpret_cast<float*>(f->data[2] + size_t(y) * f->linesize[2]);
        for (int x = 0; x < f->width; ++x) {
            r[x] = lookupCurve(t.master, lookupCurve(t.red, r[x]));
            g[x] = lookupCurve(t.master, lookupCurve(t.green, g[x]));
            b[x] = lookupCurve(t.master, lookupCurve(t.blue, b[x]));
        }
    }
}

void buildCurveLut8(const CurveSet& set, uint8_t lut[3][256])
{
    const CurveTables t(set);
    for (int i = 0; i < 256; ++i) {
        const float v = float(i) / 255.0f;
        const std::vector<float>* ch[3] = {&t.red, &t.green, &t.blue};
        for (int c = 0; c < 3; ++c)
            lut[c][i] = uint8_t(std::clamp(lookupCurve(t.master, lookupCurve(*ch[c], v)) * 255.0f + 0.5f, 0.0f, 255.0f));
    }
}

void applyCurvesRgba8(uint8_t* px, int stride, int w, int h, const CurveSet& set)
{
    uint8_t lut[3][256];
    buildCurveLut8(set, lut);
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            uint8_t* p = px + size_t(y) * stride;
            for (int x = 0; x < w; ++x, p += 4) {
                p[0] = lut[0][p[0]];
                p[1] = lut[1][p[1]];
                p[2] = lut[2][p[2]];
            }
        }
    });
}

// The clip's LUT if it should be applied at this point of the chain (and the file can be read).
std::shared_ptr<const Lut> lutFor(const Clip& clip, bool afterGrade)
{
    if (!clip.lut.active() || clip.lut.afterGrade != afterGrade)
        return nullptr;
    std::string ignored;
    return loadLut(clip.lut.path, ignored);
}

// Chroma key. Distance is measured in the Cb/Cr plane (Rec.709), so brightness changes of the
// backdrop, such as folds and shadows on a green screen, matter little.
struct KeyCoef {
    float cb0, cr0, similarity, smoothness, spill;
    int dominant; // key colour's strongest channel (0 R, 1 G, 2 B), whose excess is removed as spill
};

KeyCoef keyCoef(const ChromaKey& k)
{
    const float r = float((k.color >> 16) & 0xFF) / 255.0f, g = float((k.color >> 8) & 0xFF) / 255.0f,
                b = float(k.color & 0xFF) / 255.0f;
    const float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    KeyCoef c;
    c.cb0 = (b - y) / 1.8556f;
    c.cr0 = (r - y) / 1.5748f;
    c.similarity = float(k.similarity / 100.0 * 0.5);
    c.smoothness = std::max(1e-4f, float(k.smoothness / 100.0 * 0.5));
    c.spill = float(k.spill / 100.0);
    c.dominant = (r >= g && r >= b) ? 0 : (g >= b ? 1 : 2);
    return c;
}

// Alpha (0 = background) for one pixel, and spill removal on its colour.
inline float keyPixel(const KeyCoef& c, float& r, float& g, float& b)
{
    const float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    const float cb = (b - y) / 1.8556f - c.cb0, cr = (r - y) / 1.5748f - c.cr0;
    const float d = std::sqrt(cb * cb + cr * cr);
    float a = std::clamp((d - c.similarity) / c.smoothness, 0.0f, 1.0f);
    a = a * a * (3.0f - 2.0f * a); // smooth edge
    if (c.spill > 0 && a > 0) {
        float* ch[3] = {&r, &g, &b};
        float& dom = *ch[c.dominant];
        const float o1 = *ch[(c.dominant + 1) % 3], o2 = *ch[(c.dominant + 2) % 3];
        dom -= c.spill * std::max(0.0f, dom - std::max(o1, o2));
    }
    return a;
}

// Adds the key's transparency to a float layer. Returns `layer` itself when it already has an alpha
// plane (changed in place), otherwise a new gbrapf32le frame the caller must free.
AVFrame* applyKeyFloat(AVFrame* layer, const ChromaKey& key)
{
    const KeyCoef c = keyCoef(key);
    const bool hadAlpha = layer->format == AV_PIX_FMT_GBRAPF32LE;
    AVFrame* out = layer;
    if (!hadAlpha) {
        out = av_frame_alloc();
        out->format = AV_PIX_FMT_GBRAPF32LE;
        out->width = layer->width;
        out->height = layer->height;
        if (av_frame_get_buffer(out, 64) < 0) {
            av_frame_free(&out);
            return layer;
        }
    }
    for (int y = 0; y < layer->height; ++y) {
        auto row = [&](AVFrame* f, int plane) { return reinterpret_cast<float*>(f->data[plane] + size_t(y) * f->linesize[plane]); };
        const float *sg = row(layer, 0), *sb = row(layer, 1), *sr = row(layer, 2);
        float *g = row(out, 0), *b = row(out, 1), *r = row(out, 2), *a = row(out, 3);
        for (int x = 0; x < layer->width; ++x) {
            float pr = sr[x], pg = sg[x], pb = sb[x];
            const float ka = keyPixel(c, pr, pg, pb);
            r[x] = pr;
            g[x] = pg;
            b[x] = pb;
            a[x] = hadAlpha ? a[x] * ka : ka;
        }
    }
    return out;
}

// In place on straight-alpha RGBA8888 (the viewer).
void applyKeyRgba8(uint8_t* px, int stride, int w, int h, const ChromaKey& key)
{
    const KeyCoef c = keyCoef(key);
    constexpr float k = 1.0f / 255.0f;
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            uint8_t* p = px + size_t(y) * stride;
            for (int x = 0; x < w; ++x, p += 4) {
                float r = p[0] * k, g = p[1] * k, b = p[2] * k;
                const float a = keyPixel(c, r, g, b);
                p[0] = uint8_t(std::clamp(r * 255.0f + 0.5f, 0.0f, 255.0f));
                p[1] = uint8_t(std::clamp(g * 255.0f + 0.5f, 0.0f, 255.0f));
                p[2] = uint8_t(std::clamp(b * 255.0f + 0.5f, 0.0f, 255.0f));
                p[3] = uint8_t(std::clamp(p[3] * a + 0.5f, 0.0f, 255.0f));
            }
        }
    });
}

void fillBlack(uint8_t* rgba, int stride, int w, int h)
{
    for (int y = 0; y < h; ++y) {
        uint32_t* row = reinterpret_cast<uint32_t*>(rgba + size_t(y) * stride);
        std::fill(row, row + w, 0xFF000000u); // RGBA8888 little-endian: A in the top byte
    }
}

// ---- transitions: partial (wipe) compositing and solid colour dips

// Composites only the columns of the layer that fall in canvas columns [rx0, rx1).
void compositeFloatRevealed(AVFrame* canvas, const AVFrame* layer, int x, int y, double opacity, BlendMode mode, int rx0,
                            int rx1)
{
    const int a = std::max(x, rx0), b = std::min(x + layer->width, rx1);
    if (a >= b)
        return;
    if (a == x && b == x + layer->width) {
        compositeFloat(canvas, layer, x, y, opacity, mode);
        return;
    }
    AVFrame view = *layer; // a read-only window onto the same pixels; never freed
    for (int p = 0; p < 4; ++p)
        if (layer->data[p])
            view.data[p] = layer->data[p] + size_t(a - x) * sizeof(float);
    view.width = b - a;
    compositeFloat(canvas, &view, a, y, opacity, mode);
}

void compositeRgba8Revealed(uint8_t* dst, int dstStride, int dstW, int dstH, const uint8_t* layer, int layerStride,
                            int layerW, int layerH, int x, int y, double opacity, BlendMode mode, int rx0, int rx1)
{
    const int a = std::max(x, rx0), b = std::min(x + layerW, rx1);
    if (a >= b)
        return;
    compositeRgba8(dst, dstStride, dstW, dstH, layer + size_t(a - x) * 4, layerStride, b - a, layerH, a, y, opacity, mode);
}

// ---- rotation of a layer about its centre (Motion > Rotation): the layer grows to the box that holds the turned
// picture, edges are anti-aliased by coverage, the picture is resampled bicubic (float) / bilinear (viewer).
struct RotatedBox {
    int w = 0, h = 0; // size of the box
    int ox = 0, oy = 0; // where its top-left sits relative to the top-left of the unturned layer
};

RotatedBox rotatedBox(int w, int h, double radians)
{
    const double c = std::abs(std::cos(radians)), s = std::abs(std::sin(radians));
    RotatedBox b;
    b.w = int(std::ceil(w * c + h * s)) + 2;
    b.h = int(std::ceil(w * s + h * c)) + 2;
    b.ox = int(std::floor(w / 2.0 - b.w / 2.0));
    b.oy = int(std::floor(h / 2.0 - b.h / 2.0));
    return b;
}

inline float cubicSample(const float* plane, int stride, int w, int h, float x, float y)
{
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    const float fx = x - float(ix), fy = y - float(iy);
    auto cubic = [](float t, float p0, float p1, float p2, float p3) {
        return p1 + 0.5f * t * (p2 - p0 + t * (2 * p0 - 5 * p1 + 4 * p2 - p3 + t * (3 * (p1 - p2) + p3 - p0)));
    };
    float col[4];
    for (int j = 0; j < 4; ++j) {
        const float* r = plane + size_t(std::clamp(iy - 1 + j, 0, h - 1)) * stride;
        col[j] = cubic(fx, r[std::clamp(ix - 1, 0, w - 1)], r[std::clamp(ix, 0, w - 1)], r[std::clamp(ix + 1, 0, w - 1)], r[std::clamp(ix + 2, 0, w - 1)]);
    }
    return cubic(fy, col[0], col[1], col[2], col[3]);
}

void parallelBands(int height, const std::function<void(int, int)>& body)
{
    parallelRows(height, body);
}

// A new gbrapf32le frame holding `src` turned clockwise by `degrees`; `box` says where it goes. Caller frees it.
AVFrame* rotateLayerFloat(const AVFrame* src, double degrees, RotatedBox& box)
{
    const double radians = degrees * 3.14159265358979323846 / 180.0, c = std::cos(radians), s = std::sin(radians);
    const int w = src->width, h = src->height;
    box = rotatedBox(w, h, radians);
    AVFrame* out = av_frame_alloc();
    out->format = AV_PIX_FMT_GBRAPF32LE;
    out->width = box.w;
    out->height = box.h;
    if (av_frame_get_buffer(out, 64) < 0) {
        av_frame_free(&out);
        return nullptr;
    }
    const bool srcAlpha = src->format == AV_PIX_FMT_GBRAPF32LE;
    parallelBands(box.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            float* row[4];
            for (int p = 0; p < 4; ++p)
                row[p] = reinterpret_cast<float*>(out->data[p] + size_t(y) * out->linesize[p]);
            for (int x = 0; x < box.w; ++x) {
                const double u = box.ox + x + 0.5 - 0.5 * w, v = box.oy + y + 0.5 - 0.5 * h; // from the centre of the layer
                const double px = c * u + s * v, py = -s * u + c * v;                          // the same point before the turn
                const float coverage = float(std::clamp(std::min(0.5 * w - std::abs(px), 0.5 * h - std::abs(py)) + 0.5, 0.0, 1.0));
                const float sx = float(px + 0.5 * w - 0.5), sy = float(py + 0.5 * h - 0.5);
                for (int p = 0; p < 3; ++p)
                    row[p][x] = coverage > 0 ? cubicSample(reinterpret_cast<const float*>(src->data[p]), src->linesize[p] / int(sizeof(float)), w, h, sx, sy) : 0.0f;
                float alpha = coverage;
                if (srcAlpha && coverage > 0)
                    alpha *= std::clamp(cubicSample(reinterpret_cast<const float*>(src->data[3]), src->linesize[3] / int(sizeof(float)), w, h, sx, sy), 0.0f, 1.0f);
                row[3][x] = alpha;
            }
        }
    });
    return out;
}

// The same on straight-alpha RGBA8888 (bilinear).
void rotateLayerRgba8(const uint8_t* src, int stride, int w, int h, double degrees, std::vector<uint32_t>& out, RotatedBox& box)
{
    const double radians = degrees * 3.14159265358979323846 / 180.0, c = std::cos(radians), s = std::sin(radians);
    box = rotatedBox(w, h, radians);
    out.assign(size_t(box.w) * size_t(box.h), 0u);
    parallelBands(box.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            uint8_t* row = reinterpret_cast<uint8_t*>(out.data()) + size_t(y) * size_t(box.w) * 4;
            for (int x = 0; x < box.w; ++x) {
                const double u = box.ox + x + 0.5 - 0.5 * w, v = box.oy + y + 0.5 - 0.5 * h;
                const double px = c * u + s * v, py = -s * u + c * v;
                const float coverage = float(std::clamp(std::min(0.5 * w - std::abs(px), 0.5 * h - std::abs(py)) + 0.5, 0.0, 1.0));
                if (coverage <= 0)
                    continue;
                const float sx = std::clamp(float(px + 0.5 * w - 0.5), 0.0f, float(w - 1)), sy = std::clamp(float(py + 0.5 * h - 0.5), 0.0f, float(h - 1));
                const int x0 = std::min(int(sx), std::max(0, w - 2)), y0i = std::min(int(sy), std::max(0, h - 2));
                const float fx = sx - float(x0), fy = sy - float(y0i);
                const int dx = w > 1 ? 4 : 0, dy = h > 1 ? stride : 0;
                const uint8_t* p = src + size_t(y0i) * stride + size_t(x0) * 4;
                for (int ch = 0; ch < 4; ++ch) {
                    float value = (p[ch] * (1 - fx) + p[ch + dx] * fx) * (1 - fy) + (p[ch + dy] * (1 - fx) + p[ch + dy + dx] * fx) * fy;
                    if (ch == 3)
                        value *= coverage;
                    row[x * 4 + ch] = uint8_t(std::clamp(value + 0.5f, 0.0f, 255.0f));
                }
            }
        }
    });
}

// A decoded frame kept for as long as needed (the readers reuse their buffers).
struct FrameHold {
    AVFrame* f = nullptr;
    FrameHold() = default;
    explicit FrameHold(const AVFrame* src) : f(src ? av_frame_clone(src) : nullptr) {}
    FrameHold(FrameHold&& o) noexcept : f(o.f) { o.f = nullptr; }
    FrameHold& operator=(FrameHold&& o) noexcept
    {
        std::swap(f, o.f);
        return *this;
    }
    FrameHold(const FrameHold&) = delete;
    FrameHold& operator=(const FrameHold&) = delete;
    ~FrameHold() { av_frame_free(&f); }
};

// Frame blending: the source frames either side of source time `t` and how far between them it is (0..1). When the time
// sits on a frame (or blending is off) `b` stays empty and `a` is the frame to use.
struct BlendFrames {
    FrameHold a, b;
    double weight = 0;
};

BlendFrames blendFramesAt(VideoReader& reader, const MediaAsset& asset, bool blend, double t)
{
    BlendFrames out;
    const double fps = asset.frameRate.toDouble();
    const double pos = t * fps, k = std::floor(pos + 1e-4), w = pos - k;
    if (blend && !asset.isStill && fps > 0 && w > 0.02 && w < 0.98) {
        out.a = FrameHold(reader.frameAt(k / fps));
        if (out.a.f) {
            FrameHold next(reader.frameAt((k + 1) / fps));
            if (next.f && next.f->pts != out.a.f->pts) {
                out.b = std::move(next);
                out.weight = w;
            }
        }
        if (out.a.f)
            return out;
    }
    out.a = FrameHold(reader.frameAt(t));
    return out;
}

// dst = dst * (1 - w) + other * w, on float planes (all of them, alpha included); in light when asked.
void mixFloatFrames(AVFrame* dst, const AVFrame* other, double w, bool inLight)
{
    const int planes = dst->format == AV_PIX_FMT_GBRAPF32LE ? 4 : 3;
    const float fw = float(w);
    for (int p = 0; p < planes; ++p)
        for (int y = 0; y < dst->height; ++y) {
            float* d = reinterpret_cast<float*>(dst->data[p] + size_t(y) * dst->linesize[p]);
            const float* o = reinterpret_cast<const float*>(other->data[p] + size_t(y) * other->linesize[p]);
            if (inLight && p < 3)
                for (int x = 0; x < dst->width; ++x)
                    d[x] = linearToGamma(gammaToLinear(d[x]) * (1 - fw) + gammaToLinear(o[x]) * fw);
            else
                for (int x = 0; x < dst->width; ++x)
                    d[x] += (o[x] - d[x]) * fw;
        }
}

// The same on RGBA8888 (the viewer).
void mixRgba8(uint8_t* dst, const uint8_t* other, int pixels, double w, bool inLight)
{
    const float fw = float(w);
    const float* lin = linearFrom8bit();
    parallelRange(pixels, 16384, [&](int i0, int i1) {
        uint8_t* d = dst + size_t(i0) * 4;
        const uint8_t* o = other + size_t(i0) * 4;
        for (int i = i0; i < i1; ++i, d += 4, o += 4) {
            for (int c = 0; c < 3; ++c) {
                if (inLight)
                    d[c] = uint8_t(std::clamp(linearToGamma(lin[d[c]] * (1 - fw) + lin[o[c]] * fw) * 255.0f + 0.5f, 0.0f, 255.0f));
                else
                    d[c] = uint8_t(std::clamp(d[c] + (o[c] - d[c]) * fw + 0.5f, 0.0f, 255.0f));
            }
            d[3] = uint8_t(std::clamp(d[3] + (o[3] - d[3]) * fw + 0.5f, 0.0f, 255.0f));
        }
    });
}

// Mixes a flat grey level (0 black, 1 white) over the whole canvas.
void overlayFloat(AVFrame* canvas, float level, float amount)
{
    if (amount <= 0)
        return;
    const bool alpha = canvas->format == AV_PIX_FMT_GBRAPF32LE;
    for (int y = 0; y < canvas->height; ++y) {
        float* c[4] = {};
        for (int p = 0; p < (alpha ? 4 : 3); ++p)
            c[p] = reinterpret_cast<float*>(canvas->data[p] + size_t(y) * canvas->linesize[p]);
        for (int x = 0; x < canvas->width; ++x) {
            if (!alpha) {
                for (int p = 0; p < 3; ++p)
                    c[p][x] += (level - c[p][x]) * amount;
                continue;
            }
            const float ab = c[3][x], ao = amount + ab * (1 - amount);
            for (int p = 0; p < 3; ++p)
                c[p][x] = (amount * level + ab * (1 - amount) * c[p][x]) / ao;
            c[3][x] = ao;
        }
    }
}

void overlayRgba8(uint8_t* rgba, int stride, int w, int h, float level, float amount)
{
    if (amount <= 0)
        return;
    const float target = level * 255.0f;
    const float* lin = linearFrom8bit();
    const bool linearBlend = tlLinearBlend;
    parallelRows(h, [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y) {
        uint8_t* row = rgba + size_t(y) * stride;
        for (int x = 0; x < w; ++x, row += 4)
            for (int c = 0; c < 3; ++c) {
                if (linearBlend) {
                    const float v = lin[row[c]] + (level - lin[row[c]]) * amount; // mix the light, not the numbers
                    row[c] = uint8_t(std::clamp(linearToGamma(v) * 255.0f + 0.5f, 0.0f, 255.0f));
                } else {
                    row[c] = uint8_t(std::clamp(row[c] + (target - row[c]) * amount + 0.5f, 0.0f, 255.0f));
                }
            }
    }
    });
}

// Draws the two clips of a transition. `draw(clip, opacityFactor, x0, x1)` paints a clip into the
// canvas columns [x0, x1); `dip(level, amount)` mixes black or white over everything so far.
template <typename Draw, typename Dip>
void drawTransition(const Track::ActiveTransition& t, int canvasW, Draw&& draw, Dip&& dip)
{
    const double p = t.progress;
    switch (t.type) {
    case TransitionType::DipToBlack:
    case TransitionType::DipToWhite: {
        const float level = t.type == TransitionType::DipToWhite ? 1.0f : 0.0f;
        if (p < 0.5) {
            draw(*t.from, 1.0, 0, canvasW);
            dip(level, float(2 * p));
        } else {
            draw(*t.to, 1.0, 0, canvasW);
            dip(level, float(2 - 2 * p));
        }
        break;
    }
    case TransitionType::WipeRight: {
        const int edge = int(std::lround(p * canvasW));
        draw(*t.from, 1.0, 0, canvasW);
        draw(*t.to, 1.0, 0, edge);
        break;
    }
    case TransitionType::WipeLeft: {
        const int edge = int(std::lround(p * canvasW));
        draw(*t.from, 1.0, 0, canvasW);
        draw(*t.to, 1.0, canvasW - edge, canvasW);
        break;
    }
    default: // cross dissolve: the old picture stays, the new one fades in over it
        draw(*t.from, 1.0, 0, canvasW);
        draw(*t.to, p, 0, canvasW);
        break;
    }
}

} // namespace

void FrameDeleter::operator()(AVFrame* f) const
{
    av_frame_free(&f);
}

void setTitleRasterizer(TitleRasterizer rasterizer)
{
    titleRasterizer() = std::move(rasterizer);
}

void compositeFloat(AVFrame* canvas, const AVFrame* layer, int x, int y, double opacity, BlendMode mode)
{
    const float o = float(std::clamp(opacity, 0.0, 1.0));
    switch (mode) {
    case BlendMode::Normal: compositeFloatT<BlendMode::Normal>(canvas, layer, x, y, o); break;
    case BlendMode::Multiply: compositeFloatT<BlendMode::Multiply>(canvas, layer, x, y, o); break;
    case BlendMode::Screen: compositeFloatT<BlendMode::Screen>(canvas, layer, x, y, o); break;
    case BlendMode::Overlay: compositeFloatT<BlendMode::Overlay>(canvas, layer, x, y, o); break;
    case BlendMode::SoftLight: compositeFloatT<BlendMode::SoftLight>(canvas, layer, x, y, o); break;
    case BlendMode::Add: compositeFloatT<BlendMode::Add>(canvas, layer, x, y, o); break;
    case BlendMode::Darken: compositeFloatT<BlendMode::Darken>(canvas, layer, x, y, o); break;
    case BlendMode::Lighten: compositeFloatT<BlendMode::Lighten>(canvas, layer, x, y, o); break;
    case BlendMode::Difference: compositeFloatT<BlendMode::Difference>(canvas, layer, x, y, o); break;
    }
}

void compositeRgba8(uint8_t* dst, int dstStride, int dstW, int dstH, const uint8_t* layer, int layerStride, int layerW,
                    int layerH, int x, int y, double opacity, BlendMode mode)
{
    const float o = float(std::clamp(opacity, 0.0, 1.0));
#define CL_RGBA8(M) compositeRgba8T<M>(dst, dstStride, dstW, dstH, layer, layerStride, layerW, layerH, x, y, o)
    switch (mode) {
    case BlendMode::Normal: CL_RGBA8(BlendMode::Normal); break;
    case BlendMode::Multiply: CL_RGBA8(BlendMode::Multiply); break;
    case BlendMode::Screen: CL_RGBA8(BlendMode::Screen); break;
    case BlendMode::Overlay: CL_RGBA8(BlendMode::Overlay); break;
    case BlendMode::SoftLight: CL_RGBA8(BlendMode::SoftLight); break;
    case BlendMode::Add: CL_RGBA8(BlendMode::Add); break;
    case BlendMode::Darken: CL_RGBA8(BlendMode::Darken); break;
    case BlendMode::Lighten: CL_RGBA8(BlendMode::Lighten); break;
    case BlendMode::Difference: CL_RGBA8(BlendMode::Difference); break;
    }
#undef CL_RGBA8
}

// ---------------------------------------------------------------- FrameRenderer

FrameRenderer::FrameRenderer() = default;

FrameRenderer::~FrameRenderer()
{
    for (auto& [id, t] : titles_)
        av_frame_free(&t.frame);
}

const AVFrame* FrameRenderer::titleLayer(const Clip& clip, int w, int h, double rel)
{
    TitleCache& t = titles_[clip.id];
    const double scale = clip.scale.at(rel), posX = clip.posX.at(rel), posY = clip.posY.at(rel);
    if (t.frame && t.style == clip.title && t.scale == scale && t.posX == posX && t.posY == posY && t.w == w && t.h == h)
        return t.frame;
    av_frame_free(&t.frame);
    std::vector<uint16_t> px;
    if (!titleRasterizer() || !titleRasterizer()(*clip.title, w, h, scale, posX, posY, px)
        || px.size() < size_t(w) * size_t(h) * 4)
        return nullptr;
    AVFrame* f = av_frame_alloc();
    f->format = AV_PIX_FMT_GBRAPF32LE;
    f->width = w;
    f->height = h;
    if (av_frame_get_buffer(f, 64) < 0) {
        av_frame_free(&f);
        return nullptr;
    }
    // Premultiplied 16-bit RGBA -> straight-alpha float planes (G, B, R, A).
    for (int y = 0; y < h; ++y) {
        float* g = reinterpret_cast<float*>(f->data[0] + size_t(y) * f->linesize[0]);
        float* b = reinterpret_cast<float*>(f->data[1] + size_t(y) * f->linesize[1]);
        float* r = reinterpret_cast<float*>(f->data[2] + size_t(y) * f->linesize[2]);
        float* a = reinterpret_cast<float*>(f->data[3] + size_t(y) * f->linesize[3]);
        const uint16_t* s = px.data() + size_t(y) * size_t(w) * 4;
        for (int x = 0; x < w; ++x, s += 4) {
            const float alpha = s[3] / 65535.0f;
            const float k = alpha > 0 ? 1.0f / (65535.0f * alpha) : 0.0f;
            r[x] = s[0] * k;
            g[x] = s[1] * k;
            b[x] = s[2] * k;
            a[x] = alpha;
        }
    }
    t = {clip.title, scale, posX, posY, w, h, f};
    return f;
}

AVFrame* FrameRenderer::render(const Sequence& seq, int64_t frameIndex, bool alpha, std::string& error)
{
    AVFrame* canvas = av_frame_alloc();
    canvas->format = alpha ? AV_PIX_FMT_GBRAPF32LE : AV_PIX_FMT_GBRPF32LE;
    canvas->width = seq.width;
    canvas->height = seq.height;
    if (av_frame_get_buffer(canvas, 64) < 0) {
        av_frame_free(&canvas);
        error = "out of memory";
        return nullptr;
    }
    canvas->color_primaries = AVCOL_PRI_BT709;
    canvas->color_trc = AVCOL_TRC_BT709;
    canvas->colorspace = AVCOL_SPC_RGB;
    canvas->color_range = AVCOL_RANGE_JPEG;
    canvas->sample_aspect_ratio = {1, 1};

    // Black, and fully transparent when there is an alpha plane.
    const int planes = alpha ? 4 : 3;
    for (int p = 0; p < planes; ++p)
        for (int y = 0; y < seq.height; ++y) {
            float* row = reinterpret_cast<float*>(canvas->data[p] + size_t(y) * canvas->linesize[p]);
            std::fill(row, row + seq.width, 0.0f);
        }

    // V1 first, so higher tracks land on top.
    bool failed = false;
    const bool linear = seq.linearBlend; // layers are converted to light before they are mixed, the canvas back at the end
    auto drawClip = [&](const Clip& clip, double factor, int rx0, int rx1) {
        if (failed || rx0 >= rx1)
            return;
        const double opacity = std::clamp(clip.opacity.at(double(frameIndex - clip.start)), 0.0, 1.0) * factor;
        if (opacity <= 0)
            return;
        if (clip.title) {
            if (const AVFrame* layer = titleLayer(clip, seq.width, seq.height, double(frameIndex - clip.start))) {
                if (linear) { // the title is cached: work on a copy
                    AVFrame* copy = av_frame_alloc();
                    copy->format = layer->format;
                    copy->width = layer->width;
                    copy->height = layer->height;
                    if (av_frame_get_buffer(copy, 32) >= 0 && av_frame_copy(copy, layer) >= 0) {
                        planesToLinear(copy);
                        compositeFloatRevealed(canvas, copy, 0, 0, opacity, clip.blend, rx0, rx1);
                    }
                    av_frame_free(&copy);
                } else {
                    compositeFloatRevealed(canvas, layer, 0, 0, opacity, clip.blend, rx0, rx1);
                }
            }
            return;
        }
        VideoReader* reader = readers_.get(*clip.asset);
        if (!reader)
            return;
        BlendFrames frames = blendFramesAt(*reader, *clip.asset, clip.frameMode != FrameMode::Sample, clip.sourceTimeAt(frameIndex, seq.fps));
        const AVFrame* src = frames.a.f;
        if (!src)
            return;

        const int rotation = clip.asset->rotation;
        int dispW, dispH;
        displaySize(src, rotation, dispW, dispH);
        const double rel = double(frameIndex - clip.start);
        Placement pl = placeClip(clip, dispW, dispH, seq.width, seq.height, rel);
        {
            double rcx = 0.5, rcy = 0.5;
            if (reframe_.lookup(clip, frameIndex, seq.fps, rcx, rcy))
                pl = placeReframedClip(clip, dispW, dispH, seq.width, seq.height, rcx, rcy, rel);
        }
        int lx = int(std::lround(pl.x)), ly = int(std::lround(pl.y));
        int lw = std::max(1, int(std::lround(pl.w))), lh = std::max(1, int(std::lround(pl.h)));
        const int vx0 = std::max(0, lx), vy0 = std::max(0, ly);
        const int vx1 = std::min(seq.width, lx + lw), vy1 = std::min(seq.height, ly + lh);
        if (vx0 >= vx1 || vy0 >= vy1)
            return; // entirely off screen

        // A layer larger than the frame: process only the visible part of the source.
        std::string prefix = rotationFilter(rotation);
        double stabZoom = 1.0;
        const StabTransform* stabT = stab_.lookup(clip, frameIndex, seq.fps, stabZoom);
        // (a stabilised layer is processed whole: the correction is relative to the centre of the picture)
        const double turn = clip.rotation.at(rel);
        const bool rotating = std::abs(turn) > 1e-4;
        if (!stabT && !rotating && (lw > seq.width || lh > seq.height)) {
            const bool quarter = rotation == 90 || rotation == 270;
            const int pixW = quarter ? src->height : src->width, pixH = quarter ? src->width : src->height;
            const double sx = double(pixW) / lw, sy = double(pixH) / lh; // source pixels per layer pixel
            auto evenDown = [](double v, int max) { return std::clamp(int(std::floor(v / 2)) * 2, 0, max); };
            auto evenUp = [](double v, int max) { return std::clamp(int(std::ceil(v / 2)) * 2, 0, max); };
            const int cx0 = evenDown((vx0 - lx) * sx - 4, pixW), cy0 = evenDown((vy0 - ly) * sy - 4, pixH);
            const int cx1 = evenUp((vx1 - lx) * sx + 4, pixW), cy1 = evenUp((vy1 - ly) * sy + 4, pixH);
            char crop[96];
            std::snprintf(crop, sizeof crop, "crop=%d:%d:%d:%d:exact=1,", cx1 - cx0, cy1 - cy0, cx0, cy0);
            prefix += crop;
            lx += int(std::lround(cx0 / sx));
            ly += int(std::lround(cy0 / sy));
            lw = std::max(1, int(std::lround((cx1 - cx0) / sx)));
            lh = std::max(1, int(std::lround((cy1 - cy0) / sy)));
        }

        auto& graph = graphs_[clip.id];
        if (!graph)
            graph = std::make_unique<FilterGraph>();
        AVFrame* working = graph->run(src, prefix + sourceToWorkingFilter(src, lw, lh, true, clip.asset->isStill), error);
        if (!working) {
            failed = true;
            return;
        }
        if (const HdrToSdr* hdr = hdrConverterFor(src, hdrOutput_, seq.hdrReferenceWhite))
            hdr->convertFrame(working); // HDR (PQ / HLG) source: to SDR Rec.709 before anything else touches the colour
        if (frames.b.f) { // between two source frames: mix both pictures by how far the time has moved on
            auto& graphB = graphsB_[clip.id];
            if (!graphB)
                graphB = std::make_unique<FilterGraph>();
            AVFrame* workingB = graphB->run(frames.b.f, prefix + sourceToWorkingFilter(frames.b.f, lw, lh, true, clip.asset->isStill), error);
            if (!workingB) {
                failed = true;
                return;
            }
            if (const HdrToSdr* hdr = hdrConverterFor(frames.b.f, hdrOutput_, seq.hdrReferenceWhite))
                hdr->convertFrame(workingB);
            if (workingB->width == working->width && workingB->height == working->height && workingB->format == working->format) {
                if (clip.frameMode == FrameMode::OpticalFlow) {
                    auto& cache = flows_[clip.id];
                    if (cache.ptsA != frames.a.f->pts || cache.ptsB != frames.b.f->pts || cache.w != working->width || cache.h != working->height ||
                        !cache.flow.valid()) {
                        int factor = 1;
                        const GrayPlane la = lumaOf(working, kFlowWidth, factor), lb = lumaOf(workingB, kFlowWidth, factor);
                        cache.flow = estimateFlowPair(la, lb, factor);
                        cache.ptsA = frames.a.f->pts;
                        cache.ptsB = frames.b.f->pts;
                        cache.w = working->width;
                        cache.h = working->height;
                    }
                    AVFrame* moved = av_frame_alloc();
                    moved->format = working->format;
                    moved->width = working->width;
                    moved->height = working->height;
                    if (cache.flow.valid() && av_frame_get_buffer(moved, 32) >= 0) {
                        interpolateFrames(working, workingB, cache.flow, frames.weight, moved);
                        av_frame_copy(working, moved);
                    } else {
                        mixFloatFrames(working, workingB, frames.weight, seq.linearBlend);
                    }
                    av_frame_free(&moved);
                } else {
                    mixFloatFrames(working, workingB, frames.weight, seq.linearBlend);
                }
            }
        }
        if (stabT)
            warpFrameFloat(working, *stabT, stabZoom); // steady the picture first, as it was shot
        AVFrame* keyed = nullptr; // a new frame when the key had to add an alpha plane
        if (clip.key.enabled) {
            AVFrame* k = applyKeyFloat(working, clip.key);
            if (k != working) {
                keyed = k;
                working = k;
            }
        }
        if (const auto lut = lutFor(clip, false))
            applyLutFloat(working, *lut, clip.lut.intensity);
        if (!clip.color.neutral())
            applyGradeFloat(working, clip.color);
        if (const auto lut = lutFor(clip, true))
            applyLutFloat(working, *lut, clip.lut.intensity);
        if (!clip.curves.neutral())
            applyCurvesFloat(working, clip.curves);
        AVFrame* turned = nullptr; // the layer turned about its centre (Motion > Rotation)
        RotatedBox box;
        if (rotating)
            turned = rotateLayerFloat(working, turn, box);
        AVFrame* drawn = turned ? turned : working;
        if (linear)
            planesToLinear(drawn);
        compositeFloatRevealed(canvas, drawn, lx + (turned ? box.ox : 0), ly + (turned ? box.oy : 0), opacity, clip.blend, rx0, rx1);
        av_frame_free(&turned);
        av_frame_free(&keyed);
    };

    for (const Track& track : seq.videoTracks) {
        if (track.hidden)
            continue;
        Track::ActiveTransition tr;
        if (track.transitionAt(frameIndex, seq.fps, tr)) {
            drawTransition(tr, seq.width, drawClip, [&](float level, float amount) { overlayFloat(canvas, level, amount); });
        } else if (const Clip* clip = track.clipAt(frameIndex)) {
            drawClip(*clip, 1.0, 0, seq.width);
        }
        if (failed) {
            av_frame_free(&canvas);
            return nullptr;
        }
    }
    if (linear)
        planesToGamma(canvas);
    return canvas;
}

const AVFrame* FrameRenderer::passthroughSource(const Sequence& seq, int64_t frameIndex, bool alpha)
{
    if (alpha)
        return nullptr;
    const Clip* only = nullptr;
    for (const Track& track : seq.videoTracks) {
        if (track.hidden)
            continue;
        Track::ActiveTransition tr;
        if (track.transitionAt(frameIndex, seq.fps, tr))
            return nullptr;
        if (const Clip* c = track.clipAt(frameIndex)) {
            if (only)
                return nullptr; // layered: needs compositing
            only = c;
        }
    }
    if (!only || only->title || !only->untouchedVideo() || only->asset->rotation != 0)
        return nullptr;
    VideoReader* reader = readers_.get(*only->asset);
    if (!reader)
        return nullptr;
    const AVFrame* src = reader->frameAt(only->sourceTimeAt(frameIndex, seq.fps));
    if (!src || src->width != seq.width || src->height != seq.height || frameDisplayWidth(src) != seq.width)
        return nullptr;

    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(src->format));
    if (!d || (d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_ALPHA | AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_PAL)))
        return nullptr;
    const bool hd = looksHd(src->width, src->height);
    const bool matrix709 = src->colorspace == AVCOL_SPC_BT709 || (hd && src->colorspace == AVCOL_SPC_UNSPECIFIED);
    const bool prim709 = src->color_primaries == AVCOL_PRI_BT709 || (hd && src->color_primaries == AVCOL_PRI_UNSPECIFIED);
    // BT.601 and BT.2020 SDR use the same transfer curve as BT.709.
    const bool trc709 = src->color_trc == AVCOL_TRC_BT709 || src->color_trc == AVCOL_TRC_SMPTE170M
                        || src->color_trc == AVCOL_TRC_BT2020_10 || (hd && src->color_trc == AVCOL_TRC_UNSPECIFIED);
    const bool limited = src->color_range != AVCOL_RANGE_JPEG && src->format != AV_PIX_FMT_YUVJ420P
                         && src->format != AV_PIX_FMT_YUVJ422P && src->format != AV_PIX_FMT_YUVJ444P;
    if (!(matrix709 && prim709 && trc709 && limited))
        return nullptr;
    return src;
}

// ---------------------------------------------------------------- PreviewRenderer

PreviewRenderer::~PreviewRenderer()
{
    sws_freeContext(sws_);
    sws_freeContext(swsB_);
}

void PreviewRenderer::setProxies(std::shared_ptr<const ProxyMap> proxies)
{
    if (proxies == proxies_)
        return;
    auto find = [](const std::shared_ptr<const ProxyMap>& m, int id) -> const std::string* {
        if (!m)
            return nullptr;
        auto it = m->find(id);
        return it == m->end() ? nullptr : &it->second;
    };
    std::set<int> ids;
    for (const auto* m : {&proxies_, &proxies})
        if (*m)
            for (const auto& entry : **m)
                ids.insert(entry.first);
    for (int id : ids) {
        const std::string *before = find(proxies_, id), *after = find(proxies, id);
        if ((before == nullptr) != (after == nullptr) || (before && after && *before != *after)) {
            readers_.erase(id); // this asset reads another file now
            proxyAssets_.erase(id);
        }
    }
    proxies_ = std::move(proxies);
}

const MediaAsset& PreviewRenderer::sourceFor(const Clip& clip)
{
    if (!proxies_)
        return *clip.asset;
    const auto it = proxies_->find(clip.asset->id);
    if (it == proxies_->end())
        return *clip.asset;
    auto& slot = proxyAssets_[clip.asset->id];
    if (!slot)
        slot = proxyAssetFor(*clip.asset, it->second);
    return *slot;
}

void PreviewRenderer::render(const Sequence& seq, int64_t frameIndex, int w, int h, uint8_t* rgba, int stride)
{
    plan_ = nullptr;
    renderImpl(seq, frameIndex, w, h, rgba, stride);
}

void PreviewRenderer::plan(const Sequence& seq, int64_t frameIndex, int w, int h, PreviewPlan& out)
{
    out = PreviewPlan{};
    out.w = w;
    out.h = h;
    out.linearBlend = seq.linearBlend;
    plan_ = &out;
    renderImpl(seq, frameIndex, w, h, nullptr, 0);
    plan_ = nullptr;
}

void PreviewRenderer::renderImpl(const Sequence& seq, int64_t frameIndex, int w, int h, uint8_t* rgba, int stride)
{
    tlLinearBlend = seq.linearBlend;
    if (!plan_)
        fillBlack(rgba, stride, w, h);
    // A finished picture handed to the GPU compositor (plan mode).
    auto emitImage = [&](std::vector<uint32_t>&& px, int x, int y, int pw, int ph, double opacity, BlendMode blend, int rx0, int rx1) {
        PlanLayer L;
        L.kind = PlanLayer::Kind::Image;
        L.x = x; L.y = y; L.w = pw; L.h = ph;
        L.opacity = float(opacity);
        L.blend = blend;
        L.rx0 = rx0; L.rx1 = rx1;
        L.pixels = std::move(px);
        plan_->layers.push_back(std::move(L));
    };
    const double sx = double(w) / seq.width, sy = double(h) / seq.height;
    auto drawClip = [&](const Clip& clip, double factor, int rx0, int rx1) {
        if (rx0 >= rx1)
            return;
        const double opacity = std::clamp(clip.opacity.at(double(frameIndex - clip.start)), 0.0, 1.0) * factor;
        if (opacity <= 0)
            return;
        if (clip.title) {
            if (const std::vector<uint32_t>* layer = titleLayer(clip, w, h, sx, sy, double(frameIndex - clip.start))) {
                if (plan_) {
                    PlanLayer L;
                    L.kind = PlanLayer::Kind::Image;
                    L.w = w; L.h = h;
                    L.opacity = float(opacity);
                    L.blend = clip.blend;
                    L.rx0 = rx0; L.rx1 = rx1;
                    L.cached = layer->data();
                    L.cacheId = clip.id;
                    L.cacheVersion = titles_[clip.id].version;
                    plan_->layers.push_back(std::move(L));
                } else {
                    compositeRgba8Revealed(rgba, stride, w, h, reinterpret_cast<const uint8_t*>(layer->data()), w * 4, w, h, 0, 0,
                                           opacity, clip.blend, rx0, rx1);
                }
            }
            return;
        }
        VideoReader* reader = readers_.get(sourceFor(clip), hardware_);
        if (!reader)
            return;
        BlendFrames frames = blendFramesAt(*reader, *clip.asset, clip.frameMode != FrameMode::Sample, clip.sourceTimeAt(frameIndex, seq.fps));
        const AVFrame* src = frames.a.f;
        if (!src)
            return;

        const int rotation = clip.asset->rotation;
        int dispW, dispH;
        displaySize(src, rotation, dispW, dispH);
        const double rel = double(frameIndex - clip.start);
        Placement pl = placeClip(clip, dispW, dispH, seq.width, seq.height, rel);
        {
            double rcx = 0.5, rcy = 0.5;
            if (reframe_.lookup(clip, frameIndex, seq.fps, rcx, rcy))
                pl = placeReframedClip(clip, dispW, dispH, seq.width, seq.height, rcx, rcy, rel);
        }
        const int lx = int(std::lround(pl.x * sx)), ly = int(std::lround(pl.y * sy));
        const int lw = std::max(1, int(std::lround(pl.w * sx))), lh = std::max(1, int(std::lround(pl.h * sy)));
        if (lx >= w || ly >= h || lx + lw <= 0 || ly + lh <= 0)
            return;
        if (int64_t(lw) * lh > 40'000'000)
            return; // absurd zoom: skip in the preview rather than allocate gigabytes

        double stabZoom = 1.0;
        const StabTransform* stabT = stab_.lookup(clip, frameIndex, seq.fps, stabZoom);
        const bool inside = lx >= 0 && ly >= 0 && lx + lw <= w && ly + lh <= h;
        const double turn = clip.rotation.at(rel);
        const bool rotating = std::abs(turn) > 1e-4;
        if (!plan_ && !stabT && !rotating && !frames.b.f && clip.blend == BlendMode::Normal && opacity >= 1.0 && inside && rx0 <= 0 && rx1 >= w && !frameHasAlpha(src)
            && clip.color.neutral() && !clip.key.enabled && !clip.lut.active() && clip.curves.neutral()) {
            // Opaque and fully on screen: scale straight into place.
            scaleRotated(sws_, src, rotation, rgba + size_t(ly) * stride + size_t(lx) * 4, stride, lw, lh, true, rotated_);
            if (const HdrToSdr* hdr = hdrConverterFor(src, false, seq.hdrReferenceWhite))
                hdr->convertRgba8(rgba + size_t(ly) * stride + size_t(lx) * 4, stride, lw, lh);
            return;
        }
        if (plan_ && !frameHasAlpha(src) && gpuFrameSupported(src) && !hdrConverterFor(src, false, seq.hdrReferenceWhite)
            && (!frames.b.f
                || (clip.frameMode != FrameMode::OpticalFlow && gpuFrameSupported(frames.b.f) && frames.b.f->format == src->format
                    && frames.b.f->width == src->width && frames.b.f->height == src->height
                    && !hdrConverterFor(frames.b.f, false, seq.hdrReferenceWhite)))) {
            PlanLayer L;
            L.kind = PlanLayer::Kind::Video;
            L.x = lx; L.y = ly; L.w = lw; L.h = lh;
            L.turn = rotating ? turn : 0.0;
            L.rx0 = rx0; L.rx1 = rx1;
            L.opacity = float(opacity);
            L.blend = clip.blend;
            L.a.reset(av_frame_clone(src));
            if (frames.b.f) {
                L.b.reset(av_frame_clone(frames.b.f));
                L.weight = float(frames.weight);
            }
            L.rotation = rotation;
            if (stabT) {
                L.hasStab = true;
                L.stab = *stabT;
                L.stabZoom = stabZoom;
            }
            if (clip.key.enabled) {
                const KeyCoef kc = keyCoef(clip.key);
                L.keyOn = true;
                L.keyCb0 = kc.cb0; L.keyCr0 = kc.cr0; L.keySimilarity = kc.similarity; L.keySmoothness = kc.smoothness;
                L.keySpill = kc.spill; L.keyDominant = kc.dominant;
            }
            L.lutBefore = lutFor(clip, false);
            L.lutAfter = lutFor(clip, true);
            L.lutMix = float(std::clamp(clip.lut.intensity / 100.0, 0.0, 1.0));
            if (!clip.color.neutral()) {
                const GradeCoef gc = gradeCoef(clip.color);
                L.grade = true;
                for (int i = 0; i < 3; ++i)
                    L.gain[i] = gc.gain[i];
                L.contrast = gc.contrast;
                L.saturation = gc.saturation;
            }
            if (!clip.curves.neutral()) {
                L.curves = true;
                buildCurveLut8(clip.curves, L.curveLut);
            }
            plan_->layers.push_back(std::move(L));
            return;
        }
        // Optical flow costs more per pixel than every other preview effect together: above this width it works on a
        // smaller picture and the result is scaled up. (The export always works at full size.)
        constexpr int kPreviewFlowMaxWidth = 960;
        const bool flowMode = frames.b.f && clip.frameMode == FrameMode::OpticalFlow;
        int mw = lw, mh = lh; // the size the pictures are mixed at
        if (flowMode && lw > kPreviewFlowMaxWidth) {
            mw = kPreviewFlowMaxWidth;
            mh = std::max(1, int(std::lround(double(lh) * mw / lw)));
        }
        layer_.resize(size_t(mw) * size_t(mh));
        scaleRotated(sws_, src, rotation, reinterpret_cast<uint8_t*>(layer_.data()), mw * 4, mw, mh, true, rotated_);
        if (const HdrToSdr* hdr = hdrConverterFor(src, false, seq.hdrReferenceWhite))
            hdr->convertRgba8(reinterpret_cast<uint8_t*>(layer_.data()), mw * 4, mw, mh);
        if (frames.b.f) { // between two source frames: mix both pictures
            layerB_.resize(size_t(mw) * size_t(mh));
            scaleRotated(swsB_, frames.b.f, rotation, reinterpret_cast<uint8_t*>(layerB_.data()), mw * 4, mw, mh, true, rotated_);
            if (const HdrToSdr* hdr = hdrConverterFor(frames.b.f, false, seq.hdrReferenceWhite))
                hdr->convertRgba8(reinterpret_cast<uint8_t*>(layerB_.data()), mw * 4, mw, mh);
            if (flowMode) {
                constexpr int kPreviewFlowWidth = 320; // the viewer needs speed more than the last pixel
                auto& cache = flows_[clip.id];
                if (cache.ptsA != frames.a.f->pts || cache.ptsB != frames.b.f->pts || cache.w != mw || cache.h != mh || !cache.flow.valid()) {
                    int factor = 1;
                    const GrayPlane la = lumaOfRgba8(reinterpret_cast<const uint8_t*>(layer_.data()), mw * 4, mw, mh, kPreviewFlowWidth, factor);
                    const GrayPlane lb = lumaOfRgba8(reinterpret_cast<const uint8_t*>(layerB_.data()), mw * 4, mw, mh, kPreviewFlowWidth, factor);
                    cache.flow = estimateFlowPair(la, lb, factor);
                    cache.ptsA = frames.a.f->pts;
                    cache.ptsB = frames.b.f->pts;
                    cache.w = mw;
                    cache.h = mh;
                }
                if (cache.flow.valid())
                    interpolateRgba8(reinterpret_cast<const uint8_t*>(layer_.data()), reinterpret_cast<const uint8_t*>(layerB_.data()), mw * 4, mw, mh,
                                     cache.flow, frames.weight, reinterpret_cast<uint8_t*>(layer_.data()));
                else
                    mixRgba8(reinterpret_cast<uint8_t*>(layer_.data()), reinterpret_cast<const uint8_t*>(layerB_.data()), mw * mh, frames.weight, seq.linearBlend);
                if (mw != lw || mh != lh) { // back up to the size of the picture on screen
                    layerUp_.resize(size_t(lw) * size_t(lh));
                    upscaleRgba8(reinterpret_cast<const uint8_t*>(layer_.data()), mw, mh, reinterpret_cast<uint8_t*>(layerUp_.data()), lw, lh);
                    layer_.swap(layerUp_);
                }
            } else {
                mixRgba8(reinterpret_cast<uint8_t*>(layer_.data()), reinterpret_cast<const uint8_t*>(layerB_.data()), lw * lh, frames.weight,
                         seq.linearBlend);
            }
        }
        if (stabT)
            warpRgba8(reinterpret_cast<uint8_t*>(layer_.data()), lw * 4, lw, lh, *stabT, stabZoom);
        if (clip.key.enabled)
            applyKeyRgba8(reinterpret_cast<uint8_t*>(layer_.data()), lw * 4, lw, lh, clip.key);
        if (const auto lut = lutFor(clip, false))
            applyLutRgba8(reinterpret_cast<uint8_t*>(layer_.data()), lw * 4, lw, lh, *lut, clip.lut.intensity);
        if (!clip.color.neutral())
            applyGradeRgba8(reinterpret_cast<uint8_t*>(layer_.data()), lw * 4, lw, lh, clip.color);
        if (const auto lut = lutFor(clip, true))
            applyLutRgba8(reinterpret_cast<uint8_t*>(layer_.data()), lw * 4, lw, lh, *lut, clip.lut.intensity);
        if (!clip.curves.neutral())
            applyCurvesRgba8(reinterpret_cast<uint8_t*>(layer_.data()), lw * 4, lw, lh, clip.curves);
        if (rotating) {
            RotatedBox box;
            std::vector<uint32_t> turned;
            rotateLayerRgba8(reinterpret_cast<const uint8_t*>(layer_.data()), lw * 4, lw, lh, turn, turned, box);
            if (plan_)
                emitImage(std::move(turned), lx + box.ox, ly + box.oy, box.w, box.h, opacity, clip.blend, rx0, rx1);
            else
                compositeRgba8Revealed(rgba, stride, w, h, reinterpret_cast<const uint8_t*>(turned.data()), box.w * 4, box.w, box.h, lx + box.ox, ly + box.oy,
                                       opacity, clip.blend, rx0, rx1);
            return;
        }
        if (plan_) {
            emitImage(std::move(layer_), lx, ly, lw, lh, opacity, clip.blend, rx0, rx1);
            layer_ = {};
            return;
        }
        compositeRgba8Revealed(rgba, stride, w, h, reinterpret_cast<const uint8_t*>(layer_.data()), lw * 4, lw, lh, lx, ly,
                               opacity, clip.blend, rx0, rx1);
    };

    for (const Track& track : seq.videoTracks) {
        if (track.hidden)
            continue;
        Track::ActiveTransition tr;
        if (track.transitionAt(frameIndex, seq.fps, tr))
            drawTransition(tr, w, drawClip, [&](float level, float amount) {
                if (plan_) {
                    PlanLayer L;
                    L.kind = PlanLayer::Kind::Dip;
                    L.level = level;
                    L.amount = amount;
                    plan_->layers.push_back(std::move(L));
                } else {
                    overlayRgba8(rgba, stride, w, h, level, amount);
                }
            });
        else if (const Clip* clip = track.clipAt(frameIndex))
            drawClip(*clip, 1.0, 0, w);
    }
}

const std::vector<uint32_t>* PreviewRenderer::titleLayer(const Clip& clip, int w, int h, double sx, double sy, double rel)
{
    TitleCache& t = titles_[clip.id];
    const double scale = clip.scale.at(rel), posX = clip.posX.at(rel), posY = clip.posY.at(rel);
    if (!t.rgba.empty() && t.style == clip.title && t.scale == scale && t.posX == posX && t.posY == posY && t.w == w && t.h == h)
        return &t.rgba;
    std::vector<uint16_t> px;
    // Motion offsets are in sequence pixels; the preview is smaller.
    if (!titleRasterizer() || !titleRasterizer()(*clip.title, w, h, scale, posX * sx, posY * sy, px)
        || px.size() < size_t(w) * size_t(h) * 4)
        return nullptr;
    t = {clip.title, scale, posX, posY, w, h, {}, 0};
    t.version = ++titleVersion_;
    t.rgba.resize(size_t(w) * size_t(h));
    for (size_t i = 0; i < t.rgba.size(); ++i) {
        const uint16_t* s = px.data() + i * 4;
        const uint32_t a = s[3] >> 8;
        auto un = [&](uint16_t v) { return a ? std::min<uint32_t>(255, (uint32_t(v) * 255u / s[3])) : 0u; };
        t.rgba[i] = un(s[0]) | (un(s[1]) << 8) | (un(s[2]) << 16) | (a << 24);
    }
    return &t.rgba;
}

bool PreviewRenderer::renderAssetFrame(const MediaAsset& asset, double seconds, int w, int h, uint8_t* rgba, int stride)
{
    fillBlack(rgba, stride, w, h);
    if (!asset.hasVideo)
        return false;
    try {
        VideoReader reader(asset);
        const AVFrame* src = reader.frameAt(seconds);
        if (!src)
            return false;
        int dispW, dispH;
        displaySize(src, asset.rotation, dispW, dispH);
        const Rect r = fitRect(dispW, dispH, w, h);
        SwsContext* sws = nullptr;
        std::vector<uint32_t> tmp;
        scaleRotated(sws, src, asset.rotation, rgba + size_t(r.y) * stride + size_t(r.x) * 4, stride, r.w, r.h, false, tmp);
        sws_freeContext(sws);
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace cl
