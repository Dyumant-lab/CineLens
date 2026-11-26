#include "Lut.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

namespace cl {

namespace {

std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a])))
        ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])))
        --b;
    return s.substr(a, b - a);
}

bool readFloats(const std::string& line, int count, float* out)
{
    const char* p = line.c_str();
    for (int i = 0; i < count; ++i) {
        char* end = nullptr;
        out[i] = std::strtof(p, &end);
        if (end == p)
            return false;
        p = end;
    }
    while (*p && std::isspace(static_cast<unsigned char>(*p)))
        ++p;
    return *p == '\0'; // nothing left over
}

} // namespace

std::shared_ptr<const Lut> parseCube(const std::string& text, std::string& error)
{
    auto lut = std::make_shared<Lut>();
    int size1 = 0, size3 = 0;
    std::vector<float> values;
    std::istringstream in(text);
    std::string raw;
    int lineNo = 0;
    while (std::getline(in, raw)) {
        ++lineNo;
        std::string line = trim(raw);
        if (line.empty() || line[0] == '#')
            continue;
        if (line.rfind("TITLE", 0) == 0) {
            const size_t a = line.find('"'), b = line.rfind('"');
            lut->title = (a != std::string::npos && b > a) ? line.substr(a + 1, b - a - 1) : trim(line.substr(5));
        } else if (line.rfind("LUT_1D_SIZE", 0) == 0) {
            size1 = std::atoi(trim(line.substr(11)).c_str());
        } else if (line.rfind("LUT_3D_SIZE", 0) == 0) {
            size3 = std::atoi(trim(line.substr(11)).c_str());
        } else if (line.rfind("DOMAIN_MIN", 0) == 0) {
            if (!readFloats(line.substr(10), 3, lut->domainMin)) {
                error = "Bad DOMAIN_MIN on line " + std::to_string(lineNo) + ".";
                return nullptr;
            }
        } else if (line.rfind("DOMAIN_MAX", 0) == 0) {
            if (!readFloats(line.substr(10), 3, lut->domainMax)) {
                error = "Bad DOMAIN_MAX on line " + std::to_string(lineNo) + ".";
                return nullptr;
            }
        } else if (line.rfind("LUT_1D_INPUT_RANGE", 0) == 0 || line.rfind("LUT_3D_INPUT_RANGE", 0) == 0) {
            float r[2];
            if (!readFloats(line.substr(18), 2, r)) {
                error = "Bad input range on line " + std::to_string(lineNo) + ".";
                return nullptr;
            }
            for (int c = 0; c < 3; ++c) {
                lut->domainMin[c] = r[0];
                lut->domainMax[c] = r[1];
            }
        } else if (std::isalpha(static_cast<unsigned char>(line[0]))) {
            continue; // an unknown keyword: ignore it
        } else {
            float v[3];
            if (!readFloats(line, 3, v)) {
                error = "Cannot read the colour values on line " + std::to_string(lineNo) + ".";
                return nullptr;
            }
            values.insert(values.end(), v, v + 3);
        }
    }

    if (size1 > 0 && size3 > 0) {
        error = "Files with both a 1D and a 3D table are not supported.";
        return nullptr;
    }
    if (size3 > 0) {
        if (size3 < 2 || size3 > 256) {
            error = "The 3D size must be between 2 and 256.";
            return nullptr;
        }
        lut->dims = 3;
        lut->size = size3;
    } else if (size1 > 0) {
        if (size1 < 2 || size1 > 65536) {
            error = "The 1D size must be between 2 and 65536.";
            return nullptr;
        }
        lut->dims = 1;
        lut->size = size1;
    } else {
        error = "This is not a .cube file (no LUT_1D_SIZE or LUT_3D_SIZE).";
        return nullptr;
    }
    const size_t expected = (lut->dims == 3 ? size_t(lut->size) * lut->size * lut->size : size_t(lut->size)) * 3;
    if (values.size() != expected) {
        error = "The table has " + std::to_string(values.size() / 3) + " colours but " + std::to_string(expected / 3)
                + " were expected.";
        return nullptr;
    }
    for (int c = 0; c < 3; ++c)
        if (!(lut->domainMax[c] > lut->domainMin[c])) {
            error = "The input domain is empty.";
            return nullptr;
        }
    lut->data = std::move(values);
    return lut;
}

