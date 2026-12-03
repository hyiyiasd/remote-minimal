#include "RemoteView.h"
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <algorithm>

void DrawMonitor(QPainter& painter, const QRectF& bounds, const QColor& color)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    const auto screen = bounds.adjusted(1, 1, -1, -bounds.height() * .25);
    painter.drawRoundedRect(screen, 2, 2);
    const qreal x = bounds.center().x();
    const qreal bottom = bounds.bottom() - 1;
    painter.drawLine(QPointF(x, screen.bottom()), QPointF(x, bottom));
    painter.drawLine(QPointF(x - bounds.width() * .22, bottom), QPointF(x + bounds.width() * .22, bottom));
    painter.restore();
}

RemoteView::RemoteView(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("remoteView"));
    setAccessibleName(QStringLiteral("远程画面"));
    setMinimumHeight(270);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
}

void RemoteView::SetFrame(std::shared_ptr<const WatchSession::Frame> frame)
{
    if (frame_ && (!frame || frame_->display.epoch != frame->display.epoch))
        ReleaseButtons();
    frame_ = std::move(frame);
    update();
}

void RemoteView::SetStatus(QString title, QString detail)
{
    if (title_ == title && detail_ == detail)
        return;
    title_ = std::move(title);
    detail_ = std::move(detail);
    setAccessibleDescription(title_);
    update();
}

QRectF RemoteView::FrameRect() const
{
    if (!frame_ || width() == 0 || height() == 0)
        return {};
    QSize shape(frame_->display.width, frame_->display.height);
    shape.scale(size(), Qt::KeepAspectRatio);
    return QRectF((width() - shape.width()) / 2.0, (height() - shape.height()) / 2.0,
                  shape.width(), shape.height());
}

void RemoteView::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    if (frame_)
    {
        painter.fillRect(rect(), QColor(QStringLiteral("#0c1514")));
        const auto& display = frame_->display;
        const QImage image(frame_->bgra.data(), int(display.width), int(display.height),
                           qsizetype(display.width) * 4, QImage::Format_ARGB32);
        painter.drawImage(FrameRect(), image);
        return;
    }
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(rect()), 10, 10);
    painter.setClipPath(clip);
    const QPointF center(width() / 2.0, height() / 2.0);
    QRadialGradient gradient(center, width() * .58);
    gradient.setColorAt(0, QColor(QStringLiteral("#254b40")));
    gradient.setColorAt(1, QColor(QStringLiteral("#122521")));
    painter.fillRect(rect(), gradient);
    painter.setPen(QColor(189, 224, 210, 10));
    for (int x = 0; x < width(); x += 24)
        painter.drawLine(x, 0, x, height());
    for (int y = 0; y < height(); y += 24)
        painter.drawLine(0, y, width(), y);

    painter.setPen(QColor(QStringLiteral("#c4d9d2")));
    painter.drawText(QRect(15, 13, width() - 30, 23), Qt::AlignLeft | Qt::AlignVCenter,
                     QStringLiteral("远程画面"));
    const QRectF mark(center.x() - 25, center.y() - 58, 50, 50);
    painter.setPen(QColor(QStringLiteral("#5a8474")));
    painter.setBrush(QColor(QStringLiteral("#20463b")));
    painter.drawRoundedRect(mark, 12, 12);
    DrawMonitor(painter, mark.adjusted(12, 12, -12, -12), QColor(QStringLiteral("#a7edcf")));

    QFont heading = font();
    heading.setPointSize(13);
    heading.setBold(true);
    painter.setFont(heading);
    painter.setPen(QColor(QStringLiteral("#e6f3ed")));
    painter.drawText(QRectF(14, center.y() + 2, width() - 28, 26), Qt::AlignCenter, title_);
    painter.setFont(font());
    painter.setPen(QColor(QStringLiteral("#c4d9d2")));
    painter.drawText(QRectF(14, center.y() + 31, width() - 28, 48),
                     Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, detail_);
}

namespace
{
unsigned ButtonIndex(Qt::MouseButton button)
{
    switch (button)
    {
    case Qt::LeftButton: return 0;
    case Qt::RightButton: return 1;
    case Qt::MiddleButton: return 2;
    default: return 3;
    }
}
}

void RemoteView::Send(unsigned button, unsigned action, QPointF point)
{
    if (!frame_ || !onInput)
        return;
    const auto area = FrameRect();
    if (area.isEmpty())
        return;
    const auto& screen = frame_->display;
    const auto x = std::clamp((point.x() - area.left()) / area.width(), 0.0, 1.0);
    const auto y = std::clamp((point.y() - area.top()) / area.height(), 0.0, 1.0);
    MOUSEEV mouse;
    mouse.nButton = static_cast<std::uint16_t>(button);
    mouse.nAction = static_cast<std::uint16_t>(action);
    mouse.ptXY.x = std::min(int(x * screen.desktopWidth), int(screen.desktopWidth) - 1);
    mouse.ptXY.y = std::min(int(y * screen.desktopHeight), int(screen.desktopHeight) - 1);
    lastPoint_ = point;
    onInput(screen.epoch, mouse);
}

void RemoteView::mouseMoveEvent(QMouseEvent* event)
{
    if (pressed_ || FrameRect().contains(event->position()))
    {
        lastPoint_ = event->position();
        if (!lastMove_.isValid() || lastMove_.elapsed() >= 30)
        {
            lastMove_.start();
            Send(4, 0, lastPoint_);
        }
    }
}

void RemoteView::mousePressEvent(QMouseEvent* event)
{
    const auto button = ButtonIndex(event->button());
    if (button < 3 && FrameRect().contains(event->position()))
    {
        pressed_ |= 1u << button;
        Send(button, 2, event->position());
    }
}

void RemoteView::mouseDoubleClickEvent(QMouseEvent* event)
{
    mousePressEvent(event);
}

void RemoteView::mouseReleaseEvent(QMouseEvent* event)
{
    const auto button = ButtonIndex(event->button());
    if (button < 3 && (pressed_ & (1u << button)))
    {
        pressed_ &= ~(1u << button);
        Send(button, 3, event->position());
    }
}

void RemoteView::ReleaseButtons()
{
    const auto pressed = pressed_;
    pressed_ = 0;
    for (unsigned button = 0; button < 3; ++button)
        if (pressed & (1u << button))
            Send(button, 3, lastPoint_);
}

bool RemoteView::event(QEvent* event)
{
    if (event->type() == QEvent::UngrabMouse)
        ReleaseButtons();
    return QWidget::event(event);
}
