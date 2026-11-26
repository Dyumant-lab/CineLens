#include "WaveformCache.h"

#include "engine/Readers.h"

#include <algorithm>
#include <cmath>

WaveformCache::~WaveformCache()
{
    quit_ = true;
    for (std::thread& t : workers_)
        t.join();
}

const std::vector<float>* WaveformCache::peaks(int assetId) const
{
    auto it = peaks_.find(assetId);
    return it == peaks_.end() ? nullptr : it->second.get();
}

void WaveformCache::request(const cl::AssetPtr& asset)
{
    if (!asset->hasAudio || peaks_.count(asset->id))
        return;
    peaks_[asset->id] = nullptr; // pending
    workers_.emplace_back([this, asset] {
        constexpr int rate = 48000, block = rate / kPeaksPerSecond;
        auto result = std::make_shared<std::vector<float>>();
        try {
            cl::AudioReader reader(*asset, rate);
            const int64_t blocks = int64_t(std::ceil(asset->duration * kPeaksPerSecond));
            result->reserve(size_t(blocks));
            std::vector<float> left(block), right(block);
            for (int64_t b = 0; b < blocks && !quit_; ++b) {
                std::fill(left.begin(), left.end(), 0.f);
                std::fill(right.begin(), right.end(), 0.f);
                reader.mixInto(b * block, block, left.data(), right.data());
                float peak = 0;
                for (int i = 0; i < block; ++i)
                    peak = std::max({peak, std::abs(left[size_t(i)]), std::abs(right[size_t(i)])});
                result->push_back(std::min(1.0f, peak));
            }
        } catch (...) {
            return;
        }
        if (quit_)
            return;
        QMetaObject::invokeMethod(this, [this, id = asset->id, result] {
            peaks_[id] = result;
            emit ready(id);
        }, Qt::QueuedConnection);
    });
}
