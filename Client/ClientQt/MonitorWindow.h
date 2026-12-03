#pragma once
#include "DeviceStore.h"
#include "../WatchSession.h"
#include <QElapsedTimer>
#include <QMainWindow>

class QLabel;
class QPushButton;
class RemoteView;
class QToolButton;

class MonitorWindow : public QMainWindow
{
public:
    explicit MonitorWindow(Device target);
    ~MonitorWindow() override;
    void ConnectDevice();
    const QUuid& DeviceId() const { return target_.id; }

protected:
    bool nativeEvent(const QByteArray& type, void* message, qintptr* result) override;
    void changeEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void UpdateWatch();
    void StopWatch();
    void UpdateFrameMeter();
    void SaveStreamOptions();
    void FlipMaximized();

    Device target_;
    WatchSession watch_;
    RemoteView* view_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* streamSize_ = nullptr;
    QLabel* frameMeter_ = nullptr;
    QPushButton* reconnect_ = nullptr;
    QToolButton* maximize_ = nullptr;
    WatchWire::StreamOptions options_;
    std::uint64_t lastFrameCount_ = 0;
    QElapsedTimer frameTimer_;
    unsigned generation_ = 0;
    bool prompting_ = false;
};
