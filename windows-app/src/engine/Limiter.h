#pragma once

#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

namespace cl {

// Finds the true peak of a stereo stream as defined by ITU-R BS.1770-4 (Annex 2): the signal is oversampled 4x
// with a windowed-sinc interpolator, so peaks that fall between two samples (and clip a DAC or a codec) are seen.
class TruePeakDetector {
public:
    static constexpr int kDelay = 8; // samples: the interpolator looks 8 samples ahead of the position it reports

    TruePeakDetector();
    // Takes the next stereo sample. Returns the largest magnitude of the 4 interpolated points that start at the
    // position kDelay samples back (both channels), 0 for positions before the start.
    float push(float left, float right);

private:
    float hist_[2][32] = {};
    int w_ = 0;
};

// Measures the true peak of whatever is added.
class TruePeakMeter {
public:
    void add(const float* left, const float* right, int count);
    // Largest true peak so far, linear (1.0 = 0 dBFS). Includes the last kDelay samples.
    float peak();
    double peakDb();

private:
    TruePeakDetector det_;
    float peak_ = 0;
    bool flushed_ = false;
};

// Brick-wall limiter that keeps the true peak at or below the ceiling. Look-ahead design: the gain needed for
// every peak is found 5 ms ahead, the lowest need over the window is taken and then smoothed by a moving average
// of the same length, which guarantees the gain is never higher than any peak inside the window needs, so there
// is no overshoot; the gain returns to 1 slowly (release). Both channels share one gain, so the stereo image stays
// put. When nothing exceeds the ceiling the gain is exactly 1 and the audio passes bit-for-bit.
//
// The output is delayed by latency() samples: feed latency() extra samples (silence) at the end to get the tail,
// and drop the first latency() samples of output.
class TruePeakLimiter {
public:
    explicit TruePeakLimiter(double ceilingDb = -1.0, int sampleRate = 48000, double lookaheadMs = 5.0,
                             double releaseMs = 150.0);

    int latency() const { return delay_; }
    void process(float* left, float* right, int count); // in place
    // Largest gain reduction applied so far, in dB (0 = never limited).
    double maxReductionDb() const;

private:
    int look_;     // look-ahead window in samples
    int delay_;    // look_ + TruePeakDetector::kDelay - 1
    float ceiling_;
    double release_;
    TruePeakDetector det_;
    std::deque<std::pair<int64_t, float>> window_; // sliding minimum of the required gain
    std::vector<float> smoothRing_;                // last look_ values of the window minimum
    double smoothSum_;
    std::vector<float> delayL_, delayR_;
    int64_t n_ = 0;
    double gain_ = 1.0;
    double minGain_ = 1.0;
};

} // namespace cl
