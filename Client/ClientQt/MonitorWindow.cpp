#include "MonitorWindow.h"
#include "WindowSizing.h"
#include "PairingDialog.h"
#include "RemoteView.h"
#include <QCloseEvent>
#include <QActionGroup>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>
#include <algorithm>
#include <utility>

namespace
{
const auto RateKey = QStringLiteral("monitor/frameRate");
const auto HeightKey = QStringLiteral("monitor/resolution");
const auto BitrateKey = QStringLiteral("monitor/bitrateMbps");

class CaptionGrip : public QWidget
{
public:
    using QWidget::QWidget;

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && window()->windowHandle() &&
            window()->windowHandle()->startSystemMove())
            event->accept();
        else
            QWidget::mousePressEvent(event);
    }

};

QToolButton* CaptionButton(const char* name, const QString& symbol, const QString& label)
{
    auto* button = new QToolButton;
    button->setObjectName(QString::fromLatin1(name));
    button->setProperty("captionControl", true);
    button->setText(symbol);
    button->setAccessibleName(label);
    button->setToolTip(label);
    button->setFixedSize(42, 34);
    return button;
}
}

MonitorWindow::MonitorWindow(Device target)
    : QMainWindow(nullptr, Qt::Window | Qt::FramelessWindowHint), target_(std::move(target))
{
    setObjectName(QStringLiteral("monitorWindow"));
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("%1 · 监控控制").arg(target_.name));
    resize(1000, 670);
    setMinimumSize(580, 400);
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);

    auto* panel = new QWidget;
    setCentralWidget(panel);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);

    auto* caption = new QWidget;
    caption->setObjectName(QStringLiteral("monitorTitleBar"));
    auto* toolbar = new QHBoxLayout(caption);
    toolbar->setContentsMargins(8, 0, 0, 0);
    toolbar->setSpacing(6);
    auto* grip = new CaptionGrip;
    auto* gripLayout = new QHBoxLayout(grip);
    gripLayout->setContentsMargins(4, 0, 0, 0);
    gripLayout->setSpacing(10);
    auto* title = new QLabel(windowTitle());
    title->setObjectName(QStringLiteral("monitorCaption"));
    title->setTextFormat(Qt::PlainText);
    title->setAttribute(Qt::WA_TransparentForMouseEvents);
    title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    gripLayout->addWidget(title, 1);
    status_ = new QLabel(QStringLiteral("等待配对"));
    status_->setObjectName(QStringLiteral("monitorStatus"));
    status_->setAttribute(Qt::WA_TransparentForMouseEvents);
    gripLayout->addWidget(status_);
    streamSize_ = new QLabel;
    streamSize_->setObjectName(QStringLiteral("monitorStreamSize"));
    streamSize_->setAttribute(Qt::WA_TransparentForMouseEvents);
    streamSize_->hide();
    gripLayout->addWidget(streamSize_);
    frameMeter_ = new QLabel;
    frameMeter_->setObjectName(QStringLiteral("monitorFps"));
    frameMeter_->setAttribute(Qt::WA_TransparentForMouseEvents);
    frameMeter_->setToolTip(QStringLiteral("近一秒实际解码的帧数"));
    frameMeter_->hide();
    gripLayout->addWidget(frameMeter_);
    toolbar->addWidget(grip, 1);

    reconnect_ = new QPushButton(QStringLiteral("重新连接"));
    reconnect_->setObjectName(QStringLiteral("reconnect"));
    reconnect_->setProperty("captionAction", true);
    toolbar->addWidget(reconnect_);

    auto* settings = new QToolButton;
    settings->setObjectName(QStringLiteral("monitorSettings"));
    settings->setProperty("captionAction", true);
    settings->setText(QStringLiteral("设置"));
    settings->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(settings);
    const QSettings preferences;
    const auto height = preferences.value(HeightKey, options_.height).toUInt();
    const auto fps = preferences.value(RateKey, options_.fps).toUInt();
    const auto mbps = preferences.value(BitrateKey, options_.mbps).toUInt();
    if (WatchWire::ValidVideoHeight(height))
        options_.height = static_cast<std::uint16_t>(height);
    if (WatchWire::ValidFrameRate(fps))
        options_.fps = static_cast<std::uint8_t>(std::min(fps, WatchWire::MaxFrameRate(options_.height)));
    if (mbps <= WatchWire::MaxBitrateMbps)
        options_.mbps = static_cast<std::uint8_t>(mbps);

    auto* refreshRates = menu->addMenu(QStringLiteral("刷新率"));
    refreshRates->setObjectName(QStringLiteral("refreshRateMenu"));
    auto* rates = new QActionGroup(refreshRates);
    rates->setExclusive(true);
    for (const auto value : WatchWire::FrameRates)
    {
        auto* action = refreshRates->addAction(QStringLiteral("%1 Hz").arg(value));
        action->setCheckable(true);
        action->setData(value);
        rates->addAction(action);
    }
    auto* resolution = menu->addMenu(QStringLiteral("分辨率"));
    resolution->setObjectName(QStringLiteral("resolutionMenu"));
    auto* resolutions = new QActionGroup(resolution);
    for (const auto value : WatchWire::VideoHeights)
    {
        auto* action = resolution->addAction(value == 1440 ? QStringLiteral("2K（2560×1440）") :
                                             QStringLiteral("%1p").arg(value));
        action->setCheckable(true);
        action->setData(value);
        resolutions->addAction(action);
    }

    auto* bitrate = menu->addMenu(QStringLiteral("目标码率"));
    bitrate->setObjectName(QStringLiteral("bitrateMenu"));
    auto* recommended = bitrate->addAction(QString());
    recommended->setObjectName(QStringLiteral("recommendedBitrate"));
    auto* manual = bitrate->addAction(QString());
    manual->setObjectName(QStringLiteral("manualBitrate"));
    auto* bitrates = new QActionGroup(bitrate);
    for (auto* action : {recommended, manual})
    {
        action->setCheckable(true);
        bitrates->addAction(action);
    }

    const auto updateMenu = [this, rates, resolutions, recommended, manual] {
        for (auto* action : rates->actions())
        {
            const auto rate = action->data().toUInt();
            const bool compatible = rate <= WatchWire::MaxFrameRate(options_.height);
            action->setEnabled(compatible);
            action->setText(compatible ? QStringLiteral("%1 Hz").arg(rate) :
                QStringLiteral("%1 Hz（2K 最高 60 Hz）").arg(rate));
            action->setChecked(rate == options_.fps);
        }
        for (auto* action : resolutions->actions())
            action->setChecked(action->data().toUInt() == options_.height);
        const auto current = watch_.CurrentBitrate();
        recommended->setText(!options_.mbps && current ?
            QStringLiteral("自动（当前目标 %1 Mbps）").arg(current / 1000000.0, 0, 'f', 1) :
            QStringLiteral("自动（适应网络）"));
        manual->setText(options_.mbps ? QStringLiteral("手动设置（%1 Mbps）…").arg(options_.mbps) :
                                       QStringLiteral("手动设置…"));
        (options_.mbps ? manual : recommended)->setChecked(true);
    };
    connect(rates, &QActionGroup::triggered, this, [this, updateMenu](QAction* action) {
        options_.fps = static_cast<std::uint8_t>(action->data().toUInt());
        updateMenu();
        SaveStreamOptions();
    });
    connect(resolutions, &QActionGroup::triggered, this, [this, updateMenu](QAction* action) {
        options_.height = static_cast<std::uint16_t>(action->data().toUInt());
        options_.fps = static_cast<std::uint8_t>(
            std::min(unsigned(options_.fps), WatchWire::MaxFrameRate(options_.height)));
        updateMenu();
        SaveStreamOptions();
    });
    connect(recommended, &QAction::triggered, this, [this, updateMenu] {
        options_.mbps = 0;
        updateMenu();
        SaveStreamOptions();
    });
    connect(manual, &QAction::triggered, this, [this, updateMenu] {
        bool accepted = false;
        const auto value = QInputDialog::getInt(this, QStringLiteral("目标码率"),
            QStringLiteral("视频目标码率（Mbps）"), int(options_.Bitrate(options_.fps) / 1000000),
            1, WatchWire::MaxBitrateMbps, 1, &accepted);
        if (accepted)
        {
            options_.mbps = static_cast<std::uint8_t>(value);
            SaveStreamOptions();
        }
        updateMenu();
    });
    connect(bitrate, &QMenu::aboutToShow, this, updateMenu);
    updateMenu();
    settings->setMenu(menu);
    toolbar->addWidget(settings);

    auto* minimize = CaptionButton("minimizeMonitor", QStringLiteral("−"), QStringLiteral("最小化"));
    maximize_ = CaptionButton("maximizeMonitor", QStringLiteral("□"), QStringLiteral("最大化"));
    auto* close = CaptionButton("closeMonitor", QStringLiteral("×"), QStringLiteral("关闭监控窗口"));
    auto* buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->setSpacing(0);
    buttons->addWidget(minimize);
    buttons->addWidget(maximize_);
    buttons->addWidget(close);
    toolbar->addLayout(buttons);
    layout->addWidget(caption);

    view_ = new RemoteView;
    view_->SetStatus(QStringLiteral("等待配对"), target_.Endpoint());
    view_->onInput = [this](std::uint32_t epoch, const MOUSEEV& mouse) { watch_.Submit(epoch, mouse); };
    layout->addWidget(view_, 1);

    connect(minimize, &QToolButton::clicked, this, &MonitorWindow::showMinimized);
    connect(maximize_, &QToolButton::clicked, this, &MonitorWindow::FlipMaximized);
    connect(close, &QToolButton::clicked, this, &MonitorWindow::close);
    connect(reconnect_, &QPushButton::clicked, this, &MonitorWindow::ConnectDevice);
    auto* meterTimer = new QTimer(this);
    connect(meterTimer, &QTimer::timeout, this, &MonitorWindow::UpdateFrameMeter);
    meterTimer->start(1000);
}

