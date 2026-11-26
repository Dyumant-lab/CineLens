#include "PlaybackEngine.h"

#include "AudioOutput.h"
#include "engine/AudioMixer.h"
#include "engine/Renderer.h"
#include "gpu/GpuPreview.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace {
constexpr size_t kQueueMax = 6;
constexpr int kAudioChunk = 1024;
} // namespace

PlaybackEngine::PlaybackEngine(QObject* parent) : QObject(parent), audio_(std::make_unique<AudioOutput>())
{
    gpu_ = std::make_unique<GpuPreview>(); // creates the off-screen surface: must happen on this (GUI) thread
    tick_.setTimerType(Qt::PreciseTimer);
    tick_.setInterval(4);
    connect(&tick_, &QTimer::timeout, this, &PlaybackEngine::onTick);
    shuttleTick_.setTimerType(Qt::PreciseTimer);
    shuttleTick_.setInterval(8);
    connect(&shuttleTick_, &QTimer::timeout, this, &PlaybackEngine::onShuttleTick);
    videoThread_ = std::thread([this] { videoWorker(); });
}

PlaybackEngine::~PlaybackEngine()
{
    pause();
    {
        std::lock_guard lk(mutex_);
        quit_ = true;
    }
    cv_.notify_all();
    videoThread_.join();
}

bool PlaybackEngine::audioAvailable() const
{
    return audio_->ok();
}

std::pair<float, float> PlaybackEngine::takeAudioPeaks()
{
    return audio_->takePeaks();
}

void PlaybackEngine::setHardwareDecoding(bool on)
{
    hardwareDecoding_ = on;
    if (!playing_)
        requestStill();
}

void PlaybackEngine::setGpuCompositing(bool on)
{
    gpuCompositing_ = on;
    if (!playing_)
        requestStill();
}

QString PlaybackEngine::gpuAdapter() const
{
    return gpu_ && !gpu_->failed() ? gpu_->adapter() : QString();
}

void PlaybackEngine::setProxies(std::shared_ptr<const std::map<int, std::string>> proxies)
{
    {
        std::lock_guard lk(mutex_);
        proxies_ = std::move(proxies);
    }
    if (!playing_)
        requestStill();
}

int64_t PlaybackEngine::duration() const
{
    return seq_ ? seq_->duration() : 0; // seq_ is only replaced on the UI thread
}

void PlaybackEngine::setSequence(cl::SequencePtr seq)
{
    stopShuttle();
    const bool wasPlaying = playing_;
    if (wasPlaying)
        pause();
    {
        std::lock_guard lk(mutex_);
        seq_ = std::move(seq);
    }
    position_ = std::clamp<int64_t>(position_, 0, std::max<int64_t>(0, duration() - 1));
    emit positionChanged(position_);
    if (wasPlaying)
        play();
    else
        requestStill();
}

void PlaybackEngine::setViewportSize(QSize devicePixels)
{
    {
        std::lock_guard lk(mutex_);
        viewport_ = devicePixels;
    }
    if (!playing_)
        requestStill();
}

void PlaybackEngine::requestStill()
{
    {
        std::lock_guard lk(mutex_);
        stillPending_ = true;
        stillFrame_ = position_;
    }
    cv_.notify_all();
}

void PlaybackEngine::seek(int64_t frame)
{
    frame = std::clamp<int64_t>(frame, 0, std::max<int64_t>(0, duration() - 1));
    stopShuttle();
    const bool wasPlaying = playing_;
    if (wasPlaying)
        pause();
    position_ = frame;
    emit positionChanged(position_);
    if (wasPlaying)
        play();
    else
        requestStill();
}

void PlaybackEngine::step(int64_t frames)
{
    if (isPlaying())
        pause();
    seek(position_ + frames);
}

void PlaybackEngine::togglePlay()
{
    isPlaying() ? pause() : play();
}

void PlaybackEngine::shuttle(int direction)
{
    if (duration() <= 0)
        return;
    const double now = speed();
    double next = 0;
    if (direction > 0)
        next = now < 1.0 ? 1.0 : std::min(now * 2.0, 8.0);
    else if (direction < 0)
        next = now > -1.0 ? -1.0 : std::max(now * 2.0, -8.0);
    if (next == 0) {
        pause();
        return;
    }
    if (next == 1.0) { // normal play, with sound
        stopShuttle();
        play();
        return;
    }
    if (next < 0 && position_ <= 0)
        return; // nothing before the start
    if (next > 0 && position_ >= duration() - 1)
        return;
    startShuttle(next);
}

