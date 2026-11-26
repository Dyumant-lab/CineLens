#include "AudioMixer.h"

#include <functional>

#include "FFmpeg.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace cl {

namespace {
constexpr int kChunk = 2048;   // source samples fed per step
constexpr int kPreroll = 16384; // warm-up before a jump target (measured best of 8k/16k/24k)

// Adds `count` samples of the source played backwards into L/R: output j is source sample
// -(logicalPos + j). Positions before the start of the source are silent.
void mixReversed(AudioReader& reader, int64_t logicalPos, int count, float* left, float* right, float gain,
                 std::vector<float>& tmpL, std::vector<float>& tmpR)
{
    const int64_t src0 = -(logicalPos + count - 1); // first source sample of the block, ascending
    const int64_t lo = std::max<int64_t>(src0, 0), hi = -logicalPos; // inclusive
    if (hi < lo)
        return;
    tmpL.assign(size_t(count), 0.0f);
    tmpR.assign(size_t(count), 0.0f);
    reader.mixInto(lo, int(hi - lo + 1), tmpL.data() + (lo - src0), tmpR.data() + (lo - src0), gain);
    for (int j = 0; j < count; ++j) {
        left[j] += tmpL[size_t(count - 1 - j)];
        right[j] += tmpR[size_t(count - 1 - j)];
    }
}
} // namespace

// ---------------------------------------------------------------- StretchedAudio

StretchedAudio::StretchedAudio(const MediaAsset& asset, int rate, double speed, bool keepPitch, bool reverse)
    : reader_(asset, rate), rate_(rate), speed_(speed), keepPitch_(keepPitch), reverse_(reverse)
{
    frame_ = av_frame_alloc();
    inL_.resize(kChunk);
    inR_.resize(kChunk);
}

StretchedAudio::~StretchedAudio()
{
    avfilter_graph_free(&graph_);
    av_frame_free(&frame_);
}

void StretchedAudio::restart(int64_t origin, int64_t outPos)
{
    avfilter_graph_free(&graph_);
    graph_ = avfilter_graph_alloc();
    char args[160];
    std::snprintf(args, sizeof args, "sample_rate=%d:sample_fmt=fltp:channel_layout=stereo:time_base=1/%d", rate_, rate_);
    if (avfilter_graph_create_filter(&src_, avfilter_get_by_name("abuffer"), "in", args, nullptr, graph_) < 0
        || avfilter_graph_create_filter(&sink_, avfilter_get_by_name("abuffersink"), "out", nullptr, nullptr, graph_) < 0)
        throw std::runtime_error("audio stretch setup failed");
    // Pitch-preserving: crisp transients and joint stereo keep speech clear and the image stable.
    // Tape mode: pitch scales with tempo, which Rubber Band does as a plain high-quality resample.
    char filter[256];
    std::snprintf(filter, sizeof filter,
                  "rubberband=tempo=%.6f:pitch=%.6f:transients=crisp:detector=compound:phase=laminar:"
                  "window=standard:formant=preserved:pitchq=quality:channels=together,"
                  "aformat=sample_fmts=fltp:channel_layouts=stereo",
                  speed_, keepPitch_ ? 1.0 : speed_);
    AVFilterInOut* outputs = avfilter_inout_alloc();
    AVFilterInOut* inputs = avfilter_inout_alloc();
    outputs->name = av_strdup("in");
    outputs->filter_ctx = src_;
    inputs->name = av_strdup("out");
    inputs->filter_ctx = sink_;
    int r = avfilter_graph_parse_ptr(graph_, filter, &inputs, &outputs, nullptr);
    avfilter_inout_free(&inputs);
    avfilter_inout_free(&outputs);
    if (r < 0 || avfilter_graph_config(graph_, nullptr) < 0)
        throw std::runtime_error("audio stretch filter failed");

    // Start feeding on the same grid (multiples of kChunk from the clip's origin) that
    // continuous playback from the clip start uses: the phase-vocoder then sees identical
    // input blocks, so a jump sounds exactly like having played up to that point.
    origin_ = origin;
    const int64_t target = origin + std::llround(double(outPos) * speed_);
    const int64_t steps = (target - origin) >= 0 ? (target - origin) / kChunk : -((origin - target + kChunk - 1) / kChunk);
    feedPos_ = origin - kPreroll + steps * kChunk;
    fed_ = 0;
    discard_ = std::llround(double(target - feedPos_) / speed_);
    outL_.clear();
    outR_.clear();
    outStart_ = outPos;
}

