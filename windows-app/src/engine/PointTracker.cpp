#include "PointTracker.h"

#include "Renderer.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace cl {

namespace {

struct Img {
    int w = 0, h = 0;
    std::vector<float> v;
    float at(int x, int y) const { return v[size_t(std::clamp(y, 0, h - 1)) * size_t(w) + size_t(std::clamp(x, 0, w - 1))]; }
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
    while (p.lv.size() < 5 && std::min(p.lv.back().w, p.lv.back().h) >= 96)
        p.lv.push_back(downscale2(p.lv.back()));
    return p;
}

constexpr int kRadius = 15; // 31 x 31 window

struct LkResult {
    bool ok = false;
    float x = 0, y = 0;
    float residual = 1e9f; // mean absolute grey difference over the window at the end
};

// Where the point (px, py) of A went in B. `guess` is the expected displacement (level 0 pixels); `levels` how many pyramid levels
// to use (1: level 0 only, for refining near a good guess).
LkResult lk(const Pyramid& A, const Pyramid& B, float px, float py, float guessX, float guessY, int levels)
{
    constexpr int R = kRadius, N = (2 * R + 1) * (2 * R + 1);
    const int top = std::min<int>(levels, int(std::min(A.lv.size(), B.lv.size()))) - 1;
    float gx = guessX / float(1 << top), gy = guessY / float(1 << top);
    std::vector<float> I(static_cast<size_t>(N)), Ix(static_cast<size_t>(N)), Iy(static_cast<size_t>(N));
    for (int L = top; L >= 0; --L) {
        const float s = 1.0f / float(1 << L);
        const float x = px * s, y = py * s;
        const Img &a = A.lv[size_t(L)], &b = B.lv[size_t(L)];
        if (x < R + 2 || y < R + 2 || x > a.w - R - 3 || y > a.h - R - 3) {
            if (L == 0)
                return {};
            gx *= 2; // a coarse level has no room around a point near the edge: skip it
            gy *= 2;
            continue;
        }
        double sxx = 0, sxy = 0, syy = 0;
        int n = 0;
        for (int j = -R; j <= R; ++j)
            for (int i = -R; i <= R; ++i, ++n) {
                const float xx = x + float(i), yy = y + float(j);
                I[size_t(n)] = bilinear(a, xx, yy);
                Ix[size_t(n)] = 0.5f * (bilinear(a, xx + 1, yy) - bilinear(a, xx - 1, yy));
                Iy[size_t(n)] = 0.5f * (bilinear(a, xx, yy + 1) - bilinear(a, xx, yy - 1));
                sxx += double(Ix[size_t(n)]) * Ix[size_t(n)];
                sxy += double(Ix[size_t(n)]) * Iy[size_t(n)];
                syy += double(Iy[size_t(n)]) * Iy[size_t(n)];
            }
        const double det = sxx * syy - sxy * sxy;
        const double minEig = 0.5 * ((sxx + syy) - std::sqrt((sxx - syy) * (sxx - syy) + 4 * sxy * sxy)) / N;
        if (det < 1e-9 || minEig < 0.3)
            return {};
        for (int it = 0; it < 20; ++it) {
            double bx = 0, by = 0;
            n = 0;
            for (int j = -R; j <= R; ++j)
                for (int i = -R; i <= R; ++i, ++n) {
                    const float r = I[size_t(n)] - bilinear(b, x + gx + float(i), y + gy + float(j));
                    bx += double(Ix[size_t(n)]) * r;
                    by += double(Iy[size_t(n)]) * r;
                }
            const double dx = (syy * bx - sxy * by) / det, dy = (sxx * by - sxy * bx) / det;
            gx += float(dx);
            gy += float(dy);
            if (std::abs(gx) > 0.6f * float(b.w) || std::abs(gy) > 0.6f * float(b.h))
                return {};
            if (dx * dx + dy * dy < 1e-5)
                break;
        }
        if (L > 0) {
            gx *= 2;
            gy *= 2;
        }
    }
    LkResult out;
    out.x = px + gx;
    out.y = py + gy;
    const Img &a0 = A.lv[0], &b0 = B.lv[0];
    if (out.x < R + 2 || out.y < R + 2 || out.x > b0.w - R - 3 || out.y > b0.h - R - 3)
        return {};
    double diff = 0;
    for (int j = -R; j <= R; j += 2)
        for (int i = -R; i <= R; i += 2)
            diff += std::abs(bilinear(a0, px + float(i), py + float(j)) - bilinear(b0, out.x + float(i), out.y + float(j)));
    out.residual = float(diff / (((2 * R + 1) / 2 + 1) * ((2 * R + 1) / 2 + 1)));
    out.ok = true;
    return out;
}

} // namespace

