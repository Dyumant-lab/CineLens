#include "ViewerWidget.h"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>

ViewerWidget::ViewerWidget(QWidget* parent) : QWidget(parent)
{
    setAcceptDrops(true);
    setMinimumSize(200, 90);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

void ViewerWidget::setFrame(const QImage& image)
{
    frame_ = image;
    update();
}

void ViewerWidget::setGuides(bool on)
{
    guides_ = on;
    update();
}

void ViewerWidget::setPickMode(bool on)
{
    pickMode_ = on;
    setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor);
}

void ViewerWidget::mousePressEvent(QMouseEvent* e)
{
    if (!pickMode_ || frame_.isNull() || e->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(e);
        return;
    }
    const QSizeF avail = QSizeF(size()) - QSizeF(16, 16);
    const QSizeF fitted = QSizeF(frame_.size()).scaled(avail, Qt::KeepAspectRatio);
    const QRectF target((width() - fitted.width()) / 2, (height() - fitted.height()) / 2, fitted.width(), fitted.height());
    if (!target.contains(e->position()))
        return;
    setPickMode(false);
    emit pointClicked((e->position().x() - target.left()) / target.width(), (e->position().y() - target.top()) / target.height());
}

void ViewerWidget::setPlaceholder(const QString& text)
{
    placeholder_ = text;
    update();
}

void ViewerWidget::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(0x10, 0x11, 0x13));
    if (!frame_.isNull()) {
        // The frame (including its own black letterbox) on a slightly lighter surround,
        // so the picture edge is visible as in Resolve/Premiere.
        const QSizeF avail = QSizeF(size()) - QSizeF(16, 16);
        const QSizeF fitted = QSizeF(frame_.size()).scaled(avail, Qt::KeepAspectRatio);
        const QRectF target((width() - fitted.width()) / 2, (height() - fitted.height()) / 2, fitted.width(), fitted.height());
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(target, frame_);
        if (guides_) {
            auto inset = [&](double k) {
                const double dx = target.width() * (1 - k) / 2, dy = target.height() * (1 - k) / 2;
                return target.adjusted(dx, dy, -dx, -dy);
            };
            if (frame_.height() > frame_.width() * 1.5) { // vertical video
                p.fillRect(QRectF(target.left(), target.top(), target.width(), target.height() * 0.10), QColor(255, 80, 80, 45));
                p.fillRect(QRectF(target.left(), target.bottom() - target.height() * 0.22, target.width(), target.height() * 0.22),
                           QColor(255, 80, 80, 45));
                p.fillRect(QRectF(target.right() - target.width() * 0.15, target.top() + target.height() * 0.45, target.width() * 0.15,
                                  target.height() * 0.33), QColor(255, 80, 80, 45));
            }
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(255, 255, 255, 150), 1, Qt::DashLine));
            p.drawRect(inset(0.93));
            p.setPen(QPen(QColor(120, 190, 255, 190), 1, Qt::DashLine));
            p.drawRect(inset(0.90));
            p.setPen(QColor(255, 255, 255, 110));
            p.drawLine(QPointF(target.center().x() - 6, target.center().y()), QPointF(target.center().x() + 6, target.center().y()));
            p.drawLine(QPointF(target.center().x(), target.center().y() - 6), QPointF(target.center().x(), target.center().y() + 6));
        }
    } else if (!placeholder_.isEmpty()) {
        QFont f = font();
        f.setPointSizeF(11);
        p.setFont(f);
        p.setPen(QColor(0x6e, 0x73, 0x7d));
        p.drawText(rect(), Qt::AlignCenter, placeholder_);
    }
}

void ViewerWidget::resizeEvent(QResizeEvent*)
{
    const qreal dpr = devicePixelRatioF();
    emit viewportResized(QSize(int((width() - 16) * dpr), int((height() - 16) * dpr))); // 8 px surround
}

void ViewerWidget::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void ViewerWidget::dropEvent(QDropEvent* e)
{
    QStringList paths;
    for (const QUrl& url : e->mimeData()->urls())
        if (url.isLocalFile())
            paths << url.toLocalFile();
    if (!paths.isEmpty())
        emit filesDropped(paths);
}
