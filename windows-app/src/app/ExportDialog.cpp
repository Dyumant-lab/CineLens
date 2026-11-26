#include "ExportDialog.h"

#include "engine/Exporter.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QSignalBlocker>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>

namespace {

QString defaultExportDir()
{
    QSettings settings;
    QString dir = settings.value("export/lastDir").toString();
    if (!dir.isEmpty() && QDir(dir).exists())
        return dir;
    if (QDir("D:/CineLens-Media").exists()) {
        QDir().mkpath("D:/CineLens-Media/Exports");
        return "D:/CineLens-Media/Exports";
    }
    return QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
}

} // namespace

ExportDialog::ExportDialog(cl::SequencePtr seq, const QString& suggestedName, QWidget* parent)
    : QDialog(parent), seq_(std::move(seq)), baseName_(suggestedName)
{
    setWindowTitle("Export");
    setMinimumWidth(620);

    preset_ = new QComboBox;
    auto* model = qobject_cast<QStandardItemModel*>(preset_->model());
    for (const cl::ExportPreset& p : cl::exportPresets()) {
        if (cl::cpuTwin(p))
            continue; // the GPU version of a preset is picked with the Encoder box, not listed twice
        const bool available = cl::presetAvailable(p);
        preset_->addItem(QString::fromStdString(p.label) + (available ? "" : "  -  not available on this PC"),
                         QString::fromStdString(p.key));
        if (!available && model)
            model->item(preset_->count() - 1)->setEnabled(false);
    }
    QSettings settings;
    QString lastKey = settings.value("export/preset", "prores_hq").toString();
    bool lastGpu = settings.value("export/encoder", "cpu").toString() == "gpu";
    if (const cl::ExportPreset* saved = cl::findPreset(lastKey.toStdString()); saved && cl::cpuTwin(*saved)) {
        lastKey = QString::fromStdString(cl::cpuTwin(*saved)->key); // an older version saved the GPU preset on its own
        lastGpu = true;
    }
    int last = preset_->findData(lastKey);
    if (last < 0 || (model && !model->item(last)->isEnabled()))
        last = 0;
    preset_->setCurrentIndex(last);

    encoder_ = new QComboBox;
    encoder_->addItem("CPU  -  smallest file, best picture, slower", "cpu");
    encoder_->addItem("GPU (NVIDIA)  -  faster, bigger file for the same quality", "gpu");
    encoder_->setToolTip("H.264 and H.265 can be encoded by the processor or by the NVIDIA graphics card.\n"
                         "The CPU encoder gives the smallest file for a given picture quality; the GPU encoder is several\n"
                         "times faster and leaves the processor free. Use the CPU for the final file and the GPU for drafts.\n"
                         "ProRes, DNxHR, FFV1, AV1 and HDR presets only have a CPU encoder.");
    encoder_->setCurrentIndex(lastGpu ? 1 : 0);

    description_ = new QLabel;
    description_->setWordWrap(true);
    description_->setStyleSheet("color: #8a8f99;");

    path_ = new QLineEdit;
    browseButton_ = new QPushButton("Browse...");
    auto* pathRow = new QHBoxLayout;
    pathRow->addWidget(path_, 1);
    pathRow->addWidget(browseButton_);

    // Size: the timeline's own, or a scaled / fixed-width copy with the same shape.
    size_ = new QComboBox;
    size_->addItem("Same as timeline", 0);
    size_->addItem("75 %", -75);
    size_->addItem("50 %", -50);
    size_->addItem("25 %", -25);
    for (int w : {3840, 2560, 1920, 1280, 854})
        size_->addItem(QString("%1 px wide").arg(w), w);
    size_->setToolTip("Same shape as the timeline. Titles and positions scale with it.");

    range_ = new QComboBox;
    range_->addItem("Whole timeline", 0);
    range_->addItem("Between In and Out marks", 1);
    if (!seq_->hasWorkArea()) {
        range_->setItemText(1, "Between In and Out marks  (set with I and O)");
        if (auto* m = qobject_cast<QStandardItemModel*>(range_->model()))
            m->item(1)->setEnabled(false);
    } else {
        range_->setCurrentIndex(1);
    }

    quality_ = new QSpinBox;
    quality_->setRange(0, 51);
    qualityHint_ = new QLabel;
    qualityHint_->setStyleSheet("color: #8a8f99;");
    auto* qualityRow = new QHBoxLayout;
    qualityRow->addWidget(quality_);
    qualityRow->addWidget(qualityHint_, 1);

    rateMode_ = new QComboBox;
    rateMode_->addItem("Constant quality (best picture for the size)", 0);
    rateMode_->addItem("Target bit rate (for a set file size or a delivery spec)", 1);
    rateMode_->setToolTip("Constant quality lets the file be as big as the picture needs: it gives the best picture per megabyte.\n"
                          "Target bit rate aims at an average rate (one pass): the file lands within a few percent of the target,\n"
                          "but a hard scene can get less than it needs and an easy scene more than it needs.");
    bitrate_ = new QDoubleSpinBox;
    bitrate_->setRange(0.2, 400.0);
    bitrate_->setDecimals(1);
    bitrate_->setSingleStep(0.5);
    bitrate_->setSuffix(" Mbit/s");
    bitrate_->setValue(QSettings().value("export/bitrateMbps", 8.0).toDouble());
    audioRate_ = new QComboBox;
    for (int k : {96, 128, 192, 256, 320})
        audioRate_->addItem(QString("%1 kbit/s").arg(k), k);
    audioRate_->setCurrentIndex(audioRate_->findData(QSettings().value("export/audioKbps", 320).toInt()));
    if (audioRate_->currentIndex() < 0)
        audioRate_->setCurrentIndex(audioRate_->count() - 1);
    connect(rateMode_, &QComboBox::currentIndexChanged, this, [this] { updateRateControls(); });
    connect(bitrate_, &QDoubleSpinBox::valueChanged, this, [this] { updateSummary(); });
    connect(audioRate_, &QComboBox::currentIndexChanged, this, [this] { updateSummary(); });

    loudness_ = new QComboBox;
    loudness_->addItem("Off - keep the levels as they are", 0);
    loudness_->addItem("-14 LUFS - YouTube, Instagram, TikTok", -14);
    loudness_->addItem("-16 LUFS - podcasts, Apple", -16);
    loudness_->addItem("-23 LUFS - broadcast (EBU R128)", -23);
    loudness_->setToolTip("Measures the sound first, then raises or lowers it by one fixed amount so the whole\n"
                          "programme reaches this loudness. A true-peak limiter keeps the peaks at or below -1 dBTP\n"
                          "and the gain is adjusted so the loudness after limiting hits the target.");
    loudness_->setCurrentIndex(loudness_->findData(QSettings().value("export/loudness", 0).toInt()));
    if (!seq_->hasAudioClips())
        loudness_->setEnabled(false);

    limitPeaks_ = new QCheckBox("Limit peaks to -1 dBTP (prevents clipping)");
    limitPeaks_->setToolTip("A true-peak limiter (4x oversampled, ITU-R BS.1770-4) turns down only the peaks that would\n"
                            "go above -1 dBTP. Sound that stays below it is not touched at all.\n"
                            "Always on while a loudness target is chosen.");
    limitPeaks_->setChecked(QSettings().value("export/limitPeaks", true).toBool());
    auto updateLimitPeaks = [this] {
        const bool normalizing = loudness_->currentData().toInt() != 0;
        limitPeaks_->setEnabled(!running_ && seq_->hasAudioClips() && !normalizing);
        if (normalizing)
            limitPeaks_->setChecked(true);
    };
    connect(loudness_, &QComboBox::currentIndexChanged, this, updateLimitPeaks);
    if (!seq_->hasAudioClips())
        limitPeaks_->setEnabled(false);
    updateLimitPeaks();

    summary_ = new QLabel;
    estimate_ = new QLabel;
    estimate_->setWordWrap(true);
    estimateButton_ = new QPushButton("Estimate size and time");
    estimateButton_->setToolTip("Encodes a few short slices of your timeline with the settings above and works out the\n"
                                "file size and the time the whole export will take on this PC. Takes a few seconds.");
    auto* estimateRow = new QHBoxLayout;
    estimateRow->addWidget(estimateButton_);
    estimateRow->addWidget(estimate_, 1);

    auto* form = new QFormLayout;
    form->addRow("Format", preset_);
    form->addRow("Encoder", encoder_);
    form->addRow("", description_);
    form->addRow("Size", size_);
    form->addRow("Range", range_);
    form->addRow("Rate control", rateMode_);
    form->addRow("Quality", qualityRow);
    form->addRow("Bit rate", bitrate_);
    form->addRow("Audio", audioRate_);
    form->addRow("Loudness", loudness_);
    form->addRow("", limitPeaks_);
    form->addRow("Output", summary_);
    form->addRow("", estimateRow);
    form->addRow("File", pathRow);

    progress_ = new QProgressBar;
    progress_->setRange(0, int(seq_->duration()));
    progress_->setValue(0);
    status_ = new QLabel;

    showButton_ = new QPushButton("Show file");
    showButton_->hide();
    exportButton_ = new QPushButton("Export");
    exportButton_->setDefault(true);
    closeButton_ = new QPushButton("Close");
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(status_, 1);
    buttons->addWidget(showButton_);
    buttons->addWidget(exportButton_);
    buttons->addWidget(closeButton_);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addSpacing(8);
    layout->addWidget(progress_);
    layout->addLayout(buttons);

    connect(preset_, &QComboBox::currentIndexChanged, this, &ExportDialog::presetChanged);
    connect(encoder_, &QComboBox::currentIndexChanged, this, &ExportDialog::presetChanged);
    connect(quality_, &QSpinBox::valueChanged, this, [this] { updateSummary(); });
    connect(estimateButton_, &QPushButton::clicked, this, &ExportDialog::startEstimate);
    connect(size_, &QComboBox::currentIndexChanged, this, &ExportDialog::updateSummary);
    connect(range_, &QComboBox::currentIndexChanged, this, &ExportDialog::updateSummary);
    connect(browseButton_, &QPushButton::clicked, this, &ExportDialog::browse);
    connect(exportButton_, &QPushButton::clicked, this, &ExportDialog::startExport);
    connect(closeButton_, &QPushButton::clicked, this, &ExportDialog::reject);
    connect(showButton_, &QPushButton::clicked, this,
            [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path_->text()).absolutePath())); });

    path_->setText(QDir(defaultExportDir()).filePath(baseName_));
    presetChanged();
}

