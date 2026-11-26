#pragma once

#include "engine/Model.h"

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QSize>
#include <QTimer>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

class AudioOutput;
class GpuPreview;

// Drives the viewer: renders still frames when paused and plays the timeline in real time,
// with the audio device as the master clock (falls back to the system clock without audio).
class PlaybackEngine : public QObject {
    Q_OBJECT
public:
    explicit PlaybackEngine(QObject* parent = nullptr);
    ~PlaybackEngine() override;

    void setSequence(cl::SequencePtr seq);
    void setViewportSize(QSize devicePixels);

    void play();
    void pause();
    void togglePlay();
    void seek(int64_t frame);
    void step(int64_t frames);
    // J / K / L shuttle. direction -1 (J): play backwards, or twice as fast backwards if already going that way; +1 (L):
    // play, then 2x, 4x, 8x; 0 (K): pause. At 1x forward the sound plays; at any other speed (and backwards) the picture
    // is shown without sound, driven by a clock.
    void shuttle(int direction);
    double speed() const { return playing_ ? 1.0 : shuttling_ ? shuttleSpeed_ : 0.0; } // signed multiple of normal speed

    bool isPlaying() const { return playing_ || shuttling_; }
    int64_t position() const { return position_; }
    bool audioAvailable() const;
    void setHardwareDecoding(bool on); // GPU decoding for playback (export always uses the CPU)
    // Draw effects, blends and layers on the graphics card (frames with nothing to compute stay on the CPU). The export
    // never uses it. If the card cannot do it the preview quietly stays on the CPU.
    void setGpuCompositing(bool on);
    bool gpuCompositing() const { return gpuCompositing_; }
    QString gpuAdapter() const; // the graphics card in use, once the first frame was drawn on it ("" otherwise)
    // Proxy files to show in place of the originals (asset id -> file). Null or empty = originals.
    void setProxies(std::shared_ptr<const std::map<int, std::string>> proxies);
    std::pair<float, float> takeAudioPeaks(); // for the level meters

signals:
    void frameReady(const QImage& image);
    void positionChanged(qint64 frame);
    void playingChanged(bool playing);

private:
    void videoWorker();
    void audioFeeder(cl::SequencePtr seq, int64_t startSample);
    void onTick();
    void onShuttleTick();
    void startShuttle(double speed);
    void stopShuttle();
    void requestStill();
    QSize previewSize(const cl::Sequence& seq, QSize viewport) const;
    int64_t duration() const;

    // Shared with the video worker (guarded by mutex_).
    std::mutex mutex_;
    std::condition_variable cv_;
    cl::SequencePtr seq_;
    std::shared_ptr<const std::map<int, std::string>> proxies_;
    QSize viewport_{960, 540};
    bool quit_ = false;
    bool stillPending_ = false;
    int64_t stillFrame_ = 0;
    bool playVideo_ = false;
    int64_t nextPlayFrame_ = 0;
    uint64_t playGeneration_ = 0;
    std::deque<std::pair<int64_t, QImage>> queue_;
    std::atomic<int64_t> clockFrame_{0}; // lets a slow decoder skip ahead instead of lagging
    std::atomic<bool> hardwareDecoding_{false};
    std::atomic<bool> gpuCompositing_{true};
    std::unique_ptr<GpuPreview> gpu_;
    std::thread videoThread_;

    // Audio.
    std::unique_ptr<AudioOutput> audio_;
    std::thread feederThread_;
    std::atomic<bool> feeding_{false};

    // UI-thread state.
    bool playing_ = false;
    int64_t position_ = 0;
    int64_t playStart_ = 0;
    bool useWallClock_ = false;
    QElapsedTimer wallClock_;
    QTimer tick_;

    // Shuttle (J/L at speeds other than 1x forward): no sound, the picture follows a wall clock.
    bool shuttling_ = false;
    double shuttleSpeed_ = 0;     // frames of timeline per second of real time = speed * fps
    double shuttleStartPos_ = 0;  // position (frames, fractional) when the clock was last restarted
    QElapsedTimer shuttleClock_;
    QTimer shuttleTick_;
};
