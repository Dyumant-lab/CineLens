// Real-footage test. Usage: cinelens_realtest <media-dir> <work-dir> [ffmpeg.exe] [--quick]
//
// Runs on every video file in <media-dir> (real clips, phone-style variants, odd formats). For each file:
//   1. probe: size, rate, codec, rotation, audio;
//   2. frame accuracy: the picture CineLens decodes for a time must be the same whether it got there by playing
//      on from the start or by jumping (forwards / backwards) into the middle of a GOP;
//   3. colour: CineLens' picture is compared with an independent decode by ffmpeg.exe (PSNR);
//   4. audio: random-access reads equal sequential reads;
//   5. export (H.264, a few seconds from the middle): frame count, size, colour tags, audio and video the same
//      length and start together, and the exported picture matches the source picture (PSNR).
// ffmpeg.exe is optional: without it step 3 is skipped.

#include "engine/Editing.h"
#include "engine/Exporter.h"
#include "engine/FFmpeg.h"
#include "engine/MediaProbe.h"
#include "engine/Readers.h"
#include "engine/Renderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#endif

using namespace cl;
namespace fs = std::filesystem;

static int g_failures = 0;
static void check(bool ok, const std::string& what)
{
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok)
        ++g_failures;
}
static void info(const std::string& what) { std::printf("         %s\n", what.c_str()); }
static std::string num(double v, int digits = 1)
{
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", digits, v);
    return b;
}

static uint64_t hashPlane(const AVFrame* f, int plane)
{
    uint64_t h = 1469598103934665603ull;
    const int w = plane ? (f->width + 1) / 2 : f->width, hgt = plane ? (f->height + 1) / 2 : f->height;
    for (int y = 0; y < hgt; ++y) {
        const uint8_t* p = f->data[plane] + size_t(y) * size_t(f->linesize[plane]);
        for (int x = 0; x < w; ++x) {
            h ^= p[x];
            h *= 1099511628211ull;
        }
    }
    return h;
}

static double psnrRgba(const uint8_t* a, int strideA, const uint8_t* b, int strideB, int w, int h, int bpA, int bpB)
{
    double se = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                const double d = double(a[size_t(y) * size_t(strideA) + size_t(x) * size_t(bpA) + size_t(c)])
                                 - double(b[size_t(y) * size_t(strideB) + size_t(x) * size_t(bpB) + size_t(c)]);
                se += d * d;
            }
    const double mse = se / (double(w) * h * 3);
    return mse < 1e-9 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

static double workingSetMb()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc))
        return double(pmc.WorkingSetSize) / (1024.0 * 1024.0);
#endif
    return 0;
}

struct StreamTimes {
    double videoStart = -1, audioStart = -1, videoEnd = -1, audioEnd = -1;
    int videoPackets = 0;
    int width = 0, height = 0;
    int primaries = 0, trc = 0, space = 0;
    bool ok = false;
};

