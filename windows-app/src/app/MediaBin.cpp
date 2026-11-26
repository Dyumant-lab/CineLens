#include "MediaBin.h"

#include "Icons.h"
#include "Theme.h"
#include "engine/Renderer.h"

#include <QDragEnterEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>

#include <cmath>

namespace {

constexpr int kThumbW = 192, kThumbH = 108;
constexpr int kCardW = kThumbW + 12, kCardH = kThumbH + 34;
enum Role { AssetIdRole = Qt::UserRole, DurationRole, BadgeRole, AudioOnlyRole };

QPixmap makeThumbnail(const cl::MediaAsset& asset)
{
    QImage img(kThumbW, kThumbH, QImage::Format_RGBA8888);
    const double at = std::min(1.0, asset.duration * 0.1);
    if (!cl::PreviewRenderer::renderAssetFrame(asset, at, kThumbW, kThumbH, img.bits(), int(img.bytesPerLine()))) {
        img.fill(QColor(0x1d, 0x33, 0x29)); // audio-only: green card
    }
    return QPixmap::fromImage(img);
}

QString durationText(double seconds)
{
    const int s = int(seconds);
    return s >= 3600 ? QString("%1:%2:%3").arg(s / 3600).arg(s / 60 % 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'))
                     : QString("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
}

QString resolutionBadge(const cl::MediaAsset& a)
{
    if (!a.hasVideo)
        return "AUDIO";
    const int longSide = std::max(a.width, a.height), shortSide = std::min(a.width, a.height);
    if (longSide >= 3800) return "4K";
    if (longSide >= 2500) return "2.7K";
    if (shortSide >= 1080) return "HD";
    if (shortSide >= 720) return "720p";
    return QString("%1p").arg(shortSide);
}

QString describe(const cl::MediaAsset& a)
{
    QStringList lines;
    lines << "<b>" + QString::fromStdString(a.name).toHtmlEscaped() + "</b>";
    if (a.hasVideo) {
        if (a.isStill)
            lines << QString("%1 x %2  |  still image  |  %3").arg(a.width).arg(a.height)
                         .arg(QString::fromStdString(a.videoCodec).toUpper());
        else
            lines << QString("%1 x %2  |  %3 fps  |  %4 %5-bit")
                         .arg(a.width).arg(a.height)
                         .arg(QString::fromStdString(cl::formatFrameRate(a.frameRate)))
                         .arg(QString::fromStdString(a.videoCodec).toUpper()).arg(a.bitDepth);
        if (a.variableFrameRate)
            lines << QString("Variable frame rate (%1 fps average), edited at %2 fps")
                         .arg(a.measuredFps, 0, 'f', 2).arg(QString::fromStdString(cl::formatFrameRate(a.frameRate)));
    }
    if (a.hasAudio)
        lines << QString("Audio: %1, %2 kHz, %3 ch").arg(QString::fromStdString(a.audioCodec).toUpper())
                     .arg(a.audioSampleRate / 1000.0).arg(a.audioChannels);
    if (!a.isStill)
        lines << "Duration: " + durationText(a.duration);
    lines << "<span style='color:#8a8f99'>Double-click to add to the timeline</span>";
    return lines.join("<br>");
}

class CardDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {kCardW, kCardH}; }

    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const override
    {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const bool selected = opt.state & QStyle::State_Selected;
        const bool hover = opt.state & QStyle::State_MouseOver;
        const QRect card = opt.rect.adjusted(4, 4, -4, -4);

        if (selected || hover) {
            p->setPen(Qt::NoPen);
            p->setBrush(selected ? QColor(0x2b, 0x3a, 0x55) : QColor(0x2a, 0x2d, 0x33));
            p->drawRoundedRect(card.adjusted(-2, -2, 2, 2), 7, 7);
        }

        const QRect thumb(card.x() + (card.width() - kThumbW) / 2, card.y(), kThumbW, kThumbH);
        QPainterPath clip;
        clip.addRoundedRect(thumb, 5, 5);
        p->setClipPath(clip);
        p->drawPixmap(thumb, index.data(Qt::DecorationRole).value<QPixmap>());
        if (index.data(AudioOnlyRole).toBool())
            icons::get(icons::Id::Audio, QColor(0x5f, 0xc8, 0x8c)).paint(p, thumb.adjusted(70, 28, -70, -28));
        p->setClipping(false);
        if (selected) {
            p->setPen(QPen(QColor(theme::kAccent), 2));
            p->setBrush(Qt::NoBrush);
            p->drawRoundedRect(QRectF(thumb).adjusted(1, 1, -1, -1), 5, 5);
        }

        // Badges: resolution top-left, duration bottom-right.
        QFont badgeFont = opt.font;
        badgeFont.setPointSizeF(7.5);
        badgeFont.setBold(true);
        p->setFont(badgeFont);
        auto badge = [&](const QString& text, bool topLeft) {
            const QFontMetrics fm(badgeFont);
            const QRect r(0, 0, fm.horizontalAdvance(text) + 10, fm.height() + 2);
            const QRect placed = topLeft ? r.translated(thumb.topLeft() + QPoint(6, 6))
                                         : r.translated(thumb.bottomRight() - QPoint(r.width() + 5, r.height() + 5));
            p->setPen(Qt::NoPen);
            p->setBrush(QColor(0, 0, 0, 170));
            p->drawRoundedRect(placed, 3, 3);
            p->setPen(Qt::white);
            p->drawText(placed, Qt::AlignCenter, text);
        };
        badge(index.data(BadgeRole).toString(), true);
        badge(index.data(DurationRole).toString(), false);

        QFont nameFont = opt.font;
        p->setFont(nameFont);
        p->setPen(selected ? QColor(Qt::white) : QColor(theme::kText));
        const QRect nameRect(thumb.x(), thumb.bottom() + 6, kThumbW, 18);
        p->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(nameFont).elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideMiddle, kThumbW));
        p->restore();
    }
};

} // namespace

