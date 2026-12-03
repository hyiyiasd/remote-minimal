#pragma once
#include "../WatchSession.h"
#include <QElapsedTimer>
#include <QPointF>
#include <QWidget>
#include <functional>

class QPainter;

void DrawMonitor(QPainter& painter, const QRectF& bounds, const QColor& color);

class RemoteView : public QWidget
{
public:
    explicit RemoteView(QWidget* parent = nullptr);
    void SetFrame(std::shared_ptr<const WatchSession::Frame> frame);
    void SetStatus(QString title, QString detail);
    void ReleaseButtons();
    std::function<void(std::uint32_t, const MOUSEEV&)> onInput;

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    bool event(QEvent* event) override;

private:
    QRectF FrameRect() const;
    void Send(unsigned button, unsigned action, QPointF point);
    std::shared_ptr<const WatchSession::Frame> frame_;
    QString title_, detail_;
    unsigned pressed_ = 0;
    QPointF lastPoint_;
    QElapsedTimer lastMove_;
};