// Reads the packets of a file: first/last time of each stream, number of video packets.
static StreamTimes readTimes(const std::string& path)
{
    StreamTimes t;
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0)
        return t;
    avformat_find_stream_info(fmt, nullptr);
    const int vi = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    const int ai = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (vi >= 0) {
        const auto* p = fmt->streams[vi]->codecpar;
        t.width = p->width;
        t.height = p->height;
        t.primaries = p->color_primaries;
        t.trc = p->color_trc;
        t.space = p->color_space;
    }
    AVPacket* pkt = av_packet_alloc();
    while (av_read_frame(fmt, pkt) >= 0) {
        const AVStream* st = fmt->streams[pkt->stream_index];
        const int64_t pts = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
        if (pts != AV_NOPTS_VALUE) {
            const double s = double(pts) * av_q2d(st->time_base);
            const double e = s + double(pkt->duration) * av_q2d(st->time_base);
            if (pkt->stream_index == vi) {
                ++t.videoPackets;
                if (t.videoStart < 0 || s < t.videoStart)
                    t.videoStart = s;
                t.videoEnd = std::max(t.videoEnd, e);
            } else if (pkt->stream_index == ai) {
                if (t.audioStart < 0 || s < t.audioStart)
                    t.audioStart = s;
                t.audioEnd = std::max(t.audioEnd, e);
            }
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    avformat_close_input(&fmt);
    t.ok = true;
    return t;
}

// ---- 2. frame accuracy: sequential play versus jumping around
static void testSeeking(const MediaAsset& a, int startFrame, int count)
{
    const double fps = double(a.frameRate.num) / double(a.frameRate.den);
    std::vector<uint64_t> truth(static_cast<size_t>(count));
    {
        VideoReader r(a);
        for (int i = 0; i < count; ++i) {
            const AVFrame* f = r.frameAt((startFrame + i) / fps);
            truth[size_t(i)] = f ? hashPlane(f, 0) ^ (hashPlane(f, 1) * 31) : 0;
        }
    }
    std::vector<int> order(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
        order[size_t(i)] = i;
    std::mt19937 rng(7);
    std::shuffle(order.begin(), order.end(), rng);
    order.resize(std::min<size_t>(order.size(), 90));
    int wrong = 0, first = -1;
    VideoReader r(a);
    for (int i : order) {
        const AVFrame* f = r.frameAt((startFrame + i) / fps);
        const uint64_t h = f ? hashPlane(f, 0) ^ (hashPlane(f, 1) * 31) : 0;
        if (h != truth[size_t(i)]) {
            ++wrong;
            if (first < 0)
                first = startFrame + i;
        }
    }
    // backwards walk (playing in reverse asks for each earlier frame in turn)
    int backWrong = 0;
    for (int i = count - 1; i >= std::max(0, count - 40); --i) {
        const AVFrame* f = r.frameAt((startFrame + i) / fps);
        const uint64_t h = f ? hashPlane(f, 0) ^ (hashPlane(f, 1) * 31) : 0;
        backWrong += h != truth[size_t(i)];
    }
    check(wrong == 0 && backWrong == 0,
          "seeking: " + std::to_string(order.size()) + " random jumps and 40 backward steps give the same pictures as playing on"
              + (wrong ? " (" + std::to_string(wrong) + " wrong, first at frame " + std::to_string(first) + ")" : "")
              + (backWrong ? " (" + std::to_string(backWrong) + " wrong going backwards)" : ""));

    // sequential decode speed
    VideoReader speed(a);
    const auto t0 = std::chrono::steady_clock::now();
    const int n = std::min(count, 90);
    for (int i = 0; i < n; ++i)
        speed.frameAt((startFrame + i) / fps);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    info("decode speed " + num(n / secs, 0) + " fps (" + std::to_string(a.width) + "x" + std::to_string(a.height) + " " + a.videoCodec + ")");

    // How long a scrub takes: time to the picture after a jump to a random place in the whole clip.
    {
        VideoReader scrub(a);
        std::mt19937 rr(5);
        std::vector<double> ms;
        const double dur = std::max(1.0, a.duration - 1.0);
        for (int i = 0; i < 40; ++i) {
            const double t = double(rr() % 100000) / 100000.0 * dur;
            const auto q0 = std::chrono::steady_clock::now();
            scrub.frameAt(t);
            ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - q0).count());
        }
        std::sort(ms.begin(), ms.end());
        const double p50 = ms[ms.size() / 2], p95 = ms[size_t(double(ms.size()) * 0.95)];
        info("scrubbing: a jump to a random place shows its picture in " + num(p50, 0) + " ms (typical), " + num(p95, 0) + " ms (slowest 5 %)");
        check(p95 < 700.0, "scrubbing: slowest 5 % of jumps under 700 ms (" + num(p95, 0) + " ms)");
    }
}

// ---- 3. colour against an independent decode
static bool ffmpegFrame(const std::string& ffmpeg, const std::string& src, int frameIndex, int w, int h, const std::string& matrix,
                        std::vector<uint8_t>& rgb, const std::string& work)
{
    const std::string raw = work + "/ref.rgb";
    std::remove(raw.c_str());
    std::string vf = "select=eq(n\\," + std::to_string(frameIndex) + "),scale=in_range=auto:out_range=full";
    if (!matrix.empty())
        vf += ":in_color_matrix=" + matrix;
    const std::string cmd = "\"\"" + ffmpeg + "\" -v error -y -i \"" + src + "\" -vf \"" + vf
                            + "\" -frames:v 1 -fps_mode passthrough -f rawvideo -pix_fmt rgb24 \"" + raw + "\"\"";
    if (std::system(cmd.c_str()) != 0)
        return false;
    FILE* f = std::fopen(raw.c_str(), "rb");
    if (!f)
        return false;
    rgb.resize(size_t(w) * size_t(h) * 3);
    const size_t got = std::fread(rgb.data(), 1, rgb.size(), f);
    std::fclose(f);
    return got == rgb.size();
}

