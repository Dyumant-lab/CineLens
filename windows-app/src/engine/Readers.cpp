#include "Readers.h"

#include "FFmpeg.h"
#include <libavutil/opt.h>
#include "HardwareDevice.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <thread>

namespace cl {

namespace {

struct Opened {
    AVFormatContext* fmt = nullptr;
    AVCodecContext* dec = nullptr;
    int stream = -1;
};

AVPixelFormat pickHardwareFormat(AVCodecContext*, const AVPixelFormat* formats)
{
    for (const AVPixelFormat* f = formats; *f != AV_PIX_FMT_NONE; ++f)
        if (*f == AV_PIX_FMT_D3D11)
            return *f;
    // GPU cannot decode this profile: take the first software format.
    for (const AVPixelFormat* f = formats; *f != AV_PIX_FMT_NONE; ++f) {
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(*f);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL))
            return *f;
    }
    return AV_PIX_FMT_NONE;
}

bool supportsD3D11(const AVCodec* codec)
{
    for (int i = 0;; ++i) {
        const AVCodecHWConfig* cfg = avcodec_get_hw_config(codec, i);
        if (!cfg)
            return false;
        if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) && cfg->device_type == AV_HWDEVICE_TYPE_D3D11VA)
            return true;
    }
}

// Opens `path` and a decoder for its best stream of `type`. Throws on failure.
Opened openStream(const std::string& path, AVMediaType type, bool hardware = false)
{
    Opened o;
    int r = avformat_open_input(&o.fmt, path.c_str(), nullptr, nullptr);
    if (r < 0)
        throw std::runtime_error("open failed: " + avError(r));
    if ((r = avformat_find_stream_info(o.fmt, nullptr)) < 0) {
        avformat_close_input(&o.fmt);
        throw std::runtime_error("stream info failed: " + avError(r));
    }
    const AVCodec* codec = nullptr;
    o.stream = av_find_best_stream(o.fmt, type, -1, -1, &codec, 0);
    if (o.stream < 0 || !codec) {
        avformat_close_input(&o.fmt);
        throw std::runtime_error("no decodable stream");
    }
    for (unsigned i = 0; i < o.fmt->nb_streams; ++i)
        if (int(i) != o.stream)
            o.fmt->streams[i]->discard = AVDISCARD_ALL;

    o.dec = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(o.dec, o.fmt->streams[o.stream]->codecpar);
    o.dec->pkt_timebase = o.fmt->streams[o.stream]->time_base;
    AVBufferRef* device = hardware ? hardwareDecodeDevice() : nullptr;
    if (type == AVMEDIA_TYPE_VIDEO && device && supportsD3D11(codec)) {
        o.dec->hw_device_ctx = av_buffer_ref(device);
        o.dec->get_format = pickHardwareFormat;
        o.dec->thread_count = 1;
    } else if (type == AVMEDIA_TYPE_VIDEO) {
        o.dec->thread_count = int(std::max(1u, std::min(16u, std::thread::hardware_concurrency())));
        o.dec->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    }
    if ((r = avcodec_open2(o.dec, codec, nullptr)) < 0) {
        avcodec_free_context(&o.dec);
        avformat_close_input(&o.fmt);
        throw std::runtime_error("decoder open failed: " + avError(r));
    }
    return o;
}

} // namespace

// ---------------------------------------------------------------- VideoReader

VideoReader::VideoReader(const MediaAsset& asset, bool hardware)
{
    Opened o = openStream(asset.path, AVMEDIA_TYPE_VIDEO, hardware);
    fmt_ = o.fmt;
    dec_ = o.dec;
    stream_ = o.stream;
    AVStream* st = fmt_->streams[stream_];
    timeBase_ = av_q2d(st->time_base);
    originPts_ = std::llround(asset.startTime / timeBase_);
    const AVRational rate = av_guess_frame_rate(fmt_, st, nullptr);
    const double fps = (rate.num > 0 && rate.den > 0) ? av_q2d(rate) : asset.frameRate.toDouble();
    frameDurPts_ = std::max<int64_t>(1, std::llround(1.0 / (fps * timeBase_)));
    pkt_ = av_packet_alloc();
    cur_ = av_frame_alloc();
    next_ = av_frame_alloc();
    download_ = av_frame_alloc();
    if (asset.isStill) {
        // One picture, shown at every time: decode it once and keep it.
        still_ = true;
        haveCur_ = decodeNext(cur_);
    }
}

