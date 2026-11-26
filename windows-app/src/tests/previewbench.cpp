// Times PreviewRenderer::render per effect: ms per frame while "playing" a clip at a given viewer size.
// usage: cinelens_previewbench <test-media-dir> [viewerW viewerH]
#include "engine/Editing.h"
#include "engine/MediaProbe.h"
#include "engine/OpticalFlow.h"
#include "engine/Renderer.h"
#include "engine/Stabilizer.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

using namespace cl;

static AssetPtr load(const std::string& path)
{
    std::string err;
    auto a = probeMedia(path, err);
    if (!a)
        std::printf("cannot probe %s: %s\n", path.c_str(), err.c_str());
    else
        a->id = 1;
    return a;
}

// Average ms per frame over `frames` consecutive frames (the first, which opens the file, is not counted).
static double bench(Sequence& s, int w, int h, int first, int frames)
{
    PreviewRenderer pr;
    std::vector<uint8_t> px(size_t(w) * h * 4);
    pr.render(s, first, w, h, px.data(), w * 4);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 1; i <= frames; ++i)
        pr.render(s, first + i, w, h, px.data(), w * 4);
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / frames;
}

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::printf("usage: cinelens_previewbench <test-media-dir> [viewerW viewerH]\n");
        return 2;
    }
    const std::string dir = argv[1];
    const int w = argc > 3 ? std::atoi(argv[2]) : 960, h = argc > 3 ? std::atoi(argv[3]) : 540;
    std::printf("viewer %dx%d, ms per frame (budget at 30 fps = 33.3)\n", w, h);
    if (auto a = load(dir + "/src_1080p2997_h264.mp4")) { // optical flow, split into its parts
        Sequence s;
        edit::placeAsset(s, a, 0, 0, 0);
        PreviewRenderer pr;
        std::vector<uint8_t> fa(size_t(w) * h * 4), fb(fa.size()), fo(fa.size());
        pr.render(s, 10, w, h, fa.data(), w * 4);
        pr.render(s, 11, w, h, fb.data(), w * 4);
        for (int width : {480, 320}) {
            int factor = 1;
            auto t0 = std::chrono::steady_clock::now();
            auto ms = [&] {
                auto t = std::chrono::steady_clock::now();
                const double d = std::chrono::duration<double, std::milli>(t - t0).count();
                t0 = t;
                return d;
            };
            GrayPlane ga, gb;
            for (int i = 0; i < 5; ++i) {
                ga = lumaOfRgba8(fa.data(), w * 4, w, h, width, factor);
                gb = lumaOfRgba8(fb.data(), w * 4, w, h, width, factor);
            }
            const double luma = ms() / 5;
            FlowPair fp;
            for (int i = 0; i < 5; ++i)
                fp = estimateFlowPair(ga, gb, factor);
            const double est = ms() / 5;
            for (int i = 0; i < 5; ++i)
                interpolateRgba8(fa.data(), fb.data(), w * 4, w, h, fp, 0.5, fo.data());
            const double interp = ms() / 5;
            std::printf("flow width %d: luma %.1f ms, estimate %.1f ms, interpolate %.1f ms\n", width, luma, est, interp);
        }
    }

    struct Case {
        std::string name;
        std::function<void(Sequence&, const AssetPtr&)> setup;
    };
    auto clip0 = [](Sequence& s) -> Clip& { return s.videoTracks[0].clips[0]; };
    const std::vector<Case> cases = {
        {"plain", [](Sequence&, const AssetPtr&) {}},
        {"colour correction", [&](Sequence& s, const AssetPtr&) { clip0(s).color.exposure = 0.5; clip0(s).color.saturation = 120; }},
        {"LUT (.cube)", [&](Sequence& s, const AssetPtr&) { clip0(s).lut.path = "LUT"; }},
        {"curves", [&](Sequence& s, const AssetPtr&) { clip0(s).curves.master.points = {{0, 0}, {0.3, 0.2}, {0.7, 0.8}, {1, 1}}; }},
        {"chroma key", [&](Sequence& s, const AssetPtr&) { clip0(s).key.enabled = true; }},
        {"opacity 50 %", [&](Sequence& s, const AssetPtr&) { clip0(s).opacity = Param{0.5}; }},
        {"rotation 5 deg", [&](Sequence& s, const AssetPtr&) { clip0(s).rotation = Param{5.0}; }},
        {"speed 50 % frame blend", [&](Sequence& s, const AssetPtr&) { clip0(s).speed = 0.5; clip0(s).frameMode = FrameMode::Blend; }},
        {"speed 50 % optical flow", [&](Sequence& s, const AssetPtr&) { clip0(s).speed = 0.5; clip0(s).frameMode = FrameMode::OpticalFlow; }},
        {"stabiliser", [&](Sequence& s, const AssetPtr&) { clip0(s).stab.enabled = true; }},
        {"linear-light blend, 2 tracks",
         [&](Sequence& s, const AssetPtr& a) {
             s.linearBlend = true;
             edit::placeAsset(s, a, 0, 1, 1);
             s.videoTracks[1].clips[0].opacity = Param{0.5};
         }},
    };

    const std::vector<std::pair<std::string, std::string>> sources = {
        {"1080p H.264", "src_1080p2997_h264.mp4"}, {"4K HEVC 10-bit", "phone_hevc10_4k.mp4"}, {"720p shaky", "shaky_1280x720.mp4"}};
    for (const auto& [label, file] : sources) {
        auto asset = load(dir + "/" + file);
        if (!asset)
            continue;
        std::printf("\n== %s (%dx%d)\n", label.c_str(), asset->width, asset->height);
        for (const Case& c : cases) {
            if (c.name == "stabiliser" && file != "shaky_1280x720.mp4")
                continue;
            Sequence s;
            edit::placeAsset(s, asset, 0, 0, 0);
            c.setup(s, asset);
            if (c.name == "LUT (.cube)")
                clip0(s).lut.path = dir + "/lut_swap_rb.cube";
            if (c.name == "stabiliser") {
                StabilizerStore::setCacheDir(dir + "/stab_cache");
                std::string err;
                StabilizerStore::analyze(*asset, nullptr, err);
            }
            std::printf("  %-30s %7.1f ms\n", c.name.c_str(), bench(s, w, h, 10, 30));
        }
    }
    return 0;
}
