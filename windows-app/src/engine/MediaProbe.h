#pragma once

#include "Model.h"

#include <memory>
#include <string>

namespace cl {

// Reads stream information from a media file. Returns nullptr and sets `error` on failure.
std::shared_ptr<MediaAsset> probeMedia(const std::string& path, std::string& error);

} // namespace cl
