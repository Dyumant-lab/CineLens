#include "Reframe.h"

#include "FFmpeg.h"
#include "Readers.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace cl {

namespace {

struct Grid {
    int w = 0, h = 0;
    std::vector<float> v;
    Grid() = default;
    Grid(int w_, int h_) : w(w_), h(h_), v(size_t(w_) * size_t(h_), 0.0f) {}
    float& at(int x, int y) { return v[size_t(y) * size_t(w) + size_t(x)]; }
    float at(int x, int y) const { return v[size_t(y) * size_t(w) + size_t(x)]; }
};

Grid reduce(const GrayImage& g, int targetWidth)
{
    const int gw = std::min(targetWidth, g.w), gh = std::max(4, int(std::lround(double(g.h) * gw / g.w)));
    Grid out(gw, gh);
    for (int y = 0; y < gh; ++y) {
        const int y0 = y * g.h / gh, y1 = std::max(y0 + 1, (y + 1) * g.h / gh);
        for (int x = 0; x < gw; ++x) {
            const int x0 = x * g.w / gw, x1 = std::max(x0 + 1, (x + 1) * g.w / gw);
            double sum = 0;
            for (int yy = y0; yy < y1; ++yy)
                for (int xx = x0; xx < x1; ++xx)
                    sum += g.px[size_t(yy) * size_t(g.w) + size_t(xx)];
            out.at(x, y) = float(sum / double((y1 - y0) * (x1 - x0)) / 255.0);
        }
    }
    return out;
}

// Mean over a (2r+1)^2 window (edges repeated), through an integral image.
Grid boxMean(const Grid& s, int r)
{
    const int w = s.w, h = s.h;
    std::vector<double> ii(size_t(w + 1) * size_t(h + 1), 0.0);
    for (int y = 0; y < h; ++y) {
        double row = 0;
        for (int x = 0; x < w; ++x) {
            row += s.at(x, y);
            ii[size_t(y + 1) * size_t(w + 1) + size_t(x + 1)] = ii[size_t(y) * size_t(w + 1) + size_t(x + 1)] + row;
        }
    }
    Grid out(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int x0 = std::max(0, x - r), x1 = std::min(w, x + r + 1), y0 = std::max(0, y - r), y1 = std::min(h, y + r + 1);
            auto at = [&](int xx, int yy) { return ii[size_t(yy) * size_t(w + 1) + size_t(xx)]; };
            const double sum = at(x1, y1) - at(x0, y1) - at(x1, y0) + at(x0, y0);
            out.at(x, y) = float(sum / double((x1 - x0) * (y1 - y0)));
        }
    return out;
}

std::vector<double> gaussian(const std::vector<double>& v, double sigma)
{
    const int n = int(v.size());
    if (sigma < 0.3 || n < 2)
        return v;
    const int radius = int(std::ceil(3 * sigma));
    std::vector<double> k(size_t(2 * radius + 1));
    double sum = 0;
    for (int i = -radius; i <= radius; ++i) {
        k[size_t(i + radius)] = std::exp(-0.5 * double(i) * i / (sigma * sigma));
        sum += k[size_t(i + radius)];
    }
    auto at = [&](int i) {
        const int period = 2 * (n - 1);
        i = ((i % period) + period) % period;
        return v[size_t(i < n ? i : period - i)];
    };
    std::vector<double> out(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        double acc = 0;
        for (int d = -radius; d <= radius; ++d)
            acc += k[size_t(d + radius)] * at(i + d);
        out[size_t(i)] = acc / sum;
    }
    return out;
}

std::vector<double> median5(const std::vector<double>& v)
{
    std::vector<double> out(v.size());
    for (int i = 0; i < int(v.size()); ++i) {
        double n[5];
        for (int d = -2; d <= 2; ++d)
            n[d + 2] = v[size_t(std::clamp(i + d, 0, int(v.size()) - 1))];
        std::sort(n, n + 5);
        out[size_t(i)] = n[2];
    }
    return out;
}

} // namespace

// ---------------------------------------------------------------- analysis

