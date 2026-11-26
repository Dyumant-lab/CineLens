#pragma once

#include <string>

struct AVBufferRef;

namespace cl {

// Process-wide Direct3D 11 video device for hardware decoding (works with Intel, NVIDIA and
// AMD). Created on first use; nullptr when no GPU decoder is available. Thread-safe.
AVBufferRef* hardwareDecodeDevice();

// The graphics adapter behind hardwareDecodeDevice(), e.g. "Intel(R) UHD Graphics";
// empty when hardware decoding is unavailable.
std::string hardwareDecodeAdapterName();

} // namespace cl
