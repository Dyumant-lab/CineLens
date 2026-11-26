#pragma once

#include "Model.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace cl {

// Noise reduction for an audio clip: a frequency-domain Wiener filter (2048-point frames, 75 % overlap, sqrt-Hann
// windows, perfect reconstruction when nothing is removed). The noise is described by a profile: the quietest
// moments of the clip, found automatically, give the noise power of every frequency. The a-priori signal-to-noise
// ratio is estimated "decision-directed" (Ephraim and Malah), which avoids the warbling "musical noise" simple
// spectral subtraction leaves behind. Both channels share one gain, so the stereo image does not move.
constexpr int kNrFrame = 2048;
constexpr int kNrHop = 512;
constexpr int kNrBins = kNrFrame / 2 + 1;

struct NoiseProfile {
    std::vector<float> power; // expected |X|^2 of noise per bin (same scale as the filter's own analysis), or empty
    bool valid() const { return power.size() == size_t(kNrBins); }
};

// Reads a stretch of the clip: ADDS `count` samples starting `start` samples into the clip to the (zeroed) buffers.
using NrReadFn = std::function<void(int64_t start, int count, float* left, float* right)>;

// Finds the noise profile of a clip `length` samples long. Looks at the whole clip when it is under 90 s, otherwise
// at 30 evenly spread 3 s pieces. Frames that are digital silence are ignored. Invalid profile when there is nothing
// to learn from (silence, or under half a second of sound).
NoiseProfile estimateNoiseProfile(const NrReadFn& read, int64_t length);

// Streaming noise reducer. The output is delayed by latency() samples (the first latency() outputs are silence):
// feed latency() more samples at the end to get the tail, drop the first latency() of output.
class NoiseReducer {
public:
    NoiseReducer();

    static constexpr int latency() { return kNrFrame; }

    // Takes the profile and the settings. Keeps the signal history, so changing a slider while playing is smooth.
    void setup(const NoiseProfile& profile, const NoiseReduction& settings);
    void reset(); // forget the signal history
    void process(float* left, float* right, int count); // in place

private:
    void processFrame();

    NoiseProfile profile_;
    std::vector<float> noise_; // profile scaled by the sensitivity
    float minGain_ = 0.25f;
    double floorXi_ = 0.0625;

    std::vector<float> hist_[2];     // last kNrFrame input samples of each channel (circular)
    int histPos_ = 0;
    int64_t fed_ = 0;
    std::vector<float> ola_[2];      // overlap-add accumulator, kNrFrame long
    std::vector<float> ready_[2];    // finished output waiting to be handed out
    size_t readyPos_ = 0;
    std::vector<float> prevGain_, prevGamma_;
    bool havePrev_ = false;

    // work buffers
    std::vector<double> re_[2], im_[2];
    std::vector<float> gain_, power_;
};

} // namespace cl
