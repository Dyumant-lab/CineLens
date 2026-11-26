#include "Exporter.h"

#include "AudioMixer.h"
#include "ColorPipeline.h"
#include "FFmpeg.h"
#include <libavutil/mastering_display_metadata.h>
#include "HdrConvert.h"
#include "Limiter.h"
#include "Loudness.h"
#include "Readers.h"
#include "Renderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace cl {

const std::vector<ExportPreset>& exportPresets()
{
    static const std::vector<ExportPreset> presets = {
        {"prores_hq", "ProRes 422 HQ  (master, 10-bit)",
         "Apple ProRes 422 HQ, 10-bit 4:2:2, PCM 24-bit audio. Visually lossless master for "
         "archiving or further grading. Large files.",
         "mov", "mov", "prores_ks", "yuv422p10le", false,
         {{"profile", "hq"}, {"vendor", "apl0"}}, 0, "pcm_s24le", "s32", 0, 24},
        {"prores_4444", "ProRes 4444  (master with transparency)",
         "Apple ProRes 4444, 10-bit 4:4:4 with a 16-bit alpha channel, PCM 24-bit audio. Areas "
         "without video are transparent.",
         "mov", "mov", "prores_ks", "yuva444p10le", true,
         {{"profile", "4444"}, {"vendor", "apl0"}, {"alpha_bits", "16"}}, 0, "pcm_s24le", "s32", 0, 24},
        {"dnxhr_hqx", "DNxHR HQX  (master, 10-bit)",
         "Avid DNxHR HQX, 10-bit 4:2:2, PCM 24-bit audio. Master format preferred by Avid and "
         "broadcast workflows.",
         "mov", "mov", "dnxhd", "yuv422p10le", false,
         {{"profile", "dnxhr_hqx"}}, 0, "pcm_s24le", "s32", 0, 24},
        {"h264_high", "H.264  (delivery, YouTube / social)",
         "H.264 High profile, 8-bit 4:2:0 with error-diffusion dithering, CRF 16 (visually "
         "lossless), AAC 320 kbps. Plays everywhere.",
         "mp4", "mp4", "libx264", "yuv420p", false,
         {{"preset", "slow"}, {"crf", "16"}, {"profile", "high"}, {"x264-params", "aq-mode=3"}}, 0,
         "aac", "fltp", 320000, 0},
        {"h265_10bit", "H.265 / HEVC 10-bit  (delivery, smaller files)",
         "HEVC Main10, 10-bit 4:2:0, CRF 18, AAC 320 kbps. Same quality as H.264 at about half the "
         "size; 10-bit avoids banding in skies and gradients.",
         "mp4", "mp4", "libx265", "yuv420p10le", false,
         {{"preset", "slow"}, {"crf", "18"}, {"x265-params", "log-level=error:aq-mode=3"}},
         MKTAG('h', 'v', 'c', '1'), "aac", "fltp", 320000, 0},
        {"hevc_hdr10", "HDR10  (H.265 10-bit, PQ / BT.2020)",
         "HEVC Main10 with PQ (SMPTE ST 2084) and BT.2020 colour, tagged with HDR10 mastering metadata, AAC 320 kbps. "
         "For HDR YouTube, TVs and phones. SDR sound-and-picture clips are placed at 203 nits (reference white); HLG / "
         "PQ clips keep their highlights up to 1000 nits.",
         "mp4", "mp4", "libx265", "yuv420p10le", false,
         {{"preset", "slow"}, {"crf", "18"},
          {"x265-params", "log-level=error:aq-mode=3:hdr10=1:hdr10-opt=1:repeat-headers=1:colorprim=bt2020:transfer=smpte2084"
                          ":colormatrix=bt2020nc:range=limited"
                          ":master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1):max-cll=1000,400"}},
         MKTAG('h', 'v', 'c', '1'), "aac", "fltp", 320000, 0, false, 1},
        {"hevc_hlg", "HLG  (H.265 10-bit, BT.2020)",
         "HEVC Main10 with HLG (ARIB STD-B67) and BT.2020 colour, AAC 320 kbps. Plays as HDR on phones, TVs and YouTube "
         "and falls back gracefully on SDR screens. SDR clips are placed at HLG 75 % (reference white).",
         "mp4", "mp4", "libx265", "yuv420p10le", false,
         {{"preset", "slow"}, {"crf", "18"},
          {"x265-params", "log-level=error:aq-mode=3:repeat-headers=1:colorprim=bt2020:transfer=arib-std-b67"
                          ":colormatrix=bt2020nc:range=limited"}},
         MKTAG('h', 'v', 'c', '1'), "aac", "fltp", 320000, 0, false, 2},
        {"av1_10bit", "AV1 10-bit  (delivery, smallest files)",
         "AV1 (SVT-AV1), 10-bit 4:2:0, CRF 22, AAC 320 kbps. Best quality per megabyte; slower "
         "to encode.",
         "mp4", "mp4", "libsvtav1", "yuv420p10le", false,
         {{"preset", "5"}, {"crf", "22"}}, 0, "aac", "fltp", 320000, 0},
        {"h264_nvenc", "H.264  (fast - NVIDIA GPU)",
         "H.264 High profile encoded on the NVIDIA graphics card: several times faster than the "
         "CPU encoder with the same measured quality, files about 10% larger. AAC 320 kbps.",
         "mp4", "mp4", "h264_nvenc", "yuv420p", false,
         {{"preset", "p7"}, {"tune", "hq"}, {"rc", "vbr"}, {"cq", "17"}, {"maxrate", "400M"},
          {"spatial-aq", "1"}, {"profile", "high"}},
         0, "aac", "fltp", 320000, 0, true},
        {"hevc_nvenc", "H.265 / HEVC 10-bit  (fast - NVIDIA GPU)",
         "HEVC Main10 encoded on the NVIDIA graphics card: several times faster than the CPU "
         "encoder, files somewhat larger for the same quality. AAC 320 kbps.",
         "mp4", "mp4", "hevc_nvenc", "p010le", false,
         {{"preset", "p7"}, {"tune", "hq"}, {"rc", "vbr"}, {"cq", "19"}, {"maxrate", "400M"},
          {"spatial-aq", "1"}, {"profile", "main10"}},
         MKTAG('h', 'v', 'c', '1'), "aac", "fltp", 320000, 0, true},
        {"ffv1_lossless", "FFV1  (lossless archive)",
         "FFV1 version 3, mathematically lossless 10-bit 4:4:4, FLAC audio. Exactly what CineLens "
         "rendered, nothing discarded. Very large files.",
         "mkv", "matroska", "ffv1", "yuv444p10le", false,
         {{"level", "3"}, {"slicecrc", "1"}, {"slices", "16"}, {"g", "1"}}, 0, "flac", "s32", 0, 24},
    };
    return presets;
}

