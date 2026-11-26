#include "Proxy.h"

#include "ColorPipeline.h"
#include "FFmpeg.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <thread>

namespace cl {

std::shared_ptr<MediaAsset> proxyAssetFor(const MediaAsset& original, const std::string& proxyPath)
{
    auto p = std::make_shared<MediaAsset>(original);
    p->path = proxyPath;
    p->startTime = 0;     // proxies are rebased to start at 0
    p->hasAudio = false;  // sound always comes from the original
    return p;
}

namespace {

struct Proxy {
    AVFormatContext* in = nullptr;
    AVCodecContext* dec = nullptr;
    AVFormatContext* out = nullptr;
    AVCodecContext* enc = nullptr;
    AVStream* ost = nullptr;
    AVPacket* pkt = nullptr;
    AVPacket* opkt = nullptr;
    AVFrame* frame = nullptr;
    bool headerWritten = false;

    ~Proxy()
    {
        av_frame_free(&frame);
        av_packet_free(&pkt);
        av_packet_free(&opkt);
        avcodec_free_context(&dec);
        avcodec_free_context(&enc);
        avformat_close_input(&in);
        if (out) {
            if (out->pb)
                avio_closep(&out->pb);
            avformat_free_context(out);
        }
    }
};

bool failWith(std::string& error, const std::string& what, int code)
{
    error = what + " (" + avError(code) + ")";
    return false;
}

} // namespace

bool createProxy(const MediaAsset& source, const std::string& outPath, int height,
                 const std::function<bool(double)>& progress, std::string& error)
{
    const std::filesystem::path finalPath(std::u8string(outPath.begin(), outPath.end()));
    const std::string tempPath = outPath + ".part.mp4";
    const std::filesystem::path tempFs(std::u8string(tempPath.begin(), tempPath.end()));
    std::error_code ec;
    std::filesystem::create_directories(finalPath.parent_path(), ec);

    bool ok = false;
    bool cancelled = false;
    {
        Proxy p;
        auto body = [&]() -> bool {
            int r = avformat_open_input(&p.in, source.path.c_str(), nullptr, nullptr);
            if (r < 0)
                return failWith(error, "Cannot open the clip", r);
            if ((r = avformat_find_stream_info(p.in, nullptr)) < 0)
                return failWith(error, "Cannot read the clip", r);
            const AVCodec* codec = nullptr;
            const int vi = av_find_best_stream(p.in, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
            if (vi < 0 || !codec) {
                error = "The clip has no video.";
                return false;
            }
            for (unsigned i = 0; i < p.in->nb_streams; ++i)
                if (int(i) != vi)
                    p.in->streams[i]->discard = AVDISCARD_ALL;
            AVStream* ist = p.in->streams[vi];
            p.dec = avcodec_alloc_context3(codec);
            avcodec_parameters_to_context(p.dec, ist->codecpar);
            p.dec->pkt_timebase = ist->time_base;
            p.dec->thread_count = int(std::max(1u, std::min(16u, std::thread::hardware_concurrency())));
            p.dec->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
            if ((r = avcodec_open2(p.dec, codec, nullptr)) < 0)
                return failWith(error, "Cannot decode the clip", r);

            // Output size: the requested height (never larger than the source), width in proportion, both even.
            const int srcW = ist->codecpar->width, srcH = ist->codecpar->height;
            const int outH = std::max(2, std::min(height, srcH) & ~1);
            const int outW = std::max(2, int(std::lround(double(srcW) * outH / srcH / 2.0)) * 2);

            if ((r = avformat_alloc_output_context2(&p.out, nullptr, "mp4", tempPath.c_str())) < 0)
                return failWith(error, "Cannot create the proxy file", r);
            const AVCodec* x264 = avcodec_find_encoder_by_name("libx264");
            if (!x264) {
                error = "The H.264 encoder (libx264) is not available.";
                return false;
            }
            p.enc = avcodec_alloc_context3(x264);
            p.enc->width = outW;
            p.enc->height = outH;
            p.enc->pix_fmt = AV_PIX_FMT_YUV420P;
            p.enc->time_base = ist->time_base;
            const AVRational fr = av_guess_frame_rate(p.in, ist, nullptr);
            p.enc->framerate = fr.num > 0 ? fr : AVRational{30, 1};
            p.enc->thread_count = int(std::max(1u, std::thread::hardware_concurrency()));
            const AVRational sar = av_guess_sample_aspect_ratio(p.in, ist, nullptr);
            p.enc->sample_aspect_ratio = sar.num > 0 && sar.den > 0 ? sar : AVRational{1, 1}; // same shape as the original
            p.enc->gop_size = 1;
            p.enc->max_b_frames = 0;
            if (p.out->oformat->flags & AVFMT_GLOBALHEADER)
                p.enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            // Colour description: what the original is read with. Untagged sources are guessed from
            // their height (HD = Rec.709, SD = Rec.601); the proxy is smaller, so say it explicitly.
            const bool hd = srcH >= 720;
            auto tagged = [](int v, int unspecified) { return v == unspecified ? 0 : v; };
            const int spc = tagged(ist->codecpar->color_space, AVCOL_SPC_UNSPECIFIED);
            const int pri = tagged(ist->codecpar->color_primaries, AVCOL_PRI_UNSPECIFIED);
            const int trc = tagged(ist->codecpar->color_trc, AVCOL_TRC_UNSPECIFIED);
            p.enc->colorspace = AVColorSpace(spc ? spc : (hd ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M));
            p.enc->color_primaries = AVColorPrimaries(pri ? pri : (hd ? AVCOL_PRI_BT709 : AVCOL_PRI_SMPTE170M));
            p.enc->color_trc = AVColorTransferCharacteristic(trc ? trc : (hd ? AVCOL_TRC_BT709 : AVCOL_TRC_SMPTE170M));
            const bool fullRange = ist->codecpar->color_range == AVCOL_RANGE_JPEG
                                   || ist->codecpar->format == AV_PIX_FMT_YUVJ420P
                                   || ist->codecpar->format == AV_PIX_FMT_YUVJ422P
                                   || ist->codecpar->format == AV_PIX_FMT_YUVJ444P;
            p.enc->color_range = fullRange ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
            p.enc->chroma_sample_location = ist->codecpar->chroma_location != AVCHROMA_LOC_UNSPECIFIED
                                                ? ist->codecpar->chroma_location : AVCHROMA_LOC_LEFT;
            AVDictionary* opts = nullptr;
            av_dict_set(&opts, "preset", "veryfast", 0);
            av_dict_set(&opts, "crf", "20", 0);
            av_dict_set(&opts, "x264-params", "keyint=1:bframes=0", 0);
            r = avcodec_open2(p.enc, x264, &opts);
            av_dict_free(&opts);
            if (r < 0)
                return failWith(error, "Cannot start the proxy encoder", r);
            p.ost = avformat_new_stream(p.out, nullptr);
            avcodec_parameters_from_context(p.ost->codecpar, p.enc);
            p.ost->time_base = p.enc->time_base;
            if (!(p.out->oformat->flags & AVFMT_NOFILE) && (r = avio_open(&p.out->pb, tempPath.c_str(), AVIO_FLAG_WRITE)) < 0)
                return failWith(error, "Cannot write the proxy file", r);
            if ((r = avformat_write_header(p.out, nullptr)) < 0)
                return failWith(error, "Cannot write the proxy header", r);
            p.headerWritten = true;

            p.pkt = av_packet_alloc();
            p.opkt = av_packet_alloc();
            p.frame = av_frame_alloc();
            FilterGraph graph;
            char filter[160];
            std::snprintf(filter, sizeof filter, "scale=%d:%d:flags=bicubic%s,format=yuv420p", outW, outH, fullRange ? ":out_range=full" : "");

            const int64_t originPts = std::llround(source.startTime / av_q2d(ist->time_base));
            const double durationPts = source.duration / av_q2d(ist->time_base);
            int64_t lastPts = -1;
            const int64_t frameTicks = std::max<int64_t>(1, av_rescale_q(1, av_inv_q(p.enc->framerate), p.enc->time_base));

            auto writePackets = [&]() -> int {
                for (;;) {
                    const int rr = avcodec_receive_packet(p.enc, p.opkt);
                    if (rr == AVERROR(EAGAIN) || rr == AVERROR_EOF)
                        return 0;
                    if (rr < 0)
                        return rr;
                    if (p.opkt->duration <= 0)
                        p.opkt->duration = frameTicks; // the MP4 muxer needs it for the last sample
                    av_packet_rescale_ts(p.opkt, p.enc->time_base, p.ost->time_base);
                    p.opkt->stream_index = p.ost->index;
                    const int w = av_interleaved_write_frame(p.out, p.opkt);
                    if (w < 0)
                        return w;
                }
            };
            auto handleFrames = [&]() -> int { // 1 = go on, 0 = cancelled, <0 = error code
                for (;;) {
                    const int rr = avcodec_receive_frame(p.dec, p.frame);
                    if (rr == AVERROR(EAGAIN) || rr == AVERROR_EOF)
                        return 1;
                    if (rr < 0)
                        return rr;
                    int64_t pts = p.frame->best_effort_timestamp;
                    if (pts == AV_NOPTS_VALUE)
                        pts = lastPts + 1;
                    pts = std::max<int64_t>(0, pts - originPts);
                    if (pts <= lastPts)
                        pts = lastPts + 1; // timestamps must grow
                    lastPts = pts;
                    std::string gerr;
                    AVFrame* scaled = graph.run(p.frame, filter, gerr);
                    if (!scaled) {
                        error = "Cannot scale the clip: " + gerr;
                        return AVERROR(EINVAL);
                    }
                    scaled->pts = pts;
                    // Every frame needs a duration, or the last one gets none and the MP4 edit list cuts it off.
                    scaled->duration = p.frame->duration > 0 ? p.frame->duration : frameTicks;
                    scaled->pict_type = AV_PICTURE_TYPE_NONE;
                    int e = avcodec_send_frame(p.enc, scaled);
                    if (e >= 0)
                        e = writePackets();
                    if (e < 0)
                        return e;
                    av_frame_unref(p.frame);
                    if (progress && !progress(durationPts > 0 ? std::min(1.0, double(pts) / durationPts) : 0.0))
                        return 0;
                }
            };

            bool eof = false;
            while (!eof) {
                r = av_read_frame(p.in, p.pkt);
                if (r < 0) {
                    avcodec_send_packet(p.dec, nullptr); // drain the decoder
                    eof = true;
                } else if (p.pkt->stream_index == vi) {
                    avcodec_send_packet(p.dec, p.pkt); // a corrupt packet is skipped
                }
                av_packet_unref(p.pkt);
                const int h = handleFrames();
                if (h == 0) {
                    cancelled = true;
                    return false;
                }
                if (h < 0)
                    return error.empty() ? failWith(error, "Proxy creation failed", h) : false;
            }
            avcodec_send_frame(p.enc, nullptr);
            if ((r = writePackets()) < 0)
                return failWith(error, "Proxy creation failed", r);
            if ((r = av_write_trailer(p.out)) < 0)
                return failWith(error, "Cannot finish the proxy file", r);
            return lastPts >= 0;
        };
        ok = body();
        if (!ok && error.empty() && !cancelled)
            error = "The clip has no readable video frames.";
    } // closes the files

    if (ok) {
        std::filesystem::remove(finalPath, ec);
        std::filesystem::rename(tempFs, finalPath, ec);
        if (ec) {
            error = "Cannot save the proxy: " + ec.message();
            ok = false;
        }
    }
    if (!ok)
        std::filesystem::remove(tempFs, ec);
    return ok;
}

} // namespace cl
