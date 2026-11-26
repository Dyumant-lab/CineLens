#pragma once

#include "Model.h"

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace cl {

struct ExportPreset {
    std::string key;
    std::string label;
    std::string description;
    std::string extension; // without the dot
    std::string muxer;

    std::string videoEncoder;
    std::string pixelFormat;
    bool alpha = false;
    std::vector<std::pair<std::string, std::string>> videoOptions;
    uint32_t codecTag = 0;

    std::string audioEncoder; // empty: no audio
    std::string sampleFormat;
    int64_t audioBitrate = 0;
    int bitsPerRawSample = 0;

    bool hardware = false; // encodes on the GPU; may be unavailable on a given PC
    int hdr = 0;           // 0: SDR, Rec.709;  1: HDR10 (PQ, BT.2020);  2: HLG (BT.2020)
};

const std::vector<ExportPreset>& exportPresets();
const ExportPreset* findPreset(const std::string& key);

// Whether this PC can run the preset's video encoder (tests GPU encoders once, then caches).
bool presetAvailable(const ExportPreset& preset);

// Choices made in the Export dialog on top of the preset.
struct ExportOptions {
    bool workAreaOnly = false; // render only the part between the In and Out marks
    int width = 0, height = 0; // output size; 0 = the sequence's size (scaled sequences keep their layout)
    int quality = -1;          // replaces the preset's CRF / CQ value when >= 0 (lower = better, bigger file)
    // Target bit rate instead of constant quality, for deliveries that ask for a size or a rate (kbit/s, > 0 = on).
    // Only for presets that have a quality value (H.264, HEVC, AV1, NVENC); the quality value is then not used. The
    // encoder runs once (average bit rate, with a cap of 1.5x on H.264 / HEVC / NVENC), so the file lands near the target
    // but a hard scene can take more than its share and an easy one less.
    int videoBitrateKbps = 0;
    int audioBitrateKbps = 0;  // > 0: replaces the preset's audio bit rate (AAC presets only)
    // Loudness normalisation: when set, the sound is measured first (EBU R128 integrated loudness) and brought to
    // this level, e.g. -14 for online video. One constant gain does most of the work and a true-peak limiter
    // (ceiling below) catches the peaks; the gain is searched so the loudness AFTER limiting lands on the target.
    // The gain is held back when the limiter would have to take off more than ~10 dB.
    bool normalizeLoudness = false;
    double targetLufs = -14.0;
    // Limit true peaks (ITU-R BS.1770-4, 4x oversampled) to the ceiling even without normalisation: stops clipping
    // and codec overshoot. Always on while normalising. When nothing exceeds the ceiling the audio is bit-identical.
    bool limitTruePeak = false;
    double truePeakCeilingDb = -1.0;
    double* measuredLufs = nullptr;  // if set: receives the loudness before the gain (-inf if silent)
    double* appliedGainDb = nullptr; // if set: receives the gain that was applied (before the limiter)
    double* resultLufs = nullptr;    // if set: receives the loudness of the exported sound (after the limiter)
    double* resultTruePeakDb = nullptr;   // if set: receives the true peak of the exported sound (dBTP)
    double* limiterReductionDb = nullptr; // if set: receives the most the limiter turned the sound down (dB)
};

// The CRF / CQ value a preset uses, or -1 when it has none (ProRes, DNxHR, FFV1).
int presetQuality(const ExportPreset& preset);
// Whether the preset can encode to a target bit rate (the same presets that have a quality value).
bool presetHasBitrateMode(const ExportPreset& preset);
// Whether the preset's audio bit rate can be chosen (AAC).
bool presetHasAudioBitrate(const ExportPreset& preset);

// The same codec on the other kind of encoder: H.264 and H.265 exist on the CPU (x264 / x265) and on an NVIDIA GPU
// (NVENC). Null when the preset has no twin (ProRes, DNxHR, FFV1, AV1, HDR10, HLG).
const ExportPreset* gpuTwin(const ExportPreset& cpuPreset);
const ExportPreset* cpuTwin(const ExportPreset& gpuPreset);

// What an export is likely to produce, measured by really encoding a few short slices of the timeline.
struct ExportEstimate {
    double bytes = 0;      // expected file size
    double seconds = 0;    // expected time to export on this PC
    int sampleFrames = 0;  // frames actually encoded for the measurement
    int64_t totalFrames = 0;
    bool exact = false;    // the timeline was short enough to be encoded whole: bytes / seconds are the real result
};

// Encodes up to three slices of about two seconds (spread over the range chosen in `options`) with the same preset
// and options, then scales size and time up to the whole range. Loudness work is left out (it adds a short
// measuring pass). Temporary files go to `tempDir` and are removed. Returns false on failure or cancel.
bool estimateExport(const Sequence& seq, const ExportPreset& preset, const ExportOptions& options, const std::string& tempDir,
                    const std::function<bool()>& keepGoing, ExportEstimate& result, std::string& error);

class Exporter {
public:
    // Called after every frame; return false to cancel.
    using Progress = std::function<bool(int64_t done, int64_t total)>;

    // Renders the whole sequence (or the marked part) to `outputPath`. On failure or cancel the
    // partial file is removed, `error` is set (empty when cancelled) and false is returned.
    static bool run(const Sequence& seq, const ExportPreset& preset, const std::string& outputPath,
                    const Progress& progress, std::string& error, const ExportOptions& options = {});
};

} // namespace cl