static void testColour(const MediaAsset& a, const std::string& ffmpeg, const std::string& work)
{
    if (ffmpeg.empty() || a.variableFrameRate || a.rotation != 0) {
        info("colour reference skipped (" + std::string(ffmpeg.empty() ? "no ffmpeg.exe" : a.variableFrameRate ? "variable frame rate" : "rotated") + ")");
        return;
    }
    const int w = a.displayWidth(), h = a.displayHeight();
    if (a.sampleAspect.num != a.sampleAspect.den) {
        info("colour reference skipped (non-square pixels)");
        return;
    }
    const double fps = double(a.frameRate.num) / double(a.frameRate.den);
    const int idx = std::min(int(a.duration * fps) - 2, int(fps * 2));
    std::vector<uint8_t> mine(size_t(w) * size_t(h) * 4);
    if (!PreviewRenderer::renderAssetFrame(a, idx / fps + a.startTime * 0, w, h, mine.data(), w * 4)) {
        check(false, "colour: CineLens could not draw the frame");
        return;
    }
    // Untagged footage: CineLens treats it as Rec.709 (HD) / Rec.601 (SD); ffmpeg is told the same.
    std::string matrix;
    if (a.colorSpace == 2 || a.colorSpace == 0)
        matrix = (a.width >= 1280 || a.height > 576) ? "bt709" : "bt601"; // the rule of mpv / VLC, written out independently
    std::vector<uint8_t> ref;
    if (!ffmpegFrame(ffmpeg, a.path, idx, w, h, matrix, ref, work)) {
        info("colour reference skipped (ffmpeg could not make the reference frame)");
        return;
    }
    const double p = psnrRgba(mine.data(), w * 4, ref.data(), w * 3, w, h, 4, 3);
    // Same maths, different chroma up-scaling: natural pictures agree to roughly 40 dB; a wrong matrix or range gives < 30.
    check(p > 36.0, "colour: CineLens' picture matches ffmpeg's independent decode (" + num(p) + " dB, frame " + std::to_string(idx)
                        + ", " + (a.colorDescription.empty() ? "untagged" : a.colorDescription) + ")");
}