bool TrackPath::at(double sourceFrame, double& px, double& py, double& conf) const
{
    if (x.empty())
        return false;
    const double f = std::clamp(sourceFrame - first, 0.0, double(x.size() - 1));
    const int i = int(std::floor(f));
    const int j = std::min(i + 1, int(x.size()) - 1);
    const double t = f - i;
    px = x[size_t(i)] * (1 - t) + x[size_t(j)] * t;
    py = y[size_t(i)] * (1 - t) + y[size_t(j)] * t;
    conf = std::min(confidence[size_t(i)], confidence[size_t(j)]);
    return true;
}

double TrackPath::followedShare() const
{
    if (x.empty())
        return 0;
    int followed = 0;
    for (float c : confidence)
        followed += c > 0.5f;
    return double(followed) / double(x.size());
}

TrackPath trackPoint(const GrayFrameFn& frame, int first, int last, int anchor, double x0, double y0, double fps, const AnalysisProgress& progress)
{
    TrackPath path;
    path.fps = fps;
    first = std::min(first, anchor);
    last = std::max(last, anchor);
    path.first = first;
    const int total = last - first + 1;
    path.x.assign(size_t(total), float(x0));
    path.y.assign(size_t(total), float(y0));
    path.confidence.assign(size_t(total), 0.0f);

    GrayImage g;
    if (!frame(anchor, g) || g.w < 64 || g.h < 64)
        return TrackPath{};
    const int W = g.w, H = g.h;
    const Pyramid anchorPyr = buildPyramid(g);
    const float ax = float(x0 * W), ay = float(y0 * H);
    path.confidence[size_t(anchor - first)] = 1.0f;

    int done = 0;
    auto walk = [&](int direction) -> bool {
        Pyramid prev = anchorPyr;
        Pyramid anchorLook = anchorPyr;   // the point as it looked when last (re)anchored
        float anchorX = ax, anchorY = ay; // its position in that picture
        float cx = ax, cy = ay;           // last good position
        bool lost = false;
        for (int i = anchor + direction; i >= first && i <= last; i += direction) {
            GrayImage gi;
            if (!frame(i, gi) || gi.w != W || gi.h != H) {
                // no more frames: hold the last position for the rest
                for (int k = i; k >= first && k <= last; k += direction) {
                    path.x[size_t(k - first)] = cx / float(W);
                    path.y[size_t(k - first)] = cy / float(H);
                }
                return true;
            }
            const Pyramid cur = buildPyramid(gi);
            float nx = cx, ny = cy, conf = 0;
            if (!lost) {
                // frame to frame, checked by tracking back
                const LkResult step = lk(prev, cur, cx, cy, 0, 0, 5);
                bool good = false;
                if (step.ok) {
                    const LkResult back = lk(cur, prev, step.x, step.y, 0, 0, 5);
                    good = back.ok && std::hypot(back.x - cx, back.y - cy) < 1.0f && step.residual < 25.0f;
                    if (good) {
                        nx = step.x;
                        ny = step.y;
                        conf = 1.0f;
                        // against the look at the anchor: no drift
                        const LkResult ref = lk(anchorLook, cur, anchorX, anchorY, nx - anchorX, ny - anchorY, 1);
                        if (ref.ok && ref.residual < 14.0f && std::hypot(ref.x - nx, ref.y - ny) < 5.0f) {
                            nx = ref.x;
                            ny = ref.y;
                        } else if (!ref.ok || ref.residual >= 14.0f) {
                            anchorLook = cur; // it looks different now: take the new look as the reference
                            anchorX = nx;
                            anchorY = ny;
                        }
                    }
                }
                if (!good)
                    lost = true;
            }
            if (lost) {
                // look for it again by its look at the last anchor, near where it was
                const LkResult found = lk(anchorLook, cur, anchorX, anchorY, cx - anchorX, cy - anchorY, 4);
                if (found.ok && found.residual < 12.0f) {
                    nx = found.x;
                    ny = found.y;
                    conf = 1.0f;
                    lost = false;
                } else {
                    nx = cx;
                    ny = cy;
                    conf = 0.0f;
                }
            }
            if (conf > 0) {
                cx = nx;
                cy = ny;
            }
            path.x[size_t(i - first)] = cx / float(W);
            path.y[size_t(i - first)] = cy / float(H);
            path.confidence[size_t(i - first)] = conf;
            prev = cur;
            ++done;
            if (progress && !progress(done, total))
                return false;
        }
        return true;
    };
    if (!walk(+1) || !walk(-1))
        return TrackPath{};
    return path;
}

