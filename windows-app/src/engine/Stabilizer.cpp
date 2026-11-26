#include "Stabilizer.h"
#include "Parallel.h"

#include "FFmpeg.h"
#include "Readers.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <thread>

namespace cl {

namespace {

using Cx = std::complex<double>;
constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------- images and pyramids

struct Img {
    int w = 0, h = 0;
    std::vector<float> v;
    float at(int x, int y) const { return v[size_t(std::clamp(y, 0, h - 1)) * size_t(w) + size_t(std::clamp(x, 0, w - 1))]; }
};

inline float bilinear(const Img& im, float x, float y)
{
    x = std::clamp(x, 0.0f, float(im.w - 1));
    y = std::clamp(y, 0.0f, float(im.h - 1));
    const int x0 = std::min(int(x), im.w - 2 < 0 ? 0 : im.w - 2), y0 = std::min(int(y), im.h - 2 < 0 ? 0 : im.h - 2);
    const float fx = x - float(x0), fy = y - float(y0);
    const float* p = &im.v[size_t(y0) * size_t(im.w) + size_t(x0)];
    const int dx = im.w > 1 ? 1 : 0, dy = im.h > 1 ? im.w : 0;
    return (p[0] * (1 - fx) + p[dx] * fx) * (1 - fy) + (p[dy] * (1 - fx) + p[dy + dx] * fx) * fy;
}

Img downscale2(const Img& s)
{
    Img d;
    d.w = std::max(1, s.w / 2);
    d.h = std::max(1, s.h / 2);
    d.v.resize(size_t(d.w) * size_t(d.h));
    for (int y = 0; y < d.h; ++y)
        for (int x = 0; x < d.w; ++x)
            d.v[size_t(y) * size_t(d.w) + size_t(x)] = 0.25f * (s.at(2 * x, 2 * y) + s.at(2 * x + 1, 2 * y) + s.at(2 * x, 2 * y + 1) + s.at(2 * x + 1, 2 * y + 1));
    return d;
}

struct Pyramid {
    std::vector<Img> lv;
};

Pyramid buildPyramid(const GrayImage& g)
{
    Pyramid p;
    Img base;
    base.w = g.w;
    base.h = g.h;
    base.v.resize(size_t(g.w) * size_t(g.h));
    // light 3x3 binomial blur: keeps the corners, removes sensor noise
    std::vector<float> tmp(base.v.size());
    for (int y = 0; y < g.h; ++y)
        for (int x = 0; x < g.w; ++x) {
            auto px = [&](int xx) { return float(g.px[size_t(y) * size_t(g.w) + size_t(std::clamp(xx, 0, g.w - 1))]); };
            tmp[size_t(y) * size_t(g.w) + size_t(x)] = 0.25f * px(x - 1) + 0.5f * px(x) + 0.25f * px(x + 1);
        }
    for (int y = 0; y < g.h; ++y)
        for (int x = 0; x < g.w; ++x) {
            auto tp = [&](int yy) { return tmp[size_t(std::clamp(yy, 0, g.h - 1)) * size_t(g.w) + size_t(x)]; };
            base.v[size_t(y) * size_t(g.w) + size_t(x)] = 0.25f * tp(y - 1) + 0.5f * tp(y) + 0.25f * tp(y + 1);
        }
    p.lv.push_back(std::move(base));
    while (p.lv.size() < 4 && std::min(p.lv.back().w, p.lv.back().h) >= 64)
        p.lv.push_back(downscale2(p.lv.back()));
    return p;
}

// ---------------------------------------------------------------- corners

struct Pt {
    float x, y;
};

// The best corner (Shi-Tomasi: the smaller eigenvalue of the gradient structure tensor) of every grid cell, so the
// whole picture takes part, not just the busiest corner of it.
std::vector<Pt> pickCorners(const Img& im)
{
    const int w = im.w, h = im.h;
    std::vector<float> ixx(size_t(w) * size_t(h)), iyy(ixx.size()), ixy(ixx.size());
    for (int y = 1; y < h - 1; ++y)
        for (int x = 1; x < w - 1; ++x) {
            const float gx = 0.5f * (im.at(x + 1, y) - im.at(x - 1, y)), gy = 0.5f * (im.at(x, y + 1) - im.at(x, y - 1));
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            ixx[i] = gx * gx;
            iyy[i] = gy * gy;
            ixy[i] = gx * gy;
        }
    // 7x7 box sums through integral images
    auto integral = [&](const std::vector<float>& s) {
        std::vector<double> ii(size_t(w + 1) * size_t(h + 1), 0.0);
        for (int y = 0; y < h; ++y) {
            double row = 0;
            for (int x = 0; x < w; ++x) {
                row += s[size_t(y) * size_t(w) + size_t(x)];
                ii[size_t(y + 1) * size_t(w + 1) + size_t(x + 1)] = ii[size_t(y) * size_t(w + 1) + size_t(x + 1)] + row;
            }
        }
        return ii;
    };
    const auto a = integral(ixx), b = integral(ixy), c = integral(iyy);
    auto box = [&](const std::vector<double>& ii, int x, int y, int r) {
        const int x0 = x - r, y0 = y - r, x1 = x + r + 1, y1 = y + r + 1;
        auto at = [&](int xx, int yy) { return ii[size_t(yy) * size_t(w + 1) + size_t(xx)]; };
        return at(x1, y1) - at(x0, y1) - at(x1, y0) + at(x0, y0);
    };
    const int margin = 10, cell = std::max(14, w / 26);
    struct Best {
        float score = 0;
        Pt p{0, 0};
    };
    const int cols = (w + cell - 1) / cell, rows = (h + cell - 1) / cell;
    std::vector<Best> best(size_t(cols) * size_t(rows));
    float top = 0;
    for (int y = margin; y < h - margin; ++y)
        for (int x = margin; x < w - margin; ++x) {
            const double sa = box(a, x, y, 3), sb = box(b, x, y, 3), sc = box(c, x, y, 3);
            const float lambda = float(0.5 * ((sa + sc) - std::sqrt((sa - sc) * (sa - sc) + 4 * sb * sb)));
            Best& cellBest = best[size_t(y / cell) * size_t(cols) + size_t(x / cell)];
            if (lambda > cellBest.score) {
                cellBest.score = lambda;
                cellBest.p = {float(x), float(y)};
            }
            top = std::max(top, lambda);
        }
    // The bar is set by the typical cell, not the strongest corner: one very sharp edge (a car, a logo) must not make
    // every gentle background corner look weak. Cells with no corner of their own stay empty.
    std::vector<float> scores;
    for (const Best& cb : best)
        if (cb.score > 0)
            scores.push_back(cb.score);
    (void)top;
    float typical = 0;
    if (!scores.empty()) {
        std::nth_element(scores.begin(), scores.begin() + std::ptrdiff_t(scores.size() / 2), scores.end());
        typical = scores[scores.size() / 2];
    }
    const float threshold = std::max(40.0f, 0.25f * typical);
    std::vector<Pt> out;
    for (const Best& cb : best)
        if (cb.score > threshold)
            out.push_back(cb.p);
    return out;
}

// ---------------------------------------------------------------- Lucas-Kanade

// Where the point (px, py) of picture A went in picture B. False when the patch is not trackable.
bool trackPoint(const Pyramid& A, const Pyramid& B, float px, float py, float& qx, float& qy)
{
    constexpr int R = 7, N = (2 * R + 1) * (2 * R + 1);
    float gx = 0, gy = 0;
    float I[N], Ix[N], Iy[N];
    for (int L = int(A.lv.size()) - 1; L >= 0; --L) {
        const float s = 1.0f / float(1 << L);
        const float x = px * s, y = py * s;
        const Img &a = A.lv[size_t(L)], &b = B.lv[size_t(L)];
        if (x < R + 1 || y < R + 1 || x > a.w - R - 2 || y > a.h - R - 2) {
            if (L == 0)
                return false;
            gx *= 2;
            gy *= 2;
            continue;
        }
        double sxx = 0, sxy = 0, syy = 0;
        int n = 0;
        for (int j = -R; j <= R; ++j)
            for (int i = -R; i <= R; ++i, ++n) {
                const float xx = x + float(i), yy = y + float(j);
                I[n] = bilinear(a, xx, yy);
                Ix[n] = 0.5f * (bilinear(a, xx + 1, yy) - bilinear(a, xx - 1, yy));
                Iy[n] = 0.5f * (bilinear(a, xx, yy + 1) - bilinear(a, xx, yy - 1));
                sxx += double(Ix[n]) * Ix[n];
                sxy += double(Ix[n]) * Iy[n];
                syy += double(Iy[n]) * Iy[n];
            }
        const double det = sxx * syy - sxy * sxy;
        const double minEig = 0.5 * ((sxx + syy) - std::sqrt((sxx - syy) * (sxx - syy) + 4 * sxy * sxy)) / N;
        if (det < 1e-9 || minEig < 0.5)
            return false;
        for (int it = 0; it < 14; ++it) {
            double bx = 0, by = 0;
            n = 0;
            for (int j = -R; j <= R; ++j)
                for (int i = -R; i <= R; ++i, ++n) {
                    const float r = I[n] - bilinear(b, x + gx + float(i), y + gy + float(j));
                    bx += double(Ix[n]) * r;
                    by += double(Iy[n]) * r;
                }
            const double dx = (syy * bx - sxy * by) / det, dy = (sxx * by - sxy * bx) / det;
            gx += float(dx);
            gy += float(dy);
            if (std::abs(gx) > 0.5f * float(b.w) || std::abs(gy) > 0.5f * float(b.h))
                return false;
            if (dx * dx + dy * dy < 1e-4)
                break;
        }
        if (L > 0) {
            gx *= 2;
            gy *= 2;
        }
    }
    qx = px + gx;
    qy = py + gy;
    return true;
}

// ---------------------------------------------------------------- similarity fit

struct Fit {
    Cx a{1, 0}, b{0, 0}; // q = a * p + b, coordinates centred on the picture
    int inliers = 0;
    bool ok = false;
};

Fit fitSimilarity(const std::vector<Cx>& p, const std::vector<Cx>& q, double threshold, uint32_t seed)
{
    Fit best;
    const size_t n = p.size();
    if (n < 6)
        return best;
    std::mt19937 rng(seed);
    auto countInliers = [&](const Cx& a, const Cx& b, std::vector<char>* mask) {
        int c = 0;
        for (size_t i = 0; i < n; ++i) {
            const bool in = std::abs(a * p[i] + b - q[i]) < threshold;
            c += in;
            if (mask)
                (*mask)[i] = in;
        }
        return c;
    };
    double spread = 0;
    for (const Cx& v : p)
        spread = std::max(spread, std::abs(v));
    for (int it = 0; it < 500; ++it) {
        const size_t i = rng() % n, j = rng() % n;
        if (i == j || std::abs(p[i] - p[j]) < 0.3 * spread)
            continue;
        const Cx a = (q[j] - q[i]) / (p[j] - p[i]);
        if (std::abs(a) < 0.8 || std::abs(a) > 1.25 || std::abs(std::arg(a)) > 0.3)
            continue;
        const Cx b = q[i] - a * p[i];
        const int c = countInliers(a, b, nullptr);
        if (c > best.inliers) {
            best.inliers = c;
            best.a = a;
            best.b = b;
        }
    }
    if (best.inliers < 6)
        return best;
    // refine on the inliers (closed-form least squares), twice
    std::vector<char> mask(n);
    for (int round = 0; round < 3; ++round) {
        countInliers(best.a, best.b, &mask);
        Cx pm = 0, qm = 0;
        int m = 0;
        for (size_t i = 0; i < n; ++i)
            if (mask[i]) {
                pm += p[i];
                qm += q[i];
                ++m;
            }
        if (m < 6)
            break;
        pm /= double(m);
        qm /= double(m);
        Cx num = 0;
        double den = 0;
        for (size_t i = 0; i < n; ++i)
            if (mask[i]) {
                num += std::conj(p[i] - pm) * (q[i] - qm);
                den += std::norm(p[i] - pm);
            }
        if (den < 1e-9)
            break;
        best.a = num / den;
        best.b = qm - best.a * pm;
    }
    best.inliers = countInliers(best.a, best.b, nullptr);
    best.ok = best.inliers >= 6;
    return best;
}

// ---------------------------------------------------------------- smoothing

std::vector<double> gaussian(const std::vector<double>& v, double sigma)
{
    const int n = int(v.size());
    if (sigma < 0.3 || n < 2)
        return v;
    const int radius = int(std::ceil(3 * sigma));
    std::vector<double> k(size_t(2 * radius + 1));
    double sum = 0;
    for (int i = -radius; i <= radius; ++i) {
        k[size_t(i + radius)] = std::exp(-0.5 * double(i) * i / (sigma * sigma));
        sum += k[size_t(i + radius)];
    }
    // the path is extended by reflecting it about its ends
    auto at = [&](int i) {
        if (n == 1)
            return v[0];
        const int period = 2 * (n - 1);
        i = ((i % period) + period) % period;
        return v[size_t(i < n ? i : period - i)];
    };
    std::vector<double> out(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        double acc = 0;
        for (int d = -radius; d <= radius; ++d)
            acc += k[size_t(d + radius)] * at(i + d);
        out[size_t(i)] = acc / sum;
    }
    return out;
}

double sigmaSeconds(double smoothness) // 0 -> 0.05 s, 50 -> 0.45 s, 100 -> 4 s
{
    return 0.05 * std::pow(80.0, std::clamp(smoothness, 0.0, 100.0) / 100.0);
}

} // namespace

// ---------------------------------------------------------------- analysis

MotionPath analyzeMotion(int frames, double fps, const GrayFrameFn& frame, const AnalysisProgress& progress)
{
    MotionPath path;
    path.fps = fps;
    path.dx.assign(size_t(std::max(frames, 0)), 0.0f);
    path.dy = path.dx;
    path.rot = path.dx;
    path.logScale = path.dx;
    path.confidence.assign(path.dx.size(), 0.0f);
    Pyramid prev;
    GrayImage g;
    for (int i = 0; i < frames; ++i) {
        if (!frame(i, g) || g.w < 32 || g.h < 32) {
            path.dx.resize(size_t(i));
            path.dy.resize(size_t(i));
            path.rot.resize(size_t(i));
            path.logScale.resize(size_t(i));
            path.confidence.resize(size_t(i));
            break;
        }
        path.aspect = double(g.h) / double(g.w);
        Pyramid cur = buildPyramid(g);
        if (i > 0 && prev.lv.size() == cur.lv.size() && prev.lv[0].w == cur.lv[0].w && prev.lv[0].h == cur.lv[0].h) {
            const int w = g.w, h = g.h;
            std::vector<Cx> p, q;
            const std::vector<Pt> corners = pickCorners(prev.lv[0]);
            // every point is tracked on its own: spread them over the cores
            struct Tracked {
                bool ok = false;
                float qx = 0, qy = 0;
            };
            std::vector<Tracked> tracked(corners.size());
            auto work = [&](size_t from, size_t to) {
                for (size_t k = from; k < to; ++k) {
                    const Pt& c = corners[k];
                    float qx, qy, bx, by;
                    if (!trackPoint(prev, cur, c.x, c.y, qx, qy))
                        continue;
                    if (!trackPoint(cur, prev, qx, qy, bx, by) || std::hypot(bx - c.x, by - c.y) > 0.4f) // forward-backward check
                        continue;
                    tracked[k] = {true, qx, qy};
                }
            };
            const size_t threads = corners.size() >= 64 ? size_t(std::clamp(std::thread::hardware_concurrency(), 1u, 8u)) : 1;
            std::vector<std::thread> pool;
            for (size_t t = 1; t < threads; ++t)
                pool.emplace_back(work, corners.size() * t / threads, corners.size() * (t + 1) / threads);
            work(0, corners.size() / threads);
            for (std::thread& th : pool)
                th.join();
            for (size_t k = 0; k < corners.size(); ++k)
                if (tracked[k].ok) {
                    p.emplace_back(double(corners[k].x) - 0.5 * w, double(corners[k].y) - 0.5 * h);
                    q.emplace_back(double(tracked[k].qx) - 0.5 * w, double(tracked[k].qy) - 0.5 * h);
                }
            const Fit fit = fitSimilarity(p, q, 1.0, 1234u + uint32_t(i));
            // sanity: a real camera does not jump a quarter of the picture between two frames
            if (fit.ok && std::abs(fit.b) < 0.25 * w) {
                path.dx[size_t(i)] = float(fit.b.real() / w);
                path.dy[size_t(i)] = float(fit.b.imag() / w);
                path.rot[size_t(i)] = float(std::arg(fit.a));
                path.logScale[size_t(i)] = float(std::log(std::abs(fit.a)));
                path.confidence[size_t(i)] = float(std::min(1.0, double(fit.inliers) / double(std::max<size_t>(p.size(), 1))) * std::min(1.0, fit.inliers / 20.0));
            }
        }
        prev = std::move(cur);
        if (progress && !progress(i + 1, frames))
            return MotionPath{};
    }
    return path;
}

// ---------------------------------------------------------------- smoothing into corrections

StabilizedPath buildStabilizedPath(const MotionPath& path, const Stabilizer& settings, int first, int last)
{
    StabilizedPath out;
    const int total = path.frames();
    if (total == 0)
        return out;
    first = std::clamp(first, 0, total - 1);
    last = std::clamp(last, first, total - 1);
    const int n = last - first + 1;
    out.first = first;

    // accumulate the camera path from the first frame of the range
    std::vector<double> X(static_cast<size_t>(n)), Y(static_cast<size_t>(n)), TH(static_cast<size_t>(n), 0.0), LS(static_cast<size_t>(n), 0.0);
    Cx b = 0;
    double th = 0, ls = 0;
    for (int k = 1; k < n; ++k) {
        const int f = first + k;
        const bool full = !settings.positionOnly;
        const double stepTh = full ? double(path.rot[size_t(f)]) : 0.0, stepLs = full ? double(path.logScale[size_t(f)]) : 0.0;
        const Cx a = std::polar(std::exp(stepLs), stepTh);
        b = a * b + Cx(double(path.dx[size_t(f)]), double(path.dy[size_t(f)]));
        th += stepTh;
        ls += stepLs;
        X[size_t(k)] = b.real();
        Y[size_t(k)] = b.imag();
        TH[size_t(k)] = th;
        LS[size_t(k)] = ls;
    }
    const double sigma = sigmaSeconds(settings.smoothness) * path.fps;
    const auto sX = gaussian(X, sigma), sY = gaussian(Y, sigma), sT = gaussian(TH, sigma), sL = gaussian(LS, sigma);

    out.corr.resize(size_t(n));
    constexpr double kMaxShift = 0.15, kMaxRot = 0.15, kMaxZoom = 0.18;
    for (int k = 0; k < n; ++k) {
        const Cx ratio = std::polar(std::exp(sL[size_t(k)] - LS[size_t(k)]), sT[size_t(k)] - TH[size_t(k)]);
        const Cx t = Cx(sX[size_t(k)], sY[size_t(k)]) - ratio * Cx(X[size_t(k)], Y[size_t(k)]);
        StabTransform c;
        c.tx = std::clamp(t.real(), -kMaxShift, kMaxShift);
        c.ty = std::clamp(t.imag(), -kMaxShift, kMaxShift);
        c.rot = std::clamp(sT[size_t(k)] - TH[size_t(k)], -kMaxRot, kMaxRot);
        c.scale = std::clamp(std::exp(sL[size_t(k)] - LS[size_t(k)]), 1.0 - kMaxZoom, 1.0 + kMaxZoom);
        out.corr[size_t(k)] = c;
        out.maxShift = std::max(out.maxShift, std::hypot(c.tx, c.ty));
    }

    // auto-scale: the least zoom that keeps every corner of the frame inside the moved picture
    if (settings.autoScale) {
        const double halfW = 0.5, halfH = 0.5 * path.aspect;
        double zoom = 1.0;
        for (const StabTransform& c : out.corr) {
            const double cs = std::cos(-c.rot), sn = std::sin(-c.rot);
            for (int sx = -1; sx <= 1; sx += 2)
                for (int sy = -1; sy <= 1; sy += 2) {
                    const double px = sx * halfW - c.tx, py = sy * halfH - c.ty;
                    const double ux = (cs * px - sn * py) / c.scale, uy = (sn * px + cs * py) / c.scale;
                    zoom = std::max({zoom, std::abs(ux) / halfW, std::abs(uy) / halfH});
                }
        }
        out.zoom = std::min(zoom, 2.0);
    }
    return out;
}

// ---------------------------------------------------------------- warping

namespace {

inline float cubic(float t, float p0, float p1, float p2, float p3) // Catmull-Rom
{
    return p1 + 0.5f * t * (p2 - p0 + t * (2 * p0 - 5 * p1 + 4 * p2 - p3 + t * (3 * (p1 - p2) + p3 - p0)));
}

struct Affine {
    double a, b, c, d, tx, ty; // source = [a b; c d] * (out - centre - t) + centre
};

Affine inverseOf(const StabTransform& t, double zoom, int w, int h)
{
    const double s = t.scale * zoom, cs = std::cos(-t.rot) / s, sn = std::sin(-t.rot) / s;
    return {cs, -sn, sn, cs, t.tx * w, t.ty * w};
}

} // namespace

void warpFrameFloat(AVFrame* f, const StabTransform& t, double zoom)
{
    if (std::abs(t.tx) < 1e-9 && std::abs(t.ty) < 1e-9 && std::abs(t.rot) < 1e-12 && std::abs(t.scale * zoom - 1.0) < 1e-9)
        return;
    const int w = f->width, h = f->height;
    const Affine m = inverseOf(t, zoom, w, h);
    const int planes = f->format == AV_PIX_FMT_GBRAPF32LE ? 4 : 3;
    std::vector<float> src(size_t(w) * size_t(h));
    for (int p = 0; p < planes; ++p) {
        for (int y = 0; y < h; ++y)
            std::copy_n(reinterpret_cast<const float*>(f->data[p] + size_t(y) * f->linesize[p]), w, src.begin() + std::ptrdiff_t(size_t(y) * size_t(w)));
        parallelRows(h, [&](int y0, int y1) {
            for (int y = y0; y < y1; ++y) {
                float* row = reinterpret_cast<float*>(f->data[p] + size_t(y) * f->linesize[p]);
                const double oy = y + 0.5 - 0.5 * h - m.ty;
                for (int x = 0; x < w; ++x) {
                    const double ox = x + 0.5 - 0.5 * w - m.tx;
                    const float sx = float(m.a * ox + m.b * oy + 0.5 * w - 0.5), sy = float(m.c * ox + m.d * oy + 0.5 * h - 0.5);
                    const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
                    const float fx = sx - float(ix), fy = sy - float(iy);
                    float col[4];
                    for (int j = 0; j < 4; ++j) {
                        const int yy = std::clamp(iy - 1 + j, 0, h - 1);
                        const float* r = &src[size_t(yy) * size_t(w)];
                        col[j] = cubic(fx, r[std::clamp(ix - 1, 0, w - 1)], r[std::clamp(ix, 0, w - 1)], r[std::clamp(ix + 1, 0, w - 1)],
                                       r[std::clamp(ix + 2, 0, w - 1)]);
                    }
                    row[x] = cubic(fy, col[0], col[1], col[2], col[3]);
                }
            }
        });
    }
}

void warpRgba8(uint8_t* px, int stride, int w, int h, const StabTransform& t, double zoom)
{
    if (std::abs(t.tx) < 1e-9 && std::abs(t.ty) < 1e-9 && std::abs(t.rot) < 1e-12 && std::abs(t.scale * zoom - 1.0) < 1e-9)
        return;
    const Affine m = inverseOf(t, zoom, w, h);
    std::vector<uint8_t> src(size_t(w) * size_t(h) * 4);
    for (int y = 0; y < h; ++y)
        std::copy_n(px + size_t(y) * stride, w * 4, src.begin() + std::ptrdiff_t(size_t(y) * size_t(w) * 4));
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            uint8_t* row = px + size_t(y) * stride;
            const double oy = y + 0.5 - 0.5 * h - m.ty;
            for (int x = 0; x < w; ++x) {
                const double ox = x + 0.5 - 0.5 * w - m.tx;
                const float sx = std::clamp(float(m.a * ox + m.b * oy + 0.5 * w - 0.5), 0.0f, float(w - 1));
                const float sy = std::clamp(float(m.c * ox + m.d * oy + 0.5 * h - 0.5), 0.0f, float(h - 1));
                const int x0 = std::min(int(sx), std::max(0, w - 2)), y0i = std::min(int(sy), std::max(0, h - 2));
                const float fx = sx - float(x0), fy = sy - float(y0i);
                const int dx = w > 1 ? 4 : 0, dy = h > 1 ? w * 4 : 0;
                const uint8_t* p = &src[(size_t(y0i) * size_t(w) + size_t(x0)) * 4];
                for (int c = 0; c < 4; ++c) {
                    const float v = (p[c] * (1 - fx) + p[c + dx] * fx) * (1 - fy) + (p[c + dy] * (1 - fx) + p[c + dy + dx] * fx) * fy;
                    row[x * 4 + c] = uint8_t(std::clamp(v + 0.5f, 0.0f, 255.0f));
                }
            }
        }
    });
}

