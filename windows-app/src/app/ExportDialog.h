#pragma once

#include "engine/Exporter.h"
#include "engine/Model.h"

#include <QDialog>

#include <atomic>
#include <thread>

class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;

// Picks a preset and file name, then renders the sequence on a background thread.
class ExportDialog : public QDialog {
    Q_OBJECT
public:
    ExportDialog(cl::SequencePtr seq, const QString& suggestedName, QWidget* parent = nullptr);
    ~ExportDialog() override;

protected:
    void reject() override;

private:
    void presetChanged();
    void browse();
    void startExport();
    void finished(bool ok, const QString& error, double seconds);
    void setRunning(bool running);

    void updateSummary();
    void updateRateControls();
    // The preset to export with: the list entry, or its GPU twin when the encoder choice says so.
    const cl::ExportPreset* currentPreset() const;
    // Size, range, quality, bit rate and audio rate as chosen (no loudness).
    cl::ExportOptions baseOptions() const;
    void startEstimate();
    void estimateFinished(bool ok, const QString& error, const cl::ExportEstimate& result);

    cl::SequencePtr seq_;
    QString baseName_;
    QComboBox* preset_ = nullptr;
    QComboBox* encoder_ = nullptr;         // CPU or GPU, for presets that have both
    QComboBox* size_ = nullptr;
    QComboBox* range_ = nullptr;
    QSpinBox* quality_ = nullptr;
    QComboBox* rateMode_ = nullptr;        // constant quality, or a target bit rate
    class QDoubleSpinBox* bitrate_ = nullptr; // Mbit/s
    QComboBox* audioRate_ = nullptr;       // kbit/s (AAC presets)
    QComboBox* loudness_ = nullptr;
    class QCheckBox* limitPeaks_ = nullptr;
    double measuredLufs_ = 0, appliedGainDb_ = 0, targetLufs_ = 0, resultLufs_ = 0, resultPeakDb_ = 0, limiterDb_ = 0;
    bool normalizing_ = false;
    QLabel* qualityHint_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* estimate_ = nullptr;
    QPushButton* estimateButton_ = nullptr;
    QLabel* description_ = nullptr;
    QLineEdit* path_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* exportButton_ = nullptr;
    QPushButton* closeButton_ = nullptr;
    QPushButton* browseButton_ = nullptr;
    QPushButton* showButton_ = nullptr;

    std::thread worker_;
    std::atomic<bool> cancel_{false};
    bool running_ = false;
    bool estimating_ = false;
};
