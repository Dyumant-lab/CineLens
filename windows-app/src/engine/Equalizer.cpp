#include "Equalizer.h"

#include <algorithm>
#include <complex>

namespace cl {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

BiquadCoef eqCoefficients(int band, const EqBand& s, double fs)
{
    const double f = std::clamp(s.freq, 10.0, 0.45 * fs);
    const double q = std::clamp(s.q, 0.1, 10.0);
    const double w0 = 2.0 * kPi * f / fs;
    const double cs = std::cos(w0), sn = std::sin(w0);
    const double alpha = sn / (2.0 * q);
    const double A = std::pow(10.0, std::clamp(s.gainDb, -kEqMaxGainDb, kEqMaxGainDb) / 40.0);
    double b0, b1, b2, a0, a1, a2;
    switch (eqKindOf(band)) {
    case EqKind::HighPass:
        b0 = (1 + cs) / 2;
        b1 = -(1 + cs);
        b2 = (1 + cs) / 2;
        a0 = 1 + alpha;
        a1 = -2 * cs;
        a2 = 1 - alpha;
        break;
    case EqKind::LowPass:
        b0 = (1 - cs) / 2;
        b1 = 1 - cs;
        b2 = (1 - cs) / 2;
        a0 = 1 + alpha;
        a1 = -2 * cs;
        a2 = 1 - alpha;
        break;
    case EqKind::LowShelf: {
        const double t = 2 * std::sqrt(A) * alpha;
        b0 = A * ((A + 1) - (A - 1) * cs + t);
        b1 = 2 * A * ((A - 1) - (A + 1) * cs);
        b2 = A * ((A + 1) - (A - 1) * cs - t);
        a0 = (A + 1) + (A - 1) * cs + t;
        a1 = -2 * ((A - 1) + (A + 1) * cs);
        a2 = (A + 1) + (A - 1) * cs - t;
        break;
    }
    case EqKind::HighShelf: {
        const double t = 2 * std::sqrt(A) * alpha;
        b0 = A * ((A + 1) + (A - 1) * cs + t);
        b1 = -2 * A * ((A - 1) + (A + 1) * cs);
        b2 = A * ((A + 1) + (A - 1) * cs - t);
        a0 = (A + 1) - (A - 1) * cs + t;
        a1 = 2 * ((A - 1) - (A + 1) * cs);
        a2 = (A + 1) - (A - 1) * cs - t;
        break;
    }
    default: // bell
        b0 = 1 + alpha * A;
        b1 = -2 * cs;
        b2 = 1 - alpha * A;
        a0 = 1 + alpha / A;
        a1 = -2 * cs;
        a2 = 1 - alpha / A;
        break;
    }
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

double eqResponseDb(const AudioEq& eq, double freq, double fs)
{
    const double w = 2.0 * kPi * freq / fs;
    const std::complex<double> z1 = std::polar(1.0, -w), z2 = std::polar(1.0, -2.0 * w);
    double db = 0;
    for (int i = 0; i < kEqBands; ++i) {
        if (!eq.bandActive(i))
            continue;
        const BiquadCoef c = eqCoefficients(i, eq.bands[i], fs);
        const std::complex<double> num = c.b0 + c.b1 * z1 + c.b2 * z2;
        const std::complex<double> den = 1.0 + c.a1 * z1 + c.a2 * z2;
        db += 20.0 * std::log10(std::abs(num / den));
    }
    return db;
}

void EqFilter::setup(const AudioEq& eq, double sampleRate)
{
    count_ = 0;
    for (int i = 0; i < kEqBands; ++i) {
        Stage& s = stages_[i];
        if (!eq.bandActive(i)) {
            if (s.used) { // a band that was switched off starts clean when it is next switched on
                s.z1[0] = s.z1[1] = s.z2[0] = s.z2[1] = 0;
                s.used = false;
            }
            continue;
        }
        s.c = eqCoefficients(i, eq.bands[i], sampleRate);
        s.used = true;
        ++count_;
    }
}

void EqFilter::reset()
{
    for (Stage& s : stages_)
        s.z1[0] = s.z1[1] = s.z2[0] = s.z2[1] = 0;
}

void EqFilter::process(float* left, float* right, int count)
{
    if (count_ == 0)
        return;
    float* channel[2] = {left, right};
    for (int ch = 0; ch < 2; ++ch) {
        float* x = channel[ch];
        for (Stage& s : stages_) {
            if (!s.used)
                continue;
            double z1 = s.z1[ch], z2 = s.z2[ch];
            const BiquadCoef& c = s.c;
            for (int n = 0; n < count; ++n) { // transposed direct form II
                const double in = x[n];
                const double out = c.b0 * in + z1;
                z1 = c.b1 * in - c.a1 * out + z2;
                z2 = c.b2 * in - c.a2 * out;
                x[n] = float(out);
            }
            s.z1[ch] = z1;
            s.z2[ch] = z2;
        }
    }
}

} // namespace cl
