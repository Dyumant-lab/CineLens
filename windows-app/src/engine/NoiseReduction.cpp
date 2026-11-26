#include "NoiseReduction.h"

#include <algorithm>
#include <cmath>

namespace cl {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kLog2 = 11; // 2048

// Radix-2 FFT of kNrFrame points, in place, double precision.
struct Fft {
    std::vector<double> cosT, sinT;
    std::vector<int> rev;
    Fft()
    {
        cosT.resize(kNrFrame / 2);
        sinT.resize(kNrFrame / 2);
        for (int i = 0; i < kNrFrame / 2; ++i) {
            cosT[size_t(i)] = std::cos(2 * kPi * i / kNrFrame);
            sinT[size_t(i)] = std::sin(2 * kPi * i / kNrFrame);
        }
        rev.resize(kNrFrame);
        for (int i = 0; i < kNrFrame; ++i) {
            int r = 0;
            for (int b = 0; b < kLog2; ++b)
                r |= ((i >> b) & 1) << (kLog2 - 1 - b);
            rev[size_t(i)] = r;
        }
    }
    // inverse = conjugate twiddles; no scaling
    void run(double* re, double* im, bool inverse) const
    {
        for (int i = 0; i < kNrFrame; ++i) {
            const int j = rev[size_t(i)];
            if (j > i) {
                std::swap(re[i], re[j]);
                std::swap(im[i], im[j]);
            }
        }
        for (int len = 2; len <= kNrFrame; len <<= 1) {
            const int half = len / 2, step = kNrFrame / len;
            for (int i = 0; i < kNrFrame; i += len)
                for (int k = 0; k < half; ++k) {
                    const double wr = cosT[size_t(k * step)], wi = inverse ? sinT[size_t(k * step)] : -sinT[size_t(k * step)];
                    const int a = i + k, b = a + half;
                    const double tr = re[b] * wr - im[b] * wi, ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr;
                    im[b] = im[a] - ti;
                    re[a] += tr;
                    im[a] += ti;
                }
        }
    }
};

const Fft& fft()
{
    static const Fft f;
    return f;
}

// sqrt of the periodic Hann window: analysis and synthesis both use it, so together they make a Hann window,
// which overlap-adds to a constant (2) at 75 % overlap.
const std::vector<double>& window()
{
    static const auto w = [] {
        std::vector<double> v(kNrFrame);
        for (int i = 0; i < kNrFrame; ++i)
            v[size_t(i)] = std::sin(kPi * i / kNrFrame);
        return v;
    }();
    return w;
}

// The quietest 15 % of frames describe the noise. For a smoothed power spectrum (about 5 independent values
// per estimate) that quantile sits at 0.56 of the mean, so the profile is the quantile divided by 0.56.
constexpr double kQuantile = 0.15;
constexpr double kQuantileToMean = 0.56;

} // namespace

