#include "OpticalFlow.h"

#include "FFmpeg.h"
#include "Parallel.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace cl {

namespace {

struct Img {
    int w = 0, h = 0;
    std::vector<float> v;
    Img() = default;
    Img(int w_, int h_) : w(w_), h(h_), v(size_t(w_) * size_t(h_), 0.0f) {}
    float& at(int x, int y) { return v[size_t(y) * size_t(w) + size_t(x)]; }
    float at(int x, int y) const { return v[size_t(y) * size_t(w) + size_t(x)]; }
    float clamped(int x, int y) const { return at(std::clamp(x, 0, w - 1), std::clamp(y, 0, h - 1)); }
};

inline float bilinear(const Img& im, float x, float y)
{
    x = std::clamp(x, 0.0f, float(im.w - 1));
    y = std::clamp(y, 0.0f, float(im.h - 1));
    const int x0 = std::min(int(x), std::max(0, im.w - 2)), y0 = std::min(int(y), std::max(0, im.h - 2));
    const float fx = x - float(x0), fy = y - float(y0);
    const int dx = im.w > 1 ? 1 : 0, dy = im.h > 1 ? im.w : 0;
    const float* p = &im.v[size_t(y0) * size_t(im.w) + size_t(x0)];
    return (p[0] * (1 - fx) + p[dx] * fx) * (1 - fy) + (p[dy] * (1 - fx) + p[dy + dx] * fx) * fy;
}

Img downsample2(const Img& s)
{
    static const float k[5] = {1, 4, 6, 4, 1};
    Img tmp(s.w, s.h), out(std::max(1, s.w / 2), std::max(1, s.h / 2));
    parallelRows(s.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < s.w; ++x) {
                float a = 0;
                for (int d = -2; d <= 2; ++d)
                    a += k[d + 2] * s.clamped(x + d, y);
                tmp.at(x, y) = a / 16.0f;
            }
    });
    parallelRows(out.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < out.w; ++x) {
                float a = 0;
                for (int d = -2; d <= 2; ++d)
                    a += k[d + 2] * tmp.clamped(2 * x, 2 * y + d);
                out.at(x, y) = a / 16.0f;
            }
    });
    return out;
}

Img upsampleTo(const Img& s, int w, int h, float scale)
{
    Img out(w, h);
    const float sx = float(s.w) / float(w), sy = float(s.h) / float(h);
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < w; ++x)
                out.at(x, y) = scale * bilinear(s, (float(x) + 0.5f) * sx - 0.5f, (float(y) + 0.5f) * sy - 0.5f);
    });
    return out;
}

// Sum over a (2r+1)^2 window, edges repeated: running sums, O(1) per pixel.
void boxSum(const Img& src, Img& dst, Img& tmp, int r)
{
    const int w = src.w, h = src.h;
    parallelRows(h, [&](int y0, int y1) { // horizontal pass
        for (int y = y0; y < y1; ++y) {
            const float* row = &src.v[size_t(y) * size_t(w)];
            float* out = &tmp.v[size_t(y) * size_t(w)];
            float sum = float(r + 1) * row[0];
            for (int d = 1; d <= r; ++d)
                sum += row[std::min(d, w - 1)];
            for (int x = 0; x < w; ++x) {
                out[x] = sum;
                sum += row[std::min(x + r + 1, w - 1)] - row[std::max(x - r, 0)];
            }
        }
    });
    // vertical pass: every band of columns keeps one running sum per column
    parallelRange(w, 32, [&](int x0, int x1) {
        std::vector<float> col(size_t(x1 - x0));
        for (int x = x0; x < x1; ++x) {
            float sum = float(r + 1) * tmp.v[size_t(x)];
            for (int d = 1; d <= r; ++d)
                sum += tmp.v[size_t(std::min(d, h - 1)) * size_t(w) + size_t(x)];
            col[size_t(x - x0)] = sum;
        }
        for (int y = 0; y < h; ++y) {
            const float* add = &tmp.v[size_t(std::min(y + r + 1, h - 1)) * size_t(w)];
            const float* sub = &tmp.v[size_t(std::max(y - r, 0)) * size_t(w)];
            float* out = &dst.v[size_t(y) * size_t(w)];
            for (int x = x0; x < x1; ++x) {
                out[x] = col[size_t(x - x0)];
                col[size_t(x - x0)] += add[x] - sub[x];
            }
        }
    });
}