const ExportPreset* findPreset(const std::string& key)
{
    for (const ExportPreset& p : exportPresets())
        if (p.key == key)
            return &p;
    return nullptr;
}

bool presetAvailable(const ExportPreset& preset)
{
    static std::mutex mutex;
    static std::map<std::string, bool> cache;
    std::lock_guard lock(mutex);
    if (auto it = cache.find(preset.key); it != cache.end())
        return it->second;

    bool ok = false;
    if (const AVCodec* codec = avcodec_find_encoder_by_name(preset.videoEncoder.c_str())) {
        ok = true;
        if (preset.hardware) {
            // A GPU encoder exists in FFmpeg on every PC; only opening it proves the hardware is there.
            AVCodecContext* ctx = avcodec_alloc_context3(codec);
            ctx->width = 1280;
            ctx->height = 720;
            ctx->pix_fmt = av_get_pix_fmt(preset.pixelFormat.c_str());
            ctx->time_base = {1, 30};
            ctx->framerate = {30, 1};
            AVDictionary* opts = nullptr;
            for (const auto& [k, v] : preset.videoOptions)
                av_dict_set(&opts, k.c_str(), v.c_str(), 0);
            ok = avcodec_open2(ctx, codec, &opts) >= 0;
            av_dict_free(&opts);
            avcodec_free_context(&ctx);
        }
    }
    cache[preset.key] = ok;
    return ok;
}

