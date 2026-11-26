#include "HdrConvert.h"
#include "Parallel.h"

#include "FFmpeg.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <thread>
#include <tuple>

namespace cl {

namespace {

constexpr double kReferenceWhiteNits = 203.0; // BT.2408
constexpr double kPeakNits = 1000.0;          // assumed mastering peak, for both PQ and HLG
constexpr double kPeak = kPeakNits / kReferenceWhiteNits; // in SDR-white units
constexpr double kKnee = 0.7;

constexpr int kEotfSize = 16384;
constexpr int kOetfSize = 65536;
constexpr int kGainSize = 8192;

double pqEotf(double e) // encoded 0..1 -> absolute nits
{
    constexpr double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 4096.0 * 128.0, c1 = 3424.0 / 4096.0, c2 = 2413.0 / 4096.0 * 32.0,
                     c3 = 2392.0 / 4096.0 * 32.0;
    const double p = std::pow(std::clamp(e, 0.0, 1.0), 1.0 / m2);
    return 10000.0 * std::pow(std::max(p - c1, 0.0) / (c2 - c3 * p), 1.0 / m1);
}

double hlgInverseOetf(double e) // encoded 0..1 -> scene light 0..1
{
    constexpr double a = 0.17883277, b = 0.28466892, c = 0.55991073;
    e = std::clamp(e, 0.0, 1.0);
    return e <= 0.5 ? e * e / 3.0 : (std::exp((e - c) / a) + b) / 12.0;
}

double rec709Oetf(double l)
{
    return l < 0.018053968510807 ? 4.5 * l : 1.09929682680944 * std::pow(l, 0.45) - 0.09929682680944;
}

inline float lookup(const std::vector<float>& t, float x, float scale) // linear interpolation, x in 0..1
{
    const float p = std::clamp(x, 0.0f, 1.0f) * scale;
    const int i = std::min(int(p), int(t.size()) - 2);
    const float f = p - float(i);
    return t[size_t(i)] + (t[size_t(i) + 1] - t[size_t(i)]) * f;
}

} // namespace

namespace {

double pqEncode(double nits) // absolute nits -> PQ signal 0..1
{
    constexpr double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 4096.0 * 128.0, c1 = 3424.0 / 4096.0, c2 = 2413.0 / 4096.0 * 32.0,
                     c3 = 2392.0 / 4096.0 * 32.0;
    const double y = std::pow(std::clamp(nits / 10000.0, 0.0, 1.0), m1);
    return std::pow((c1 + c2 * y) / (1.0 + c3 * y), m2);
}

double hlgOetf(double e) // scene light 0..1 -> HLG signal 0..1
{
    constexpr double a = 0.17883277, b = 0.28466892, c = 0.55991073;
    e = std::clamp(e, 0.0, 1.0);
    return e <= 1.0 / 12.0 ? std::sqrt(3.0 * e) : a * std::log(12.0 * e - b) + c;
}

constexpr int kEncodeSize = 16384;

} // namespace

SdrToHdr::SdrToHdr(int transfer) : hlg_(transfer == AVCOL_TRC_ARIB_STD_B67)
{
    invOetf709_.resize(kOetfSize + 1);
    for (int i = 0; i <= kOetfSize; ++i) {
        const double v = double(i) / kOetfSize;
        invOetf709_[size_t(i)] = float(v < 4.5 * 0.018053968510807 ? v / 4.5 : std::pow((v + 0.09929682680944) / 1.09929682680944, 1.0 / 0.45));
    }
    encode_.resize(kEncodeSize + 1);
    for (int i = 0; i <= kEncodeSize; ++i) {
        const double t = double(i) / kEncodeSize;
        encode_[size_t(i)] = float(hlg_ ? hlgOetf(t * t) : pqEncode(std::pow(t, 4.0) * 10000.0));
    }
}

void SdrToHdr::map(float& r, float& g, float& b) const
{
    auto linear = [this](float v) {
        if (v <= 0.0f)
            return 0.0f;
        return v <= 1.0f ? lookup(invOetf709_, v, kOetfSize) : float(std::pow((double(v) + 0.09929682680944) / 1.09929682680944, 1.0 / 0.45));
    };
    const float lr = linear(r), lg = linear(g), lb = linear(b); // display light, SDR white = 1.0
    // Rec.709 -> BT.2020 primaries, then to nits (SDR white = 203 nits)
    const float scale = float(kReferenceWhiteNits);
    float R = (0.627404f * lr + 0.329283f * lg + 0.043313f * lb) * scale;
    float G = (0.069097f * lr + 0.919540f * lg + 0.011362f * lb) * scale;
    float B = (0.016391f * lr + 0.088013f * lg + 0.895595f * lb) * scale;
    if (!hlg_) {
        auto pq = [this](float nits) {
            const float x = std::clamp(nits / 10000.0f, 0.0f, 1.0f);
            return lookup(encode_, std::sqrt(std::sqrt(x)), kEncodeSize);
        };
        r = pq(R);
        g = pq(G);
        b = pq(B);
        return;
    }
    // HLG: undo the system gamma. display = 1000 * Ys^0.2 * E  =>  E = (display / 1000) / Yd^(1/6)
    const double yd = (0.2627 * R + 0.6780 * G + 0.0593 * B) / kPeakNits;
    if (yd <= 0.0) {
        r = g = b = 0.0f;
        return;
    }
    const float k = float(1.0 / (kPeakNits * std::pow(yd, 1.0 / 6.0)));
    auto hlg = [this](float e) { return lookup(encode_, std::sqrt(std::clamp(e, 0.0f, 1.0f)), kEncodeSize); };
    r = hlg(R * k);
    g = hlg(G * k);
    b = hlg(B * k);
}

void SdrToHdr::convertFrame(AVFrame* f) const
{
    auto rows = [this, f](int from, int to) {
        for (int y = from; y < to; ++y) {
            float* g = reinterpret_cast<float*>(f->data[0] + size_t(y) * f->linesize[0]);
            float* b = reinterpret_cast<float*>(f->data[1] + size_t(y) * f->linesize[1]);
            float* r = reinterpret_cast<float*>(f->data[2] + size_t(y) * f->linesize[2]);
            for (int x = 0; x < f->width; ++x)
                map(r[x], g[x], b[x]);
        }
    };
    const int threads = f->height >= 256 ? int(std::clamp(std::thread::hardware_concurrency(), 1u, 8u)) : 1;
    if (threads <= 1) {
        rows(0, f->height);
        return;
    }
    std::vector<std::thread> pool;
    for (int t = 1; t < threads; ++t)
        pool.emplace_back(rows, f->height * t / threads, f->height * (t + 1) / threads);
    rows(0, f->height / threads);
    for (std::thread& th : pool)
        th.join();
}

bool isHdrTransfer(int trc)
{
    return trc == AVCOL_TRC_SMPTE2084 || trc == AVCOL_TRC_ARIB_STD_B67;
}

double HdrToSdr::rollOff(double x)
{
    if (x <= kKnee)
        return x;
    const double u = (x - kKnee) / (1.0 - kKnee), w = (kPeak - kKnee) / (1.0 - kKnee);
    return std::min(1.0, kKnee + (1.0 - kKnee) * u * (1.0 + u / (w * w)) / (1.0 + u));
}

HdrToSdr::HdrToSdr(int transfer, int primaries, bool keepHighlights, bool referenceWhite)
    : hlg_(transfer == AVCOL_TRC_ARIB_STD_B67), keep_(keepHighlights), clip_(referenceWhite && !keepHighlights)
{
    static const float bt2020To709[9] = {1.660491f, -0.587641f, -0.072850f, -0.124550f, 1.132900f, -0.008349f,
                                         -0.018151f, -0.100579f, 1.118730f};
    static const float p3To709[9] = {1.224940f, -0.224940f, 0.0f, -0.042057f, 1.042057f, 0.0f, -0.019638f, -0.078636f, 1.098274f};
    static const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const float* m = primaries == AVCOL_PRI_BT709 ? identity : primaries == AVCOL_PRI_SMPTE432 ? p3To709 : bt2020To709;
    std::copy(m, m + 9, matrix_);
    if (primaries == AVCOL_PRI_BT709) {
        lumaWeights_[0] = 0.2126f; lumaWeights_[1] = 0.7152f; lumaWeights_[2] = 0.0722f;
    } else if (primaries == AVCOL_PRI_SMPTE432) {
        lumaWeights_[0] = 0.2095f; lumaWeights_[1] = 0.7216f; lumaWeights_[2] = 0.0689f;
    } else {
        lumaWeights_[0] = 0.2627f; lumaWeights_[1] = 0.6780f; lumaWeights_[2] = 0.0593f;
    }

    eotf_.resize(kEotfSize + 1);
    for (int i = 0; i <= kEotfSize; ++i) {
        const double e = double(i) / kEotfSize;
        eotf_[size_t(i)] = float(hlg_ ? hlgInverseOetf(e) : pqEotf(e) / kReferenceWhiteNits);
    }
    oetf_.resize(kOetfSize + 1);
    for (int i = 0; i <= kOetfSize; ++i)
        oetf_[size_t(i)] = float(rec709Oetf(double(i) / kOetfSize));
    ootfGain_.resize(kGainSize + 1);
    for (int i = 0; i <= kGainSize; ++i) // system gamma 1.2 at 1000 nits: display = 1000 * Ys^0.2 * E, in SDR-white units
        ootfGain_[size_t(i)] = float(std::pow(double(i) / kGainSize, 0.2) * kPeak);
}

void HdrToSdr::map(float& r, float& g, float& b) const
{
    // 1-2. display light in SDR-white units (reference white = 1.0)
    float lr = lookup(eotf_, r, kEotfSize), lg = lookup(eotf_, g, kEotfSize), lb = lookup(eotf_, b, kEotfSize);
    if (hlg_) {
        const float ys = lumaWeights_[0] * lr + lumaWeights_[1] * lg + lumaWeights_[2] * lb;
        const float gain = lookup(ootfGain_, ys, kGainSize);
        lr *= gain;
        lg *= gain;
        lb *= gain;
    }
    // 3. primaries
    float R = matrix_[0] * lr + matrix_[1] * lg + matrix_[2] * lb;
    float G = matrix_[3] * lr + matrix_[4] * lg + matrix_[5] * lb;
    float B = matrix_[6] * lr + matrix_[7] * lg + matrix_[8] * lb;
    float y = 0.2126f * R + 0.7152f * G + 0.0722f * B;
    if (y <= 0.0f) {
        r = g = b = 0.0f;
        return;
    }
    const float low = std::min({R, G, B});
    if (low < 0.0f) { // outside the Rec.709 gamut: desaturate towards the luminance until nothing is negative
        const float t = y / (y - low);
        R = y + (R - y) * t;
        G = y + (G - y) * t;
        B = y + (B - y) * t;
    }
    // 4. highlight roll-off on the luminance, hue kept (HDR export keeps the highlights as they are)
    const float y2 = keep_ ? y : (clip_ ? std::min(y, 1.0f) : float(rollOff(double(y))));
    const float s = y2 / y;
    R *= s;
    G *= s;
    B *= s;
    const float high = std::max({R, G, B});
    if (!keep_ && high > 1.0f) { // a very saturated bright colour: desaturate towards the new luminance so nothing exceeds 1
        const float t = y2 >= 1.0f ? 0.0f : (1.0f - y2) / (high - y2);
        R = y2 + (R - y2) * t;
        G = y2 + (G - y2) * t;
        B = y2 + (B - y2) * t;
    }
    // 5. Rec.709 transfer
    // (above 1.0 the table ends: HDR export keeps going with the same formula)
    r = R <= 1.0f ? lookup(oetf_, R, kOetfSize) : float(rec709Oetf(double(R)));
    g = G <= 1.0f ? lookup(oetf_, G, kOetfSize) : float(rec709Oetf(double(G)));
    b = B <= 1.0f ? lookup(oetf_, B, kOetfSize) : float(rec709Oetf(double(B)));
}

void HdrToSdr::convertFrame(AVFrame* f) const
{
    auto rows = [this, f](int from, int to) {
        for (int y = from; y < to; ++y) {
            float* g = reinterpret_cast<float*>(f->data[0] + size_t(y) * f->linesize[0]);
            float* b = reinterpret_cast<float*>(f->data[1] + size_t(y) * f->linesize[1]);
            float* r = reinterpret_cast<float*>(f->data[2] + size_t(y) * f->linesize[2]);
            for (int x = 0; x < f->width; ++x)
                map(r[x], g[x], b[x]);
        }
    };
    // Every pixel is independent: spread the rows over the cores (a Full HD frame is two million pixels).
    parallelRows(f->height, rows);
}

void HdrToSdr::convertRgba8(uint8_t* px, int stride, int w, int h) const
{
    constexpr float k = 1.0f / 255.0f;
    parallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            uint8_t* p = px + size_t(y) * stride;
            for (int x = 0; x < w; ++x, p += 4) {
                float r = p[0] * k, g = p[1] * k, b = p[2] * k;
                map(r, g, b);
                p[0] = uint8_t(std::clamp(r * 255.0f + 0.5f, 0.0f, 255.0f));
                p[1] = uint8_t(std::clamp(g * 255.0f + 0.5f, 0.0f, 255.0f));
                p[2] = uint8_t(std::clamp(b * 255.0f + 0.5f, 0.0f, 255.0f));
            }
        }
    });
}

const HdrToSdr* hdrConverterFor(const AVFrame* frame, bool keepHighlights, bool referenceWhite)
{
    if (!frame || !isHdrTransfer(frame->color_trc))
        return nullptr;
    int primaries = frame->color_primaries;
    if (primaries != AVCOL_PRI_BT709 && primaries != AVCOL_PRI_SMPTE432)
        primaries = AVCOL_PRI_BT2020; // untagged or BT.2020
    static std::mutex mutex;
    static std::map<std::tuple<int, int, bool, bool>, std::unique_ptr<HdrToSdr>> cache;
    std::lock_guard<std::mutex> lock(mutex);
    auto& slot = cache[{int(frame->color_trc), primaries, keepHighlights, referenceWhite}];
    if (!slot)
        slot = std::make_unique<HdrToSdr>(int(frame->color_trc), primaries, keepHighlights, referenceWhite);
    return slot.get();
}

} // namespace cl
