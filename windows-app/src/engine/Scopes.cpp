#include "Scopes.h"

#include <algorithm>
#include <cmath>

namespace cl {

int lumaLevel(int r, int g, int b)
{
    // 0.2126 R + 0.7152 G + 0.0722 B in integers (weights x 65536), rounded.
    return (13933 * r + 46871 * g + 4732 * b + 32768) >> 16;
}

Waveform computeWaveform(const uint8_t* rgba, int width, int height, int stride, ScopeChannel channel, int columns)
{
    Waveform w;
    columns = std::max(1, std::min(columns, std::max(1, width)));
    w.columns = columns;
    w.counts.assign(size_t(columns) * 256, 0);
    if (!rgba || width <= 0 || height <= 0)
        return w;
    for (int y = 0; y < height; ++y) {
        const uint8_t* p = rgba + size_t(y) * stride;
        for (int x = 0; x < width; ++x, p += 4) {
            int level;
            switch (channel) {
            case ScopeChannel::Red: level = p[0]; break;
            case ScopeChannel::Green: level = p[1]; break;
            case ScopeChannel::Blue: level = p[2]; break;
            default: level = lumaLevel(p[0], p[1], p[2]); break;
            }
            const int column = int((int64_t(x) * columns) / width);
            ++w.counts[size_t(column) * 256 + size_t(level)];
        }
    }
    w.maxCount = *std::max_element(w.counts.begin(), w.counts.end());
    return w;
}

void vectorscopePosition(double r, double g, double b, double& x, double& y)
{
    const double luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
    const double cb = (b - luma) / 1.8556; // -0.5 .. 0.5
    const double cr = (r - luma) / 1.5748;
    x = cb + 0.5;
    y = 0.5 - cr;
}

Vectorscope computeVectorscope(const uint8_t* rgba, int width, int height, int stride, int size)
{
    Vectorscope v;
    v.size = std::max(8, size);
    v.counts.assign(size_t(v.size) * size_t(v.size), 0);
    if (!rgba || width <= 0 || height <= 0)
        return v;
    const double scale = double(v.size - 1);
    for (int y = 0; y < height; ++y) {
        const uint8_t* p = rgba + size_t(y) * stride;
        for (int x = 0; x < width; ++x, p += 4) {
            double fx, fy;
            vectorscopePosition(p[0] / 255.0, p[1] / 255.0, p[2] / 255.0, fx, fy);
            const int bx = std::clamp(int(std::lround(fx * scale)), 0, v.size - 1);
            const int by = std::clamp(int(std::lround(fy * scale)), 0, v.size - 1);
            ++v.counts[size_t(by) * size_t(v.size) + size_t(bx)];
        }
    }
    v.maxCount = *std::max_element(v.counts.begin(), v.counts.end());
    return v;
}

Histogram computeHistogram(const uint8_t* rgba, int width, int height, int stride)
{
    Histogram h;
    if (!rgba || width <= 0 || height <= 0)
        return h;
    for (int y = 0; y < height; ++y) {
        const uint8_t* p = rgba + size_t(y) * stride;
        for (int x = 0; x < width; ++x, p += 4) {
            ++h.bins[0][p[0]];
            ++h.bins[1][p[1]];
            ++h.bins[2][p[2]];
            ++h.bins[3][lumaLevel(p[0], p[1], p[2])];
        }
    }
    for (auto& channel : h.bins)
        for (uint32_t c : channel)
            h.maxCount = std::max(h.maxCount, c);
    return h;
}

} // namespace cl