inline void sortPair(float& a, float& b)
{
    if (b < a)
        std::swap(a, b);
}

// Median of 9 by a sorting network (19 compare-exchanges).
inline float median9(float* p)
{
    sortPair(p[1], p[2]); sortPair(p[4], p[5]); sortPair(p[7], p[8]);
    sortPair(p[0], p[1]); sortPair(p[3], p[4]); sortPair(p[6], p[7]);
    sortPair(p[1], p[2]); sortPair(p[4], p[5]); sortPair(p[7], p[8]);
    sortPair(p[0], p[3]); sortPair(p[5], p[8]); sortPair(p[4], p[7]);
    sortPair(p[3], p[6]); sortPair(p[1], p[4]); sortPair(p[2], p[5]);
    sortPair(p[4], p[7]); sortPair(p[4], p[2]); sortPair(p[6], p[4]);
    sortPair(p[4], p[2]);
    return p[4];
}

void median3(Img& im)
{
    Img out(im.w, im.h);
    parallelRows(im.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < im.w; ++x) {
                float n[9];
                if (x > 0 && y > 0 && x < im.w - 1 && y < im.h - 1) {
                    const float* c = &im.v[size_t(y) * size_t(im.w) + size_t(x)];
                    const int w = im.w;
                    n[0] = c[-w - 1]; n[1] = c[-w]; n[2] = c[-w + 1];
                    n[3] = c[-1];     n[4] = c[0];  n[5] = c[1];
                    n[6] = c[w - 1];  n[7] = c[w];  n[8] = c[w + 1];
                } else {
                    int k = 0;
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx)
                            n[k++] = im.clamped(x + dx, y + dy);
                }
                out.at(x, y) = median9(n);
            }
    });
    im = std::move(out);
}

Img lumaPlaneFull(const float* const* planes, const int* stride, int w, int h)
{
    Img out(w, h);
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const float* g = planes[0] + size_t(y) * stride[0];
            const float* b = planes[1] + size_t(y) * stride[1];
            const float* r = planes[2] + size_t(y) * stride[2];
            for (int x = 0; x < w; ++x)
                out.at(x, y) = 0.2126f * r[x] + 0.7152f * g[x] + 0.0722f * b[x];
        }
    });
    return out;
}

inline float smoothstep(float e0, float e1, float x)
{
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

inline float catmullRom(const float* plane, int stride, int w, int h, float x, float y)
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

// Catmull-Rom sampling position: the integer corner, the four weights per axis, and whether all 16 taps lie inside.
struct CubicTaps {
    int ix, iy, w, h;
    float wx[4], wy[4];
    bool inside;
};

inline void catmullWeights(float t, float* w)
{
    const float t2 = t * t, t3 = t2 * t;
    w[0] = 0.5f * (-t + 2 * t2 - t3);
    w[1] = 0.5f * (2 - 5 * t2 + 3 * t3);
    w[2] = 0.5f * (t + 4 * t2 - 3 * t3);
    w[3] = 0.5f * (-t2 + t3);
}

inline CubicTaps cubicTaps(float x, float y, int w, int h)
{
    CubicTaps t;
    t.w = w;
    t.h = h;
    t.ix = int(std::floor(x));
    t.iy = int(std::floor(y));
    catmullWeights(x - float(t.ix), t.wx);
    catmullWeights(y - float(t.iy), t.wy);
    t.inside = t.ix >= 1 && t.iy >= 1 && t.ix + 2 < w && t.iy + 2 < h;
    return t;
}

inline float sampleCubic(const float* plane, int stride, const CubicTaps& t)
{
    float sum = 0;
    if (t.inside) {
        for (int j = 0; j < 4; ++j) {
            const float* r = plane + size_t(t.iy - 1 + j) * stride + (t.ix - 1);
            sum += t.wy[j] * (t.wx[0] * r[0] + t.wx[1] * r[1] + t.wx[2] * r[2] + t.wx[3] * r[3]);
        }
        return sum;
    }
    for (int j = 0; j < 4; ++j) { // near an edge: clamp every tap
        const float* r = plane + size_t(std::clamp(t.iy - 1 + j, 0, t.h - 1)) * stride;
        float row = 0;
        for (int i = 0; i < 4; ++i)
            row += t.wx[i] * r[std::clamp(t.ix - 1 + i, 0, t.w - 1)];
        sum += t.wy[j] * row;
    }
    return sum;
}

struct Planes {
    const float* p[4] = {};
    int stride[4] = {};
    int w = 0, h = 0, count = 3;
};

} // namespace