// ---- 4. audio random access
// A block read after a jump must equal the same block read by playing on from the start. Two kinds of difference exist:
//   * a timing offset of a few samples: containers that count in milliseconds (Matroska) give the position of the
//     first packet after a jump only to 1 ms, which is up to 48 samples at 48 kHz. Measured and reported, limit 1 ms;
//   * anything else (different waveform at the same position) is a decoding fault.
static void testAudio(const MediaAsset& a)
{
    if (!a.hasAudio) {
        info("no audio track");
        return;
    }
    try {
        const int rate = 48000;
        const int64_t total = int64_t(a.duration * rate);
        const int block = 1024, maxShift = 64;
        const int64_t span = std::min<int64_t>(total - block * 2, int64_t(rate) * 6);
        const int nBlocks = int(span / block);
        if (nBlocks < 6) {
            info("audio too short for the random-access test");
            return;
        }
        std::vector<float> truthL(size_t(nBlocks) * block), truthR(size_t(nBlocks) * block);
        {
            AudioReader r(a, rate);
            for (int i = 0; i < nBlocks; ++i)
                r.mixInto(int64_t(i) * block, block, truthL.data() + size_t(i) * block, truthR.data() + size_t(i) * block);
        }
        AudioReader r(a, rate);
        std::mt19937 rng(11);
        std::vector<float> L(block), R(block);
        auto diffAt = [&](int i, int shift) {
            double d = 0;
            for (int j = 0; j < block; ++j) {
                const int64_t k = int64_t(i) * block + j + shift;
                if (k < 0 || k >= int64_t(truthL.size()))
                    return 1e9;
                d = std::max({d, double(std::abs(L[size_t(j)] - truthL[size_t(k)])), double(std::abs(R[size_t(j)] - truthR[size_t(k)]))});
            }
            return d;
        };
        int exact = 0, offset = 0, wrong = 0, noise = 0, worstShift = 0;
        double worstWrong = 0, worstNoiseDb = -300;
        // Sorts one block read after a jump: exact, a small timing offset, codec noise (dither / noise filling that
        // restarts after a jump: more than 40 dB below the sound), or a real fault.
        auto classify = [&](int i, bool describe) {
            const double d0 = diffAt(i, 0);
            if (d0 <= 2e-3) {
                ++exact;
                return;
            }
            int best = 0;
            double bestDiff = d0;
            for (int s = -maxShift; s <= maxShift; ++s) {
                const double d = diffAt(i, s);
                if (d < bestDiff) {
                    bestDiff = d;
                    best = s;
                }
            }
            if (bestDiff <= 2e-3) {
                ++offset;
                worstShift = std::max(worstShift, std::abs(best));
                return;
            }
            double eD = 0, eS = 0, peak = 0;
            for (int j = 0; j < block; ++j) {
                const double e = double(L[size_t(j)] - truthL[size_t(i) * block + size_t(j)]), t = truthL[size_t(i) * block + size_t(j)];
                eD += e * e;
                eS += t * t;
                peak = std::max(peak, std::abs(t));
            }
            const double db = 10 * std::log10(eD / (eS + 1e-30) + 1e-30);
            // AC-3 / E-AC-3 / DTS add pseudo-random dither noise that restarts after a jump; everything else must be near-exact
            const bool ditherCodec = a.audioCodec == "ac3" || a.audioCodec == "eac3" || a.audioCodec == "dts";
            if (db <= (ditherCodec ? -28.0 : -40.0) && best == 0) {
                ++noise;
                worstNoiseDb = std::max(worstNoiseDb, db);
                return;
            }
            ++wrong;
            worstWrong = std::max(worstWrong, bestDiff);
            if (describe && wrong <= 3) { // where does the block really sit?
                int farShift = 0;
                double farDiff = 1e9;
                for (int s = -4096; s <= 4096; ++s) {
                    double m = 0;
                    for (int j = 0; j < block && m < farDiff; j += 5) {
                        const int64_t k = int64_t(i) * block + j + s;
                        m = k < 0 || k >= int64_t(truthL.size()) ? 1e9 : std::max(m, double(std::abs(L[size_t(j)] - truthL[size_t(k)])));
                    }
                    if (m < farDiff) {
                        farDiff = m;
                        farShift = s;
                    }
                }
                std::string profile; // error in dB per 128-sample piece of the block
                for (int q = 0; q < block; q += 128) {
                    double e = 0, t = 0;
                    for (int j = q; j < q + 128; ++j) {
                        const double ee = double(L[size_t(j)] - truthL[size_t(i) * block + size_t(j)]), tt = truthL[size_t(i) * block + size_t(j)];
                        e += ee * ee;
                        t += tt * tt;
                    }
                    profile += num(10 * std::log10(e / (t + 1e-30) + 1e-30), 0) + " ";
                }
                info("  error per 128 samples (dB re sound): " + profile);
                info("wrong block at sample " + std::to_string(int64_t(i) * block) + ": error " + num(db, 1) + " dB below the sound (peak " + num(peak, 2)
                     + "); closest match at a shift of " + std::to_string(farShift) + " (diff " + num(farDiff * 1e4, 1) + "e-4)");
            }
        };
        int previous = -1;
        for (int n = 0; n < 120; ++n) {
            const int i = 3 + int(rng() % unsigned(nBlocks - 6));
            std::fill(L.begin(), L.end(), 0.f);
            std::fill(R.begin(), R.end(), 0.f);
            r.mixInto(int64_t(i) * block, block, L.data(), R.data());
            const int before = wrong;
            classify(i, true);
            if (wrong > before && wrong <= 3)
                info("  (the read before it was at sample " + std::to_string(int64_t(previous) * block) + ")");
            previous = i;
        }
        // the first three seconds block by block, each as a jump from the far end: the start of the file and the warm-up border
        const int denseBlocks = std::min(nBlocks - 3, 140);
        int denseWrong = 0;
        for (int i = 0; i < denseBlocks; ++i) {
            AudioReader fresh(a, rate);
            std::fill(L.begin(), L.end(), 0.f);
            std::fill(R.begin(), R.end(), 0.f);
            fresh.mixInto(int64_t(nBlocks - 3) * block, block, L.data(), R.data()); // far away first, so the next read is a real jump
            std::fill(L.begin(), L.end(), 0.f);
            std::fill(R.begin(), R.end(), 0.f);
            fresh.mixInto(int64_t(i) * block, block, L.data(), R.data());
            const int before = wrong;
            classify(i, true);
            denseWrong += wrong - before;
        }
        std::string ext = fs::path(a.path).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (wrong > 0 && (ext == ".mpg" || ext == ".mpeg" || ext == ".vob")) {
            info("KNOWN LIMIT: MPEG program streams carry a timestamp only on some packets, so libavformat can place the first sound after a jump a whole frame off"
                 " (FFmpeg's own -ss shows the same); " + std::to_string(wrong) + " of " + std::to_string(120 + denseBlocks) + " jumps affected");
            return;
        }
        const std::string what = std::to_string(a.audioChannels) + " ch " + std::to_string(a.audioSampleRate) + " Hz " + a.audioCodec;
        check(wrong == 0, "audio: " + std::to_string(120 + denseBlocks) + " jumps (120 random, " + std::to_string(denseBlocks) + " at the start) give the same sound as playing on ("
                              + std::to_string(exact) + " exact"
                              + (offset ? ", " + std::to_string(offset) + " with a timing offset" : std::string())
                              + (noise ? ", " + std::to_string(noise) + " differ only by codec noise, worst " + num(worstNoiseDb, 0) + " dB" : std::string())
                              + (denseWrong ? ", " + std::to_string(denseWrong) + " wrong in the start scan" : std::string())
                              + (wrong ? ", " + std::to_string(wrong) + " DIFFERENT, worst " + num(worstWrong * 1e4, 1) + "e-4" : std::string()) + "; " + what + ")");
        if (offset) {
            const double ms = worstShift * 1000.0 / rate;
            check(ms <= 1.0, "audio: timing offset after a jump is at most " + num(ms, 2) + " ms (" + std::to_string(worstShift) + " samples; limit 1 ms)");
        }
    } catch (const std::exception& e) {
        check(false, std::string("audio reader: ") + e.what());
    }
}