void StretchedAudio::pump()
{
    std::fill(inL_.begin(), inL_.end(), 0.f);
    std::fill(inR_.begin(), inR_.end(), 0.f);
    if (reverse_)
        mixReversed(reader_, feedPos_, kChunk, inL_.data(), inR_.data(), 1.0f, revL_, revR_);
    else
        reader_.mixInto(feedPos_, kChunk, inL_.data(), inR_.data());
    feedPos_ += kChunk;

    av_frame_unref(frame_);
    frame_->nb_samples = kChunk;
    frame_->format = AV_SAMPLE_FMT_FLTP;
    frame_->sample_rate = rate_;
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    av_channel_layout_copy(&frame_->ch_layout, &stereo);
    frame_->pts = fed_;
    fed_ += kChunk;
    if (av_frame_get_buffer(frame_, 0) < 0)
        return;
    std::copy(inL_.begin(), inL_.end(), reinterpret_cast<float*>(frame_->data[0]));
    std::copy(inR_.begin(), inR_.end(), reinterpret_cast<float*>(frame_->data[1]));
    if (av_buffersrc_add_frame(src_, frame_) < 0)
        return;

    AVFrame* out = av_frame_alloc();
    while (av_buffersink_get_frame(sink_, out) >= 0) {
        const float* l = reinterpret_cast<const float*>(out->data[0]);
        const float* r = reinterpret_cast<const float*>(out->data[1]);
        int skip = int(std::min<int64_t>(discard_, out->nb_samples));
        discard_ -= skip;
        outL_.insert(outL_.end(), l + skip, l + out->nb_samples);
        outR_.insert(outR_.end(), r + skip, r + out->nb_samples);
        av_frame_unref(out);
    }
    av_frame_free(&out);
}

void StretchedAudio::mixInto(int64_t origin, int64_t outPos, int count, float* left, float* right, float gain)
{
    if (!graph_ || origin != origin_ || outPos < outStart_ || outPos > outEnd() + rate_)
        restart(origin, outPos);
    // Each pump yields about kChunk / speed samples; guard against a stalled filter.
    for (int guard = 0; outEnd() < outPos + count && guard < 4096; ++guard)
        pump();
    const int64_t from = std::max(outPos, outStart_), to = std::min(outPos + count, outEnd());
    for (int64_t s = from; s < to; ++s) {
        const size_t i = size_t(s - outStart_);
        left[s - outPos] += outL_[i] * gain;
        right[s - outPos] += outR_[i] * gain;
    }
    const int64_t keepFrom = outPos - rate_ / 2;
    if (keepFrom - outStart_ > int64_t(rate_) * 4) {
        const size_t drop = size_t(keepFrom - outStart_);
        outL_.erase(outL_.begin(), outL_.begin() + drop);
        outR_.erase(outR_.begin(), outR_.begin() + drop);
        outStart_ += int64_t(drop);
    }
}

// ---------------------------------------------------------------- AudioMixer

namespace {

// True when `next` carries on exactly where `prev` stopped (a clip that was only split): there is
// no edit between them, so nothing should be faded.
bool continuesFrom(const Clip& prev, const Clip& next, Rational fps)
{
    if (prev.asset != next.asset || prev.speed != next.speed || prev.reverse != next.reverse || prev.end() != next.start)
        return false;
    const double prevOut = prev.sourceIn + double(prev.duration) * prev.secondsPerFrame(fps);
    return std::abs(prevOut - next.sourceIn) < 0.5 / 48000.0;
}

} // namespace

