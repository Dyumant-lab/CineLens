#pragma once

#include "engine/Model.h"

#include <QObject>

#include <atomic>
#include <map>
#include <memory>
#include <thread>
#include <vector>

// Computes audio peak envelopes on background threads for drawing waveforms.
class WaveformCache : public QObject {
    Q_OBJECT
public:
    static constexpr int kPeaksPerSecond = 100;

    explicit WaveformCache(QObject* parent = nullptr) : QObject(parent) {}
    ~WaveformCache() override;

    void request(const cl::AssetPtr& asset);
    // Peak level (0..1) per 1/100 s of source audio; nullptr until computed.
    const std::vector<float>* peaks(int assetId) const;

signals:
    void ready(int assetId);

private:
    std::map<int, std::shared_ptr<const std::vector<float>>> peaks_;
    std::vector<std::thread> workers_;
    std::atomic<bool> quit_{false};
};