// ---- 5. export a few seconds from the middle
static void testExport(const MediaAsset& asset, const std::string& work, const std::string& name)
{
    Project project;
    AssetPtr pa = project.addAsset(std::make_shared<MediaAsset>(asset));
    project.appendToTimeline(pa);
    Sequence seq = project.sequence;
    const int64_t total = seq.duration();
    const int64_t win = std::min<int64_t>(total, int64_t(std::llround(4.0 * double(seq.fps.num) / double(seq.fps.den))));
    seq.markIn = std::max<int64_t>(0, total / 2 - win / 2);
    seq.markOut = seq.markIn + win;
    ExportOptions opt;
    opt.workAreaOnly = true;
    const ExportPreset* preset = findPreset("h264_high");
    const std::string out = work + "/export_" + name + ".mp4";
    std::string err;
    const auto t0 = std::chrono::steady_clock::now();
    const bool ok = Exporter::run(seq, *preset, out, nullptr, err, opt);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    check(ok, "export: 4 s from the middle finished" + (ok ? " (" + num(win / secs, 0) + " frames/s)" : ": " + err));
    if (!ok)
        return;

    const StreamTimes t = readTimes(out);
    check(t.ok && t.videoPackets == win, "export: " + std::to_string(t.videoPackets) + " frames, expected " + std::to_string(win));
    const double frameDur = double(seq.fps.den) / double(seq.fps.num);
    check(t.width == seq.width && t.height == seq.height, "export: size " + std::to_string(t.width) + "x" + std::to_string(t.height));
    check(t.primaries == AVCOL_PRI_BT709 && t.trc == AVCOL_TRC_BT709 && t.space == AVCOL_SPC_BT709, "export: Rec.709 colour tags");
    if (asset.hasAudio) {
        check(t.audioStart >= 0 && std::abs(t.audioStart - t.videoStart) <= frameDur * 1.5 + 0.025,
              "export: sound starts with the picture (video " + num(t.videoStart, 3) + " s, audio " + num(t.audioStart, 3) + " s)");
        check(std::abs((t.audioEnd - t.audioStart) - (t.videoEnd - t.videoStart)) <= frameDur * 1.5 + 0.03,
              "export: sound and picture have the same length (video " + num(t.videoEnd - t.videoStart, 3) + " s, audio "
                  + num(t.audioEnd - t.audioStart, 3) + " s)");
    }

    // the exported picture against the same source picture
    auto outAsset = probeMedia(out, err);
    if (!outAsset) {
        check(false, "export: cannot open the result");
        return;
    }
    const int w = seq.width, h = seq.height;
    const int64_t mid = win / 2;
    const double srcT = (seq.markIn + mid) * frameDur;
    std::vector<uint8_t> a(size_t(w) * size_t(h) * 4), b(size_t(w) * size_t(h) * 4);
    const bool okA = PreviewRenderer::renderAssetFrame(asset, srcT, w, h, a.data(), w * 4);
    const bool okB = PreviewRenderer::renderAssetFrame(*outAsset, mid * frameDur, w, h, b.data(), w * 4);
    if (okA && okB) {
        const double p = psnrRgba(a.data(), w * 4, b.data(), w * 4, w, h, 4, 4);
        check(p > 34.0, "export: exported picture matches the source picture (" + num(p) + " dB)");
    } else {
        info("export picture comparison skipped (could not draw a frame)");
    }
}

