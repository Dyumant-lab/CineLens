#pragma once

#include "Model.h"

#include <functional>
#include <string>

namespace cl {

// Proxy: a small, fast-to-decode copy of a video clip used for editing and preview (export always
// uses the original). It keeps every frame at its original time, is intra-only (every frame is a
// keyframe, so stepping and playing backwards are quick), starts at time 0, carries no sound,
// and is tagged with the colour description the original is read with, so colours match.
//
// Writes `outPath` (through a temporary file, so a cancelled or failed run leaves nothing behind).
// `progress` gets 0..1 after each frame; return false to cancel (then `error` stays empty).
bool createProxy(const MediaAsset& source, const std::string& outPath, int height,
                 const std::function<bool(double)>& progress, std::string& error);

// The asset to use in place of `original` when its proxy lives at `proxyPath`: same id, picture
// properties and timing, but reading the proxy file. Frame size is the proxy's real size.
std::shared_ptr<MediaAsset> proxyAssetFor(const MediaAsset& original, const std::string& proxyPath);

} // namespace cl
