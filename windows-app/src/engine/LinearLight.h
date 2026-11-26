#pragma once

struct AVFrame;

namespace cl {

// Linear-light compositing ("Blend layers in linear light" in Sequence Settings).
//
// The working space is gamma encoded (the Rec.709 transfer curve). Mixing two layers on those numbers is what most
// editors do by default and it is fine for opaque clips, but opacity, dissolves, soft edges and blend modes are
// physically right only on light itself: a 50 % dissolve of white over black must be half the LIGHT, which is signal
// 0.71, not 0.5. These convert with the exact Rec.709 curve and its inverse (tables for 0..1, the formula above 1 so
// HDR highlights survive), so linear -> gamma -> linear is the identity.

// Both mirror the curve below zero (out-of-gamut values from colour conversions survive the round trip).
float gammaToLinear(float v);
float linearToGamma(float v);

// gbrpf32le / gbrapf32le: the colour planes in place (alpha is left alone), on all cores.
void planesToLinear(AVFrame* f);
void planesToGamma(AVFrame* f);

// Linear light of every 8-bit gamma value, for the viewer.
const float* linearFrom8bit();

} // namespace cl