MediaBin::MediaBin(QWidget* parent) : QListWidget(parent)
{
    setViewMode(QListView::IconMode);
    setItemDelegate(new CardDelegate(this));
    setGridSize(QSize(kCardW + 8, kCardH + 8));
    setUniformItemSizes(true);
    setResizeMode(QListView::Adjust);
    setMovement(QListView::Static);
    setSpacing(0);
    setMouseTracking(true);
    setDragEnabled(true);
    setAcceptDrops(true);
    setDragDropMode(QAbstractItemView::DragDrop);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setContentsMargins(6, 6, 6, 6);
    setViewportMargins(6, 8, 6, 6);
    connect(this, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem* item) { emit assetActivated(item->data(AssetIdRole).toInt()); });
    connect(this, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem* item) { emit assetSelected(item ? item->data(AssetIdRole).toInt() : 0); });
}

void MediaBin::clearAll()
{
    clear();
    thumbnails_.clear();
}

int MediaBin::selectedAssetId() const
{
    const QListWidgetItem* it = currentItem();
    return it && it->isSelected() ? it->data(AssetIdRole).toInt() : 0;
}

void MediaBin::selectAsset(int assetId)
{
    for (int i = 0; i < count(); ++i)
        if (item(i)->data(AssetIdRole).toInt() == assetId) {
            setCurrentItem(item(i));
            scrollToItem(item(i));
            return;
        }
}

void MediaBin::addAsset(const cl::AssetPtr& asset)
{
    const QPixmap thumb = makeThumbnail(*asset);
    thumbnails_[asset->id] = thumb;
    auto* item = new QListWidgetItem(QString::fromStdString(asset->name), this);
    item->setData(Qt::DecorationRole, thumb);
    item->setData(AssetIdRole, asset->id);
    item->setData(DurationRole, asset->isStill ? QString("IMAGE") : durationText(asset->duration));
    item->setData(BadgeRole, asset->offline ? QString("OFFLINE") : resolutionBadge(*asset));
    if (asset->offline)
        item->setForeground(QColor(0xff, 0x6b, 0x6b));
    item->setData(AudioOnlyRole, !asset->hasVideo);
    item->setToolTip(describe(*asset));
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
    item->setSizeHint(QSize(kCardW, kCardH));
}