// ---------------------------------------------------------------- flow

FlowField estimateFlow(const GrayPlane& a, const GrayPlane& b)
{
    FlowField out;
    if (a.w != b.w || a.h != b.h || a.w < 16 || a.h < 16)
        return out;
    // pyramids
    std::vector<Img> pa, pb;
    {
        Img ia(a.w, a.h), ib(a.w, a.h);
        ia.v = a.v;
        ib.v = b.v;
        pa.push_back(std::move(ia));
        pb.push_back(std::move(ib));
        while (pa.size() < 6 && std::min(pa.back().w, pa.back().h) >= 40) {
            pa.push_back(downsample2(pa.back()));
            pb.push_back(downsample2(pb.back()));
        }
    }
    Img u, v;
    for (int L = int(pa.size()) - 1; L >= 0; --L) {
        const Img &A = pa[size_t(L)], &B = pb[size_t(L)];
        const int w = A.w, h = A.h;
        if (u.w == 0) {
            u = Img(w, h);
            v = Img(w, h);
        } else {
            u = upsampleTo(u, w, h, float(w) / float(u.w));
            v = upsampleTo(v, w, h, float(h) / float(v.h));
        }
        const int iterations = L == 0 ? 3 : 5, radius = L == 0 ? 4 : 3;
        Img warped(w, h), pxx(w, h), pyy(w, h), pxy(w, h), pxt(w, h), pyt(w, h);
        Img sxx(w, h), syy(w, h), sxy(w, h), sxt(w, h), syt(w, h), tmp(w, h);
        for (int it = 0; it < iterations; ++it) {
            parallelRows(h, [&](int y0, int y1) {
                for (int y = y0; y < y1; ++y)
                    for (int x = 0; x < w; ++x)
                        warped.at(x, y) = bilinear(B, float(x) + u.at(x, y), float(y) + v.at(x, y));
            });
            parallelRows(h, [&](int y0, int y1) {
                for (int y = y0; y < y1; ++y)
                    for (int x = 0; x < w; ++x) {
                        float ix, iy;
                        if (x > 0 && y > 0 && x < w - 1 && y < h - 1) {
                            const size_t i = size_t(y) * size_t(w) + size_t(x);
                            ix = 0.25f * ((A.v[i + 1] - A.v[i - 1]) + (warped.v[i + 1] - warped.v[i - 1]));
                            iy = 0.25f * ((A.v[i + size_t(w)] - A.v[i - size_t(w)]) + (warped.v[i + size_t(w)] - warped.v[i - size_t(w)]));
                        } else {
                            ix = 0.25f * ((A.clamped(x + 1, y) - A.clamped(x - 1, y)) + (warped.clamped(x + 1, y) - warped.clamped(x - 1, y)));
                            iy = 0.25f * ((A.clamped(x, y + 1) - A.clamped(x, y - 1)) + (warped.clamped(x, y + 1) - warped.clamped(x, y - 1)));
                        }
                        const float itv = warped.at(x, y) - A.at(x, y);
                        pxx.at(x, y) = ix * ix;
                        pyy.at(x, y) = iy * iy;
                        pxy.at(x, y) = ix * iy;
                        pxt.at(x, y) = ix * itv;
                        pyt.at(x, y) = iy * itv;
                    }
            });
            boxSum(pxx, sxx, tmp, radius);
            boxSum(pyy, syy, tmp, radius);
            boxSum(pxy, sxy, tmp, radius);
            boxSum(pxt, sxt, tmp, radius);
            boxSum(pyt, syt, tmp, radius);
            parallelRows(h, [&](int y0, int y1) {
                constexpr float eps = 2e-3f;
                for (int y = y0; y < y1; ++y)
                    for (int x = 0; x < w; ++x) {
                        const float a11 = sxx.at(x, y) + eps, a22 = syy.at(x, y) + eps, a12 = sxy.at(x, y);
                        const float det = a11 * a22 - a12 * a12;
                        if (det < 1e-9f)
                            continue;
                        const float du = -(a22 * sxt.at(x, y) - a12 * syt.at(x, y)) / det;
                        const float dv = -(a11 * syt.at(x, y) - a12 * sxt.at(x, y)) / det;
                        u.at(x, y) += std::clamp(du, -1.0f, 1.0f);
                        v.at(x, y) += std::clamp(dv, -1.0f, 1.0f);
                    }
            });
            median3(u);
            median3(v);
        }
    }
    out.w = u.w;
    out.h = u.h;
    out.u = std::move(u.v);
    out.v = std::move(v.v);
    return out;
}