MonitorWindow::~MonitorWindow()
{
    watch_.Stop();
}

void MonitorWindow::ConnectDevice()
{
    if (prompting_)
        return;
    prompting_ = true;
    auto pairing = RememberedPairing(this, target_);
    prompting_ = false;
    if (!pairing)
    {
        status_->setText(QStringLiteral("等待配对"));
        return;
    }

    StopWatch();
    status_->setText(QStringLiteral("正在连接"));
    view_->SetStatus(QStringLiteral("正在连接"), target_.Endpoint());
    reconnect_->hide();
    const auto generation = generation_;
    watch_.Start(target_.host.toStdString(), target_.port, std::move(*pairing), options_, [this, generation] {
        return QMetaObject::invokeMethod(this, [this, generation] {
            if (generation_ == generation)
                UpdateWatch();
        }, Qt::QueuedConnection);
    });
    frameTimer_.start();
}

void MonitorWindow::UpdateWatch()
{
    auto update = watch_.TakeUpdate();
    if (update.status.empty())
        return;
    const auto message = QString::fromStdWString(update.status);
    if (message == QStringLiteral("配对码不正确")) ForgetPairing(target_);
    status_->setText(message);
    if (!update.running)
    {
        frameMeter_->hide();
        streamSize_->hide();
    }
    if (update.frame)
    {
        const auto& display = update.frame->display;
        streamSize_->setText(QStringLiteral("%1×%2").arg(display.width).arg(display.height));
        streamSize_->show();
    }
    view_->SetFrame(std::move(update.frame));
    view_->SetStatus(message, {});
    reconnect_->setVisible(!update.running);
}