namespace {

struct ExportState {
    AVFormatContext* oc = nullptr;
    AVCodecContext* venc = nullptr;
    AVCodecContext* aenc = nullptr;
    AVStream* vst = nullptr;
    AVStream* ast = nullptr;
    SwrContext* swr = nullptr;
    AVPacket* pkt = nullptr;
    bool headerWritten = false;

    ~ExportState()
    {
        avcodec_free_context(&venc);
        avcodec_free_context(&aenc);
        swr_free(&swr);
        av_packet_free(&pkt);
        if (oc) {
            if (oc->pb)
                avio_closep(&oc->pb);
            avformat_free_context(oc);
        }
    }
};

// Sends one frame (or nullptr to flush) and writes every packet the encoder produces.
int encode(ExportState& s, AVCodecContext* enc, AVStream* st, AVFrame* frame)
{
    int r = avcodec_send_frame(enc, frame);
    if (r < 0)
        return r;
    for (;;) {
        r = avcodec_receive_packet(enc, s.pkt);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF)
            return 0;
        if (r < 0)
            return r;
        av_packet_rescale_ts(s.pkt, enc->time_base, st->time_base);
        s.pkt->stream_index = st->index;
        r = av_interleaved_write_frame(s.oc, s.pkt);
        if (r < 0)
            return r;
    }
}

bool fail(std::string& error, const std::string& what, int code)
{
    error = what + " (" + avError(code) + ")";
    return false;
}

} // namespace

int presetQuality(const ExportPreset& preset)
{
    for (const auto& [k, v] : preset.videoOptions)
        if (k == "crf" || k == "cq")
            return std::atoi(v.c_str());
    return -1;
}

bool presetHasBitrateMode(const ExportPreset& preset)
{
    return presetQuality(preset) >= 0;
}

bool presetHasAudioBitrate(const ExportPreset& preset)
{
    return preset.audioBitrate > 0;
}

