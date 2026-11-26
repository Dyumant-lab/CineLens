#pragma once

#include "engine/Model.h"

#include <QWidget>

class QLabel;

// Details of the selected media: file, video, colour and audio properties.
class MediaInfoPanel : public QWidget {
    Q_OBJECT
public:
    explicit MediaInfoPanel(QWidget* parent = nullptr);
    void showAsset(const cl::AssetPtr& asset, const QPixmap& thumbnail);

private:
    QLabel* thumb_ = nullptr;
    QLabel* text_ = nullptr;
};