VideoReader::~VideoReader()
{
    clearBack();
    av_frame_free(&cur_);
    av_frame_free(&next_);
    av_frame_free(&download_);
    av_packet_free(&pkt_);
    avcodec_free_context(&dec_);
    avformat_close_input(&fmt_);
}

bool VideoReader::decodeNext(AVFrame* out)
{
    av_frame_unref(out);
    for (;;) {
        int r = avcodec_receive_frame(dec_, out);
        if (r == 0 && out->format == AV_PIX_FMT_D3D11) {
            // Copy the GPU picture to system memory (NV12 / P010), keeping timestamps and colour tags.
            av_frame_unref(download_);
            if (av_hwframe_transfer_data(download_, out, 0) < 0 || av_frame_copy_props(download_, out) < 0) {
                av_frame_unref(out);
                continue; // skip a frame that could not be downloaded
            }
            av_frame_unref(out);
            av_frame_move_ref(out, download_);
        }
        if (r == 0) {
            int64_t pts = out->best_effort_timestamp;
            if (pts == AV_NOPTS_VALUE)
                pts = lastPtsValid_ ? lastPts_ + frameDurPts_ : originPts_;
            out->pts = pts;
            lastPts_ = pts;
            lastPtsValid_ = true;
            return true;
        }
        if (r != AVERROR(EAGAIN))
            return false; // end of stream (or an unrecoverable decoder error)

        r = av_read_frame(fmt_, pkt_);
        if (r < 0) {
            if (demuxEof_)
                return false;
            demuxEof_ = true;
            avcodec_send_packet(dec_, nullptr); // drain buffered frames
            continue;
        }
        if (pkt_->stream_index == stream_)
            avcodec_send_packet(dec_, pkt_); // corrupt packets are skipped
        av_packet_unref(pkt_);
    }
}

namespace {
// Bytes held by the backwards-stepping frames of all readers together. Each reader on its own could keep up to the
// limit, and after scrubbing over several clips every one of them would, so the limit is shared.
std::atomic<size_t> g_backBytes{0};
constexpr size_t kBackLimit = size_t(600) << 20;
} // namespace

size_t VideoReader::backCacheBytes()
{
    return g_backBytes;
}

void VideoReader::clearBack()
{
    for (AVFrame* f : back_)
        av_frame_free(&f);
    back_.clear();
    g_backBytes -= backBytes_;
    backBytes_ = 0;
}

const AVFrame* VideoReader::backFrame(int64_t target) const
{
    if (back_.empty() || target < back_.front()->pts)
        return nullptr;
    // Last cached frame shown at or before the target.
    auto it = std::upper_bound(back_.begin(), back_.end(), target, [](int64_t t, const AVFrame* f) { return t < f->pts; });
    return *(it - 1);
}