SubjectPath analyzeSubject(int frames, double fps, const GrayFrameFn& frame, const AnalysisProgress& progress)
{
    SubjectPath path;
    path.fps = fps;
    path.cx.assign(size_t(std::max(frames, 0)), 0.5f);
    path.cy = path.cx;
    path.confidence.assign(path.cx.size(), 0.0f);
    Grid prev;
    GrayImage g;
    for (int i = 0; i < frames; ++i) {
        if (!frame(i, g) || g.w < 8 || g.h < 8) {
            path.cx.resize(size_t(i));
            path.cy.resize(size_t(i));
            path.confidence.resize(size_t(i));
            break;
        }
        const Grid cur = reduce(g, 96);
        const int w = cur.w, h = cur.h;
        // spatial saliency: what stands out from its surroundings
        const Grid near = boxMean(cur, 2), far = boxMean(cur, 10);
        Grid score(w, h);
        float sMax = 0;
        for (size_t k = 0; k < score.v.size(); ++k) {
            score.v[k] = std::abs(near.v[k] - far.v[k]);
            sMax = std::max(sMax, score.v[k]);
        }
        const float sNorm = sMax > 0.02f ? 1.0f / sMax : 0.0f;
        for (float& v : score.v)
            v *= sNorm * 0.35f;
        // motion: what changed since the last frame, beyond the average change (a pan changes everything)
        float motionStrength = 0;
        if (prev.w == w && prev.h == h) {
            Grid motion(w, h);
            double mean = 0;
            for (size_t k = 0; k < motion.v.size(); ++k) {
                motion.v[k] = std::abs(cur.v[k] - prev.v[k]);
                mean += motion.v[k];
            }
            mean /= double(motion.v.size());
            float mMax = 0;
            for (float& v : motion.v) {
                v = std::max(0.0f, v - float(2.0 * mean) - 0.01f);
                mMax = std::max(mMax, v);
            }
            motion = boxMean(motion, 2);
            mMax = 0;
            for (float v : motion.v)
                mMax = std::max(mMax, v);
            const float strength = std::clamp(mMax / 0.06f, 0.0f, 1.0f); // only real movement counts
            motionStrength = strength;
            if (mMax > 1e-4f)
                for (size_t k = 0; k < score.v.size(); ++k)
                    score.v[k] += motion.v[k] / mMax * strength;
        }
        // a gentle preference for the middle
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float dx = (float(x) + 0.5f) / float(w) - 0.5f, dy = (float(y) + 0.5f) / float(h) - 0.5f;
                score.at(x, y) *= 0.75f + 0.25f * std::exp(-(dx * dx + dy * dy) / (2 * 0.45f * 0.45f));
            }
        score = boxMean(score, 2);
        float peak = 0, sum = 0;
        int px = w / 2, py = h / 2;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                sum += score.at(x, y);
                if (score.at(x, y) > peak) {
                    peak = score.at(x, y);
                    px = x;
                    py = y;
                }
            }
        const float mean = sum / float(w * h);
        if (peak > 1e-3f) {
            // the centre of mass of the blob around the strongest point
            const float radius = 0.18f * float(w);
            double wx = 0, wy = 0, wsum = 0;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    if (std::hypot(float(x - px), float(y - py)) > radius)
                        continue;
                    const double weight = std::max(0.0f, score.at(x, y) - 0.5f * peak);
                    wx += weight * (x + 0.5);
                    wy += weight * (y + 0.5);
                    wsum += weight;
                }
            if (wsum > 0) {
                path.cx[size_t(i)] = float(wx / wsum / w);
                path.cy[size_t(i)] = float(wy / wsum / h);
            } else {
                path.cx[size_t(i)] = (float(px) + 0.5f) / float(w);
                path.cy[size_t(i)] = (float(py) + 0.5f) / float(h);
            }
            const float ratio = std::log2(peak / (mean + 1e-4f));
            if (motionStrength > 0.3f) // something is moving: a clear peak is believable
                path.confidence[size_t(i)] = std::clamp(ratio / 4.0f, 0.0f, 1.0f);
            else // nothing moves: only something that really stands out may pull the frame (texture noise must not)
                path.confidence[size_t(i)] = 0.5f * std::clamp((ratio - 2.5f) / 3.0f, 0.0f, 1.0f);
        }
        prev = cur;
        if (progress && !progress(i + 1, frames))
            return SubjectPath{};
    }
    return path;
}

// ---------------------------------------------------------------- path