// ---------------------------------------------------------------- upright grey frames of a file

UprightGrayReader::UprightGrayReader(const MediaAsset& asset, int maxWidth)
    : rotation_(asset.rotation), maxWidth_(maxWidth), fps_(asset.frameRate.toDouble())
{
    reader_ = std::make_unique<VideoReader>(asset);
    frames_ = int(std::floor(asset.duration * fps_ + 1e-6));
}

UprightGrayReader::~UprightGrayReader()
{
    sws_freeContext(sws_);
}

bool UprightGrayReader::frame(int index, GrayImage& out)
{
    const AVFrame* f = reader_->frameAt(double(index) / fps_);
    if (!f)
        return false;
    const bool quarter = rotation_ == 90 || rotation_ == 270;
    const int srcW = f->width, srcH = f->height;
    const int w = std::min(maxWidth_, srcW), h = std::max(2, int(std::lround(double(srcH) * w / srcW)) & ~1);
    sws_ = sws_getCachedContext(sws_, srcW, srcH, AVPixelFormat(f->format), w, h, AV_PIX_FMT_GRAY8, SWS_AREA, nullptr, nullptr, nullptr);
    if (!sws_)
        return false;
    std::vector<uint8_t> gray(size_t(w) * size_t(h));
    uint8_t* dst[4] = {gray.data(), nullptr, nullptr, nullptr};
    int dstLines[4] = {w, 0, 0, 0};
    sws_scale(sws_, f->data, f->linesize, 0, srcH, dst, dstLines);
    if (rotation_ == 0) {
        out.w = w;
        out.h = h;
        out.px = std::move(gray);
        return true;
    }
    out.w = quarter ? h : w;
    out.h = quarter ? w : h;
    out.px.resize(gray.size());
    for (int y = 0; y < out.h; ++y)
        for (int x = 0; x < out.w; ++x) {
            int sx, sy; // where this upright pixel comes from in the stored picture (turned clockwise by `rotation`)
            if (rotation_ == 90) { sx = y; sy = h - 1 - x; }
            else if (rotation_ == 270) { sx = w - 1 - y; sy = x; }
            else { sx = w - 1 - x; sy = h - 1 - y; }
            out.px[size_t(y) * size_t(out.w) + size_t(x)] = gray[size_t(sy) * size_t(w) + size_t(sx)];
        }
    return true;
}

