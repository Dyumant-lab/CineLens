#include "Curves.h"

#include <algorithm>
#include <cmath>

namespace cl {

Curve normalizedCurve(const Curve& in, double minGap)
{
    std::vector<CurvePoint> pts;
    for (CurvePoint p : in.points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y))
            continue;
        p.x = std::clamp(p.x, 0.0, 1.0);
        pts.push_back(p);
    }
    std::stable_sort(pts.begin(), pts.end(), [](const CurvePoint& a, const CurvePoint& b) { return a.x < b.x; });
    Curve out;
    out.points.clear();
    for (const CurvePoint& p : pts) {
        if (!out.points.empty() && p.x - out.points.back().x < minGap)
            continue; // too close to the previous point
        out.points.push_back(p);
    }
    if (out.points.empty())
        return Curve{};
    out.points.front().x = 0.0;
    if (out.points.size() == 1)
        out.points.push_back({1.0, out.points.front().y});
    out.points.back().x = 1.0;
    return out;
}

namespace {

// Slopes at the control points for monotone cubic Hermite interpolation (Fritsch-Carlson, as used by
// PCHIP): zero where the data turns, harmonic mean of the neighbouring slopes elsewhere.
std::vector<double> pchipSlopes(const std::vector<CurvePoint>& p)
{
    const size_t n = p.size();
    std::vector<double> h(n - 1), d(n - 1), m(n);
    for (size_t k = 0; k + 1 < n; ++k) {
        h[k] = p[k + 1].x - p[k].x;
        d[k] = (p[k + 1].y - p[k].y) / h[k];
    }
    if (n == 2) {
        m[0] = m[1] = d[0];
        return m;
    }
    for (size_t k = 1; k + 1 < n; ++k) {
        if (d[k - 1] * d[k] <= 0) {
            m[k] = 0;
        } else {
            const double w1 = 2 * h[k] + h[k - 1], w2 = h[k] + 2 * h[k - 1];
            m[k] = (w1 + w2) / (w1 / d[k - 1] + w2 / d[k]);
        }
    }
    auto endSlope = [](double h0, double h1, double d0, double d1) {
        double s = ((2 * h0 + h1) * d0 - h0 * d1) / (h0 + h1);
        if (s * d0 <= 0)
            s = 0;
        else if (d0 * d1 <= 0 && std::abs(s) > 3 * std::abs(d0))
            s = 3 * d0;
        return s;
    };
    m[0] = endSlope(h[0], h[1], d[0], d[1]);
    m[n - 1] = endSlope(h[n - 2], h[n - 3], d[n - 2], d[n - 3]); // n >= 3 here
    return m;
}

} // namespace

double evalCurve(const Curve& curve, double x)
{
    const Curve c = normalizedCurve(curve);
    const auto& p = c.points;
    x = std::clamp(x, 0.0, 1.0);
    if (x <= p.front().x)
        return p.front().y;
    if (x >= p.back().x)
        return p.back().y;
    const std::vector<double> m = pchipSlopes(p);
    size_t k = size_t(std::upper_bound(p.begin(), p.end(), x, [](double v, const CurvePoint& q) { return v < q.x; }) - p.begin()) - 1;
    const double h = p[k + 1].x - p[k].x, t = (x - p[k].x) / h;
    const double t2 = t * t, t3 = t2 * t;
    return (2 * t3 - 3 * t2 + 1) * p[k].y + (t3 - 2 * t2 + t) * h * m[k] + (-2 * t3 + 3 * t2) * p[k + 1].y + (t3 - t2) * h * m[k + 1];
}

std::vector<float> buildCurveTable(const Curve& curve, int size)
{
    const Curve c = normalizedCurve(curve);
    const auto& p = c.points;
    const std::vector<double> m = pchipSlopes(p);
    std::vector<float> table;
    table.resize(static_cast<size_t>(size));
    size_t k = 0;
    for (int i = 0; i < size; ++i) {
        const double x = double(i) / double(size - 1);
        while (k + 2 < p.size() && x > p[k + 1].x)
            ++k;
        const double h = p[k + 1].x - p[k].x, t = std::clamp((x - p[k].x) / h, 0.0, 1.0);
        const double t2 = t * t, t3 = t2 * t;
        table[size_t(i)] = float((2 * t3 - 3 * t2 + 1) * p[k].y + (t3 - 2 * t2 + t) * h * m[k] +
                                 (-2 * t3 + 3 * t2) * p[k + 1].y + (t3 - t2) * h * m[k + 1]);
    }
    return table;
}

} // namespace cl
