// Checks the GPU preview against the CPU preview: the same timeline frame is drawn both ways and compared.
// usage: cinelens_gputest <test-media-dir> [viewerW viewerH]
#include "engine/Editing.h"
#include "engine/MediaProbe.h"
#include "engine/Renderer.h"
#include "engine/Stabilizer.h"
#include "gpu/GpuPreview.h"

#include <QGuiApplication>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

using namespace cl;

static int g_failures = 0;
static int g_checks = 0;

static AssetPtr load(const std::string& path, int id = 1)
{
    std::string err;
    auto a = probeMedia(path, err);
    if (!a)
        std::printf("  cannot probe %s: %s\n", path.c_str(), err.c_str());
    else
        a->id = id;
    return a;
}

struct Diff {
    double mean = 0;     // mean absolute difference per colour channel, 0..255
    double bad = 0;      // percent of pixels where any channel differs by more than 12
    int max = 0;
};

static Diff compare(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int w, int h)
{
    Diff d;
    double sum = 0;
    long bad = 0;
    for (int i = 0; i < w * h; ++i) {
        int worst = 0;
        for (int c = 0; c < 3; ++c) {
            const int v = std::abs(int(a[size_t(i) * 4 + c]) - int(b[size_t(i) * 4 + c]));
            sum += v;
            worst = std::max(worst, v);
        }
        d.max = std::max(d.max, worst);
        if (worst > 12)
            ++bad;
    }
    d.mean = sum / (double(w) * h * 3);
    d.bad = 100.0 * double(bad) / (double(w) * h);
    return d;
}

static GpuPreview* g_gpu = nullptr;
static int g_w = 960, g_h = 540;
static std::string g_dir;

// Draws frame `frame` on the CPU and on the GPU and compares them.
static void scenario(const std::string& name, Sequence& seq, int64_t frame, double maxMean = 2.0, double maxBad = 8.0)
{
    PreviewRenderer cpu, gpu;
    std::vector<uint8_t> a(size_t(g_w) * g_h * 4), b(a.size());
    cpu.render(seq, frame, g_w, g_h, a.data(), g_w * 4);
    PreviewPlan plan;
    gpu.plan(seq, frame, g_w, g_h, plan);
    int video = 0, image = 0, dip = 0;
    for (const PlanLayer& L : plan.layers)
        (L.kind == PlanLayer::Kind::Video ? video : (L.kind == PlanLayer::Kind::Image ? image : dip))++;
    const bool ok = g_gpu->render(plan, b.data(), g_w * 4);
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("  [FAIL] %-34s GPU path failed: %s\n", name.c_str(), g_gpu->lastError().toStdString().c_str());
        return;
    }
    const Diff d = compare(a, b, g_w, g_h);
    const bool pass = d.mean <= maxMean && d.bad <= maxBad;
    if (!pass)
        ++g_failures;
    std::printf("  [%s] %-34s mean %.2f  >12: %.2f %%  max %3d   (layers: %d video, %d image, %d dip)\n", pass ? "PASS" : "FAIL", name.c_str(),
                d.mean, d.bad, d.max, video, image, dip);
    if (!pass || getenv("CL_DUMP")) { // write both pictures for a look
        auto dump = [&](const std::vector<uint8_t>& px, const char* tag) {
            std::string f = g_dir + "/gpu_" + name + "_" + tag + ".ppm";
            for (char& ch : f)
                if (ch == ' ' || ch == '%' || ch == '(' || ch == ')')
                    ch = '_';
            FILE* fp = std::fopen(f.c_str(), "wb");
            if (!fp)
                return;
            std::fprintf(fp, "P6\n%d %d\n255\n", g_w, g_h);
            for (int i = 0; i < g_w * g_h; ++i)
                std::fwrite(px.data() + size_t(i) * 4, 1, 3, fp);
            std::fclose(fp);
        };
        dump(a, "cpu");
        dump(b, "gpu");
    }
}