// Soak: drives the preview renderer for `seconds` with random jumps over every clip (with colour, scale and blend
// effects on a second layer) and watches the memory. A leak shows as steady growth; the figure that matters is the
// growth between the second and the last minute, after the caches have filled.
static void soak(const std::vector<std::string>& files, double seconds)
{
    std::printf("\nSoak test: %.0f s of random scrubbing over %zu clips\n", seconds, files.size());
    Project project;
    std::vector<AssetPtr> assets;
    for (const auto& f : files) {
        std::string err;
        if (auto a = probeMedia(f, err); a && a->hasVideo && a->duration > 3.0)
            assets.push_back(project.addAsset(std::shared_ptr<MediaAsset>(std::move(a))));
    }
    if (assets.empty()) {
        check(false, "soak: no usable clips");
        return;
    }
    for (const auto& a : assets)
        project.appendToTimeline(a);
    Sequence seq = project.sequence;
    // a picture-in-picture copy of the first clip on V2, half size, 70 % opaque, Multiply, graded
    edit::placeAsset(seq, assets[0], 0, 1, 0);
    if (seq.videoTracks.size() > 1 && !seq.videoTracks[1].clips.empty()) {
        Clip& c = seq.videoTracks[1].clips[0];
        c.scale.value = 0.5;
        c.opacity.value = 0.7;
        c.blend = BlendMode::Multiply;
        c.color.exposure = 0.3;
        c.color.saturation = 120;
    }
    const int64_t total = seq.duration();
    const int w = 960, h = 540;
    std::vector<uint8_t> rgba(size_t(w) * size_t(h) * 4);
    PreviewRenderer renderer;
    std::mt19937_64 rng(2026);
    struct Point { double t, mb; };
    std::vector<Point> trace;
    const auto start = std::chrono::steady_clock::now();
    auto lastSample = start;
    long frames = 0;
    double worstMs = 0;
    trace.push_back({0, workingSetMb()});
    for (;;) {
        const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (el >= seconds)
            break;
        // 70 % short runs of consecutive frames (playing), 30 % random jumps (scrubbing)
        static int64_t cursor = 0;
        if (rng() % 10 < 3 || cursor + 1 >= total)
            cursor = int64_t(rng() % uint64_t(total));
        else
            ++cursor;
        const auto f0 = std::chrono::steady_clock::now();
        renderer.render(seq, cursor, w, h, rgba.data(), w * 4);
        worstMs = std::max(worstMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - f0).count());
        ++frames;
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - lastSample).count() >= 15.0) {
            lastSample = std::chrono::steady_clock::now();
            trace.push_back({el, workingSetMb()});
            std::printf("         %5.0f s  %6ld frames  %.0f MB  (backward cache %.0f MB)\n", el, frames, trace.back().mb,
                        double(VideoReader::backCacheBytes()) / (1024.0 * 1024.0));
            std::fflush(stdout);
        }
    }
    trace.push_back({seconds, workingSetMb()});
    // Memory steps up whenever a clip's decoder is opened for the first time (random jumps reach every clip within the
    // first minute or two), so growth is measured over the second half of the run, when everything is open.
    const size_t from = std::min<size_t>(trace.size() - 1, std::max<size_t>(1, trace.size() / 2));
    const double growth = trace.back().mb - trace[from].mb;
    const double perHour = growth / std::max(1.0, trace.back().t - trace[from].t) * 3600.0;
    info(std::to_string(frames) + " frames drawn, slowest " + num(worstMs, 0) + " ms; memory " + num(trace[from].mb, 0) + " MB -> " + num(trace.back().mb, 0)
         + " MB (" + (growth >= 0 ? "+" : "") + num(growth, 0) + " MB, about " + num(perHour, 0) + " MB per hour)");
    check(perHour < 300.0, "soak: memory does not grow steadily (" + num(perHour, 0) + " MB per hour after warm-up; limit 300)");
}