// ---------------------------------------------------------------- the store

namespace {

std::mutex g_storeMutex;
std::atomic<int> g_generation{0};
std::string g_cacheDir;
std::map<std::string, std::shared_ptr<const MotionPath>> g_memory;

std::filesystem::path pathOf(const std::string& utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string cacheDir()
{
    if (!g_cacheDir.empty())
        return g_cacheDir;
    const char* local = std::getenv("LOCALAPPDATA");
    return std::string(local ? local : ".") + "/CineLens/stabilize";
}

std::string keyOf(const MediaAsset& a)
{
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(pathOf(a.path), ec).time_since_epoch().count();
    const auto size = std::filesystem::file_size(pathOf(a.path), ec);
    const size_t h = std::hash<std::string>{}(a.path) ^ (size_t(stamp) * 1099511628211ull) ^ (size_t(size) * 14695981039346656037ull);
    char buf[40];
    std::snprintf(buf, sizeof buf, "%016llx", (unsigned long long)h);
    return buf;
}

constexpr char kMagic[8] = {'C', 'L', 'S', 'T', 'A', 'B', '0', '2'};

bool save(const std::string& file, const MotionPath& p)
{
    std::error_code ec;
    std::filesystem::create_directories(pathOf(file).parent_path(), ec);
    std::ofstream f(pathOf(file), std::ios::binary);
    if (!f)
        return false;
    const int32_t n = p.frames();
    f.write(kMagic, 8);
    f.write(reinterpret_cast<const char*>(&n), 4);
    f.write(reinterpret_cast<const char*>(&p.fps), 8);
    f.write(reinterpret_cast<const char*>(&p.aspect), 8);
    for (const auto* v : {&p.dx, &p.dy, &p.rot, &p.logScale, &p.confidence})
        f.write(reinterpret_cast<const char*>(v->data()), std::streamsize(size_t(n) * 4));
    return bool(f);
}

std::shared_ptr<const MotionPath> load(const std::string& file)
{
    std::ifstream f(pathOf(file), std::ios::binary);
    if (!f)
        return nullptr;
    char magic[8];
    int32_t n = 0;
    auto p = std::make_shared<MotionPath>();
    f.read(magic, 8);
    f.read(reinterpret_cast<char*>(&n), 4);
    f.read(reinterpret_cast<char*>(&p->fps), 8);
    f.read(reinterpret_cast<char*>(&p->aspect), 8);
    if (!f || std::string(magic, 8) != std::string(kMagic, 8) || n <= 0 || n > 20'000'000)
        return nullptr;
    for (auto* v : {&p->dx, &p->dy, &p->rot, &p->logScale, &p->confidence}) {
        v->resize(size_t(n));
        f.read(reinterpret_cast<char*>(v->data()), std::streamsize(size_t(n) * 4));
    }
    return f ? p : nullptr;
}

} // namespace

void StabilizerStore::setCacheDir(const std::string& dir)
{
    std::lock_guard<std::mutex> lock(g_storeMutex);
    g_cacheDir = dir;
    g_memory.clear();
    ++g_generation;
}

int StabilizerStore::generation()
{
    return g_generation.load();
}

std::shared_ptr<const MotionPath> StabilizerStore::find(const MediaAsset& asset)
{
    if (asset.path.empty() || asset.offline)
        return nullptr;
    const std::string key = keyOf(asset);
    std::lock_guard<std::mutex> lock(g_storeMutex);
    if (auto it = g_memory.find(key); it != g_memory.end())
        return it->second;
    if (auto p = load(cacheDir() + "/" + key + ".stab")) {
        g_memory[key] = p;
        return p;
    }
    return nullptr;
}

std::shared_ptr<const MotionPath> StabilizerStore::analyze(const MediaAsset& asset, const AnalysisProgress& progress, std::string& error)
{
    if (auto cached = find(asset))
        return cached;
    if (!asset.hasVideo || asset.isStill) {
        error = "There is no video to stabilise.";
        return nullptr;
    }
    std::unique_ptr<UprightGrayReader> gray;
    try {
        gray = std::make_unique<UprightGrayReader>(asset);
    } catch (const std::exception& e) {
        error = e.what();
        return nullptr;
    }
    GrayFrameFn grab = [&](int index, GrayImage& out) { return gray->frame(index, out); };
    MotionPath path = analyzeMotion(gray->frames(), gray->fps(), grab, progress);
    if (path.frames() == 0) {
        error.clear(); // cancelled (or nothing readable)
        return nullptr;
    }
    auto result = std::make_shared<const MotionPath>(std::move(path));
    const std::string key = keyOf(asset);
    {
        std::lock_guard<std::mutex> lock(g_storeMutex);
        g_memory[key] = result;
    }
    save(cacheDir() + "/" + key + ".stab", *result);
    ++g_generation;
    return result;
}

// ---------------------------------------------------------------- runtime

const StabTransform* StabilizerRuntime::lookup(const Clip& clip, int64_t frame, Rational fps, double& zoom)
{
    zoom = 1.0;
    if (!clip.stab.enabled || !clip.asset || clip.asset->isStill || clip.title)
        return nullptr;
    Entry& e = entries_[clip.id];
    if (!e.motion) {
        // look for a finished analysis, but only when something new could have been stored (a file-system call)
        if (e.looked && e.lookedGeneration == StabilizerStore::generation())
            return nullptr;
        e.looked = true;
        e.lookedGeneration = StabilizerStore::generation();
        e.motion = StabilizerStore::find(*clip.asset);
        if (!e.motion)
            return nullptr;
        e.settings.enabled = !clip.stab.enabled; // force a rebuild
    }
    const bool stale = !(e.settings == clip.stab) || e.sourceIn != clip.sourceIn || e.speed != clip.speed || e.duration != clip.duration ||
                       e.reverse != clip.reverse;
    if (stale) {
        const double t0 = clip.sourceTimeAt(clip.start, fps), t1 = clip.sourceTimeAt(clip.start + std::max<int64_t>(clip.duration - 1, 0), fps);
        const int first = int(std::lround(std::min(t0, t1) * e.motion->fps)), last = int(std::lround(std::max(t0, t1) * e.motion->fps));
        e.path = buildStabilizedPath(*e.motion, clip.stab, first, last);
        e.settings = clip.stab;
        e.sourceIn = clip.sourceIn;
        e.speed = clip.speed;
        e.duration = clip.duration;
        e.reverse = clip.reverse;
    }
    const int index = int(std::lround(clip.sourceTimeAt(frame, fps) * e.motion->fps));
    zoom = e.path.zoom;
    return e.path.at(index);
}

} // namespace cl
