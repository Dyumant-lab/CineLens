#include "Time.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace cl {

Rational snapFrameRate(double fps, double tolerance, bool integerOnly)
{
    static const Rational kStandard[] = {
        {24000, 1001}, {24, 1}, {25, 1}, {30000, 1001}, {30, 1}, {48, 1},
        {50, 1}, {60000, 1001}, {60, 1}, {100, 1}, {120000, 1001}, {120, 1},
    };
    if (!(fps > 0))
        return {30, 1};

    Rational best = kStandard[0];
    double bestErr = 1e9;
    for (const Rational& r : kStandard) {
        if (integerOnly && r.den != 1)
            continue;
        const double err = std::abs(r.toDouble() - fps) / r.toDouble();
        if (err < bestErr) {
            bestErr = err;
            best = r;
        }
    }
    if (bestErr < tolerance)
        return best;
    return {int64_t(std::llround(fps * 1000.0)), 1000};
}

std::string formatTimecode(int64_t frame, Rational fps)
{
    frame = std::max<int64_t>(frame, 0);
    const int64_t nominal = std::max<int64_t>(1, std::llround(fps.toDouble()));
    const int64_t ff = frame % nominal;
    const int64_t totalSeconds = frame / nominal;
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld:%02lld",
                  (long long)(totalSeconds / 3600), (long long)(totalSeconds / 60 % 60),
                  (long long)(totalSeconds % 60), (long long)ff);
    return buf;
}

int64_t parseTimecode(const std::string& text, Rational fps)
{
    const int64_t nominal = std::max<int64_t>(1, std::llround(fps.toDouble()));
    int64_t fields[4] = {0, 0, 0, 0};
    int count = 0;
    int64_t value = -1;
    for (char ch : text + ":") {
        if (ch >= '0' && ch <= '9') {
            value = (value < 0 ? 0 : value * 10) + (ch - '0');
        } else if (ch == ':' || ch == ';' || ch == '.') {
            if (value < 0 || count == 4)
                return -1;
            fields[count++] = value;
            value = -1;
        } else if (ch != ' ') {
            return -1;
        }
    }
    if (count == 0)
        return -1;
    // Right-align: the last field is frames.
    int64_t hh = 0, mm = 0, ss = 0, ff = fields[count - 1];
    if (count >= 2) ss = fields[count - 2];
    if (count >= 3) mm = fields[count - 3];
    if (count >= 4) hh = fields[0];
    return ((hh * 60 + mm) * 60 + ss) * nominal + ff;
}

std::string formatFrameRate(Rational fps)
{
    char buf[32];
    const double v = fps.toDouble();
    if (fps.den == 1)
        std::snprintf(buf, sizeof buf, "%lld", (long long)fps.num);
    else if (fps.den == 1001 && fps.num == 24000)
        std::snprintf(buf, sizeof buf, "23.976");
    else
        std::snprintf(buf, sizeof buf, "%.2f", v);
    return buf;
}

} // namespace cl
