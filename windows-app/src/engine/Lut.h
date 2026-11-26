#pragma once

#include <memory>
#include <string>
#include <vector>

namespace cl {

// A colour look-up table read from an Adobe / Resolve ".cube" file: 1D (one curve per channel) or 3D
// (a colour cube). It maps the picture's code values, so a camera log -> Rec.709 LUT works on log
// footage and a creative look works on a Rec.709 picture.
struct Lut {
    int dims = 0; // 1 or 3
    int size = 0; // entries per axis
    float domainMin[3] = {0, 0, 0};
    float domainMax[3] = {1, 1, 1};
    std::vector<float> data; // 1D: size x RGB; 3D: size^3 x RGB, red index changing fastest
    std::string title;

    // Maps one colour. Inputs outside the domain are clamped to it. 3D tables use tetrahedral
    // interpolation (the usual choice in grading software: no colour shifts along the grey axis),
    // 1D tables use linear interpolation.
    void apply(float& r, float& g, float& b) const;
};

// Reads a .cube file. Returns nullptr and sets `error` if it cannot be read or is malformed.
// Reads are cached by path and modification time, so asking for the same file every frame is cheap.
std::shared_ptr<const Lut> loadLut(const std::string& path, std::string& error);

// Parses .cube text (exposed for tests).
std::shared_ptr<const Lut> parseCube(const std::string& text, std::string& error);

} // namespace cl
