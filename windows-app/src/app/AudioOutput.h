#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

// Lock-free single-producer / single-consumer buffer of interleaved stereo float frames.
class AudioRing {
public:
    explicit AudioRing(size_t frames) : buf_(frames * 2), capacity_(frames) {}

    size_t freeFrames() const { return capacity_ - (write_.load(std::memory_order_acquire) - read_.load(std::memory_order_acquire)); }
    void write(const float* interleaved, size_t frames);
    size_t read(float* interleaved, size_t frames); // returns frames actually read
    void clear() { read_.store(write_.load()); }

private:
    std::vector<float> buf_;
    size_t capacity_;
    std::atomic<size_t> read_{0}, write_{0};
};

// Plays 48 kHz stereo float through the default Windows output device. The number of
// samples actually played is the master clock for playback.
class AudioOutput {
public:
    static constexpr int kSampleRate = 48000;

    AudioOutput();
    ~AudioOutput();

    bool ok() const { return ok_; }
    bool start(); // resets the clock
    void stop();
    double playedSeconds() const;
    AudioRing& ring() { return ring_; }
    // Highest sample level (0..1) per channel sent to the speakers since the last call.
    std::pair<float, float> takePeaks();

private:
    struct Device;
    static void callback(void* device, void* out, const void* in, unsigned frames);

    std::unique_ptr<Device> device_;
    AudioRing ring_{kSampleRate / 2};
    std::atomic<int64_t> played_{0};
    std::atomic<float> peakL_{0}, peakR_{0};
    int latencyFrames_ = 0;
    bool ok_ = false;
};