void MonitorWindow::StopWatch()
{
    ++generation_;
    view_->ReleaseButtons();
    watch_.Stop();
    frameTimer_.invalidate();
    lastFrameCount_ = 0;
    frameMeter_->hide();
    streamSize_->hide();
    view_->SetFrame(nullptr);
}

void MonitorWindow::SaveStreamOptions()
{
    QSettings preferences;
    preferences.setValue(HeightKey, unsigned(options_.height));
    preferences.setValue(RateKey, unsigned(options_.fps));
    preferences.setValue(BitrateKey, unsigned(options_.mbps));
    watch_.SetStreamOptions(options_);
}

void MonitorWindow::UpdateFrameMeter()
{
    if (!frameTimer_.isValid() || reconnect_->isVisible())
        return;
    const auto elapsed = frameTimer_.restart();
    const auto frames = watch_.DecodedFrameCount();
    if (elapsed > 0 && frames != 0)
    {
        const auto fps = qRound((frames - lastFrameCount_) * 1000.0 / elapsed);
        frameMeter_->setText(QStringLiteral("实测 %1 FPS").arg(fps));
        frameMeter_->show();
    }
    lastFrameCount_ = frames;
}

void MonitorWindow::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::WindowStateChange && maximize_)
    {
        const auto label = isMaximized() ? QStringLiteral("还原") : QStringLiteral("最大化");
        maximize_->setText(isMaximized() ? QStringLiteral("❐") : QStringLiteral("□"));
        maximize_->setAccessibleName(label);
        maximize_->setToolTip(label);
    }
    if (view_ && event->type() == QEvent::ActivationChange && !isActiveWindow())
        view_->ReleaseButtons();
    QMainWindow::changeEvent(event);
}

void MonitorWindow::FlipMaximized()
{
    if (isMaximized())
        showNormal();
    else
        showMaximized();
}

bool MonitorWindow::nativeEvent(const QByteArray& type, void* message, qintptr* result)
{
    return SuppressWindowResize(message, result) || QMainWindow::nativeEvent(type, message, result);
}

void MonitorWindow::closeEvent(QCloseEvent* event)
{
    if (prompting_)
    {
        event->ignore();
        return;
    }
    StopWatch();
    QMainWindow::closeEvent(event);
}
