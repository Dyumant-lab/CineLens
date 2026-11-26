#pragma once

#include "engine/Model.h"

#include <QListWidget>
#include <QPixmap>

#include <map>

inline constexpr const char* kAssetMimeType = "application/x-cinelens-asset";

// Imported media as thumbnail cards. Double-click a card to add it to the timeline,
// double-click empty space to import, drag cards to the timeline, drop files from Explorer.
class MediaBin : public QListWidget {
    Q_OBJECT
public:
    explicit MediaBin(QWidget* parent = nullptr);

    void addAsset(const cl::AssetPtr& asset);
    void clearAll(); // new / opened project
    QPixmap thumbnail(int assetId) const;
    void selectAsset(int assetId);
    int selectedAssetId() const; // 0 when nothing is selected

signals:
    void assetActivated(int assetId);
    void assetSelected(int assetId); // 0 when nothing is selected
    void importRequested();
    void filesDropped(const QStringList& paths);

protected:
    QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override;
    QStringList mimeTypes() const override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragMoveEvent(QDragMoveEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent* e) override;
    void dropEvent(QDropEvent* e) override;
    void paintEvent(QPaintEvent* e) override;

private:
    std::map<int, QPixmap> thumbnails_;
    bool dropHover_ = false;
};