// ---------------------------------------------------------------- attaching

namespace {

// Ramer-Douglas-Peucker on (frame, value): keeps the keys that matter.
void thin(const std::vector<std::pair<double, double>>& pts, double tolerance, std::vector<bool>& keep, size_t lo, size_t hi)
{
    if (hi <= lo + 1)
        return;
    double worst = 0;
    size_t at = lo;
    for (size_t i = lo + 1; i < hi; ++i) {
        const double t = (pts[i].first - pts[lo].first) / (pts[hi].first - pts[lo].first);
        const double d = std::abs(pts[i].second - (pts[lo].second + (pts[hi].second - pts[lo].second) * t));
        if (d > worst) {
            worst = d;
            at = i;
        }
    }
    if (worst > tolerance) {
        keep[at] = true;
        thin(pts, tolerance, keep, lo, at);
        thin(pts, tolerance, keep, at, hi);
    }
}

void writeKeys(Param& p, const std::vector<std::pair<double, double>>& pts, double tolerance)
{
    p.keys.clear();
    if (pts.empty())
        return;
    std::vector<bool> keep(pts.size(), false);
    keep.front() = keep.back() = true;
    thin(pts, tolerance, keep, 0, pts.size() - 1);
    for (size_t i = 0; i < pts.size(); ++i)
        if (keep[i])
            p.keys.push_back({pts[i].first, pts[i].second, Ease::Linear});
    p.value = p.keys.front().value;
}

} // namespace

bool attachToTrack(const Sequence& seq, const Clip& footage, const TrackPath& track, Clip& target, int64_t anchorFrame, double tolerancePx)
{
    if (track.frames() == 0 || !footage.asset)
        return false;
    const int64_t from = std::max(target.start, footage.start), to = std::min(target.end(), footage.end());
    if (from >= to)
        return false;
    const int dispW = footage.asset->displayWidth(), dispH = footage.asset->displayHeight();
    auto pointAt = [&](int64_t f, double& sx, double& sy) {
        double px, py, conf;
        if (!track.at(footage.sourceTimeAt(f, seq.fps) * track.fps, px, py, conf))
            return false;
        const Placement pl = placeClip(footage, dispW, dispH, seq.width, seq.height, double(f - footage.start));
        sx = pl.x + px * pl.w;
        sy = pl.y + py * pl.h;
        return true;
    };
    const int64_t reference = std::clamp(anchorFrame, from, to - 1);
    double rx, ry;
    if (!pointAt(reference, rx, ry))
        return false;
    // where the target's centre is, relative to the point, at the reference frame
    const double relRef = double(reference - target.start);
    const double offX = 0.5 * seq.width + target.posX.at(relRef) - rx, offY = 0.5 * seq.height + target.posY.at(relRef) - ry;
    std::vector<std::pair<double, double>> xs, ys;
    for (int64_t f = from; f < to; ++f) {
        double sx, sy;
        if (!pointAt(f, sx, sy))
            continue;
        const double rel = double(f - target.start);
        xs.push_back({rel, sx + offX - 0.5 * seq.width});
        ys.push_back({rel, sy + offY - 0.5 * seq.height});
    }
    if (xs.size() < 2)
        return false;
    writeKeys(target.posX, xs, tolerancePx);
    writeKeys(target.posY, ys, tolerancePx);
    return true;
}

} // namespace cl
