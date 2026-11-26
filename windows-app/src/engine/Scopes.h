#pragma once

#include <cstdint>
#include <vector>

namespace cl {

// Measurements of a picture for the scopes panel. They read 8-bit RGBA (the picture shown in the
// viewer, so they show what the viewer shows; they include the preview's own 8-bit rounding) and use
// the Rec.709 luma and chroma weights the editor works in.

enum class ScopeChannel { Luma, Red, Green, Blue };

// Waveform: for every column of the picture, how many pixels sit at each of 256 signal levels.
// counts[column * 256 + level]. Level 0 is black, 255 is full signal.
struct Waveform {
    int columns = 0;
    std::vector<uint32_t> counts;
    uint32_t maxCount = 0;
    uint32_t at(int column, int level) const { return counts[size_t(column) * 256 + size_t(level)]; }
};
Waveform computeWaveform(const uint8_t* rgba, int width, int height, int stride, ScopeChannel channel, int columns);

// Vectorscope: pixel count in the Cb / Cr plane, size x size bins. Cb (blue - luma) runs left to right,
// Cr (red - luma) bottom to top, so red lands up-left, blue down-right, as on a hardware scope.
// counts[y * size + x].
struct Vectorscope {
    int size = 0;
    std::vector<uint32_t> counts;
    uint32_t maxCount = 0;
};
Vectorscope computeVectorscope(const uint8_t* rgba, int width, int height, int stride, int size = 256);

// Where a colour (0..1 per channel) lands on the vectorscope, as 0..1 fractions of its width and height
// (x to the right, y downwards; the centre is neutral grey). Used for the colour targets and the
// graticule so they always agree with the measurement.
void vectorscopePosition(double r, double g, double b, double& x, double& y);

// Histogram: pixel counts per level for red, green, blue and luma.
struct Histogram {
    uint32_t bins[4][256] = {};
    uint32_t maxCount = 0; // largest bin of any channel
};
Histogram computeHistogram(const uint8_t* rgba, int width, int height, int stride);

// Rec.709 luma of gamma-coded 8-bit RGB, 0..255 (rounded).
int lumaLevel(int r, int g, int b);

} // namespace cl
