#include "MediaProbe.h"

#include "ColorPipeline.h"
#include "FFmpeg.h"

extern "C" {
#include <libavutil/display.h>
}

#include <algorithm>
#include <cmath>
#include <cstring>

namespace cl {

static std::string fileName(const std::string& path)
{
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

static std::string describeColor(const AVCodecParameters& p)
{
    auto name = [](const char* n) { return std::string(n ? n : "?"); };
    if (p.color_space == AVCOL_SPC_UNSPECIFIED && p.color_primaries == AVCOL_PRI_UNSPECIFIED && p.color_trc == AVCOL_TRC_UNSPECIFIED)
        return std::string("not tagged (treated as ") + (looksHd(p.width, p.height) ? "BT.709" : "BT.601") + ")";
    std::string s = "matrix " + name(av_color_space_name(AVColorSpace(p.color_space))) + ", primaries "
                    + name(av_color_primaries_name(AVColorPrimaries(p.color_primaries))) + ", transfer "
                    + name(av_color_transfer_name(AVColorTransferCharacteristic(p.color_trc)));
    s += p.color_range == AVCOL_RANGE_JPEG ? ", full range" : ", limited range";
    return s;
}

static double streamStart(const AVStream* st)
{
    return st->start_time == AV_NOPTS_VALUE ? 0.0 : double(st->start_time) * av_q2d(st->time_base);
}

// Clockwise degrees (0/90/180/270) of a display matrix, or -1 if there is none.
static int rotationFromMatrix(const uint8_t* data)
{
    const double ccw = av_display_rotation_get(reinterpret_cast<const int32_t*>(data));
    if (std::isnan(ccw))
        return -1;
    const int cw = int(std::lround(-ccw / 90.0)) * 90;
    return ((cw % 360) + 360) % 360;
}

// Photos carry their EXIF orientation as display-matrix side data on the decoded frame, not on the stream:
// decode the picture once to see it. Returns 0 when there is no orientation or the picture cannot be decoded.
static int pictureRotation(AVFormatContext* fmt, int stream)
{
    const AVCodecParameters* p = fmt->streams[stream]->codecpar;
    const AVCodec* codec = avcodec_find_decoder(p->codec_id);
    if (!codec)
        return 0;
    AVCodecContext* dec = avcodec_alloc_context3(codec);
    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    int rotation = 0;
    if (avcodec_parameters_to_context(dec, p) >= 0 && avcodec_open2(dec, codec, nullptr) >= 0) {
        bool got = false;
        while (!got && av_read_frame(fmt, pkt) >= 0) {
            if (pkt->stream_index == stream && avcodec_send_packet(dec, pkt) >= 0)
                got = avcodec_receive_frame(dec, frame) >= 0;
            av_packet_unref(pkt);
        }
        if (!got && avcodec_send_packet(dec, nullptr) >= 0)
            got = avcodec_receive_frame(dec, frame) >= 0;
        if (got)
            if (const AVFrameSideData* sd = av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX))
                rotation = std::max(0, rotationFromMatrix(sd->data));
    }
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&dec);
    return rotation;
}

