#pragma once

#include <QImage>
#include <QWidget>

// Shows the current preview frame, letterboxed, on a black background.
class ViewerWidget : public QWidget {
    Q_OBJECT
public:
    explicit ViewerWidget(QWidget* parent = nullptr);

    void setFrame(const QImage& image);
    const QImage& frame() const { return frame_; }
    void setPlaceholder(const QString& text);
    // Safe-area guides over the picture: action safe (93 %) and title safe (90 %). On vertical frames
    // the zones that Reels / Shorts / TikTok cover with their own buttons and captions are shaded.
    void setGuides(bool on);
    bool guides() const { return guides_; }

    // Click-to-pick mode (motion tracking): the next click on the picture is reported once, as fractions of the frame.
    void setPickMode(bool on);

signals:
    void pointClicked(double x, double y);
    void viewportResized(QSize devicePixels);
    void filesDropped(const QStringList& paths);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    QImage frame_;
    QString placeholder_;
    bool guides_ = false;
    bool pickMode_ = false;
};