ExportDialog::~ExportDialog()
{
    cancel_ = true;
    if (worker_.joinable())
        worker_.join();
}

const cl::ExportPreset* ExportDialog::currentPreset() const
{
    const cl::ExportPreset* p = cl::findPreset(preset_->currentData().toString().toStdString());
    if (p && encoder_->currentData().toString() == "gpu")
        if (const cl::ExportPreset* gpu = cl::gpuTwin(*p); gpu && cl::presetAvailable(*gpu))
            return gpu;
    return p;
}

void ExportDialog::presetChanged()
{
    // The encoder box only applies to presets that have a GPU version, on a PC that can run it.
    const cl::ExportPreset* base = cl::findPreset(preset_->currentData().toString().toStdString());
    const cl::ExportPreset* twin = base ? cl::gpuTwin(*base) : nullptr;
    const bool gpuOk = twin && cl::presetAvailable(*twin);
    encoder_->setEnabled(gpuOk && !running_);
    if (!gpuOk) {
        QSignalBlocker block(encoder_);
        encoder_->setCurrentIndex(0);
    }
    const cl::ExportPreset* p = currentPreset();
    if (!p)
        return;
    description_->setText(QString::fromStdString(p->description));
    QFileInfo fi(path_->text());
    path_->setText(QDir(fi.absolutePath()).filePath(fi.completeBaseName() + "." + QString::fromStdString(p->extension)));

    // Codecs with a CRF / CQ setting get an editable quality; the others (ProRes, DNxHR, FFV1) have none.
    const int q = cl::presetQuality(*p);
    quality_->setEnabled(q >= 0);
    if (q >= 0) {
        quality_->setValue(q);
        qualityHint_->setText(QString("lower = better picture, bigger file (default %1)").arg(q));
    } else {
        quality_->setValue(0);
        qualityHint_->setText("this format has a fixed quality");
    }
    // Audio bit rate (AAC presets) starts from the preset's own rate unless the user chose another earlier.
    audioRate_->setEnabled(cl::presetHasAudioBitrate(*p) && !running_);
    updateRateControls();
    updateSummary();
}

