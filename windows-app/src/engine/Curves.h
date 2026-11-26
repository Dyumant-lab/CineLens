#pragma once

#include "Model.h"

#include <vector>

namespace cl {

// Brings user-edited points into a valid curve: sorted by x, limited to 0..1 in x, endpoints at x = 0 and
// x = 1, points closer than `minGap` in x merged. Always returns at least two points.
Curve normalizedCurve(const Curve& curve, double minGap = 1e-4);

// The curve's output for input x (0..1) by monotone cubic interpolation (PCHIP): it passes exactly
// through every control point and, if the points rise, never dips or overshoots between them.
double evalCurve(const Curve& curve, double x);

// The curve sampled at x = i / (size - 1), i = 0 .. size-1. Look values up with linear interpolation.
std::vector<float> buildCurveTable(const Curve& curve, int size = 4097);

// Applies a table from buildCurveTable to one value. Values outside 0..1 keep their distance from the
// edge (the curve's offset at 0 or 1 is carried over), so highlights above 1.0 are not clipped.
inline float lookupCurve(const std::vector<float>& table, float v)
{
    const int last = int(table.size()) - 1;
    const float c = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    const float t = c * float(last);
    int i = int(t);
    if (i >= last)
        i = last - 1;
    const float f = t - float(i);
    const float y = table[size_t(i)] * (1.0f - f) + table[size_t(i) + 1] * f;
    return y + (v - c);
}

} // namespace cl