// Mean time to draw consecutive frames, CPU path and GPU path.
static void timing(const std::string& name, Sequence& seq, int first, int frames)
{
    PreviewRenderer cpu, gpu;
    std::vector<uint8_t> a(size_t(g_w) * g_h * 4), b(a.size());
    PreviewPlan plan;
    cpu.render(seq, first, g_w, g_h, a.data(), g_w * 4);
    gpu.plan(seq, first, g_w, g_h, plan);
    for (int i = 0; i < 20; ++i) { // warm-up: the graphics card ramps its clocks up
        cpu.render(seq, first + i, g_w, g_h, a.data(), g_w * 4);
        gpu.plan(seq, first + i, g_w, g_h, plan);
        g_gpu->render(plan, b.data(), g_w * 4);
    }
    using clock = std::chrono::steady_clock;
    auto t0 = clock::now();
    for (int i = 1; i <= frames; ++i)
        cpu.render(seq, first + i, g_w, g_h, a.data(), g_w * 4);
    const double cpuMs = std::chrono::duration<double, std::milli>(clock::now() - t0).count() / frames;
    t0 = clock::now();
    double planMs = 0;
    for (int i = 1; i <= frames; ++i) {
        const auto p0 = clock::now();
        gpu.plan(seq, first + i, g_w, g_h, plan);
        planMs += std::chrono::duration<double, std::milli>(clock::now() - p0).count();
        g_gpu->render(plan, b.data(), g_w * 4);
    }
    const double gpuMs = std::chrono::duration<double, std::milli>(clock::now() - t0).count() / frames;
    std::printf("  %-34s CPU %6.1f ms   GPU %6.1f ms (decode+plan %5.1f)\n", name.c_str(), cpuMs, gpuMs, planMs / frames);
}

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    if (argc < 2) {
        std::printf("usage: cinelens_gputest <test-media-dir> [viewerW viewerH]\n");
        return 2;
    }
    g_dir = argv[1];
    if (argc > 3) {
        g_w = std::atoi(argv[2]);
        g_h = std::atoi(argv[3]);
    }
    GpuPreview gpu;
    g_gpu = &gpu;
    // the first draw creates the context; report which graphics card it is
    {
        Sequence s;
        PreviewPlan plan;
        plan.w = 64;
        plan.h = 64;
        std::vector<uint8_t> px(64 * 64 * 4);
        if (!gpu.render(plan, px.data(), 64 * 4)) {
            std::printf("GPU preview not available: %s\n", gpu.lastError().toStdString().c_str());
            return 1;
        }
        std::printf("GPU: %s\nviewer %dx%d\n", gpu.adapter().toStdString().c_str(), g_w, g_h);
    }

    auto base = load(g_dir + "/src_1080p2997_h264.mp4", 1);
    auto other = load(g_dir + "/shaky_1280x720.mp4", 2);
    if (!base || !other)
        return 2;

    std::printf("\nOne layer\n");
    {
        Sequence s;
        edit::placeAsset(s, base, 0, 0, 0);
        scenario("plain", s, 20);
        scenario("plain, later frame", s, 77);
        s.videoTracks[0].clips[0].color.exposure = 0.5;
        s.videoTracks[0].clips[0].color.saturation = 130;
        s.videoTracks[0].clips[0].color.contrast = 20;
        s.videoTracks[0].clips[0].color.temperature = 25;
        scenario("colour correction", s, 20);
    }
    {
        Sequence s;
        edit::placeAsset(s, base, 0, 0, 0);
        s.videoTracks[0].clips[0].curves.master.points = {{0, 0}, {0.3, 0.2}, {0.7, 0.8}, {1, 1}};
        s.videoTracks[0].clips[0].curves.red.points = {{0, 0.05}, {1, 0.95}};
        scenario("curves", s, 20);
    }
    for (const char* lutFile : {"lut_swap_rb.cube", "lut_square.cube", "lut_invert1d.cube", "lut_no_red.cube"}) {
        Sequence s;
        edit::placeAsset(s, base, 0, 0, 0);
        s.videoTracks[0].clips[0].lut.path = g_dir + "/" + lutFile;
        s.videoTracks[0].clips[0].lut.intensity = 80;
        scenario(std::string("LUT ") + lutFile, s, 20, 3.0, 8.0);
    }
    {
        Sequence s;
        edit::placeAsset(s, base, 0, 0, 0);
        s.videoTracks[0].clips[0].lut.path = g_dir + "/lut_swap_rb.cube";
        s.videoTracks[0].clips[0].lut.afterGrade = true;
        s.videoTracks[0].clips[0].color.exposure = 0.3;
        scenario("LUT after the grade", s, 20, 3.0, 8.0);
    }
    {
        Sequence s;
        edit::placeAsset(s, base, 0, 0, 0);
        Clip& c = s.videoTracks[0].clips[0];
        c.scale = Param{0.6};
        c.posX = Param{120.0};
        c.posY = Param{-60.0};
        c.rotation = Param{12.0};
        c.opacity = Param{0.8};
        scenario("scale + move + rotate 12 deg", s, 20, 2.5, 8.0);
        c.rotation = Param{0.0};
        scenario("scale + move, no rotation", s, 20);
    }
    {
        Sequence s;
        edit::placeAsset(s, base, 0, 0, 0);
        s.videoTracks[0].clips[0].speed = 0.5;
        s.videoTracks[0].clips[0].frameMode = FrameMode::Blend;
        scenario("frame blend (slow motion)", s, 21);
        s.linearBlend = true;
        scenario("frame blend in linear light", s, 21, 2.5, 8.0);
        s.linearBlend = false;
        s.videoTracks[0].clips[0].frameMode = FrameMode::OpticalFlow;
        scenario("optical flow (CPU layer)", s, 21);
    }

    std::printf("\nTwo layers\n");
    for (BlendMode m : kBlendModes) {
        Sequence s;
        edit::placeAsset(s, base, 0, 0, 0);
        edit::placeAsset(s, other, 0, 1, 1);
        s.videoTracks[1].clips[0].blend = m;
        s.videoTracks[1].clips[0].opacity = Param{0.7};
        s.videoTracks[1].clips[0].scale = Param{0.7};
        static const char* names[] = {"Normal", "Multiply", "Screen", "Overlay", "SoftLight", "Add", "Darken", "Lighten", "Difference"};
        scenario(std::string("blend ") + names[int(m)] + " 70 %", s, 20);
        s.linearBlend = true;
        if (m == BlendMode::Normal || m == BlendMode::Screen || m == BlendMode::Multiply)
            scenario(std::string("blend ") + names[int(m)] + " linear light", s, 20, 2.5, 8.0);
    }
    {
        auto green = load(g_dir + "/greenscreen_320x240.mp4", 3);
        if (green) {
            Sequence s;
            edit::placeAsset(s, base, 0, 0, 0);
            edit::placeAsset(s, green, 0, 1, 1);
            Clip& top = s.videoTracks[1].clips[0];
            top.key.enabled = true;
            scenario("chroma key (green screen)", s, 10, 2.5, 8.0);
            top.key.spill = 100;
            top.key.color = 0xFFFF0000;
            scenario("chroma key red, full spill", s, 10, 2.5, 8.0);
        }
    }
    {
        Sequence s;
        edit::placeAsset(s, base, 0, 0, 0);
        s.videoTracks[0].clips[0].duration = 60;
        edit::placeAsset(s, other, 60, 0, 0);
        Clip& second = s.videoTracks[0].clips[1];
        second.duration = 60;
        second.sourceIn = 1.0;
        for (TransitionType t : {TransitionType::CrossDissolve, TransitionType::DipToBlack, TransitionType::DipToWhite, TransitionType::WipeRight,
                                 TransitionType::WipeLeft}) {
            edit::setTransition(s, {second.id}, t, 20);
            static const char* names[] = {"none", "cross dissolve", "dip to black", "dip to white", "wipe right", "wipe left"};
            scenario(std::string("transition ") + names[int(t)] + " start", s, 52, 2.5, 8.0);
            scenario(std::string("transition ") + names[int(t)] + " middle", s, 60, 2.5, 8.0);
            scenario(std::string("transition ") + names[int(t)] + " end", s, 67, 2.5, 8.0);
        }
    }

    std::printf("\nOther sources\n");
    {
        Sequence s;
        auto cw = load(g_dir + "/rotated_cw90.mp4", 4);
        if (cw) {
            edit::placeAsset(s, cw, 0, 0, 0);
            scenario("phone clip rotated 90 cw", s, 10, 2.5, 8.0);
        }
        Sequence s2;
        auto ccw = load(g_dir + "/rotated_ccw90.mp4", 5);
        if (ccw) {
            edit::placeAsset(s2, ccw, 0, 0, 0);
            scenario("phone clip rotated 90 ccw", s2, 10, 2.5, 8.0);
        }
        Sequence s3;
        auto still = load(g_dir + "/still_halfalpha.png", 6);
        if (still) {
            edit::placeAsset(s3, base, 0, 0, 0);
            edit::placeAsset(s3, still, 0, 1, 1);
            scenario("PNG still with transparency", s3, 5);
        }
        Sequence s4;
        auto jpg = load(g_dir + "/still_blue.jpg", 7);
        if (jpg) {
            edit::placeAsset(s4, jpg, 0, 0, 0);
            scenario("JPEG still", s4, 5);
        }
        Sequence s5;
        auto k4 = load(g_dir + "/phone_hevc10_4k.mp4", 8);
        if (k4) {
            edit::placeAsset(s5, k4, 0, 0, 0);
            scenario("4K 10-bit phone clip", s5, 10, 2.5, 8.0);
        }
        Sequence s6;
        auto p422 = load(g_dir + "/z422.mov", 9);
        if (p422) {
            edit::placeAsset(s6, p422, 0, 0, 0);
            scenario("ProRes 4:2:2 10-bit", s6, 10, 2.5, 8.0);
        }
    }
    {
        Sequence s;
        edit::placeAsset(s, other, 0, 0, 0);
        StabilizerStore::setCacheDir(g_dir + "/stab_cache");
        std::string err;
        StabilizerStore::analyze(*other, nullptr, err);
        s.videoTracks[0].clips[0].stab.enabled = true;
        s.videoTracks[0].clips[0].stab.smoothness = 60;
        scenario("stabiliser", s, 40, 3.0, 8.0);
    }

    std::printf("\nSpeed (ms per frame, drawing consecutive frames)\n");
    {
        Sequence s;
        edit::placeAsset(s, base, 0, 0, 0);
        timing("plain", s, 10, 40);
        s.videoTracks[0].clips[0].color.exposure = 0.4;
        s.videoTracks[0].clips[0].lut.path = g_dir + "/lut_square.cube";
        s.videoTracks[0].clips[0].curves.master.points = {{0, 0}, {0.3, 0.2}, {0.7, 0.8}, {1, 1}};
        timing("grade + LUT + curves", s, 10, 40);
        Sequence t;
        edit::placeAsset(t, base, 0, 0, 0);
        edit::placeAsset(t, other, 0, 1, 1);
        t.videoTracks[1].clips[0].blend = BlendMode::Overlay;
        t.videoTracks[1].clips[0].opacity = Param{0.6};
        t.linearBlend = true;
        timing("2 layers, overlay, linear light", t, 10, 40);
        if (auto k4 = load(g_dir + "/phone_hevc10_4k.mp4", 8)) {
            Sequence u;
            edit::placeAsset(u, k4, 0, 0, 0);
            timing("4K 10-bit phone clip", u, 10, 40);
            u.videoTracks[0].clips[0].color.exposure = 0.4;
            u.videoTracks[0].clips[0].lut.path = g_dir + "/lut_square.cube";
            timing("4K + grade + LUT", u, 10, 40);
        }
    }

    std::printf("\n%d checks, %d failed\n", g_checks, g_failures);
    gpu.release();
    return g_failures ? 1 : 0;
}