NoiseProfile estimateNoiseProfile(const NrReadFn& read, int64_t length)
{
    NoiseProfile profile;
    constexpr int64_t kRate = 48000;
    if (length < kRate / 2)
        return profile;

    // which stretches to look at
    std::vector<std::pair<int64_t, int64_t>> pieces; // start, length
    if (length <= 90 * kRate) {
        pieces.push_back({0, length});
    } else {
        const int64_t pieceLen = 3 * kRate;
        for (int i = 0; i < 30; ++i)
            pieces.push_back({(length - pieceLen) * i / 29, pieceLen});
    }

    const auto& w = window();
    std::vector<std::vector<float>> frames; // power spectra, one per analysed frame
    std::vector<double> re(kNrFrame), im(kNrFrame), re2(kNrFrame), im2(kNrFrame);
    for (const auto& piece : pieces) {
        std::vector<float> l(size_t(piece.second), 0.0f), r(size_t(piece.second), 0.0f);
        read(piece.first, int(piece.second), l.data(), r.data());
        for (int64_t t = 0; t + kNrFrame <= piece.second; t += kNrHop) {
            double energy = 0;
            for (int i = 0; i < kNrFrame; ++i) {
                const double a = l[size_t(t + i)], b = r[size_t(t + i)];
                re[size_t(i)] = a * w[size_t(i)];
                re2[size_t(i)] = b * w[size_t(i)];
                energy += a * a + b * b;
            }
            if (energy < 1e-14) // digital silence says nothing about the noise
                continue;
            std::fill(im.begin(), im.end(), 0.0);
            std::fill(im2.begin(), im2.end(), 0.0);
            fft().run(re.data(), im.data(), false);
            fft().run(re2.data(), im2.data(), false);
            std::vector<float> p(kNrBins);
            for (int k = 0; k < kNrBins; ++k)
                p[size_t(k)] = float(0.5 * (re[size_t(k)] * re[size_t(k)] + im[size_t(k)] * im[size_t(k)] +
                                            re2[size_t(k)] * re2[size_t(k)] + im2[size_t(k)] * im2[size_t(k)]));
            frames.push_back(std::move(p));
        }
    }
    if (frames.size() < 8)
        return profile;

    // smooth each frame across 5 bins first, so a quantile of the result is a stable estimate
    for (auto& f : frames) {
        std::vector<float> s(kNrBins);
        for (int k = 0; k < kNrBins; ++k) {
            double sum = 0;
            int n = 0;
            for (int d = -2; d <= 2; ++d) {
                const int j = k + d;
                if (j >= 0 && j < kNrBins) {
                    sum += f[size_t(j)];
                    ++n;
                }
            }
            s[size_t(k)] = float(sum / n);
        }
        f = std::move(s);
    }

    profile.power.assign(size_t(kNrBins), 0.0f);
    std::vector<float> column(frames.size());
    const size_t rank = size_t(kQuantile * double(frames.size() - 1));
    for (int k = 0; k < kNrBins; ++k) {
        for (size_t i = 0; i < frames.size(); ++i)
            column[i] = frames[i][size_t(k)];
        std::nth_element(column.begin(), column.begin() + std::ptrdiff_t(rank), column.end());
        profile.power[size_t(k)] = float(double(column[rank]) / kQuantileToMean);
    }
    return profile;
}

NoiseReducer::NoiseReducer()
{
    for (int c = 0; c < 2; ++c) {
        hist_[c].assign(kNrFrame, 0.0f);
        ola_[c].assign(kNrFrame, 0.0f);
        re_[c].assign(kNrFrame, 0.0);
        im_[c].assign(kNrFrame, 0.0);
    }
    prevGain_.assign(kNrBins, 1.0f);
    prevGamma_.assign(kNrBins, 1.0f);
    gain_.assign(kNrBins, 1.0f);
    power_.assign(kNrBins, 0.0f);
    reset();
}

void NoiseReducer::setup(const NoiseProfile& profile, const NoiseReduction& s)
{
    if (profile.valid() && (!profile_.valid() || profile.power != profile_.power))
        profile_ = profile;
    if (!profile_.valid()) { // nothing to remove: a noise floor far below any signal lets everything through
        noise_.assign(size_t(kNrBins), 1e-20f);
        minGain_ = 1.0f;
        floorXi_ = 1.0;
        return;
    }
    const double sensitivityGain = std::pow(10.0, s.sensitivity / 10.0); // dB on the noise power
    noise_.resize(profile_.power.size());
    for (size_t k = 0; k < noise_.size(); ++k)
        noise_[k] = float(std::max(1e-20, double(profile_.power[k]) * sensitivityGain));
    const double reduction = std::clamp(s.reductionDb, 0.0, 60.0);
    minGain_ = float(std::pow(10.0, -reduction / 20.0));
    floorXi_ = std::pow(10.0, -reduction / 10.0);
}

void NoiseReducer::reset()
{
    for (int c = 0; c < 2; ++c) {
        std::fill(hist_[c].begin(), hist_[c].end(), 0.0f);
        std::fill(ola_[c].begin(), ola_[c].end(), 0.0f);
        // the output is delayed by kNrFrame samples: start with that much silence ready to hand out
        ready_[c].assign(size_t(kNrFrame), 0.0f);
    }
    readyPos_ = 0;
    histPos_ = 0;
    fed_ = 0;
    havePrev_ = false;
    std::fill(prevGain_.begin(), prevGain_.end(), 1.0f);
    std::fill(prevGamma_.begin(), prevGamma_.end(), 1.0f);
}