GrayPlane lumaOf(const AVFrame* f, int maxWidth, int& factor)
{
    factor = std::max(1, (f->width + maxWidth - 1) / maxWidth);
    const int w = std::max(8, f->width / factor), h = std::max(8, f->height / factor);
    GrayPlane out;
    out.w = w;
    out.h = h;
    out.v.resize(size_t(w) * size_t(h));
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < w; ++x) {
                float sum = 0;
                int n = 0;
                for (int dy = 0; dy < factor; ++dy)
                    for (int dx = 0; dx < factor; ++dx) {
                        const int sx = std::min(x * factor + dx, f->width - 1), sy = std::min(y * factor + dy, f->height - 1);
                        const float g = reinterpret_cast<const float*>(f->data[0] + size_t(sy) * f->linesize[0])[sx];
                        const float b = reinterpret_cast<const float*>(f->data[1] + size_t(sy) * f->linesize[1])[sx];
                        const float r = reinterpret_cast<const float*>(f->data[2] + size_t(sy) * f->linesize[2])[sx];
                        sum += 0.2126f * r + 0.7152f * g + 0.0722f * b;
                        ++n;
                    }
                out.v[size_t(y) * size_t(w) + size_t(x)] = sum / float(n);
            }
    });
    return out;
}

GrayPlane lumaOfRgba8(const uint8_t* px, int stride, int w0, int h0, int maxWidth, int& factor)
{
    factor = std::max(1, (w0 + maxWidth - 1) / maxWidth);
    const int w = std::max(8, w0 / factor), h = std::max(8, h0 / factor);
    GrayPlane out;
    out.w = w;
    out.h = h;
    out.v.resize(size_t(w) * size_t(h));
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < w; ++x) {
                float sum = 0;
                int n = 0;
                for (int dy = 0; dy < factor; ++dy)
                    for (int dx = 0; dx < factor; ++dx) {
                        const uint8_t* p = px + size_t(std::min(y * factor + dy, h0 - 1)) * stride + size_t(std::min(x * factor + dx, w0 - 1)) * 4;
                        sum += (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) / 255.0f;
                        ++n;
                    }
                out.v[size_t(y) * size_t(w) + size_t(x)] = sum / float(n);
            }
    });
    return out;
}

FlowPair estimateFlowPair(const GrayPlane& a, const GrayPlane& b, int factor)
{
    FlowPair p;
    p.factor = factor;
    p.ab = estimateFlow(a, b);
    p.ba = estimateFlow(b, a);
    return p;
}

// ---------------------------------------------------------------- interpolation