QPixmap MediaBin::thumbnail(int assetId) const
{
    auto it = thumbnails_.find(assetId);
    return it == thumbnails_.end() ? QPixmap() : it->second;
}

QStringList MediaBin::mimeTypes() const
{
    return {kAssetMimeType, "text/uri-list"};
}

QMimeData* MediaBin::mimeData(const QList<QListWidgetItem*>& items) const
{
    auto* data = new QMimeData;
    if (!items.isEmpty())
        data->setData(kAssetMimeType, QByteArray::number(items.first()->data(AssetIdRole).toInt()));
    return data;
}

void MediaBin::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (!itemAt(e->position().toPoint())) {
        emit importRequested(); // empty space: open the file picker
        return;
    }
    QListWidget::mouseDoubleClickEvent(e);
}

void MediaBin::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasUrls()) {
        dropHover_ = true;
        viewport()->update();
        e->acceptProposedAction();
    } else {
        QListWidget::dragEnterEvent(e);
    }
}

void MediaBin::dragMoveEvent(QDragMoveEvent* e)
{
    if (e->mimeData()->hasUrls())
        e->acceptProposedAction();
    else
        QListWidget::dragMoveEvent(e);
}

void MediaBin::dragLeaveEvent(QDragLeaveEvent* e)
{
    dropHover_ = false;
    viewport()->update();
    QListWidget::dragLeaveEvent(e);
}

void MediaBin::dropEvent(QDropEvent* e)
{
    dropHover_ = false;
    viewport()->update();
    if (!e->mimeData()->hasUrls())
        return; // rearranging inside the bin does nothing
    QStringList paths;
    for (const QUrl& url : e->mimeData()->urls())
        if (url.isLocalFile())
            paths << url.toLocalFile();
    e->acceptProposedAction();
    if (!paths.isEmpty())
        emit filesDropped(paths);
}

void MediaBin::paintEvent(QPaintEvent* e)
{
    QListWidget::paintEvent(e);
    QPainter p(viewport());
    p.setRenderHint(QPainter::Antialiasing);
    if (count() == 0) {
        p.fillRect(viewport()->rect(), QColor(theme::kPanel));
        const QRect box = viewport()->rect().adjusted(6, 6, -6, -6);
        p.setPen(QPen(QColor(dropHover_ ? theme::kAccent : 0x3a3e46), 1.5, Qt::DashLine));
        p.setBrush(dropHover_ ? QBrush(QColor(76, 141, 255, 25)) : QBrush(Qt::NoBrush));
        p.drawRoundedRect(box, 10, 10);
        const QPoint c = box.center();
        icons::get(icons::Id::Import, QColor(theme::kTextDim)).paint(&p, QRect(c.x() - 20, c.y() - 50, 40, 40));
        p.setPen(QColor(theme::kText));
        QFont f = font();
        f.setPointSizeF(10.5);
        p.setFont(f);
        p.drawText(QRect(box.x(), c.y() - 2, box.width(), 22), Qt::AlignCenter, "Drop video or audio files here");
        p.setPen(QColor(theme::kTextDim));
        f.setPointSizeF(9);
        p.setFont(f);
        p.drawText(QRect(box.x(), c.y() + 22, box.width(), 20), Qt::AlignCenter, "or double-click to browse  (Ctrl+I)");
    } else if (dropHover_) {
        p.setPen(QPen(QColor(theme::kAccent), 2));
        p.setBrush(QColor(76, 141, 255, 20));
        p.drawRoundedRect(viewport()->rect().adjusted(2, 2, -2, -2), 8, 8);
    }
}