void ExportDialog::updateRateControls()
{
    const cl::ExportPreset* p = currentPreset();
    const bool canRate = p && cl::presetHasBitrateMode(*p);
    rateMode_->setEnabled(canRate && !running_);
    if (!canRate)
        rateMode_->setCurrentIndex(0);
    const bool byRate = canRate && rateMode_->currentData().toInt() == 1;
    quality_->setEnabled(canRate && !byRate && !running_);
    bitrate_->setEnabled(byRate && !running_);
    qualityHint_->setVisible(!byRate);
    updateSummary();
}

void ExportDialog::updateSummary()
{
    int w = seq_->width, h = seq_->height;
    const int mode = size_->currentData().toInt();
    if (mode < 0) {
        w = int(std::lround(seq_->width * (-mode) / 100.0));
        h = int(std::lround(seq_->height * (-mode) / 100.0));
    } else if (mode > 0) {
        w = mode;
        h = int(std::lround(double(seq_->height) * mode / seq_->width));
    }
    w &= ~1;
    h &= ~1;
    int64_t from = 0, to = seq_->duration();
    if (range_->currentData().toInt() == 1)
        seq_->workArea(from, to);
    progress_->setRange(0, int(to - from));
    QString text = QString("%1 x %2, %3 fps, %4 frames")
                       .arg(w).arg(h)
                       .arg(QString::fromStdString(cl::formatFrameRate(seq_->fps)))
                       .arg(to - from);
    if (rateMode_ && rateMode_->isEnabled() && rateMode_->currentData().toInt() == 1) {
        // Expected size of a bit-rate export: (video + audio rate) x length.
        const double seconds = double(to - from) * seq_->fps.den / seq_->fps.num;
        const double kbits = (bitrate_->value() * 1000.0 + (audioRate_->isEnabled() && seq_->hasAudioClips() ? audioRate_->currentData().toInt() : 0)) * seconds;
        text += QString(", about %1 MB").arg(kbits / 8.0 / 1000.0, 0, 'f', kbits / 8000.0 < 10 ? 1 : 0);
    }
    summary_->setText(text);
    if (!running_)
        estimate_->clear(); // a measured estimate belongs to the settings it was made with
}