bool Exporter::run(const Sequence& source, const ExportPreset& preset, const std::string& outputPath,
                   const Progress& progress, std::string& error, const ExportOptions& options)
{
    const std::filesystem::path fsPath(std::u8string(outputPath.begin(), outputPath.end()));
    bool ok = false;
    // A resized export works on a copy whose Motion positions are scaled to the new frame.
    Sequence work = source;
    if (options.width > 0 && options.height > 0)
        work.changeSize(options.width & ~1, options.height & ~1);
    const Sequence& seq = work;
    int64_t from = 0, to = seq.duration();
    if (options.workAreaOnly)
        seq.workArea(from, to);
    {
        ExportState s;
        auto body = [&]() -> bool {
            const int64_t total = to - from;
            if (total <= 0) {
                error = "The timeline is empty.";
                return false;
            }
            int r = avformat_alloc_output_context2(&s.oc, nullptr, preset.muxer.c_str(), outputPath.c_str());
            if (r < 0)
                return fail(error, "Cannot create the output file format", r);
            s.pkt = av_packet_alloc();

            // ---- video encoder
            const AVCodec* vcodec = avcodec_find_encoder_by_name(preset.videoEncoder.c_str());
            if (!vcodec) {
                error = "Encoder " + preset.videoEncoder + " is not available.";
                return false;
            }
            s.venc = avcodec_alloc_context3(vcodec);
            s.venc->width = seq.width;
            s.venc->height = seq.height;
            s.venc->pix_fmt = av_get_pix_fmt(preset.pixelFormat.c_str());
            s.venc->time_base = {int(seq.fps.den), int(seq.fps.num)};
            s.venc->framerate = {int(seq.fps.num), int(seq.fps.den)};
            s.venc->sample_aspect_ratio = {1, 1};
            s.venc->color_primaries = preset.hdr ? AVCOL_PRI_BT2020 : AVCOL_PRI_BT709;
            s.venc->color_trc = preset.hdr == 1 ? AVCOL_TRC_SMPTE2084 : preset.hdr == 2 ? AVCOL_TRC_ARIB_STD_B67 : AVCOL_TRC_BT709;
            s.venc->colorspace = preset.hdr ? AVCOL_SPC_BT2020_NCL : AVCOL_SPC_BT709;
            s.venc->color_range = AVCOL_RANGE_MPEG;
            s.venc->chroma_sample_location = AVCHROMA_LOC_LEFT;
            s.venc->thread_count = int(std::max(1u, std::thread::hardware_concurrency()));
            if (s.oc->oformat->flags & AVFMT_GLOBALHEADER)
                s.venc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            AVDictionary* vopts = nullptr;
            const bool targetBitrate = options.videoBitrateKbps > 0 && presetHasBitrateMode(preset);
            for (const auto& [k, v] : preset.videoOptions) {
                const bool quality = k == "crf" || k == "cq";
                if (targetBitrate && (quality || k == "maxrate"))
                    continue; // a bit rate target replaces the constant-quality setting and the fixed ceiling
                av_dict_set(&vopts, k.c_str(), (quality && options.quality >= 0 ? std::to_string(options.quality) : v).c_str(), 0);
            }
            if (targetBitrate) {
                s.venc->bit_rate = int64_t(options.videoBitrateKbps) * 1000;
                if (preset.videoEncoder != "libsvtav1") { // SVT-AV1 takes the average only
                    s.venc->rc_max_rate = s.venc->bit_rate * 3 / 2;
                    s.venc->rc_buffer_size = int(std::min<int64_t>(s.venc->bit_rate * 2, std::numeric_limits<int>::max()));
                }
            }
            r = avcodec_open2(s.venc, vcodec, &vopts);
            av_dict_free(&vopts);
            if (r < 0)
                return fail(error, "Cannot start the " + preset.videoEncoder + " encoder", r);
            s.vst = avformat_new_stream(s.oc, nullptr);
            avcodec_parameters_from_context(s.vst->codecpar, s.venc);
            s.vst->time_base = s.venc->time_base;
            if (preset.hdr == 1) {
                // HDR10 static metadata in the container as well as in the bitstream: P3-D65 mastering display,
                // 1000 nits peak, 0.0001 nits black; MaxCLL 1000, MaxFALL 400.
                AVPacketSideData* md = av_packet_side_data_new(&s.vst->codecpar->coded_side_data, &s.vst->codecpar->nb_coded_side_data,
                                                               AV_PKT_DATA_MASTERING_DISPLAY_METADATA, sizeof(AVMasteringDisplayMetadata), 0);
                if (md) {
                    auto* m = reinterpret_cast<AVMasteringDisplayMetadata*>(md->data);
                    *m = AVMasteringDisplayMetadata{};
                    m->display_primaries[0][0] = av_make_q(34000, 50000); // R
                    m->display_primaries[0][1] = av_make_q(16000, 50000);
                    m->display_primaries[1][0] = av_make_q(13250, 50000); // G
                    m->display_primaries[1][1] = av_make_q(34500, 50000);
                    m->display_primaries[2][0] = av_make_q(7500, 50000);  // B
                    m->display_primaries[2][1] = av_make_q(3000, 50000);
                    m->white_point[0] = av_make_q(15635, 50000);
                    m->white_point[1] = av_make_q(16450, 50000);
                    m->min_luminance = av_make_q(1, 10000);
                    m->max_luminance = av_make_q(1000, 1);
                    m->has_primaries = 1;
                    m->has_luminance = 1;
                }
                AVPacketSideData* cll = av_packet_side_data_new(&s.vst->codecpar->coded_side_data, &s.vst->codecpar->nb_coded_side_data,
                                                                AV_PKT_DATA_CONTENT_LIGHT_LEVEL, sizeof(AVContentLightMetadata), 0);
                if (cll) {
                    auto* c = reinterpret_cast<AVContentLightMetadata*>(cll->data);
                    c->MaxCLL = 1000;
                    c->MaxFALL = 400;
                }
            }
            s.vst->avg_frame_rate = s.venc->framerate;
            if (preset.codecTag)
                s.vst->codecpar->codec_tag = preset.codecTag;

            // ---- audio encoder
            int audioFrameSize = 0;
            if (!preset.audioEncoder.empty() && seq.hasAudioClips()) {
                const AVCodec* acodec = avcodec_find_encoder_by_name(preset.audioEncoder.c_str());
                if (!acodec) {
                    error = "Encoder " + preset.audioEncoder + " is not available.";
                    return false;
                }
                s.aenc = avcodec_alloc_context3(acodec);
                s.aenc->sample_rate = seq.sampleRate;
                s.aenc->sample_fmt = av_get_sample_fmt(preset.sampleFormat.c_str());
                av_channel_layout_default(&s.aenc->ch_layout, 2);
                s.aenc->time_base = {1, seq.sampleRate};
                if (preset.audioBitrate)
                    s.aenc->bit_rate = options.audioBitrateKbps > 0 ? int64_t(options.audioBitrateKbps) * 1000 : preset.audioBitrate;
                if (preset.bitsPerRawSample)
                    s.aenc->bits_per_raw_sample = preset.bitsPerRawSample;
                if (s.oc->oformat->flags & AVFMT_GLOBALHEADER)
                    s.aenc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
                if ((r = avcodec_open2(s.aenc, acodec, nullptr)) < 0)
                    return fail(error, "Cannot start the " + preset.audioEncoder + " encoder", r);
                s.ast = avformat_new_stream(s.oc, nullptr);
                avcodec_parameters_from_context(s.ast->codecpar, s.aenc);
                s.ast->time_base = s.aenc->time_base;
                audioFrameSize = s.aenc->frame_size > 0 ? s.aenc->frame_size : 1024;

                AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
                r = swr_alloc_set_opts2(&s.swr, &s.aenc->ch_layout, s.aenc->sample_fmt, seq.sampleRate, &stereo,
                                        AV_SAMPLE_FMT_FLTP, seq.sampleRate, 0, nullptr);
                if (r < 0 || (r = swr_init(s.swr)) < 0)
                    return fail(error, "Cannot set up audio conversion", r);
            }

            // ---- file
            if (!(s.oc->oformat->flags & AVFMT_NOFILE)) {
                if ((r = avio_open(&s.oc->pb, outputPath.c_str(), AVIO_FLAG_WRITE)) < 0)
                    return fail(error, "Cannot write to the output file", r);
            }
            AVDictionary* muxOpts = nullptr;
            if (preset.muxer == "mp4")
                av_dict_set(&muxOpts, "movflags", "+faststart+write_colr", 0);
            else if (preset.muxer == "mov")
                av_dict_set(&muxOpts, "movflags", "+write_colr", 0);
            r = avformat_write_header(s.oc, &muxOpts);
            av_dict_free(&muxOpts);
            if (r < 0)
                return fail(error, "Cannot write the file header", r);
            s.headerWritten = true;

            // ---- render loop
            FrameRenderer renderer;
            renderer.setHdrOutput(preset.hdr != 0);
            FilterGraph outputGraph;
            const int hdrTrc = preset.hdr == 1 ? int(AVCOL_TRC_SMPTE2084) : int(AVCOL_TRC_ARIB_STD_B67);
            std::unique_ptr<SdrToHdr> toHdr;
            if (preset.hdr)
                toHdr = std::make_unique<SdrToHdr>(hdrTrc);
            const std::string outputFilter = preset.hdr ? hdrToOutputFilter(preset.pixelFormat, hdrTrc) : workingToOutputFilter(preset.pixelFormat);
            AudioMixer audioMixer;
            std::vector<float> mixL, mixR;
            int64_t audioDone = 0;
            const int64_t audioBase = seq.frameToSample(from); // the marked part starts here in the timeline
            const int64_t audioTotal = seq.frameToSample(to) - audioBase;

            // Sound the limiter sees: the mix of the marked range, silence beyond its end.
            const bool limiting = options.normalizeLoudness || options.limitTruePeak;
            auto fetchMix = [&](AudioMixer& mixer, int64_t pos, int n, float* l, float* r) {
                std::fill(l, l + n, 0.0f);
                std::fill(r, r + n, 0.0f);
                const int real = int(std::clamp<int64_t>(audioTotal - pos, 0, n));
                if (real > 0)
                    mixer.mix(seq, audioBase + pos, real, l, r);
            };
            // One full pass over the sound with a gain and (maybe) the limiter, measuring what comes out.
            struct PassResult {
                double lufs = -std::numeric_limits<double>::infinity();
                double truePeakDb = -std::numeric_limits<double>::infinity();
                double reductionDb = 0;
                bool cancelled = false;
            };
            auto measurePass = [&](double gainDb, bool withLimiter) {
                PassResult res;
                AudioMixer passMixer;
                LoudnessMeter meter;
                TruePeakMeter peaks;
                TruePeakLimiter passLimiter(options.truePeakCeilingDb);
                const int latency = withLimiter ? passLimiter.latency() : 0;
                const float gain = float(std::pow(10.0, gainDb / 20.0));
                const int chunk = 4800;
                std::vector<float> ml(chunk), mr(chunk);
                for (int64_t pos = 0; pos < audioTotal + latency; pos += chunk) {
                    const int n = int(std::min<int64_t>(chunk, audioTotal + latency - pos));
                    fetchMix(passMixer, pos, n, ml.data(), mr.data());
                    if (gain != 1.0f)
                        for (int i = 0; i < n; ++i) {
                            ml[size_t(i)] *= gain;
                            mr[size_t(i)] *= gain;
                        }
                    if (withLimiter)
                        passLimiter.process(ml.data(), mr.data(), n);
                    // output index k carries input position k - latency; the first `latency` outputs are warm-up
                    const int skip = int(std::clamp<int64_t>(latency - pos, 0, n));
                    if (n > skip) {
                        meter.add(ml.data() + skip, mr.data() + skip, n - skip);
                        peaks.add(ml.data() + skip, mr.data() + skip, n - skip);
                    }
                    if (progress && !progress(0, total)) { // lets the user cancel during the measuring passes
                        res.cancelled = true;
                        return res;
                    }
                }
                res.lufs = meter.integratedLufs();
                res.truePeakDb = peaks.peakDb();
                res.reductionDb = withLimiter ? passLimiter.maxReductionDb() : 0.0;
                return res;
            };

            // Loudness: measure the whole marked range, then find the gain that lands the limited result on the target.
            float loudnessGain = 1.0f;
            if (options.normalizeLoudness && s.aenc) {
                PassResult raw = measurePass(0.0, false);
                if (raw.cancelled) {
                    error.clear();
                    return false;
                }
                double gainDb = 0;
                PassResult last = raw;
                if (std::isfinite(raw.lufs)) {
                    const double maxGainDb = options.truePeakCeilingDb - raw.truePeakDb + 10.0; // at most ~10 dB of limiting
                    gainDb = std::min(options.targetLufs - raw.lufs, maxGainDb);
                    for (int attempt = 0; attempt < 4; ++attempt) { // the limiter lowers the loudness a little: correct it
                        last = measurePass(gainDb, true);
                        if (last.cancelled) {
                            error.clear();
                            return false;
                        }
                        const double miss = options.targetLufs - last.lufs;
                        if (std::abs(miss) < 0.05 || (miss > 0 && gainDb >= maxGainDb - 1e-9))
                            break;
                        gainDb = std::min(gainDb + miss, maxGainDb);
                    }
                } else {
                    last = measurePass(0.0, true);
                }
                loudnessGain = float(std::pow(10.0, gainDb / 20.0));
                if (options.measuredLufs)
                    *options.measuredLufs = raw.lufs;
                if (options.appliedGainDb)
                    *options.appliedGainDb = gainDb;
                if (options.resultLufs)
                    *options.resultLufs = last.lufs;
                if (options.resultTruePeakDb)
                    *options.resultTruePeakDb = last.truePeakDb;
                if (options.limiterReductionDb)
                    *options.limiterReductionDb = last.reductionDb;
            }

            std::unique_ptr<TruePeakLimiter> limiter;
            if (limiting && s.aenc) {
                limiter = std::make_unique<TruePeakLimiter>(options.truePeakCeilingDb);
                const int latency = limiter->latency(); // warm-up: positions before the start come out as silence
                std::vector<float> wl(static_cast<size_t>(latency)), wr(static_cast<size_t>(latency));
                fetchMix(audioMixer, 0, latency, wl.data(), wr.data());
                for (int i = 0; i < latency; ++i) {
                    wl[size_t(i)] *= loudnessGain;
                    wr[size_t(i)] *= loudnessGain;
                }
                limiter->process(wl.data(), wr.data(), latency);
            }

            auto encodeAudioUpTo = [&](int64_t until) -> bool {
                while (s.aenc && audioDone < until) {
                    int n = int(std::min<int64_t>(audioFrameSize, until - audioDone));
                    const bool variable = s.aenc->codec->capabilities & AV_CODEC_CAP_VARIABLE_FRAME_SIZE;
                    const bool lastSmall = s.aenc->codec->capabilities & AV_CODEC_CAP_SMALL_LAST_FRAME;
                    if (n < audioFrameSize && !variable) {
                        if (until != audioTotal)
                            return true; // wait for a full frame
                        if (!lastSmall)
                            n = audioFrameSize; // pad the final frame with silence
                    }
                    mixL.resize(size_t(n));
                    mixR.resize(size_t(n));
                    if (limiter) {
                        // the limiter delays the sound by its look-ahead: feed that far ahead to get this stretch out
                        fetchMix(audioMixer, audioDone + limiter->latency(), n, mixL.data(), mixR.data());
                        if (loudnessGain != 1.0f)
                            for (int i = 0; i < n; ++i) {
                                mixL[size_t(i)] *= loudnessGain;
                                mixR[size_t(i)] *= loudnessGain;
                            }
                        limiter->process(mixL.data(), mixR.data(), n);
                    } else {
                        audioMixer.mix(seq, audioBase + audioDone, n, mixL.data(), mixR.data());
                    }

                    AVFrame* af = av_frame_alloc();
                    af->nb_samples = n;
                    af->format = s.aenc->sample_fmt;
                    af->sample_rate = seq.sampleRate;
                    av_channel_layout_copy(&af->ch_layout, &s.aenc->ch_layout);
                    int rr = av_frame_get_buffer(af, 0);
                    if (rr >= 0) {
                        const uint8_t* in[2] = {reinterpret_cast<const uint8_t*>(mixL.data()),
                                                reinterpret_cast<const uint8_t*>(mixR.data())};
                        rr = swr_convert(s.swr, af->data, n, in, n);
                    }
                    af->pts = audioDone;
                    if (rr >= 0)
                        rr = encode(s, s.aenc, s.ast, af);
                    av_frame_free(&af);
                    if (rr < 0)
                        return fail(error, "Audio encoding failed", rr);
                    audioDone += n;
                }
                return true;
            };

            FilterGraph passthroughGraph;
            for (int64_t f = from; f < to; ++f) {
                AVFrame* out = nullptr;
                if (const AVFrame* src = preset.hdr ? nullptr : renderer.passthroughSource(seq, f, preset.alpha)) {
                    out = passthroughGraph.run(src, passthroughToOutputFilter(src, preset.pixelFormat), error);
                } else {
                    AVFrame* canvas = renderer.render(seq, f, preset.alpha, error);
                    if (!canvas)
                        return false;
                    if (toHdr)
                        toHdr->convertFrame(canvas); // working space -> PQ / HLG, BT.2020
                    out = outputGraph.run(canvas, outputFilter, error);
                    av_frame_free(&canvas);
                }
                if (!out)
                    return false;
                out->pts = f - from;
                out->duration = 1;
                out->pict_type = AV_PICTURE_TYPE_NONE;
                if ((r = encode(s, s.venc, s.vst, out)) < 0)
                    return fail(error, "Video encoding failed", r);
                if (!encodeAudioUpTo(seq.frameToSample(f + 1) - audioBase))
                    return false;
                if (progress && !progress(f + 1 - from, total)) {
                    error.clear();
                    return false;
                }
            }
            if (!encodeAudioUpTo(audioTotal))
                return false;

            if ((r = encode(s, s.venc, s.vst, nullptr)) < 0)
                return fail(error, "Video encoding failed", r);
            if (s.aenc && (r = encode(s, s.aenc, s.ast, nullptr)) < 0)
                return fail(error, "Audio encoding failed", r);
            if ((r = av_write_trailer(s.oc)) < 0)
                return fail(error, "Cannot finish the file", r);
            return true;
        };
        ok = body();
    } // closes the file before a failed export is removed

    if (!ok) {
        std::error_code ec;
        std::filesystem::remove(fsPath, ec);
    }
    return ok;
}

