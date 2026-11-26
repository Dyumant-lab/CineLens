#pragma once

#include "Model.h"

#include <map>
#include <memory>
#include <string>
#include <vector>
#include <cstddef>

struct AVCodecContext;
struct AVFormatContext;
struct AVFrame;
struct AVPacket;
struct SwrContext;

namespace cl {

// Decodes one video stream with frame-accurate random access.
// Not thread-safe: each thread that needs frames owns its own reader.
class VideoReader {
public:
    // With `hardware`, decodes on the GPU when it supports the stream (falls back to the CPU
    // otherwise). Frames are always returned in system memory. Throws std::runtime_error.
    explicit VideoReader(const MediaAsset& asset, bool hardware = false);
    ~VideoReader();
    VideoReader(const VideoReader&) = delete;
    VideoReader& operator=(const VideoReader&) = delete;

    // The source frame displayed at `seconds` (nearest frame). Owned by the reader and
    // valid until the next call. Returns nullptr only if the stream has no frames at all.
    const AVFrame* frameAt(double seconds);

    // Bytes of earlier frames all readers hold together for stepping backwards (shared, capped).
    static size_t backCacheBytes();

private:
    bool decodeNext(AVFrame* out);
    void seekTo(int64_t targetPts, bool record = false);
    void clearBack();
    const AVFrame* backFrame(int64_t targetPts) const;

    AVFormatContext* fmt_ = nullptr;
    AVCodecContext* dec_ = nullptr;
    AVPacket* pkt_ = nullptr;
    AVFrame* cur_ = nullptr;
    AVFrame* next_ = nullptr;
    AVFrame* download_ = nullptr; // GPU frame copied to system memory
    bool haveCur_ = false, haveNext_ = false, demuxEof_ = false;
    bool still_ = false;      // a picture: cur_ is returned for every time
    // Frames from a keyframe up to the last seek target, in display order. Playing backwards asks for
    // each earlier frame in turn, so decoding the whole group once serves the next frames from here.
    std::vector<AVFrame*> back_;
    size_t backBytes_ = 0;
    int stream_ = -1;
    double timeBase_ = 0;     // seconds per pts tick
    int64_t originPts_ = 0;   // pts of source time 0
    int64_t frameDurPts_ = 1; // nominal frame duration in pts ticks
    int64_t lastPts_ = 0;
    bool lastPtsValid_ = false;
};

// Decodes one audio stream to stereo float at the sequence rate, with sample-accurate seeking.
class AudioReader {
public:
    AudioReader(const MediaAsset& asset, int outRate); // throws std::runtime_error
    ~AudioReader();
    AudioReader(const AudioReader&) = delete;
    AudioReader& operator=(const AudioReader&) = delete;

    // Adds `count` samples starting at source sample `pos` (outRate units, 0 = source time 0)
    // into L/R. Positions outside the source contribute silence.
    void mixInto(int64_t pos, int count, float* left, float* right, float gain = 1.0f);

private:
    bool decodeFrame();
    void seek(int64_t pos);
    void append(int n);
    int64_t bufEnd() const { return bufStart_ + int64_t(bufL_.size()); }

    AVFormatContext* fmt_ = nullptr;
    AVCodecContext* dec_ = nullptr;
    SwrContext* swr_ = nullptr;
    AVPacket* pkt_ = nullptr;
    AVFrame* frame_ = nullptr;
    int stream_ = -1;
    std::string path_;
    int outRate_ = 48000;
    double timeBase_ = 0;
    double origin_ = 0;
    // outRate/inRate in lowest terms: every ratioStep_ input samples are exactly ratioOut_ output samples. After a
    // seek the resampler starts on an input sample that is a multiple of ratioStep_, so its output grid is the same
    // one a play-through from the start has (otherwise it sits up to half a sample off: -20..-35 dB differences).
    int64_t ratioStep_ = 1, ratioOut_ = 1;
    bool demuxEof_ = false, finished_ = false, needStart_ = true;
    int64_t skipSamples_ = 0; // output samples still to throw away after a seek (the decoder is not warm yet)
    std::vector<float> bufL_, bufR_;
    int64_t bufStart_ = 0;
    std::vector<float> tmpL_, tmpR_;
};

// One reader per asset, created on first use. A file that fails to open is remembered.
template <typename Reader>
class ReaderPool {
public:
    template <typename... Args>
    Reader* get(const MediaAsset& asset, Args... args)
    {
        auto it = readers_.find(asset.id);
        if (it != readers_.end())
            return it->second.get();
        std::unique_ptr<Reader> r;
        try {
            r = std::make_unique<Reader>(asset, args...);
        } catch (...) {
        }
        return readers_.emplace(asset.id, std::move(r)).first->second.get();
    }

    // Forgets the reader of an asset (its file changed); the next get() opens it again.
    void erase(int assetId) { readers_.erase(assetId); }

private:
    std::map<int, std::unique_ptr<Reader>> readers_;
};
using VideoReaderPool = ReaderPool<VideoReader>;
using AudioReaderPool = ReaderPool<AudioReader>;

} // namespace cl
