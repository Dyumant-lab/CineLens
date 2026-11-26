#pragma once

#include "Model.h"

namespace cl {

// One second-order section (biquad), coefficients normalised so a0 = 1.
struct BiquadCoef {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};

// Coefficients of one band (Audio EQ Cookbook by R. Bristow-Johnson) for a sample rate. The frequency is
// kept below 0.45 x the sample rate so the filter stays well-behaved.
BiquadCoef eqCoefficients(int band, const EqBand& settings, double sampleRate);

// The equaliser's gain in dB at a frequency, from the exact filter coefficients (so the graph, the tests
// and the sound agree). Inactive bands are skipped.
double eqResponseDb(const AudioEq& eq, double freq, double sampleRate);

// Runs the bands on stereo audio in 64-bit float, keeping the filter memory between calls so audio can be
// processed in chunks without clicks. Changing the settings keeps the memory (smooth while you drag).
class EqFilter {
public:
    void setup(const AudioEq& eq, double sampleRate);
    void reset(); // forget the signal history
    bool active() const { return count_ > 0; }
    void process(float* left, float* right, int count);

private:
    struct Stage {
        BiquadCoef c;
        double z1[2] = {0, 0}, z2[2] = {0, 0};
        bool used = false;
    };
    Stage stages_[kEqBands];
    int count_ = 0;
};

} // namespace cl
