#pragma once

#include <cstdint>
#include <string>

namespace cl {

struct Rational {
    int64_t num = 0;
    int64_t den = 1;

    double toDouble() const { return den ? double(num) / double(den) : 0.0; }
    bool valid() const { return num > 0 && den > 0; }
    bool operator==(const Rational&) const = default;
};

// Snaps a measured rate to the nearest standard rate within `tolerance` (relative). With
// `integerOnly`, NTSC rates (29.97...) are skipped: phones record at nominal 30/60, not 29.97.
// Rates with nothing standard nearby are kept, rounded to 1/1000 fps.
Rational snapFrameRate(double fps, double tolerance = 0.02, bool integerOnly = false);

// HH:MM:SS:FF, non-drop-frame.
std::string formatTimecode(int64_t frame, Rational fps);

// Parses HH:MM:SS:FF (or fewer fields, e.g. "5:12" = 5 s 12 frames); -1 if invalid.
int64_t parseTimecode(const std::string& text, Rational fps);

// "29.97", "25", "23.976"
std::string formatFrameRate(Rational fps);

} // namespace cl