ReframePath buildReframePath(const SubjectPath& sp, const AutoReframe& settings, int first, int last)
{
    ReframePath out;
    const int total = sp.frames();
    if (total == 0)
        return out;
    first = std::clamp(first, 0, total - 1);
    last = std::clamp(last, first, total - 1);
    const int n = last - first + 1;
    out.first = first;
    // frames with a doubtful subject keep the last good position
    std::vector<double> x(static_cast<size_t>(n)), y(static_cast<size_t>(n));
    double lastX = 0.5, lastY = 0.5;
    int firstGood = -1;
    for (int k = 0; k < n; ++k)
        if (sp.confidence[size_t(first + k)] >= 0.2f) {
            firstGood = k;
            break;
        }
    if (firstGood >= 0) {
        lastX = sp.cx[size_t(first + firstGood)];
        lastY = sp.cy[size_t(first + firstGood)];
    }
    for (int k = 0; k < n; ++k) {
        if (sp.confidence[size_t(first + k)] >= 0.2f) {
            lastX = sp.cx[size_t(first + k)];
            lastY = sp.cy[size_t(first + k)];
        }
        x[size_t(k)] = lastX;
        y[size_t(k)] = lastY;
    }
    const int speed = std::clamp(settings.speed, 0, 2);
    const double sigmaSec[3] = {1.2, 0.6, 0.25}, dead[3] = {0.12, 0.07, 0.03};
    const double sigma = sigmaSec[speed] * sp.fps;
    x = gaussian(median5(x), sigma);
    y = gaussian(median5(y), sigma);
    // dead zone: hold still until the subject has moved a real distance, then follow it (lagging by the dead zone)
    auto hold = [&](std::vector<double>& v) {
        double cur = v[0];
        for (double& value : v) {
            const double d = value - cur;
            if (std::abs(d) > dead[speed])
                cur += d > 0 ? d - dead[speed] : d + dead[speed];
            value = cur;
        }
    };
    hold(x);
    hold(y);
    x = gaussian(x, 0.15 * sp.fps); // ease the starts and stops
    y = gaussian(y, 0.15 * sp.fps);
    out.cx.resize(size_t(n));
    out.cy.resize(size_t(n));
    for (int k = 0; k < n; ++k) {
        out.cx[size_t(k)] = float(std::clamp(x[size_t(k)], 0.0, 1.0));
        out.cy[size_t(k)] = float(std::clamp(y[size_t(k)], 0.0, 1.0));
    }
    return out;
}

void placeReframed(double cx, double cy, double layerW, double layerH, int canvasW, int canvasH, double offsetX, double offsetY, double& x, double& y)
{
    x = 0.5 * canvasW - cx * layerW + offsetX;
    y = 0.5 * canvasH - cy * layerH + offsetY;
    // the picture must still cover the frame (when it is big enough to)
    if (layerW >= canvasW)
        x = std::clamp(x, double(canvasW) - layerW, 0.0);
    else
        x = 0.5 * (canvasW - layerW) + offsetX;
    if (layerH >= canvasH)
        y = std::clamp(y, double(canvasH) - layerH, 0.0);
    else
        y = 0.5 * (canvasH - layerH) + offsetY;
}

// ---------------------------------------------------------------- store