void PlaybackEngine::startShuttle(double speed)
{
    if (playing_)
        pause(); // stops the sound; pause() reports "not playing" and we report "playing" again below
    if (shuttling_)
        shuttleStartPos_ = std::clamp(shuttleStartPos_ + shuttleSpeed_ * shuttleClock_.nsecsElapsed() / 1e9,
                                      0.0, double(std::max<int64_t>(0, duration() - 1)));
    else
        shuttleStartPos_ = double(position_);
    shuttleSpeed_ = speed * seq_->fps.toDouble();
    shuttleClock_.start();
    shuttling_ = true;
    shuttleTick_.start();
    emit playingChanged(true);
}

void PlaybackEngine::stopShuttle()
{
    if (!shuttling_)
        return;
    shuttleTick_.stop();
    shuttling_ = false;
    shuttleSpeed_ = 0;
    requestStill();
    emit playingChanged(false);
}

void PlaybackEngine::onShuttleTick()
{
    const int64_t last = std::max<int64_t>(0, duration() - 1);
    const double pos = shuttleStartPos_ + shuttleSpeed_ * shuttleClock_.nsecsElapsed() / 1e9;
    const bool atEnd = pos <= 0.0 || pos >= double(last);
    const int64_t frame = std::clamp<int64_t>(int64_t(std::floor(pos)), 0, last);
    if (frame != position_) {
        position_ = frame;
        emit positionChanged(position_);
        requestStill(); // the worker draws the newest frame it is asked for, so a slow decoder drops frames
    }
    if (atEnd)
        stopShuttle();
}

void PlaybackEngine::play()
{
    const int64_t dur = duration();
    stopShuttle();
    if (playing_ || dur <= 0)
        return;
    if (position_ >= dur - 1)
        position_ = 0;
    playStart_ = position_;
    clockFrame_ = position_;
    {
        std::lock_guard lk(mutex_);
        playVideo_ = true;
        nextPlayFrame_ = position_;
        ++playGeneration_;
        queue_.clear();
        stillPending_ = false;
    }
    cv_.notify_all();

    useWallClock_ = !audio_->ok();
    if (!useWallClock_) {
        audio_->ring().clear();
        feeding_ = true;
        feederThread_ = std::thread([this, seq = seq_, start = seq_->frameToSample(position_)] { audioFeeder(seq, start); });
        if (!audio_->start()) {
            feeding_ = false;
            feederThread_.join();
            useWallClock_ = true;
        }
    }
    if (useWallClock_)
        wallClock_.start();

    playing_ = true;
    tick_.start();
    emit playingChanged(true);
}

void PlaybackEngine::pause()
{
    stopShuttle();
    if (!playing_)
        return;
    tick_.stop();
    playing_ = false;
    {
        std::lock_guard lk(mutex_);
        playVideo_ = false;
        ++playGeneration_;
        queue_.clear();
    }
    audio_->stop();
    feeding_ = false;
    if (feederThread_.joinable())
        feederThread_.join();
    requestStill();
    emit playingChanged(false);
}

void PlaybackEngine::onTick()
{
    const double fps = seq_->fps.toDouble();
    const double t = useWallClock_ ? wallClock_.nsecsElapsed() / 1e9 : audio_->playedSeconds();
    const int64_t frame = playStart_ + int64_t(std::floor(t * fps + 1e-9));
    const int64_t dur = duration();
    if (frame >= dur) {
        position_ = dur - 1;
        pause();
        emit positionChanged(position_);
        return;
    }
    clockFrame_ = frame;

    QImage show;
    bool popped = false;
    {
        std::lock_guard lk(mutex_);
        while (!queue_.empty() && queue_.front().first <= frame) {
            show = std::move(queue_.front().second);
            queue_.pop_front();
            popped = true;
        }
    }
    if (popped) {
        cv_.notify_all();
        emit frameReady(show);
    }
    if (frame != position_) {
        position_ = frame;
        emit positionChanged(position_);
    }
}

QSize PlaybackEngine::previewSize(const cl::Sequence& seq, QSize viewport) const
{
    // Fit the sequence's aspect into the viewer, never larger than the sequence itself.
    const double scale = std::min({double(viewport.width()) / seq.width, double(viewport.height()) / seq.height, 1.0});
    return QSize(std::max(16, int(seq.width * scale)), std::max(16, int(seq.height * scale)));
}