void AudioMixer::mix(const Sequence& seq, int64_t startSample, int count, float* left, float* right)
{
    std::fill(left, left + count, 0.0f);
    std::fill(right, right + count, 0.0f);
    const int64_t endSample = startSample + count;
    const bool solo = seq.anySolo();
    const int64_t fadeSamples = std::llround(edgeFadeMs_ * seq.sampleRate / 1000.0);
    for (const Track& track : seq.audioTracks) {
        if (track.muted || (solo && !track.solo))
            continue;
        for (size_t ci = 0; ci < track.clips.size(); ++ci) {
            const Clip& clip = track.clips[ci];
            const int64_t clipStart = seq.frameToSample(clip.start);
            const int64_t clipEnd = seq.frameToSample(clip.end());
            const int64_t from = std::max(startSample, clipStart);
            const int64_t to = std::min(endSample, clipEnd);
            if (from >= to)
                continue;
            // Reversed clips read the source backwards: their logical positions are negated.
            // The first frame of a reversed clip covers the source from sourceIn up to one frame later,
            // played backwards, so its sound starts at the sample just before that point.
            const double inTime = clip.reverse ? clip.sourceIn + std::abs(clip.secondsPerFrame(seq.fps)) : clip.sourceIn;
            const int64_t sourceOrigin = std::llround(inTime * seq.sampleRate);
            const int64_t origin = clip.reverse ? -(sourceOrigin - 1) : sourceOrigin;
            const int n = int(to - from);
            // Volume: a constant gain goes straight into the read; keyframes need a per-sample ramp.
            const bool ramp = clip.volume.animated();
            if (!ramp && clip.volume.value <= kSilenceDb)
                continue;
            // A few milliseconds of fade at the edges of a clip stop clicks, except where the
            // neighbour simply continues this clip.
            const bool fadeIn = fadeSamples > 0 && from < clipStart + fadeSamples
                                && !(ci > 0 && continuesFrom(track.clips[ci - 1], clip, seq.fps));
            const bool fadeOut = fadeSamples > 0 && to > clipEnd - fadeSamples
                                 && !(ci + 1 < track.clips.size() && continuesFrom(clip, track.clips[ci + 1], seq.fps));
            const bool useNr = !clip.nr.neutral();
            const bool useEq = !clip.eq.neutral();
            const bool useFx = useNr || useEq;
            const bool buffered = ramp || fadeIn || fadeOut || useFx;
            float* l = left + (from - startSample);
            float* r = right + (from - startSample);
            float* outL = l;
            float* outR = r;
            if (buffered) {
                tmpL_.assign(size_t(n), 0.0f);
                tmpR_.assign(size_t(n), 0.0f);
                l = tmpL_.data();
                r = tmpR_.data();
            }
            // Effects work on the clip's own sound; the volume comes after them.
            const float clipGain = ramp ? 1.0f : float(dbToGain(clip.volume.value));
            const float gain = useFx ? 1.0f : clipGain; // applied while reading
            // Adds `cnt` samples of the clip's own sound, starting `rel` samples into the clip.
            std::function<void(int64_t, int, float*, float*)> readSource;
            if (std::abs(clip.speed - 1.0) < 1e-9) {
                // normal speed (forwards or backwards): straight reads
                if (AudioReader* reader = readers_.get(*clip.asset, seq.sampleRate)) {
                    readSource = [&, reader](int64_t rel, int cnt, float* dl, float* dr) {
                        if (clip.reverse)
                            mixReversed(*reader, origin + rel, cnt, dl, dr, gain, revL_, revR_);
                        else
                            reader->mixInto(origin + rel, cnt, dl, dr, gain);
                    };
                }
            } else {
                Stretch& st = stretched_[clip.id];
                if (!st.audio || st.speed != clip.speed || st.keepPitch != clip.keepPitch || st.reverse != clip.reverse) {
                    st.speed = clip.speed;
                    st.keepPitch = clip.keepPitch;
                    st.reverse = clip.reverse;
                    try {
                        st.audio = std::make_unique<StretchedAudio>(*clip.asset, seq.sampleRate, clip.speed, clip.keepPitch,
                                                                    clip.reverse);
                    } catch (...) {
                        st.audio.reset();
                    }
                }
                if (st.audio) {
                    StretchedAudio* audio = st.audio.get();
                    readSource = [&, audio](int64_t rel, int cnt, float* dl, float* dr) {
                        audio->mixInto(origin, rel, cnt, dl, dr, gain);
                    };
                }
            }
            const int64_t rel = from - clipStart;
            // After noise reduction has been through its warm-up, the stretch of its output just before `rel`
            // (so the equaliser can warm up on what it will really hear).
            int64_t warmStart = rel, warmCount = 0;
            constexpr int kNrLatency = NoiseReducer::latency();
            if (useNr) {
                // The noise profile is learned once per clip (and again when the clip's sound changes).
                NrState& ns = nr_[clip.id];
                const NrKey key{clip.asset.get(), clip.sourceIn, clip.speed, clip.duration, clip.keepPitch, clip.reverse};
                if (!ns.haveProfile || !(ns.key == key)) {
                    ns.key = key;
                    ns.haveProfile = true;
                    ns.next = -1;
                    ns.profile = readSource ? estimateNoiseProfile(readSource, clipEnd - clipStart) : NoiseProfile{};
                }
                ns.reducer.setup(ns.profile, clip.nr);
                if (ns.next != from) {
                    // a seek or a first call: run the reducer over the sound before this point to warm it up
                    ns.reducer.reset();
                    const bool beforeStartIsReal = std::abs(clip.speed - 1.0) < 1e-9 && !clip.reverse; // the source before the in-point
                    int64_t start = rel - 8192;
                    if (!beforeStartIsReal)
                        start = std::max<int64_t>(0, start);
                    const int64_t span = rel + kNrLatency - start;
                    preL_.assign(size_t(span), 0.0f);
                    preR_.assign(size_t(span), 0.0f);
                    if (readSource)
                        readSource(start, int(span), preL_.data(), preR_.data());
                    ns.reducer.process(preL_.data(), preR_.data(), int(span));
                    // outputs kNrLatency.. are the processed sound at positions start .. rel - 1
                    warmStart = start;
                    warmCount = rel - start;
                    warmL_.assign(preL_.begin() + kNrLatency, preL_.end());
                    warmR_.assign(preR_.begin() + kNrLatency, preR_.end());
                }
                // the reducer delays by kNrLatency: feed that far ahead to get this stretch out
                nrL_.assign(size_t(n), 0.0f);
                nrR_.assign(size_t(n), 0.0f);
                if (readSource)
                    readSource(rel + kNrLatency, n, nrL_.data(), nrR_.data());
                ns.reducer.process(nrL_.data(), nrR_.data(), n);
                std::copy(nrL_.begin(), nrL_.end(), l);
                std::copy(nrR_.begin(), nrR_.end(), r);
                ns.next = to;
            } else if (readSource) {
                readSource(rel, n, l, r);
            }
            if (useEq) {
                // The filter has memory: carry on from the previous call when this one follows it directly,
                // otherwise (a seek, a first call) warm it up on the stretch of sound just before.
                EqState& es = eq_[clip.id];
                es.filter.setup(clip.eq, seq.sampleRate);
                if (es.next != from) {
                    es.filter.reset();
                    if (warmCount > 0) {
                        es.filter.process(warmL_.data(), warmR_.data(), int(warmCount));
                    } else if (!useNr) {
                        const int64_t pre = std::min<int64_t>(rel, int64_t(seq.sampleRate) / 2);
                        if (pre > 0 && readSource) {
                            preL_.assign(size_t(pre), 0.0f);
                            preR_.assign(size_t(pre), 0.0f);
                            readSource(rel - pre, int(pre), preL_.data(), preR_.data());
                            es.filter.process(preL_.data(), preR_.data(), int(pre));
                        }
                    }
                }
                es.filter.process(l, r, n);
                es.next = to;
            }
            (void)warmStart;
            if (buffered) {
                const double framesPerSample = seq.fps.toDouble() / seq.sampleRate;
                const float constGain = useFx ? clipGain : 1.0f;
                for (int i = 0; i < n; ++i) {
                    const int64_t pos = from + i;
                    float g = ramp ? float(dbToGain(clip.volume.at(double(pos - clipStart) * framesPerSample))) : constGain;
                    if (fadeIn && pos - clipStart < fadeSamples)
                        g *= float(pos - clipStart) / float(fadeSamples);
                    if (fadeOut && clipEnd - 1 - pos < fadeSamples)
                        g *= float(clipEnd - 1 - pos) / float(fadeSamples);
                    outL[i] += l[i] * g;
                    outR[i] += r[i] * g;
                }
            }
        }
    }
}

} // namespace cl
