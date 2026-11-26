#include "MediaInfoPanel.h"

#include "Theme.h"

#include <QDateTime>
#include <QFileInfo>
#include <QLabel>
#include <QLocale>
#include <QScrollArea>
#include <QVBoxLayout>

#include <cmath>
#include <numeric>

namespace {

QString bytes(int64_t n)
{
    if (n <= 0)
        return "-";
    if (n >= (int64_t(1) << 30))
        return QString("%1 GB").arg(n / double(int64_t(1) << 30), 0, 'f', 2);
    return QString("%1 MB").arg(n / double(1 << 20), 0, 'f', 1);
}

QString bitrate(int64_t bps)
{
    if (bps <= 0)
        return "-";
    return bps >= 1000000 ? QString("%1 Mbps").arg(bps / 1e6, 0, 'f', 1) : QString("%1 kbps").arg(bps / 1000);
}

QString aspect(int w, int h)
{
    if (w <= 0 || h <= 0)
        return "";
    const int g = std::gcd(w, h);
    int a = w / g, b = h / g;
    if (a > 50 || b > 50) // e.g. 1.85 or 2.39 cinema widths
        return QString("%1:1").arg(double(w) / h, 0, 'f', 2);
    return QString("%1:%2").arg(a).arg(b);
}

QString section(const QString& title)
{
    return QString("<tr><td colspan=2 style='padding-top:12px; padding-bottom:4px; color:#4c8dff; font-weight:600;'>%1</td></tr>")
        .arg(title.toUpper());
}

QString row(const QString& key, const QString& value)
{
    if (value.isEmpty())
        return {};
    return QString("<tr><td style='color:#8a8f99; padding:2px 10px 2px 0; white-space:nowrap;' valign=top>%1</td>"
                   "<td style='color:#d7dae0; padding:2px 0;'>%2</td></tr>")
        .arg(key, value.toHtmlEscaped());
}

} // namespace

MediaInfoPanel::MediaInfoPanel(QWidget* parent) : QWidget(parent)
{
    setMinimumWidth(220);
    auto* inner = new QWidget;
    auto* l = new QVBoxLayout(inner);
    l->setContentsMargins(12, 10, 12, 12);
    l->setSpacing(6);
    thumb_ = new QLabel;
    thumb_->setAlignment(Qt::AlignCenter);
    thumb_->setStyleSheet("background: #141518; border-radius: 6px;");
    thumb_->setFixedHeight(120);
    text_ = new QLabel;
    text_->setTextFormat(Qt::RichText);
    text_->setWordWrap(true);
    text_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    text_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    l->addWidget(thumb_);
    l->addWidget(text_, 1);

    auto* scroll = new QScrollArea;
    scroll->setWidget(inner);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet("QScrollArea { background: #1b1d21; } QScrollArea > QWidget > QWidget { background: #1b1d21; }");
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(scroll);
    showAsset(nullptr, {});
}

void MediaInfoPanel::showAsset(const cl::AssetPtr& asset, const QPixmap& thumbnail)
{
    if (!asset) {
        thumb_->hide();
        text_->setText("<div style='color:#6e737d; padding-top:30px;' align=center>Click a clip to see its details</div>");
        return;
    }
    const cl::MediaAsset& a = *asset;
    thumb_->setVisible(!thumbnail.isNull());
    if (!thumbnail.isNull())
        thumb_->setPixmap(thumbnail.scaledToHeight(116, Qt::SmoothTransformation));

    const QFileInfo fi(QString::fromStdString(a.path));
    const int secs = int(a.duration);
    QString html = "<div style='font-weight:600; font-size:10pt; color:#f1f3f5;'>" + fi.fileName().toHtmlEscaped() + "</div><table width=100%>";

    html += section("File");
    html += row("Folder", fi.absolutePath());
    html += row("Size", bytes(a.fileSize));
    html += row("Format", QString::fromStdString(a.container));
    html += row("Duration", QString("%1:%2:%3  (%4 s)").arg(secs / 3600, 2, 10, QChar('0')).arg(secs / 60 % 60, 2, 10, QChar('0'))
                                .arg(secs % 60, 2, 10, QChar('0')).arg(a.duration, 0, 'f', 3));
    html += row("Bitrate", bitrate(a.bitRate));
    // Files store UTC ("2026-10-15T04:35:19.000000Z"); show it in local time.
    QDateTime recorded = QDateTime::fromString(QString::fromStdString(a.creationTime), Qt::ISODateWithMs);
    if (!recorded.isValid())
        recorded = QDateTime::fromString(QString::fromStdString(a.creationTime), Qt::ISODate);
    html += row("Recorded", recorded.isValid() ? QLocale().toString(recorded.toLocalTime(), "d MMM yyyy, h:mm AP")
                                               : QString::fromStdString(a.creationTime));
    html += row("Device", QString::fromStdString(a.device));

    if (a.hasVideo) {
        html += section("Video");
        QString res = QString("%1 x %2  (%3)").arg(a.width).arg(a.height).arg(aspect(a.displayWidth(), a.height));
        if (a.displayWidth() != a.width)
            res += QString(", anamorphic -> %1 wide").arg(a.displayWidth());
        html += row("Resolution", res);
        QString rate = QString::fromStdString(cl::formatFrameRate(a.frameRate)) + " fps";
        if (a.variableFrameRate)
            rate += QString("  (variable, average %1)").arg(a.measuredFps, 0, 'f', 2);
        html += row("Frame rate", rate);
        QString codec = QString::fromStdString(a.videoCodec).toUpper();
        if (!a.videoProfile.empty())
            codec += " " + QString::fromStdString(a.videoProfile);
        html += row("Codec", codec);
        html += row("Pixels", QString("%1  (%2-bit)").arg(QString::fromStdString(a.pixelFormat)).arg(a.bitDepth));
        html += row("Colour", QString::fromStdString(a.colorDescription));
        html += row("Bitrate", bitrate(a.videoBitRate));
        if (a.rotation)
            html += row("Rotation", QString("%1 degrees").arg(a.rotation));
    }
    if (a.hasAudio) {
        html += section("Audio");
        html += row("Codec", QString::fromStdString(a.audioCodec).toUpper());
        html += row("Sample rate", QString("%1 kHz").arg(a.audioSampleRate / 1000.0));
        html += row("Channels", QString("%1  (%2)").arg(a.audioChannels).arg(QString::fromStdString(a.audioLayout)));
        html += row("Bitrate", bitrate(a.audioBitRate));
    }
    html += "</table>";
    text_->setText(html);
}