void VideoReader::seekTo(int64_t target, bool record)
{
    auto keep = [&](const AVFrame* f) {
        if (!record)
            return;
        const size_t bytes = size_t(std::max(0, av_image_get_buffer_size(AVPixelFormat(f->format), f->width, f->height, 1)));
        back_.push_back(av_frame_clone(f));
        backBytes_ += bytes;
        g_backBytes += bytes;
        while (g_backBytes > kBackLimit && back_.size() > 1) { // drop the frames furthest from the target
            backBytes_ -= bytes;
            g_backBytes -= bytes;
            av_frame_free(&back_.front());
            back_.erase(back_.begin());
        }
    };
    const int64_t second = std::max<int64_t>(1, std::llround(1.0 / timeBase_));
    // If the demuxer lands after the target (imprecise index), retry further back.
    const int64_t backoff[] = {0, second, 5 * second, -1};
    for (int64_t back : backoff) {
        if (back < 0)
            av_seek_frame(fmt_, stream_, INT64_MIN, AVSEEK_FLAG_BACKWARD);
        else
            av_seek_frame(fmt_, stream_, target - back, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(dec_);
        demuxEof_ = false;
        lastPtsValid_ = false;
        haveNext_ = false;
        clearBack();
        haveCur_ = decodeNext(cur_);
        if (!haveCur_)
            continue;
        if (cur_->pts > target && back >= 0)
            continue;
        keep(cur_);
        while ((haveNext_ = decodeNext(next_)) && next_->pts <= target) {
            std::swap(cur_, next_);
            haveNext_ = false;
            keep(cur_);
        }
        return;
    }
}

const AVFrame* VideoReader::frameAt(double seconds)
{
    if (still_)
        return haveCur_ ? cur_ : nullptr;
    // Bias by half a frame so the nearest frame wins over timestamp rounding noise.
    const int64_t target = originPts_ + std::llround(seconds / timeBase_) + frameDurPts_ / 2;
    const int64_t forwardLimit = std::llround(3.0 / timeBase_); // decode ahead rather than seek

    if (haveCur_ && target < cur_->pts && !back_.empty())
        if (const AVFrame* cached = backFrame(target))
            return cached;
    if (haveCur_ && cur_->pts <= target && target - cur_->pts <= forwardLimit) {
        clearBack();
        for (;;) {
            if (!haveNext_ && !(haveNext_ = decodeNext(next_)))
                return cur_; // past the last frame: hold it
            if (next_->pts > target)
                return cur_;
            std::swap(cur_, next_);
            haveNext_ = false;
        }
    }
    // Stepping backwards a little (frame step, reverse play): keep the frames passed on the way, the next steps need them.
    // A long jump back (scrubbing) will not be followed by steps from here, so it keeps nothing.
    const bool steppingBack = haveCur_ && target < cur_->pts && cur_->pts - target <= 2 * std::llround(1.0 / timeBase_);
    seekTo(target, steppingBack);
    return haveCur_ ? cur_ : nullptr;
}

// ---------------------------------------------------------------- AudioReader

AudioReader::AudioReader(const MediaAsset& asset, int outRate)
    : path_(asset.path), outRate_(outRate), origin_(asset.startTime)
{
    Opened o = openStream(asset.path, AVMEDIA_TYPE_AUDIO);
    fmt_ = o.fmt;
    dec_ = o.dec;
    stream_ = o.stream;
    timeBase_ = av_q2d(fmt_->streams[stream_]->time_base);

    AVChannelLayout in{};
    if (dec_->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC || dec_->ch_layout.nb_channels <= 0)
        av_channel_layout_default(&in, std::max(1, dec_->ch_layout.nb_channels));
    else
        av_channel_layout_copy(&in, &dec_->ch_layout);
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    int r = swr_alloc_set_opts2(&swr_, &stereo, AV_SAMPLE_FMT_FLTP, outRate_, &in, dec_->sample_fmt,
                                dec_->sample_rate, 0, nullptr);
    // Sample-rate conversion at the best quality swresample offers: a long, sharp filter (the defaults roll
    // off early and let 19 kHz fall to about 45 dB of purity), so 44.1 kHz material keeps its top octave.
    if (r >= 0) {
        av_opt_set_int(swr_, "filter_size", 128, 0);
        av_opt_set_int(swr_, "phase_shift", 12, 0);
        av_opt_set_double(swr_, "cutoff", 0.99, 0);
        av_opt_set_int(swr_, "precision", 33, 0);
        av_opt_set_double(swr_, "kaiser_beta", 14, 0);
    }
    // Mono plays at full level in both channels, as in other editors (FFmpeg defaults to -3 dB).
    if (r >= 0 && in.nb_channels == 1) {
        const double monoToStereo[2] = {1.0, 1.0};
        swr_set_matrix(swr_, monoToStereo, 1);
    }
    av_channel_layout_uninit(&in);
    if (r < 0 || swr_init(swr_) < 0) {
        swr_free(&swr_);
        avcodec_free_context(&dec_);
        avformat_close_input(&fmt_);
        throw std::runtime_error("resampler init failed");
    }
    if (dec_->sample_rate > 0 && outRate_ > 0) {
        const int64_t g = std::gcd<int64_t, int64_t>(dec_->sample_rate, outRate_);
        ratioStep_ = dec_->sample_rate / g;
        ratioOut_ = outRate_ / g;
    }
    pkt_ = av_packet_alloc();
    frame_ = av_frame_alloc();
}

AudioReader::~AudioReader()
{
    av_frame_free(&frame_);
    av_packet_free(&pkt_);
    swr_free(&swr_);
    avcodec_free_context(&dec_);
    avformat_close_input(&fmt_);
}

void AudioReader::append(int n)
{
    if (n <= 0)
        return;
    bufL_.insert(bufL_.end(), tmpL_.begin(), tmpL_.begin() + n);
    bufR_.insert(bufR_.end(), tmpR_.begin(), tmpR_.begin() + n);
}

bool AudioReader::decodeFrame()
{
    if (finished_)
        return false;
    for (;;) {
        int r = avcodec_receive_frame(dec_, frame_);
        if (r == 0) {
            int trim = 0; // input samples left out so that the resampler starts on its own output grid
            if (needStart_) {
                const int64_t pts = frame_->best_effort_timestamp;
                if (pts != AV_NOPTS_VALUE) {
                    const int inRate = dec_->sample_rate > 0 ? dec_->sample_rate : outRate_;
                    const int64_t n0 = std::llround((double(pts) * timeBase_ - origin_) * inRate); // input sample index
                    int64_t m = ((ratioStep_ - n0 % ratioStep_) % ratioStep_);
                    if (m >= frame_->nb_samples)
                        m = 0; // a frame shorter than the step: keep it whole, the grid is then half a sample off at worst
                    trim = int(m);
                    const int64_t first = n0 + m;
                    bufStart_ = first % ratioStep_ == 0 ? first / ratioStep_ * ratioOut_
                                                        : std::llround(double(first) * double(outRate_) / double(inRate));
                }
                needStart_ = false;
            }
            const int keep = frame_->nb_samples - trim;
            const int maxOut = swr_get_out_samples(swr_, keep);
            tmpL_.resize(std::max<size_t>(tmpL_.size(), size_t(maxOut)));
            tmpR_.resize(tmpL_.size());
            uint8_t* out[2] = {reinterpret_cast<uint8_t*>(tmpL_.data()), reinterpret_cast<uint8_t*>(tmpR_.data())};
            const uint8_t* in[AV_NUM_DATA_POINTERS] = {};
            const uint8_t* const* inPtr = const_cast<const uint8_t**>(frame_->extended_data);
            if (trim > 0) {
                const bool planar = av_sample_fmt_is_planar(AVSampleFormat(frame_->format));
                const int bps = av_get_bytes_per_sample(AVSampleFormat(frame_->format));
                const int planes = planar ? std::min(frame_->ch_layout.nb_channels, int(AV_NUM_DATA_POINTERS)) : 1;
                const size_t step = size_t(trim) * size_t(bps) * size_t(planar ? 1 : frame_->ch_layout.nb_channels);
                for (int p = 0; p < planes; ++p)
                    in[p] = frame_->extended_data[p] + step;
                inPtr = in;
            }
            append(swr_convert(swr_, out, maxOut, inPtr, keep));
            av_frame_unref(frame_);
            if (skipSamples_ > 0) { // overlap-add codecs (AAC, MP3...) decode their first frames after a seek wrongly
                skipSamples_ -= int64_t(bufL_.size());
                bufStart_ += int64_t(bufL_.size());
                bufL_.clear();
                bufR_.clear();
            }
            return true;
        }
        if (r != AVERROR(EAGAIN)) {
            // Flush the resampler's tail once the decoder is drained.
            const int maxOut = swr_get_out_samples(swr_, 0);
            if (maxOut > 0) {
                tmpL_.resize(std::max<size_t>(tmpL_.size(), size_t(maxOut)));
                tmpR_.resize(tmpL_.size());
                uint8_t* out[2] = {reinterpret_cast<uint8_t*>(tmpL_.data()), reinterpret_cast<uint8_t*>(tmpR_.data())};
                append(swr_convert(swr_, out, maxOut, nullptr, 0));
            }
            finished_ = true;
            return false;
        }
        r = av_read_frame(fmt_, pkt_);
        if (r < 0) {
            if (demuxEof_) {
                finished_ = true;
                return false;
            }
            demuxEof_ = true;
            avcodec_send_packet(dec_, nullptr);
            continue;
        }
        if (pkt_->stream_index == stream_)
            avcodec_send_packet(dec_, pkt_);
        av_packet_unref(pkt_);
    }
}

void AudioReader::seek(int64_t pos)
{
    // Land well before the target and throw away the first frames: they were decoded without the frame
    // before them, so a codec with overlapping windows gets the first samples wrong. Near the start of the
    // file, read from the very beginning instead (nothing to throw away there).
    // MP3's bit reservoir reaches back up to three frames and its overlap adds one more, so the warm-up is counted
    // in samples (about 170 ms, 7 MP3 frames) rather than in frames: right for short and long frames alike.
    constexpr int64_t kWarmUp = 16384;  // samples to land before the target
    constexpr int64_t kSkip = 8192;     // samples of decoded sound to throw away after landing
    const bool warm = pos > 2 * kWarmUp;
    const int64_t landing = warm ? pos - kWarmUp : 0;
    skipSamples_ = warm ? kSkip : 0;
    bool reopened = false;
    if (!warm) {
        // Back to the start: open the stream afresh. A seek to time 0 lands on the first packet at or after 0 and
        // misses the priming packet before it that AAC (and others) need, so the first ~500 samples came out wrong.
        try {
            Opened o = openStream(path_, AVMEDIA_TYPE_AUDIO);
            avcodec_free_context(&dec_);
            avformat_close_input(&fmt_);
            fmt_ = o.fmt;
            dec_ = o.dec;
            stream_ = o.stream;
            timeBase_ = av_q2d(fmt_->streams[stream_]->time_base);
            reopened = true;
        } catch (const std::exception&) {
            // keep the open stream and seek in it
        }
    }
    if (!reopened) {
        const double seconds = origin_ + double(landing) / outRate_;
        av_seek_frame(fmt_, stream_, std::llround(seconds / timeBase_), AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(dec_);
    }
    swr_close(swr_);
    swr_init(swr_);
    bufL_.clear();
    bufR_.clear();
    bufStart_ = landing;
    needStart_ = true;
    demuxEof_ = false;
    finished_ = false;
}

void AudioReader::mixInto(int64_t pos, int count, float* left, float* right, float gain)
{
    if (pos < bufStart_ || pos > bufEnd() + outRate_)
        seek(pos);
    while (bufEnd() < pos + count && decodeFrame()) {
    }

    const int64_t from = std::max(pos, bufStart_);
    const int64_t to = std::min(pos + count, bufEnd());
    for (int64_t s = from; s < to; ++s) {
        const size_t i = size_t(s - bufStart_);
        left[s - pos] += bufL_[i] * gain;
        right[s - pos] += bufR_[i] * gain;
    }

    // Keep half a second of history for small backward steps; drop the rest.
    const int64_t keepFrom = pos - outRate_ / 2;
    if (keepFrom - bufStart_ > int64_t(outRate_) * 4) {
        const size_t drop = size_t(keepFrom - bufStart_);
        bufL_.erase(bufL_.begin(), bufL_.begin() + drop);
        bufR_.erase(bufR_.begin(), bufR_.begin() + drop);
        bufStart_ += int64_t(drop);
    }
}

} // namespace cl
