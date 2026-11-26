#pragma once

#include "Equalizer.h"
#include "Model.h"
#include "NoiseReduction.h"
#include "Readers.h"

#include <map>
#include <memory>
#include <vector>

struct AVFilterContext;
struct AVFilterGraph;
struct AVFrame;

namespace cl {

// Source audio played at a different speed. With `keepPitch` it is time-stretched by Rubber
// Band (voices keep their pitch); otherwise it is resampled like a tape (pitch follows speed,
// timing is sample-exact). Output sample n plays source sample origin + n * speed.
// Random access is supported: a jump restarts the stretcher a little before the target and
// discards that warm-up, so seeks sound the same as continuous playback.
class StretchedAudio {
public:
    // With `reverse` the source is played backwards: pass origin = -(source sample of the clip's
    // first frame) to mixInto, so output sample n plays source sample -(origin + n * speed).
    StretchedAudio(const MediaAsset& asset, int rate, double speed, bool keepPitch, bool reverse = false); // throws
    ~StretchedAudio();
    StretchedAudio(const StretchedAudio&) = delete;
    StretchedAudio& operator=(const StretchedAudio&) = delete;

    double speed() const { return speed_; }
    bool keepPitch() const { return keepPitch_; }
    void mixInto(int64_t origin, int64_t outPos, int count, float* left, float* right, float gain = 1.0f);

private:
    void restart(int64_t origin, int64_t outPos);
    void pump();
    int64_t outEnd() const { return outStart_ + int64_t(outL_.size()); }

    AudioReader reader_;
    int rate_;
    double speed_;
    bool keepPitch_;
    bool reverse_;
    std::vector<float> revL_, revR_;
    AVFilterGraph* graph_ = nullptr;
    AVFilterContext* src_ = nullptr;
    AVFilterContext* sink_ = nullptr;
    AVFrame* frame_ = nullptr;
    int64_t origin_ = -1;
    int64_t feedPos_ = 0; // next source sample to feed
    int64_t fed_ = 0;     // samples fed since restart (input timestamps)
    int64_t discard_ = 0; // warm-up output still to drop
    std::vector<float> outL_, outR_;
    int64_t outStart_ = 0;
    std::vector<float> inL_, inR_;
};

// Mixes a sequence's audio tracks (mute/solo aware, any clip speed) to stereo float.
// Keeps decoders open between calls; one mixer per thread.
class AudioMixer {
public:
    // Overwrites L/R with the mix of [startSample, startSample + count).
    void mix(const Sequence& seq, int64_t startSample, int count, float* left, float* right);

    // Length of the automatic fade at the edges of each clip (stops clicks at cuts). 0 turns it off.
    // No fade is applied where a clip simply continues the one before it (a split).
    void setEdgeFadeMs(double ms) { edgeFadeMs_ = ms; }

private:
    double edgeFadeMs_ = 5.0;
    AudioReaderPool readers_;
    struct Stretch {
        double speed = 1;
        bool keepPitch = true;
        bool reverse = false;
        std::unique_ptr<StretchedAudio> audio;
    };
    std::map<int, Stretch> stretched_; // by clip id
    struct EqState {
        EqFilter filter;
        int64_t next = -1; // the sample the filter is ready to receive
    };
    std::map<int, EqState> eq_;        // by clip id
    struct NrKey {
        const MediaAsset* asset;
        double sourceIn, speed;
        int64_t duration;
        bool keepPitch, reverse;
        bool operator==(const NrKey&) const = default;
    };
    struct NrState {
        NoiseReducer reducer;
        NoiseProfile profile;
        NrKey key{};
        bool haveProfile = false;
        int64_t next = -1; // the timeline sample the reducer is ready to deliver next
    };
    std::map<int, NrState> nr_;        // by clip id
    std::vector<float> nrL_, nrR_;     // noise reduction scratch
    std::vector<float> warmL_, warmR_; // noise-reduced sound before a seek, for the equaliser's warm-up
    std::vector<float> preL_, preR_;   // EQ warm-up scratch
    std::vector<float> tmpL_, tmpR_;   // per-clip buffer when volume is keyframed
    std::vector<float> revL_, revR_;   // scratch for reversed reads
};

} // namespace cl
