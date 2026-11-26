#include "Captions.h"

#include "Editing.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace cl {

namespace {

std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
        ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
        --b;
    return s.substr(a, b - a);
}

// "00:01:02,345" or "1:02.5" -> seconds, or -1.
double parseTime(const std::string& t)
{
    int parts[3] = {0, 0, 0};
    int n = 0;
    size_t i = 0;
    double frac = 0;
    while (i < t.size() && n < 3) {
        if (!std::isdigit(static_cast<unsigned char>(t[i])))
            return -1;
        int v = 0;
        while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i])))
            v = v * 10 + (t[i++] - '0');
        parts[n++] = v;
        if (i < t.size() && t[i] == ':') {
            ++i;
            continue;
        }
        break;
    }
    if (i < t.size() && (t[i] == ',' || t[i] == '.')) {
        ++i;
        double scale = 0.1;
        while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) {
            frac += (t[i++] - '0') * scale;
            scale /= 10;
        }
    }
    if (n == 3)
        return parts[0] * 3600.0 + parts[1] * 60.0 + parts[2] + frac;
    if (n == 2)
        return parts[0] * 60.0 + parts[1] + frac;
    return -1;
}

// Removes <i>, </b>, <font ...> and {\an8}-style markers.
std::string stripTags(const std::string& s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '<') {
            const size_t e = s.find('>', i);
            if (e != std::string::npos) {
                i = e;
                continue;
            }
        } else if (s[i] == '{' && i + 1 < s.size() && s[i + 1] == '\\') {
            const size_t e = s.find('}', i);
            if (e != std::string::npos) {
                i = e;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

} // namespace

std::vector<CaptionCue> parseSrt(const std::string& input)
{
    std::string text = input;
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB
        && static_cast<unsigned char>(text[2]) == 0xBF)
        text.erase(0, 3);
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());

    std::vector<CaptionCue> cues;
    size_t pos = 0;
    while (pos <= text.size()) {
        // One block: lines up to the next blank line.
        size_t end = text.find("\n\n", pos);
        if (end == std::string::npos)
            end = text.size();
        const std::string block = text.substr(pos, end - pos);
        pos = end + 2;

        std::vector<std::string> lines;
        size_t p = 0;
        while (p <= block.size()) {
            const size_t nl = block.find('\n', p);
            lines.push_back(block.substr(p, nl == std::string::npos ? std::string::npos : nl - p));
            if (nl == std::string::npos)
                break;
            p = nl + 1;
        }
        // The timing line is the first one containing "-->" (the line before it is the cue number).
        size_t t = 0;
        while (t < lines.size() && lines[t].find("-->") == std::string::npos)
            ++t;
        if (t == lines.size())
            continue;
        const std::string& timing = lines[t];
        const size_t arrow = timing.find("-->");
        const std::string a = trim(timing.substr(0, arrow));
        std::string b = trim(timing.substr(arrow + 3));
        b = b.substr(0, b.find(' ')); // drop position settings after the end time
        const double start = parseTime(a), stop = parseTime(b);
        if (start < 0 || stop <= start)
            continue;
        std::string body;
        for (size_t i = t + 1; i < lines.size(); ++i) {
            const std::string line = trim(stripTags(lines[i]));
            if (line.empty())
                continue;
            body += (body.empty() ? "" : "\n") + line;
        }
        if (!body.empty())
            cues.push_back({start, stop, body});
        if (end == text.size())
            break;
    }
    std::stable_sort(cues.begin(), cues.end(), [](const CaptionCue& x, const CaptionCue& y) { return x.start < y.start; });
    return cues;
}

namespace edit {

int placeCaptions(Sequence& seq, const std::vector<CaptionCue>& cues, int64_t offsetFrames)
{
    if (cues.empty())
        return 0;
    seq.configured = true;
    seq.addTrack(TrackType::Video);
    const int track = int(seq.videoTracks.size()) - 1;
    seq.videoTracks[size_t(track)].name = "CC"; // short: the track header is narrow

    TitleStyle style;
    style.size = 0.055;
    style.bold = false;
    style.shadow = true;
    style.box = true;
    style.boxColor = 0xB0000000;
    style.align = 1;
    style.x = 0.5;
    style.y = 0.87;

    const double fps = seq.fps.toDouble();
    int placed = 0;
    for (size_t i = 0; i < cues.size(); ++i) {
        const int64_t from = offsetFrames + std::llround(cues[i].start * fps);
        int64_t to = offsetFrames + std::llround(cues[i].end * fps);
        if (i + 1 < cues.size())
            to = std::min<int64_t>(to, offsetFrames + std::llround(cues[i + 1].start * fps)); // no overlap
        if (to <= from)
            to = from + 1;
        style.text = cues[i].text;
        placeTitle(seq, style, from, to - from, track);
        ++placed;
    }
    return placed;
}

} // namespace edit
} // namespace cl
