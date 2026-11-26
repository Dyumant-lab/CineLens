#include "AudioOutput.h"

#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#include "miniaudio.h"

#include <algorithm>
#include <cmath>
#include <cstring>

void AudioRing::write(const float* interleaved, size_t frames)
{
    size_t w = write_.load(std::memory_order_relaxed);
    for (size_t i = 0; i < frames; ++i, ++w) {
        const size_t slot = (w % capacity_) * 2;
        buf_[slot] = interleaved[i * 2];
        buf_[slot + 1] = interleaved[i * 2 + 1];
    }
    write_.store(w, std::memory_order_release);
}

size_t AudioRing::read(float* interleaved, size_t frames)
{
    size_t r = read_.load(std::memory_order_relaxed);
    const size_t available = write_.load(std::memory_order_acquire) - r;
    const size_t n = std::min(frames, available);
    for (size_t i = 0; i < n; ++i, ++r) {
        const size_t slot = (r % capacity_) * 2;
        interleaved[i * 2] = buf_[slot];
        interleaved[i * 2 + 1] = buf_[slot + 1];
    }
    read_.store(r, std::memory_order_release);
    return n;
}

struct AudioOutput::Device {
    ma_device device;
};

void AudioOutput::callback(void* device, void* out, const void*, unsigned frames)
{
    auto* self = static_cast<AudioOutput*>(static_cast<ma_device*>(device)->pUserData);
    float* dst = static_cast<float*>(out);
    const size_t got = self->ring_.read(dst, frames);
    if (got < frames)
        std::memset(dst + got * 2, 0, (frames - got) * 2 * sizeof(float)); // underrun: silence, clock waits
    self->played_.fetch_add(int64_t(got), std::memory_order_relaxed);

    float l = 0, r = 0;
    for (size_t i = 0; i < got; ++i) {
        l = std::max(l, std::abs(dst[i * 2]));
        r = std::max(r, std::abs(dst[i * 2 + 1]));
    }
    if (l > self->peakL_.load(std::memory_order_relaxed))
        self->peakL_.store(l, std::memory_order_relaxed);
    if (r > self->peakR_.load(std::memory_order_relaxed))
        self->peakR_.store(r, std::memory_order_relaxed);
}

std::pair<float, float> AudioOutput::takePeaks()
{
    return {peakL_.exchange(0.f), peakR_.exchange(0.f)};
}

AudioOutput::AudioOutput() : device_(std::make_unique<Device>())
{
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 2;
    cfg.sampleRate = kSampleRate;
    cfg.periodSizeInMilliseconds = 10;
    cfg.dataCallback = [](ma_device* d, void* o, const void* i, ma_uint32 n) { callback(d, o, i, n); };
    cfg.pUserData = this;
    ok_ = ma_device_init(nullptr, &cfg, &device_->device) == MA_SUCCESS;
    if (ok_)
        latencyFrames_ = int(device_->device.playback.internalPeriodSizeInFrames * device_->device.playback.internalPeriods);
}

AudioOutput::~AudioOutput()
{
    if (ok_)
        ma_device_uninit(&device_->device);
}

bool AudioOutput::start()
{
    if (!ok_)
        return false;
    played_ = 0;
    return ma_device_start(&device_->device) == MA_SUCCESS;
}

void AudioOutput::stop()
{
    if (ok_)
        ma_device_stop(&device_->device);
}

double AudioOutput::playedSeconds() const
{
    const int64_t audible = std::max<int64_t>(0, played_.load(std::memory_order_relaxed) - latencyFrames_);
    return double(audible) / kSampleRate;
}