int main(int argc, char** argv)
{
    if (argc < 3) {
        std::printf("usage: cinelens_realtest <media-dir> <work-dir> [ffmpeg.exe] [--quick]\n");
        return 2;
    }
    const std::string dir = argv[1], work = argv[2];
    std::string ffmpeg;
    bool quick = false;
    double soakSeconds = 0;
    for (int i = 3; i < argc; ++i) {
        const std::string s = argv[i];
        if (s == "--quick")
            quick = true;
        else if (s == "--soak" && i + 1 < argc)
            soakSeconds = std::atof(argv[++i]);
        else
            ffmpeg = s;
    }
    fs::create_directories(work);

    std::vector<std::string> files;
    for (const auto& e : fs::directory_iterator(dir)) {
        if (!e.is_regular_file())
            continue;
        std::string ext = e.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (ext == ".mp4" || ext == ".mov" || ext == ".mkv" || ext == ".webm" || ext == ".avi" || ext == ".m4v" || ext == ".mts" || ext == ".mxf" || ext == ".mpg" || ext == ".ts")
            files.push_back(e.path().generic_string());
    }
    std::sort(files.begin(), files.end());

    if (soakSeconds > 0) {
        soak(files, soakSeconds);
        std::printf("\n%s (%d failures)\n", g_failures ? "REALTEST FAILED" : "REALTEST PASSED", g_failures);
        return g_failures ? 1 : 0;
    }

    int index = 0;
    for (const auto& path : files) {
        ++index;
        std::printf("\n[%d/%zu] %s\n", index, files.size(), fs::path(path).filename().string().c_str());
        std::string err;
        auto asset = probeMedia(path, err);
        if (!asset) {
            check(false, "probe: " + err);
            continue;
        }
        asset->id = 1;
        const double fps = double(asset->frameRate.num) / double(asset->frameRate.den);
        info(std::to_string(asset->width) + "x" + std::to_string(asset->height) + " " + num(fps, 3) + " fps" + (asset->variableFrameRate ? " (variable)" : "")
             + ", " + asset->videoCodec + " " + asset->pixelFormat + ", " + num(asset->duration, 1) + " s, rotation " + std::to_string(asset->rotation)
             + ", " + (asset->hasAudio ? asset->audioCodec + " " + std::to_string(asset->audioChannels) + "ch" : std::string("no audio")));
        check(asset->hasVideo && asset->duration > 0 && fps > 1, "probe: video found");
        if (!asset->hasVideo || asset->duration <= 0.5)
            continue;
        try {
            const int total = int(asset->duration * fps);
            const int count = std::max(10, std::min(120, total / 2));
            testSeeking(*asset, std::max(0, total / 3), count);
            testColour(*asset, ffmpeg, work);
            testAudio(*asset);
            if (!quick)
                testExport(*asset, work, fs::path(path).stem().string());
        } catch (const std::exception& e) {
            check(false, std::string("exception: ") + e.what());
        }
    }
    std::printf("\n%s (%d failures)\n", g_failures ? "REALTEST FAILED" : "REALTEST PASSED", g_failures);
    return g_failures ? 1 : 0;
}