void NoiseReducer::processFrame()
{
    const auto& w = window();
    for (int c = 0; c < 2; ++c) {
        // oldest sample first: the circular history's write position is the oldest
        for (int i = 0; i < kNrFrame; ++i)
            re_[c][size_t(i)] = double(hist_[c][size_t((histPos_ + i) & (kNrFrame - 1))]) * w[size_t(i)];
        std::fill(im_[c].begin(), im_[c].end(), 0.0);
        fft().run(re_[c].data(), im_[c].data(), false);
    }

    constexpr double kAlpha = 0.98; // weight of the previous frame in the decision-directed estimate
    for (int k = 0; k < kNrBins; ++k) {
        const double p = 0.5 * (re_[0][size_t(k)] * re_[0][size_t(k)] + im_[0][size_t(k)] * im_[0][size_t(k)] +
                                re_[1][size_t(k)] * re_[1][size_t(k)] + im_[1][size_t(k)] * im_[1][size_t(k)]);
        const double lambda = noise_[size_t(k)];
        const double gamma = p / lambda;
        double xi = (1.0 - kAlpha) * std::max(gamma - 1.0, 0.0);
        if (havePrev_)
            xi += kAlpha * double(prevGain_[size_t(k)]) * double(prevGain_[size_t(k)]) * double(prevGamma_[size_t(k)]);
        xi = std::max(xi, floorXi_);
        gain_[size_t(k)] = float(xi / (1.0 + xi));
        prevGain_[size_t(k)] = gain_[size_t(k)];
        prevGamma_[size_t(k)] = float(gamma);
    }
    havePrev_ = true;

    // smooth across frequency (3 taps) so isolated bins do not flicker, then apply the floor
    std::vector<float>& g = power_; // reuse as scratch
    for (int k = 0; k < kNrBins; ++k) {
        const float a = gain_[size_t(std::max(0, k - 1))], b = gain_[size_t(k)], c = gain_[size_t(std::min(kNrBins - 1, k + 1))];
        g[size_t(k)] = std::max(minGain_, 0.25f * a + 0.5f * b + 0.25f * c);
    }

    for (int c = 0; c < 2; ++c) {
        for (int k = 0; k < kNrBins; ++k) {
            re_[c][size_t(k)] *= g[size_t(k)];
            im_[c][size_t(k)] *= g[size_t(k)];
        }
        for (int k = 1; k < kNrFrame / 2; ++k) { // mirror: the spectrum of a real signal is conjugate-symmetric
            re_[c][size_t(kNrFrame - k)] = re_[c][size_t(k)];
            im_[c][size_t(kNrFrame - k)] = -im_[c][size_t(k)];
        }
        fft().run(re_[c].data(), im_[c].data(), true);
        for (int i = 0; i < kNrFrame; ++i)
            ola_[c][size_t(i)] += float(re_[c][size_t(i)] / kNrFrame * w[size_t(i)]);
        // the first hop of the accumulator is now complete (frames overlap by 75 %, the window sums to 2)
        for (int i = 0; i < kNrHop; ++i)
            ready_[c].push_back(0.5f * ola_[c][size_t(i)]);
        std::copy(ola_[c].begin() + kNrHop, ola_[c].end(), ola_[c].begin());
        std::fill(ola_[c].end() - kNrHop, ola_[c].end(), 0.0f);
    }
}

void NoiseReducer::process(float* left, float* right, int count)
{
    float* io[2] = {left, right};
    for (int i = 0; i < count; ++i) {
        for (int c = 0; c < 2; ++c)
            hist_[c][size_t(histPos_)] = io[c][i];
        histPos_ = (histPos_ + 1) & (kNrFrame - 1);
        ++fed_;
        if (fed_ >= kNrFrame && (fed_ - kNrFrame) % kNrHop == 0) // frames start once a whole frame of input exists
            processFrame();
        // hand out one sample of output per sample of input
        for (int c = 0; c < 2; ++c)
            io[c][i] = readyPos_ < ready_[c].size() ? ready_[c][readyPos_] : 0.0f;
        ++readyPos_;
        if (readyPos_ >= 8192) { // drop what was handed out
            for (int c = 0; c < 2; ++c)
                ready_[c].erase(ready_[c].begin(), ready_[c].begin() + std::ptrdiff_t(readyPos_));
            readyPos_ = 0;
        }
    }
}

} // namespace cl