const ExportPreset* gpuTwin(const ExportPreset& cpuPreset)
{
    if (cpuPreset.key == "h264_high")
        return findPreset("h264_nvenc");
    if (cpuPreset.key == "h265_10bit")
        return findPreset("hevc_nvenc");
    return nullptr;
}

const ExportPreset* cpuTwin(const ExportPreset& gpuPreset)
{
    if (gpuPreset.key == "h264_nvenc")
        return findPreset("h264_high");
    if (gpuPreset.key == "hevc_nvenc")
        return findPreset("h265_10bit");
    return nullptr;
}

bool estimateExport(const Sequence& seq, const ExportPreset& preset, const ExportOptions& options, const std::string& tempDir,
                    const std::function<bool()>& keepGoing, ExportEstimate& result, std::string& error)
{
    result = {};
    int64_t from = 0, to = seq.duration();
    if (options.workAreaOnly)
        seq.workArea(from, to);
    const int64_t total = to - from;
    if (total <= 0) {
        error = "The timeline is empty.";
        return false;
    }
    result.totalFrames = total;

    const int64_t sliceLen = std::max<int64_t>(1, std::llround(2.0 * seq.fps.num / seq.fps.den));
    std::vector<std::pair<int64_t, int64_t>> slices; // [start, end)
    if (total <= sliceLen * 3) {
        slices.push_back({from, to}); // short enough to encode whole: the result is then the real one
        result.exact = true;
    } else {
        for (double f : {0.1, 0.5, 0.9}) {
            const int64_t start = from + int64_t(std::llround(double(total - sliceLen) * f));
            slices.push_back({start, start + sliceLen});
        }
    }

    ExportOptions sliceOptions = options;
    sliceOptions.workAreaOnly = true;
    sliceOptions.normalizeLoudness = false;
    sliceOptions.measuredLufs = sliceOptions.appliedGainDb = sliceOptions.resultLufs = nullptr;
    sliceOptions.resultTruePeakDb = sliceOptions.limiterReductionDb = nullptr;

    // Encodes frames [start, end) to a temporary file; returns false on failure or cancel (error empty when cancelled).
    int index = 0;
    auto encodeSlice = [&](int64_t start, int64_t end, double& took, double& fileBytes) {
        Sequence slice = seq;
        slice.markIn = start;
        slice.markOut = end;
        const std::filesystem::path path = std::filesystem::path(std::u8string(tempDir.begin(), tempDir.end()))
                                           / ("cinelens-estimate-" + std::to_string(index++) + "." + preset.extension);
        const auto t0 = std::chrono::steady_clock::now();
        std::string e;
        const bool ok = Exporter::run(slice, preset, path.string(), [&](int64_t, int64_t) { return !keepGoing || keepGoing(); }, e, sliceOptions);
        took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (!ok) {
            error = e;
            return false;
        }
        std::error_code ec;
        fileBytes = double(std::filesystem::file_size(path, ec));
        std::filesystem::remove(path, ec);
        return true;
    };

    // Every export pays a fixed cost to open the encoder and the sources and to flush the last frames. A one-frame
    // export measures it, so it is counted once (as in the real export) and not once per slice.
    double overhead = 0;
    if (!result.exact) {
        double ignoredBytes = 0;
        if (!encodeSlice(slices[0].first, slices[0].first + 1, overhead, ignoredBytes))
            return false;
    }

    double bytes = 0, work = 0;
    int64_t frames = 0;
    for (const auto& [start, end] : slices) {
        double took = 0, fileBytes = 0;
        if (!encodeSlice(start, end, took, fileBytes))
            return false;
        bytes += fileBytes;
        work += std::max(0.0, took - overhead);
        frames += end - start;
    }
    result.sampleFrames = int(frames);
    const double scale = double(total) / double(frames);
    result.bytes = bytes * scale;
    result.seconds = work * scale + overhead;
    return true;
}

} // namespace cl
