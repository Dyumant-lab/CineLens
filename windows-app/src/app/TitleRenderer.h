#pragma once

#include "engine/Model.h"

#include <cstdint>
#include <vector>

// Draws a title with Qt's text engine (HarfBuzz shaping, so Devanagari and other complex
// scripts come out right) as vector paths, into 16-bit premultiplied RGBA. Thread-safe: used by
// the viewer and by exports running in the background.
bool rasterizeTitle(const cl::TitleStyle& style, int w, int h, double scale, double offsetX, double offsetY,
                    std::vector<uint16_t>& rgba);