namespace {

std::mutex g_mutex;
std::atomic<int> g_generation{0};
std::map<std::string, std::shared_ptr<const SubjectPath>> g_memory;

std::filesystem::path pathOf(const std::string& utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string cacheFolder()
{
    const char* local = std::getenv("LOCALAPPDATA");
    return std::string(local ? local : ".") + "/CineLens/reframe";
}

std::string keyOf(const MediaAsset& a)
{
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(pathOf(a.path), ec).time_since_epoch().count();
    const auto size = std::filesystem::file_size(pathOf(a.path), ec);
    const size_t h = std::hash<std::string>{}(a.path) ^ (size_t(stamp) * 1099511628211ull) ^ (size_t(size) * 14695981039346656037ull);
    char buf[40];
    std::snprintf(buf, sizeof buf, "%016llx", (unsigned long long)h);
    return buf;
}

constexpr char kMagic[8] = {'C', 'L', 'R', 'E', 'F', 'R', '0', '1'};

bool save(const std::string& file, const SubjectPath& p)
{
    std::error_code ec;
    std::filesystem::create_directories(pathOf(file).parent_path(), ec);
    std::ofstream f(pathOf(file), std::ios::binary);
    if (!f)
        return false;
    const int32_t n = p.frames();
    f.write(kMagic, 8);
    f.write(reinterpret_cast<const char*>(&n), 4);
    f.write(reinterpret_cast<const char*>(&p.fps), 8);
    for (const auto* v : {&p.cx, &p.cy, &p.confidence})
        f.write(reinterpret_cast<const char*>(v->data()), std::streamsize(size_t(n) * 4));
    return bool(f);
}

std::shared_ptr<const SubjectPath> load(const std::string& file)
{
    std::ifstream f(pathOf(file), std::ios::binary);
    if (!f)
        return nullptr;
    char magic[8];
    int32_t n = 0;
    auto p = std::make_shared<SubjectPath>();
    f.read(magic, 8);
    f.read(reinterpret_cast<char*>(&n), 4);
    f.read(reinterpret_cast<char*>(&p->fps), 8);
    if (!f || std::string(magic, 8) != std::string(kMagic, 8) || n <= 0 || n > 20'000'000)
        return nullptr;
    for (auto* v : {&p->cx, &p->cy, &p->confidence}) {
        v->resize(size_t(n));
        f.read(reinterpret_cast<char*>(v->data()), std::streamsize(size_t(n) * 4));
    }
    return f ? p : nullptr;
}

} // namespace

int ReframeStore::generation()
{
    return g_generation.load();
}

std::shared_ptr<const SubjectPath> ReframeStore::find(const MediaAsset& asset)
{
    if (asset.path.empty() || asset.offline)
        return nullptr;
    const std::string key = keyOf(asset);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (auto it = g_memory.find(key); it != g_memory.end())
        return it->second;
    if (auto p = load(cacheFolder() + "/" + key + ".ref")) {
        g_memory[key] = p;
        return p;
    }
    return nullptr;
}

std::shared_ptr<const SubjectPath> ReframeStore::analyze(const MediaAsset& asset, const AnalysisProgress& progress, std::string& error)
{
    if (auto cached = find(asset))
        return cached;
    if (!asset.hasVideo || asset.isStill) {
        error = "There is no video to analyse.";
        return nullptr;
    }
    std::unique_ptr<UprightGrayReader> gray;
    try {
        gray = std::make_unique<UprightGrayReader>(asset, 192);
    } catch (const std::exception& e) {
        error = e.what();
        return nullptr;
    }
    SubjectPath path = analyzeSubject(gray->frames(), gray->fps(), [&](int i, GrayImage& g) { return gray->frame(i, g); }, progress);
    if (path.frames() == 0) {
        error.clear();
        return nullptr;
    }
    auto result = std::make_shared<const SubjectPath>(std::move(path));
    const std::string key = keyOf(asset);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_memory[key] = result;
    }
    save(cacheFolder() + "/" + key + ".ref", *result);
    ++g_generation;
    return result;
}

// ---------------------------------------------------------------- runtime

bool ReframeRuntime::lookup(const Clip& clip, int64_t frame, Rational fps, double& cx, double& cy)
{
    if (!clip.reframe.enabled || !clip.asset || clip.asset->isStill || clip.title)
        return false;
    Entry& e = entries_[clip.id];
    if (!e.subject) {
        if (e.looked && e.lookedGeneration == ReframeStore::generation())
            return false;
        e.looked = true;
        e.lookedGeneration = ReframeStore::generation();
        e.subject = ReframeStore::find(*clip.asset);
        if (!e.subject)
            return false;
        e.settings.enabled = !clip.reframe.enabled; // force a rebuild
    }
    const bool stale = !(e.settings == clip.reframe) || e.sourceIn != clip.sourceIn || e.speed != clip.speed || e.duration != clip.duration ||
                       e.reverse != clip.reverse;
    if (stale) {
        const double t0 = clip.sourceTimeAt(clip.start, fps), t1 = clip.sourceTimeAt(clip.start + std::max<int64_t>(clip.duration - 1, 0), fps);
        e.path = buildReframePath(*e.subject, clip.reframe, int(std::lround(std::min(t0, t1) * e.subject->fps)),
                                  int(std::lround(std::max(t0, t1) * e.subject->fps)));
        e.settings = clip.reframe;
        e.sourceIn = clip.sourceIn;
        e.speed = clip.speed;
        e.duration = clip.duration;
        e.reverse = clip.reverse;
    }
    return e.path.at(int(std::lround(clip.sourceTimeAt(frame, fps) * e.subject->fps)), cx, cy);
}

} // namespace cl