cl::ExportOptions ExportDialog::baseOptions() const
{
    const cl::ExportPreset* preset = currentPreset();
    cl::ExportOptions options;
    options.workAreaOnly = range_->currentData().toInt() == 1;
    const int sizeMode = size_->currentData().toInt();
    if (sizeMode < 0) {
        options.width = int(std::lround(seq_->width * (-sizeMode) / 100.0));
        options.height = int(std::lround(seq_->height * (-sizeMode) / 100.0));
    } else if (sizeMode > 0) {
        options.width = sizeMode;
        options.height = int(std::lround(double(seq_->height) * sizeMode / seq_->width));
    }
    if (preset && quality_->isEnabled() && quality_->value() != cl::presetQuality(*preset))
        options.quality = quality_->value();
    if (rateMode_->isEnabled() && rateMode_->currentData().toInt() == 1)
        options.videoBitrateKbps = int(std::lround(bitrate_->value() * 1000.0));
    if (audioRate_->isEnabled())
        options.audioBitrateKbps = audioRate_->currentData().toInt();
    return options;
}

void ExportDialog::startEstimate()
{
    const cl::ExportPreset* p = currentPreset();
    if (!p || running_)
        return;
    if (worker_.joinable())
        worker_.join();
    cancel_ = false;
    estimating_ = true;
    setRunning(true);
    progress_->setValue(0);
    status_->setText("Measuring a few short slices of the timeline...");
    estimate_->clear();

    const cl::ExportPreset preset = *p;
    const cl::ExportOptions options = baseOptions();
    const std::string tempDir = QStandardPaths::writableLocation(QStandardPaths::TempLocation).toStdString();
    worker_ = std::thread([this, preset, options, tempDir, seq = seq_] {
        cl::ExportEstimate result;
        std::string error;
        const bool ok = cl::estimateExport(*seq, preset, options, tempDir, [this] { return !cancel_.load(); }, result, error);
        QMetaObject::invokeMethod(this, [this, ok, error, result] { estimateFinished(ok, QString::fromStdString(error), result); },
                                  Qt::QueuedConnection);
    });
}

