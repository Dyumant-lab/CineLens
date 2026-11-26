#include "Limiter.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace cl {

namespace {

constexpr int kTaps = 16; // taps per phase: 64 in all, a Kaiser-windowed sinc cut at the original Nyquist
constexpr double kPi = 3.14159265358979323846;

double besselI0(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 60; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < 1e-18 * sum)
            break;
    }
    return sum;
}

// phase p (0..3) gives the signal at (newest - kDelay + p / 4); the window holds the last 16 samples, oldest first.
const std::array<std::array<float, kTaps>, 4>& phaseTaps()
{
    static const auto taps = [] {
        std::array<std::array<float, kTaps>, 4> t{};
        const double beta = 9.0, half = TruePeakDetector::kDelay;
        for (int p = 0; p < 4; ++p) {
            double sum = 0;
            std::array<double, kTaps> h{};
            for (int m = 0; m < kTaps; ++m) {
                const double d = m - 7.0 - p / 4.0; // distance in samples from the interpolated point
                const double sinc = std::abs(d) < 1e-12 ? 1.0 : std::sin(kPi * d) / (kPi * d);
                const double r = d / half;
                const double w = std::abs(r) >= 1 ? 0.0 : besselI0(beta * std::sqrt(1 - r * r)) / besselI0(beta);
                h[size_t(m)] = sinc * w;
                sum += h[size_t(m)];
            }
            for (int m = 0; m < kTaps; ++m)
                t[size_t(p)][size_t(m)] = float(h[size_t(m)] / sum); // unity gain at DC for every phase
        }
        return t;
    }();
    return taps;
}

} // namespace

TruePeakDetector::TruePeakDetector() { phaseTaps(); }

float TruePeakDetector::push(float left, float right)
{
    const float in[2] = {left, right};
    float peak = 0;
    for (int ch = 0; ch < 2; ++ch) {
        float* h = hist_[ch];
        h[w_] = h[w_ + 16] = in[ch];
        const float* window = h + w_ + 1; // oldest ... newest
        for (const auto& taps : phaseTaps()) {
            float acc = 0;
            for (int m = 0; m < kTaps; ++m)
                acc += taps[size_t(m)] * window[m];
            peak = std::max(peak, std::abs(acc));
        }
    }
    w_ = (w_ + 1) & 15;
    return peak;
}

void TruePeakMeter::add(const float* left, const float* right, int count)
{
    for (int i = 0; i < count; ++i) {
        peak_ = std::max({peak_, std::abs(left[i]), std::abs(right[i]), det_.push(left[i], right[i])});
    }
}

float TruePeakMeter::peak()
{
    if (!flushed_) {
        flushed_ = true;
        for (int i = 0; i < TruePeakDetector::kDelay + 1; ++i)
            peak_ = std::max(peak_, det_.push(0.0f, 0.0f));
    }
    return peak_;
}

double TruePeakMeter::peakDb()
{
    return 20.0 * std::log10(std::max(1e-9f, peak()));
}

TruePeakLimiter::TruePeakLimiter(double ceilingDb, int sampleRate, double lookaheadMs, double releaseMs)
    : look_(std::max(2, int(std::lround(lookaheadMs * sampleRate / 1000.0)))),
      delay_(look_ + TruePeakDetector::kDelay - 1),
      // 0.05 dB under the ceiling absorbs the tiny error of a gain that changes while the signal is interpolated
      ceiling_(float(std::pow(10.0, (ceilingDb - 0.05) / 20.0))),
      release_(1.0 - std::exp(-1.0 / (releaseMs * 0.001 * sampleRate))),
      smoothRing_(size_t(look_), 1.0f),
      smoothSum_(look_),
      delayL_(size_t(delay_) + 1, 0.0f),
      delayR_(size_t(delay_) + 1, 0.0f)
{
}

void TruePeakLimiter::process(float* left, float* right, int count)
{
    const int64_t ring = int64_t(delay_) + 1;
    for (int i = 0; i < count; ++i, ++n_) {
        delayL_[size_t(n_ % ring)] = left[i];
        delayR_[size_t(n_ % ring)] = right[i];

        // gain this position needs so that its interpolated peak lands on the ceiling
        const float peak = det_.push(left[i], right[i]);
        const float need = peak > ceiling_ ? ceiling_ / peak : 1.0f;

        // lowest need over the last look_ positions
        while (!window_.empty() && window_.back().second >= need)
            window_.pop_back();
        window_.emplace_back(n_, need);
        while (window_.front().first <= n_ - look_)
            window_.pop_front();
        const float lowest = window_.front().second;

        // moving average of that minimum
        float& slot = smoothRing_[size_t(n_ % look_)];
        smoothSum_ += double(lowest) - double(slot);
        slot = lowest;
        if ((n_ & 0xFFFF) == 0) { // stop rounding errors from piling up over hours of audio
            smoothSum_ = 0;
            for (float v : smoothRing_)
                smoothSum_ += v;
        }
        const double smooth = std::min(1.0, smoothSum_ / look_);

        // never above what the window needs; recovers slowly
        gain_ = std::min(smooth, gain_ + (1.0 - gain_) * release_);
        minGain_ = std::min(minGain_, gain_);

        const size_t at = size_t((n_ + 1) % ring); // the sample from delay_ positions ago
        left[i] = n_ >= delay_ ? float(delayL_[at] * gain_) : 0.0f;
        right[i] = n_ >= delay_ ? float(delayR_[at] * gain_) : 0.0f;
    }
}

double TruePeakLimiter::maxReductionDb() const
{
    return -20.0 * std::log10(std::max(minGain_, 1e-9));
}

} // namespace cl