namespace {

void interpolateCore(const Planes& A, const Planes& B, const FlowPair& flow, double wd, float* const* out, const int* outStride)
{
    const int W = A.w, H = A.h;
    const float w = float(wd);
    if (wd <= 0.0 || wd >= 1.0 || !flow.valid()) {
        const Planes& src = wd >= 1.0 ? B : A;
        for (int p = 0; p < A.count; ++p)
            for (int y = 0; y < H; ++y)
                std::copy_n(src.p[p] + size_t(y) * src.stride[p], W, out[p] + size_t(y) * outStride[p]);
        return;
    }
    const int aw = flow.ab.w, ah = flow.ab.h;
    // 1. motion at the in-between time, on the flow grid
    Img mu(aw, ah), mv(aw, ah), weight(aw, ah);
    std::fill(weight.v.begin(), weight.v.end(), -1.0f);
    auto splat = [&](int px, int py, float dx, float dy, float t, float mx, float my) {
        const int tx = int(std::lround(float(px) + t * dx)), ty = int(std::lround(float(py) + t * dy));
        if (tx < 0 || ty < 0 || tx >= aw || ty >= ah)
            return;
        const float mag = mx * mx + my * my; // the faster pixel is in front
        if (mag > weight.at(tx, ty)) {
            weight.at(tx, ty) = mag;
            mu.at(tx, ty) = mx;
            mv.at(tx, ty) = my;
        }
    };
    for (int y = 0; y < ah; ++y)
        for (int x = 0; x < aw; ++x) {
            const size_t i = size_t(y) * size_t(aw) + size_t(x);
            const float fx = flow.ab.u[i], fy = flow.ab.v[i], gx = flow.ba.u[i], gy = flow.ba.v[i];
            splat(x, y, fx, fy, w, fx, fy);        // A -> B motion, carried forward by w
            splat(x, y, gx, gy, 1.0f - w, -gx, -gy); // B -> A motion reversed, carried back by 1 - w
        }
    for (int y = 0; y < ah; ++y)
        for (int x = 0; x < aw; ++x)
            if (weight.at(x, y) < 0) { // a hole: nothing lands here; take the plain average of the two fields
                const size_t i = size_t(y) * size_t(aw) + size_t(x);
                mu.at(x, y) = 0.5f * (flow.ab.u[i] - flow.ba.u[i]);
                mv.at(x, y) = 0.5f * (flow.ab.v[i] - flow.ba.v[i]);
            }
    median3(mu);
    median3(mv);

    const float sx = float(W) / float(aw), sy = float(H) / float(ah);
    auto motionAt = [&](int x, int y, float& mx, float& my) {
        const float fx = (float(x) + 0.5f) / sx - 0.5f, fy = (float(y) + 0.5f) / sy - 0.5f;
        mx = bilinear(mu, fx, fy) * sx;
        my = bilinear(mv, fx, fy) * sy;
    };

    // 2. the motion of every output pixel, once (the passes below all need it)
    Img motionX(W, H), motionY(W, H);
    parallelRows(H, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < W; ++x)
                motionAt(x, y, motionX.at(x, y), motionY.at(x, y));
    });

    // 3. how well the two warped pictures agree
    const float* lumaA[3] = {A.p[0], A.p[1], A.p[2]};
    const float* lumaB[3] = {B.p[0], B.p[1], B.p[2]};
    const int strideA[3] = {A.stride[0], A.stride[1], A.stride[2]}, strideB[3] = {B.stride[0], B.stride[1], B.stride[2]};
    const Img ya = lumaPlaneFull(lumaA, strideA, W, H), yb = lumaPlaneFull(lumaB, strideB, W, H);
    Img diff(W, H), blurred(W, H), tmp(W, H);
    parallelRows(H, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < W; ++x) {
                const float mx = motionX.at(x, y), my = motionY.at(x, y);
                diff.at(x, y) = std::abs(bilinear(ya, float(x) - w * mx, float(y) - w * my) - bilinear(yb, float(x) + (1 - w) * mx, float(y) + (1 - w) * my));
            }
    });
    boxSum(diff, blurred, tmp, 2);
    // 4. warp both frames to the in-between time and mix; where they disagree keep the nearer frame.
    // The sampling position is the same for every colour plane, so its filter weights are worked out once per pixel.
    parallelRows(H, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < W; ++x) {
                const float mx = motionX.at(x, y), my = motionY.at(x, y);
                const float trust = 1.0f - smoothstep(0.03f, 0.15f, blurred.at(x, y) / 25.0f);
                const bool nearerIsA = w < 0.5f;
                if (trust <= 0.0f) { // the two pictures disagree here: just the nearer one
                    for (int p = 0; p < A.count; ++p)
                        out[p][size_t(y) * outStride[p] + size_t(x)] = nearerIsA ? A.p[p][size_t(y) * A.stride[p] + size_t(x)] : B.p[p][size_t(y) * B.stride[p] + size_t(x)];
                    continue;
                }
                const CubicTaps ta = cubicTaps(float(x) - w * mx, float(y) - w * my, W, H);
                const CubicTaps tb = cubicTaps(float(x) + (1 - w) * mx, float(y) + (1 - w) * my, W, H);
                for (int p = 0; p < A.count; ++p) {
                    const float ra = A.p[p][size_t(y) * A.stride[p] + size_t(x)];
                    const float rb = B.p[p][size_t(y) * B.stride[p] + size_t(x)];
                    float value = (1 - w) * ra + w * rb;
                    if (p != 3) {
                        const float wa = sampleCubic(A.p[p], A.stride[p], ta);
                        const float wb = sampleCubic(B.p[p], B.stride[p], tb);
                        value = trust * ((1 - w) * wa + w * wb) + (1 - trust) * (nearerIsA ? ra : rb);
                    }
                    out[p][size_t(y) * outStride[p] + size_t(x)] = value;
                }
            }
    });
}

