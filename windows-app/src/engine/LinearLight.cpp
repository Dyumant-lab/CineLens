#include "LinearLight.h"

#include "FFmpeg.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <thread>
#include <vector>

namespace cl {

namespace {

constexpr int kSize = 65536;
constexpr double kBreakGamma = 4.5 * 0.018053968510807; // encoded value where the linear segment ends
constexpr double kA = 1.09929682680944, kB = 0.09929682680944;

double decode(double v) // Rec.709 encoded -> linear
{
    return v < kBreakGamma ? v / 4.5 : std::pow((v + kB) / kA, 1.0 / 0.45);
}

double encode(double l) // linear -> Rec.709 encoded
{
    return l < 0.018053968510807 ? 4.5 * l : kA * std::pow(l, 0.45) - kB;
}

struct Tables {
    std::vector<float> toLinear, toGamma;
    float eight[256];
    Tables() : toLinear(kSize + 1), toGamma(kSize + 1)
    {
        for (int i = 0; i <= kSize; ++i) {
            toLinear[size_t(i)] = float(decode(double(i) / kSize));
            toGamma[size_t(i)] = float(encode(double(i) / kSize));
        }
        for (int i = 0; i < 256; ++i)
            eight[i] = float(decode(double(i) / 255.0));
    }
};

const Tables& tables()
{
    static const Tables t;
    return t;
}

inline float lookup(const std::vector<float>& t, float v)
{
    const float p = v * float(kSize);
    const int i = std::min(int(p), kSize - 1);
    const float f = p - float(i);
    return t[size_t(i)] + (t[size_t(i) + 1] - t[size_t(i)]) * f;
}

void convertPlanes(AVFrame* f, bool toLinear)
{
    const Tables& t = tables();
    auto rows = [&](int from, int to) {
        for (int p = 0; p < 3; ++p)
            for (int y = from; y < to; ++y) {
                float* row = reinterpret_cast<float*>(f->data[p] + size_t(y) * f->linesize[p]);
                for (int x = 0; x < f->width; ++x) {
                    const float v = row[x], m = std::abs(v); // the curve is mirrored below zero, so out-of-gamut values survive
                    float out;
                    if (m <= 1.0f)
                        out = lookup(toLinear ? t.toLinear : t.toGamma, m);
                    else
                        out = toLinear ? float(decode(double(m))) : float(encode(double(m)));
                    row[x] = v < 0.0f ? -out : out;
                }
            }
    };
    const int threads = f->height >= 256 ? int(std::clamp(std::thread::hardware_concurrency(), 1u, 8u)) : 1;
    if (threads <= 1) {
        rows(0, f->height);
        return;
    }
    std::vector<std::thread> pool;
    for (int k = 1; k < threads; ++k)
        pool.emplace_back(rows, f->height * k / threads, f->height * (k + 1) / threads);
    rows(0, f->height / threads);
    for (std::thread& th : pool)
        th.join();
}

} // namespace

float gammaToLinear(float v)
{
    const float m = std::abs(v);
    const float out = m <= 1.0f ? lookup(tables().toLinear, m) : float(decode(double(m)));
    return v < 0.0f ? -out : out;
}

float linearToGamma(float v)
{
    const float m = std::abs(v);
    const float out = m <= 1.0f ? lookup(tables().toGamma, m) : float(encode(double(m)));
    return v < 0.0f ? -out : out;
}

void planesToLinear(AVFrame* f)
{
    convertPlanes(f, true);
}

void planesToGamma(AVFrame* f)
{
    convertPlanes(f, false);
}

const float* linearFrom8bit()
{
    return tables().eight;
}

} // namespace cl
