#pragma once

#include <cstdint>
#include <vector>

namespace cl {

// Integrated loudness of a stereo signal in LUFS, following ITU-R BS.1770-4 / EBU R128:
// K-weighting, 400 ms blocks every 100 ms, an absolute gate at -70 LUFS and a relative gate
// 10 LU below the gated average. Works on a stream, so a whole programme never sits in memory.
// Only 48 kHz is supported (the editor mixes at 48 kHz).
class LoudnessMeter {
public:
    LoudnessMeter();

    void add(const float* left, const float* right, int count);

    // Integrated loudness so far, or -infinity when everything was silent / shorter than 400 ms.
    double integratedLufs() const;
    // Largest absolute sample seen, 0..1+ (the sample peak, not the true peak).
    float samplePeak() const { return peak_; }

private:
    struct Biquad {
        double b0, b1, b2, a1, a2;
        double z1 = 0, z2 = 0;
        double run(double x)
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };
    Biquad shelf_[2], high_[2];
    static constexpr int kHop = 4800; // 100 ms
    double hopSum_ = 0;               // sum of squared K-weighted samples (both channels) in this hop
    int hopCount_ = 0;
    std::vector<double> hops_;        // mean square of each completed hop, channels summed
    float peak_ = 0;
};

} // namespace cl