std::shared_ptr<MediaAsset> probeMedia(const std::string& path, std::string& error)
{
    AVFormatContext* fmt = nullptr;
    int r = avformat_open_input(&fmt, path.c_str(), nullptr, nullptr);
    if (r < 0) {
        error = "Cannot open file (" + avError(r) + ").";
        return nullptr;
    }
    struct Closer {
        AVFormatContext*& f;
        ~Closer() { avformat_close_input(&f); }
    } closer{fmt};

    r = avformat_find_stream_info(fmt, nullptr);
    if (r < 0) {
        error = "Cannot read stream information (" + avError(r) + ").";
        return nullptr;
    }

    const char* demuxer = fmt->iformat->name;
    const bool still = std::strstr(demuxer, "image2") || std::strstr(demuxer, "_pipe");

    auto asset = std::make_shared<MediaAsset>();
    asset->path = path;
    asset->name = fileName(path);
    asset->isStill = still;

    double duration = fmt->duration != AV_NOPTS_VALUE ? double(fmt->duration) / AV_TIME_BASE : 0.0;
    if (still)
        duration = kStillSourceSeconds;

    const int vi = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vi >= 0 && !(fmt->streams[vi]->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
        AVStream* st = fmt->streams[vi];
        const AVCodecParameters* p = st->codecpar;
        asset->hasVideo = true;
        asset->width = p->width;
        asset->height = p->height;

        const AVRational sar = av_guess_sample_aspect_ratio(fmt, st, nullptr);
        if (sar.num > 0 && sar.den > 0)
            asset->sampleAspect = {sar.num, sar.den};

        const AVRational guessed = av_guess_frame_rate(fmt, st, nullptr);
        const AVRational avg = st->avg_frame_rate;
        const AVRational real = st->r_frame_rate;
        const double fps = (guessed.num > 0 && guessed.den > 0) ? av_q2d(guessed) : 25.0;
        asset->measuredFps = fps;
        asset->frameRate = snapFrameRate(fps);
        if (avg.num > 0 && avg.den > 0 && real.num > 0 && real.den > 0
            && std::abs(av_q2d(avg) - av_q2d(real)) / av_q2d(real) > 0.01) {
            // Variable frame rate (phones): edit at the nominal rate the device aimed for.
            // Prefer the container's nominal rate when it is standard (e.g. 30/1), otherwise
            // snap the average to the nearest whole rate.
            asset->variableFrameRate = true;
            asset->measuredFps = av_q2d(avg);
            const Rational nominal = snapFrameRate(av_q2d(real), 0.001);
            const bool nominalIsStandard = nominal.den == 1 || nominal.den == 1001;
            if (nominalIsStandard && std::abs(nominal.toDouble() - av_q2d(avg)) / nominal.toDouble() < 0.1)
                asset->frameRate = nominal;
            else
                asset->frameRate = snapFrameRate(av_q2d(avg), 0.1, true);
        }

        asset->videoCodec = avcodec_get_name(p->codec_id);
        if (const char* pf = av_get_pix_fmt_name(AVPixelFormat(p->format)))
            asset->pixelFormat = pf;
        if (const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(p->format)))
            asset->bitDepth = d->comp[0].depth;
        asset->colorPrimaries = p->color_primaries;
        asset->colorTransfer = p->color_trc;
        asset->colorSpace = p->color_space;
        asset->colorRange = p->color_range;
        asset->videoBitRate = p->bit_rate;
        if (const char* profile = avcodec_profile_name(p->codec_id, p->profile))
            asset->videoProfile = profile;
        asset->colorDescription = describeColor(*p);
        if (const AVPacketSideData* sd = av_packet_side_data_get(p->coded_side_data, p->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX)) {
            // The matrix stores counter-clockwise degrees; keep clockwise, snapped to 0/90/180/270.
            asset->rotation = std::max(0, rotationFromMatrix(sd->data));
        }
        if (still && asset->rotation == 0)
            asset->rotation = pictureRotation(fmt, vi); // EXIF orientation of a photo
        asset->startTime = streamStart(st);
        if (!still && st->duration != AV_NOPTS_VALUE && st->duration > 0)
            duration = double(st->duration) * av_q2d(st->time_base);
        if (still) {
            asset->variableFrameRate = false;
            asset->frameRate = {30, 1};
            asset->measuredFps = 0;
            asset->startTime = 0;
        }
    }

    const int ai = still ? -1 : av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (ai >= 0) {
        AVStream* st = fmt->streams[ai];
        asset->hasAudio = true;
        asset->audioSampleRate = st->codecpar->sample_rate;
        asset->audioChannels = st->codecpar->ch_layout.nb_channels;
        asset->audioCodec = avcodec_get_name(st->codecpar->codec_id);
        asset->audioBitRate = st->codecpar->bit_rate;
        char layout[64] = {};
        if (av_channel_layout_describe(&st->codecpar->ch_layout, layout, sizeof layout) > 0)
            asset->audioLayout = layout;
        if (!asset->hasVideo) {
            asset->startTime = streamStart(st);
            if (st->duration != AV_NOPTS_VALUE && st->duration > 0)
                duration = double(st->duration) * av_q2d(st->time_base);
        }
    }

    if (!asset->hasVideo && !asset->hasAudio) {
        error = "The file has no video or audio.";
        return nullptr;
    }
    if (!(duration > 0)) {
        error = "The file's duration is unknown.";
        return nullptr;
    }
    asset->duration = duration;
    asset->container = fmt->iformat->long_name ? fmt->iformat->long_name : fmt->iformat->name;
    asset->bitRate = fmt->bit_rate;
    if (fmt->pb)
        asset->fileSize = avio_size(fmt->pb);
    auto tag = [&](const char* key) -> std::string {
        const AVDictionaryEntry* e = av_dict_get(fmt->metadata, key, nullptr, 0);
        return e ? e->value : "";
    };
    asset->creationTime = tag("creation_time");
    // Phones write their make/model under vendor keys.
    std::string make = tag("com.android.manufacturer"), model = tag("com.android.model");
    if (model.empty()) {
        make = tag("com.apple.quicktime.make");
        model = tag("com.apple.quicktime.model");
    }
    asset->device = make.empty() ? model : (model.rfind(make, 0) == 0 ? model : make + " " + model);
    return asset;
}

} // namespace cl