void ExportDialog::estimateFinished(bool ok, const QString& error, const cl::ExportEstimate& result)
{
    estimating_ = false;
    setRunning(false);
    if (!ok) {
        status_->setText(error.isEmpty() ? "Estimate cancelled." : "Could not estimate.");
        if (!error.isEmpty())
            QMessageBox::warning(this, "Estimate", error);
        return;
    }
    status_->clear();
    const double mb = result.bytes / 1e6;
    const QString size = mb >= 1000 ? QString("%1 GB").arg(mb / 1000.0, 0, 'f', 2) : QString("%1 MB").arg(mb, 0, 'f', mb < 10 ? 1 : 0);
    const int secs = int(std::lround(result.seconds));
    const QString time = secs >= 60 ? QString("%1 min %2 s").arg(secs / 60).arg(secs % 60) : QString("%1 s").arg(std::max(1, secs));
    const double fps = result.seconds > 0 ? double(result.totalFrames) / result.seconds : 0.0;
    estimate_->setText(QString("About %1, about %2 to export (%3 frames/s). %4")
                           .arg(size, time).arg(fps, 0, 'f', 1)
                           .arg(result.exact ? "Measured on the whole timeline, loudness work not included."
                                             : QString("Measured on %1 frames in 3 slices; the real file can differ.").arg(result.sampleFrames)));
}

void ExportDialog::browse()
{
    const cl::ExportPreset* p = currentPreset();
    const QString ext = QString::fromStdString(p->extension);
    const QString file = QFileDialog::getSaveFileName(this, "Export to", path_->text(), QString("%1 files (*.%2)").arg(ext.toUpper(), ext));
    if (!file.isEmpty())
        path_->setText(file);
}

void ExportDialog::setRunning(bool running)
{
    running_ = running;
    exportButton_->setEnabled(!running);
    preset_->setEnabled(!running);
    estimateButton_->setEnabled(!running);
    if (running)
        encoder_->setEnabled(false);
    size_->setEnabled(!running);
    range_->setEnabled(!running);
    loudness_->setEnabled(!running && seq_->hasAudioClips());
    limitPeaks_->setEnabled(!running && seq_->hasAudioClips() && loudness_->currentData().toInt() == 0);
    rateMode_->setEnabled(!running);
    audioRate_->setEnabled(false); // switched back on below for presets that have an audio bit rate
    bitrate_->setEnabled(!running);
    quality_->setEnabled(!running);
    if (!running) {
        const cl::ExportPreset* base = cl::findPreset(preset_->currentData().toString().toStdString());
        const cl::ExportPreset* twin = base ? cl::gpuTwin(*base) : nullptr;
        encoder_->setEnabled(twin && cl::presetAvailable(*twin));
        const cl::ExportPreset* current = currentPreset();
        audioRate_->setEnabled(current && cl::presetHasAudioBitrate(*current));
        updateRateControls();
    }
    path_->setEnabled(!running);
    browseButton_->setEnabled(!running);
    closeButton_->setText(running ? "Cancel" : "Close");
}