Planes viewOf(const AVFrame* f)
{
    Planes v;
    v.w = f->width;
    v.h = f->height;
    v.count = f->format == AV_PIX_FMT_GBRAPF32LE ? 4 : 3;
    for (int p = 0; p < v.count; ++p) {
        v.p[p] = reinterpret_cast<const float*>(f->data[p]);
        v.stride[p] = f->linesize[p] / int(sizeof(float));
    }
    return v;
}

} // namespace

void interpolateFrames(const AVFrame* A, const AVFrame* B, const FlowPair& flow, double w, AVFrame* out)
{
    const Planes a = viewOf(A), b = viewOf(B);
    float* dst[4] = {};
    int dstStride[4] = {};
    for (int p = 0; p < a.count; ++p) {
        dst[p] = reinterpret_cast<float*>(out->data[p]);
        dstStride[p] = out->linesize[p] / int(sizeof(float));
    }
    interpolateCore(a, b, flow, w, dst, dstStride);
}

void interpolateRgba8(const uint8_t* a, const uint8_t* b, int stride, int w, int h, const FlowPair& flow, double t, uint8_t* out)
{
    // to float planes (G, B, R, A order like the working frames), interpolate, back
    std::vector<float> fa(size_t(w) * size_t(h) * 4), fb(fa.size()), fo(fa.size());
    const size_t n = size_t(w) * size_t(h);
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < w; ++x) {
                const uint8_t* pa = a + size_t(y) * stride + size_t(x) * 4;
                const uint8_t* pb = b + size_t(y) * stride + size_t(x) * 4;
                const size_t i = size_t(y) * size_t(w) + size_t(x);
                fa[i] = pa[1] / 255.0f; fa[n + i] = pa[2] / 255.0f; fa[2 * n + i] = pa[0] / 255.0f; fa[3 * n + i] = pa[3] / 255.0f;
                fb[i] = pb[1] / 255.0f; fb[n + i] = pb[2] / 255.0f; fb[2 * n + i] = pb[0] / 255.0f; fb[3 * n + i] = pb[3] / 255.0f;
            }
    });
    Planes pa, pb;
    pa.w = pb.w = w;
    pa.h = pb.h = h;
    pa.count = pb.count = 4;
    float* dst[4];
    int dstStride[4];
    for (int p = 0; p < 4; ++p) {
        pa.p[p] = &fa[size_t(p) * n];
        pb.p[p] = &fb[size_t(p) * n];
        pa.stride[p] = pb.stride[p] = w;
        dst[p] = &fo[size_t(p) * n];
        dstStride[p] = w;
    }
    interpolateCore(pa, pb, flow, t, dst, dstStride);
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < w; ++x) {
                uint8_t* po = out + size_t(y) * stride + size_t(x) * 4;
                const size_t i = size_t(y) * size_t(w) + size_t(x);
                auto q = [](float v) { return uint8_t(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f)); };
                po[0] = q(fo[2 * n + i]);
                po[1] = q(fo[i]);
                po[2] = q(fo[n + i]);
                po[3] = q(fo[3 * n + i]);
            }
    });
}

} // namespace cl