void PlaybackEngine::videoWorker()
{
    bool rendererHardware = hardwareDecoding_;
    auto renderer = std::make_unique<cl::PreviewRenderer>(rendererHardware);
    if (gpu_ && gpuCompositing_) {
        // Creating the OpenGL context and compiling the shader takes a few hundred milliseconds: do it now, while nothing is
        // waiting, instead of on the first frame that needs the graphics card.
        cl::PreviewPlan warm;
        warm.w = warm.h = 16;
        cl::PlanLayer dip;
        dip.kind = cl::PlanLayer::Kind::Dip;
        dip.amount = 0.5f;
        warm.layers.push_back(std::move(dip));
        cl::PlanLayer image;
        image.kind = cl::PlanLayer::Kind::Image;
        image.w = image.h = 4;
        image.rx1 = 16;
        image.pixels.assign(16, 0x80808080u);
        warm.layers.push_back(std::move(image));
        std::vector<uint8_t> scratch(16 * 16 * 4);
        gpu_->render(warm, scratch.data(), 16 * 4);
    }
    auto render = [&](const cl::SequencePtr& seq, int64_t frame, QSize viewport,
                      const std::shared_ptr<const std::map<int, std::string>>& proxies) {
        if (!seq || seq->duration() == 0)
            return QImage(); // empty timeline: the viewer shows its hint text instead
        if (rendererHardware != hardwareDecoding_) { // decoder choice changed: reopen the files
            rendererHardware = hardwareDecoding_;
            renderer = std::make_unique<cl::PreviewRenderer>(rendererHardware);
        }
        renderer->setProxies(proxies);
        const QSize size = previewSize(*seq, viewport);
        QImage img(size, QImage::Format_RGBA8888);
        if (gpuCompositing_ && gpu_ && !gpu_->failed()) {
            // The CPU side decodes and plans; frames with real work to do are drawn on the graphics card. A plan that is
            // not heavy is cheaper on the CPU (the decoder keeps the frame, so drawing it again costs next to nothing).
            cl::PreviewPlan plan;
            renderer->plan(*seq, frame, img.width(), img.height(), plan);
            if (plan.heavy() && gpu_->render(plan, img.bits(), int(img.bytesPerLine())))
                return img;
        }
        renderer->render(*seq, frame, img.width(), img.height(), img.bits(), int(img.bytesPerLine()));
        return img;
    };

    std::unique_lock lk(mutex_);
    for (;;) {
        cv_.wait(lk, [&] {
            const int64_t dur = seq_ ? seq_->duration() : 0;
            return quit_ || stillPending_ || (playVideo_ && queue_.size() < kQueueMax && nextPlayFrame_ < dur);
        });
        if (quit_)
            break;
        const cl::SequencePtr seq = seq_;
        const auto proxies = proxies_;
        const QSize viewport = viewport_;

        if (stillPending_) {
            stillPending_ = false;
            const int64_t frame = stillFrame_;
            lk.unlock();
            QImage img = render(seq, frame, viewport, proxies);
            QMetaObject::invokeMethod(this, [this, img] {
                if (!playing_)
                    emit frameReady(img);
            }, Qt::QueuedConnection);
            lk.lock();
            continue;
        }

        // If decoding fell behind the clock, jump ahead (drop frames) to stay in sync.
        const int64_t frame = std::max(nextPlayFrame_, clockFrame_.load());
        nextPlayFrame_ = frame + 1;
        const uint64_t generation = playGeneration_;
        lk.unlock();
        QImage img = render(seq, frame, viewport, proxies);
        lk.lock();
        if (generation == playGeneration_ && playVideo_)
            queue_.emplace_back(frame, std::move(img));
    }
    lk.unlock();
    if (gpu_)
        gpu_->release(); // the OpenGL objects belong to this thread
}

void PlaybackEngine::audioFeeder(cl::SequencePtr seq, int64_t startSample)
{
    cl::AudioMixer mixer;
    std::vector<float> left(kAudioChunk), right(kAudioChunk), interleaved(kAudioChunk * 2);
    int64_t pos = startSample;
    while (feeding_) {
        if (audio_->ring().freeFrames() < size_t(kAudioChunk)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }
        mixer.mix(*seq, pos, kAudioChunk, left.data(), right.data());
        for (int i = 0; i < kAudioChunk; ++i) {
            interleaved[size_t(i) * 2] = std::clamp(left[size_t(i)], -1.0f, 1.0f);
            interleaved[size_t(i) * 2 + 1] = std::clamp(right[size_t(i)], -1.0f, 1.0f);
        }
        audio_->ring().write(interleaved.data(), kAudioChunk);
        pos += kAudioChunk;
    }
}
