#include "Loudness.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace cl {

LoudnessMeter::LoudnessMeter()
{
    // BS.1770-4 K-weighting at 48 kHz: a high-shelf ("head") stage, then a high-pass.
    for (int c = 0; c < 2; ++c) {
        shelf_[c] = {1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585};
        high_[c] = {1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621};
    }
}

void LoudnessMeter::add(const float* left, const float* right, int count)
{
    for (int i = 0; i < count; ++i) {
        peak_ = std::max({peak_, std::abs(left[i]), std::abs(right[i])});
        const double l = high_[0].run(shelf_[0].run(left[i]));
        const double r = high_[1].run(shelf_[1].run(right[i]));
        hopSum_ += l * l + r * r;
        if (++hopCount_ == kHop) {
            hops_.push_back(hopSum_ / kHop);
            hopSum_ = 0;
            hopCount_ = 0;
        }
    }
}

double LoudnessMeter::integratedLufs() const
{
    constexpr double kAbsoluteGate = -70.0;
    auto lufs = [](double meanSquare) { return -0.691 + 10.0 * std::log10(meanSquare); };
    // A block is four hops (400 ms) and starts every hop.
    std::vector<double> blocks;
    for (size_t i = 0; i + 4 <= hops_.size(); ++i)
        blocks.push_back((hops_[i] + hops_[i + 1] + hops_[i + 2] + hops_[i + 3]) / 4.0);

    double sum = 0;
    size_t n = 0;
    for (double b : blocks)
        if (b > 0 && lufs(b) > kAbsoluteGate) {
            sum += b;
            ++n;
        }
    if (n == 0)
        return -std::numeric_limits<double>::infinity();
    const double relativeGate = lufs(sum / double(n)) - 10.0;

    sum = 0;
    n = 0;
    for (double b : blocks)
        if (b > 0 && lufs(b) > kAbsoluteGate && lufs(b) > relativeGate) {
            sum += b;
            ++n;
        }
    return n ? lufs(sum / double(n)) : -std::numeric_limits<double>::infinity();
}

} // namespace cl