void Lut::apply(float& r, float& g, float& b) const
{
    const float in[3] = {r, g, b};
    float u[3];
    for (int c = 0; c < 3; ++c) {
        const float t = (in[c] - domainMin[c]) / (domainMax[c] - domainMin[c]);
        u[c] = std::clamp(t, 0.0f, 1.0f) * float(size - 1);
    }

    if (dims == 1) {
        float out[3];
        for (int c = 0; c < 3; ++c) {
            const int i0 = std::min(int(u[c]), size - 2);
            const float f = u[c] - float(i0);
            out[c] = data[size_t(i0) * 3 + c] * (1 - f) + data[size_t(i0 + 1) * 3 + c] * f;
        }
        r = out[0];
        g = out[1];
        b = out[2];
        return;
    }

    const int n = size;
    int i0[3];
    float f[3];
    for (int c = 0; c < 3; ++c) {
        i0[c] = std::min(int(u[c]), n - 2);
        f[c] = u[c] - float(i0[c]);
    }
    auto at = [&](int dr, int dg, int db) {
        return &data[((size_t(i0[2] + db) * n + size_t(i0[1] + dg)) * n + size_t(i0[0] + dr)) * 3];
    };
    const float *c000 = at(0, 0, 0), *c100 = at(1, 0, 0), *c010 = at(0, 1, 0), *c001 = at(0, 0, 1), *c110 = at(1, 1, 0),
                *c101 = at(1, 0, 1), *c011 = at(0, 1, 1), *c111 = at(1, 1, 1);
    const float fr = f[0], fg = f[1], fb = f[2];
    float out[3];
    // Tetrahedral interpolation: the cell is split into six tetrahedra along its grey diagonal and the
    // colour is interpolated inside the one that holds the point.
    for (int c = 0; c < 3; ++c) {
        float v;
        if (fr > fg) {
            if (fg > fb)
                v = c000[c] + fr * (c100[c] - c000[c]) + fg * (c110[c] - c100[c]) + fb * (c111[c] - c110[c]);
            else if (fr > fb)
                v = c000[c] + fr * (c100[c] - c000[c]) + fb * (c101[c] - c100[c]) + fg * (c111[c] - c101[c]);
            else
                v = c000[c] + fb * (c001[c] - c000[c]) + fr * (c101[c] - c001[c]) + fg * (c111[c] - c101[c]);
        } else {
            if (fb > fg)
                v = c000[c] + fb * (c001[c] - c000[c]) + fg * (c011[c] - c001[c]) + fr * (c111[c] - c011[c]);
            else if (fb > fr)
                v = c000[c] + fg * (c010[c] - c000[c]) + fb * (c011[c] - c010[c]) + fr * (c111[c] - c011[c]);
            else
                v = c000[c] + fg * (c010[c] - c000[c]) + fr * (c110[c] - c010[c]) + fb * (c111[c] - c110[c]);
        }
        out[c] = v;
    }
    r = out[0];
    g = out[1];
    b = out[2];
}

std::shared_ptr<const Lut> loadLut(const std::string& path, std::string& error)
{
    struct Entry {
        std::shared_ptr<const Lut> lut;
        std::filesystem::file_time_type stamp;
        std::chrono::steady_clock::time_point checked;
        std::string error;
    };
    static std::mutex mutex;
    static std::map<std::string, Entry> cache;
    std::lock_guard lock(mutex);

    const auto now = std::chrono::steady_clock::now();
    auto it = cache.find(path);
    if (it != cache.end() && now - it->second.checked < std::chrono::seconds(1)) {
        error = it->second.error;
        return it->second.lut;
    }
    const std::filesystem::path fsPath(std::u8string(path.begin(), path.end()));
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(fsPath, ec);
    if (ec) {
        error = "Cannot find the LUT file.";
        cache.erase(path);
        return nullptr;
    }
    if (it != cache.end() && it->second.stamp == stamp) {
        it->second.checked = now;
        error = it->second.error;
        return it->second.lut;
    }
    Entry e;
    e.stamp = stamp;
    e.checked = now;
    std::ifstream file(fsPath, std::ios::binary);
    if (!file) {
        error = "Cannot open the LUT file.";
        return nullptr;
    }
    std::stringstream ss;
    ss << file.rdbuf();
    e.lut = parseCube(ss.str(), e.error);
    error = e.error;
    cache[path] = e;
    return e.lut;
}

} // namespace cl