void ExportDialog::startExport()
{
    const cl::ExportPreset* p = currentPreset();
    QString file = path_->text().trimmed();
    if (!p || file.isEmpty())
        return;
    QFileInfo fi(file);
    if (fi.suffix().compare(QString::fromStdString(p->extension), Qt::CaseInsensitive) != 0)
        file += "." + QString::fromStdString(p->extension);
    if (QFileInfo::exists(file)
        && QMessageBox::question(this, "Export", QString("%1 already exists. Replace it?").arg(QFileInfo(file).fileName()))
               != QMessageBox::Yes)
        return;

    QSettings settings;
    settings.setValue("export/lastDir", QFileInfo(file).absolutePath());
    settings.setValue("export/preset", preset_->currentData().toString());
    settings.setValue("export/encoder", encoder_->currentData().toString());

    if (worker_.joinable())
        worker_.join();
    cancel_ = false;
    showButton_->hide();
    setRunning(true);
    progress_->setValue(0);
    status_->setText("Rendering...");

    const cl::ExportPreset preset = *p;
    const std::string out = file.toStdString();
    cl::ExportOptions options = baseOptions();
    if (options.videoBitrateKbps > 0)
        QSettings().setValue("export/bitrateMbps", bitrate_->value());
    if (options.audioBitrateKbps > 0)
        QSettings().setValue("export/audioKbps", options.audioBitrateKbps);
    const int loudnessTarget = loudness_->currentData().toInt();
    QSettings().setValue("export/loudness", loudnessTarget);
    normalizing_ = loudnessTarget != 0 && loudness_->isEnabled();
    if (limitPeaks_->isEnabled())
        QSettings().setValue("export/limitPeaks", limitPeaks_->isChecked());
    options.limitTruePeak = seq_->hasAudioClips() && limitPeaks_->isChecked();
    if (normalizing_) {
        options.normalizeLoudness = true;
        options.targetLufs = targetLufs_ = loudnessTarget;
        options.measuredLufs = &measuredLufs_;
        options.appliedGainDb = &appliedGainDb_;
        options.resultLufs = &resultLufs_;
        options.resultTruePeakDb = &resultPeakDb_;
        options.limiterReductionDb = &limiterDb_;
    }
    worker_ = std::thread([this, preset, out, options, seq = seq_] {
        QElapsedTimer timer;
        timer.start();
        std::string error;
        const bool ok = cl::Exporter::run(*seq, preset, out, [this, &timer](int64_t done, int64_t total) {
            QMetaObject::invokeMethod(this, [this, done, total, ms = timer.elapsed()] {
                progress_->setValue(int(done));
                const double fps = done * 1000.0 / std::max<qint64>(1, ms);
                const double left = (total - done) / std::max(0.01, fps);
                status_->setText(QString("Frame %1 of %2  -  %3 fps  -  about %4 s left")
                                     .arg(done).arg(total).arg(fps, 0, 'f', 1).arg(int(left)));
            }, Qt::QueuedConnection);
            return !cancel_.load();
        }, error, options);
        const double seconds = timer.elapsed() / 1000.0;
        QMetaObject::invokeMethod(this, [this, ok, error, seconds] { finished(ok, QString::fromStdString(error), seconds); },
                                  Qt::QueuedConnection);
    });
    path_->setText(file);
}

void ExportDialog::finished(bool ok, const QString& error, double seconds)
{
    setRunning(false);
    if (ok) {
        progress_->setValue(progress_->maximum());
        QString text = QString("Done in %1 s").arg(seconds, 0, 'f', 1);
        if (normalizing_) {
            if (std::isfinite(measuredLufs_)) {
                text += QString(". Loudness was %1 LUFS; %2 %3 dB, now %4 LUFS with a true peak of %5 dBTP.")
                            .arg(measuredLufs_, 0, 'f', 1).arg(appliedGainDb_ >= 0 ? "raised by" : "lowered by")
                            .arg(std::abs(appliedGainDb_), 0, 'f', 1).arg(resultLufs_, 0, 'f', 1).arg(resultPeakDb_, 0, 'f', 1);
                if (limiterDb_ > 0.05)
                    text += QString(" The limiter turned peaks down by up to %1 dB.").arg(limiterDb_, 0, 'f', 1);
                if (std::abs(resultLufs_ - targetLufs_) > 0.5)
                    text += " The target was not reached: it would have needed more than 10 dB of limiting.";
            }
            else
                text += ". The sound is silent, so the loudness was left alone.";
        }
        status_->setText(text);
        showButton_->show();
    } else if (error.isEmpty()) {
        status_->setText("Export cancelled.");
        progress_->setValue(0);
    } else {
        status_->setText("Export failed.");
        QMessageBox::critical(this, "Export failed", error);
    }
}

void ExportDialog::reject()
{
    if (running_) {
        cancel_ = true; // the worker reports back through finished()
        return;
    }
    QDialog::reject();
}
