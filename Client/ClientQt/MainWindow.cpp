#include "MainWindow.h"
#include "AliDdns.h"
#include "WindowSizing.h"
#include "ConnectionProbe.h"
#include "FileTransferDialog.h"
#include "MonitorWindow.h"
#include "PairingDialog.h"
#include "ShortRequest.h"
#include "RemoteView.h"
#include <QAbstractButton>
#include <QAbstractItemView>
#include <QDialog>
#include <QDialogButtonBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <utility>
#include <windows.h>

class DevicePreview : public QAbstractButton
{
public:
    explicit DevicePreview(QWidget* parent = nullptr) : QAbstractButton(parent)
    {
        setObjectName(QStringLiteral("devicePreview"));
        setMinimumHeight(265);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setFocusPolicy(Qt::StrongFocus);
    }

    void Present(QString title, QString detail, bool available)
    {
        setText(std::move(title));
        detail_ = std::move(detail);
        setAccessibleName(text());
        setAccessibleDescription(detail_);
        setEnabled(available);
        setCursor(available ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF panel = QRectF(rect()).adjusted(1, 1, -1, -1);
        const auto middle = panel.center();
        QRadialGradient gradient(middle, panel.width() * .58);
        gradient.setColorAt(0, QColor(isEnabled() ? (underMouse() ? "#397b66" : "#326e5c") : "#2b4541"));
        gradient.setColorAt(1, QColor(isEnabled() ? "#173e35" : "#1c2d2b"));
        painter.setPen(QPen(QColor(hasFocus() ? "#a3e7d0" : "#42685e"), hasFocus() ? 2 : 1));
        painter.setBrush(gradient);
        painter.drawRoundedRect(panel, 11, 11);

        const QRectF plate(middle.x() - 30, middle.y() - 69, 60, 60);
        painter.setPen(QColor(isEnabled() ? "#8ec4b0" : "#708681"));
        painter.setBrush(QColor(isEnabled() ? "#2d6354" : "#334c47"));
        painter.drawRoundedRect(plate, 15, 15);
        DrawMonitor(painter, plate.adjusted(15, 15, -15, -15),
                    QColor(isEnabled() ? "#bbf4df" : "#d1e1db"));

        painter.setPen(QColor(QStringLiteral("#edf6f3")));
        QFont heading = font();
        heading.setBold(true);
        heading.setPointSize(16);
        painter.setFont(heading);
        painter.drawText(QRectF(15, middle.y() + 5, width() - 30, 32), Qt::AlignCenter, text());
        painter.setFont(font());
        painter.setPen(QColor(QStringLiteral("#cfdfda")));
        painter.drawText(QRectF(15, middle.y() + 45, width() - 30, 45),
                         Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, detail_);
    }

private:
    QString detail_;
};

namespace
{
const auto Green = QColor(QStringLiteral("#176048"));
constexpr int AddressRole = Qt::UserRole + 1;

class DeviceRow : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {180, 54}; }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& model) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRect item = option.rect.adjusted(0, 2, -1, -2);
        const bool selected = option.state & QStyle::State_Selected;
        if (selected || option.state & QStyle::State_MouseOver)
        {
            painter->setPen(Qt::NoPen);
            painter->setBrush(selected ? QColor(QStringLiteral("#dcefe8")) :
                                          QColor(QStringLiteral("#e9f1ee")));
            painter->drawRoundedRect(item, 8, 8);
        }
        if (selected)
        {
            painter->setBrush(Green);
            painter->drawRoundedRect(QRect(item.left(), item.top() + 10, 3, item.height() - 20), 1, 1);
        }
        const QRect tile(item.left() + 9, item.center().y() - 13, 27, 27);
        painter->setPen(QColor(QStringLiteral("#dce7e3")));
        painter->setBrush(Qt::white);
        painter->drawRoundedRect(tile, 7, 7);
        DrawMonitor(*painter, QRectF(tile.adjusted(6, 6, -6, -6)), Green);

        QRect text = item.adjusted(45, 6, -6, -6);
        text.setHeight(20);
        QFont name = option.font;
        name.setBold(true);
        painter->setFont(name);
        painter->setPen(QColor(QStringLiteral("#152623")));
        painter->drawText(text, Qt::AlignVCenter,
                          QFontMetrics(name).elidedText(model.data().toString(), Qt::ElideRight, text.width()));
        QFont address = option.font;
        address.setPointSize(9);
        painter->setFont(address);
        painter->setPen(QColor(QStringLiteral("#546967")));
        text.translate(0, 20);
        painter->drawText(text, Qt::AlignTop,
                          QFontMetrics(address).elidedText(model.data(AddressRole).toString(),
                                                           Qt::ElideRight, text.width()));
        if (option.state & QStyle::State_HasFocus)
        {
            painter->setBrush(Qt::NoBrush);
            painter->setPen(QPen(Green, 1, Qt::DotLine));
            painter->drawRoundedRect(item.adjusted(1, 1, -1, -1), 7, 7);
        }
        painter->restore();
    }
};

enum class Action { Check, Files, Restart, Shutdown };

QIcon ActionIcon(Action action)
{
    QPixmap image(32, 32);
    image.setDevicePixelRatio(2);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor(QStringLiteral("#526e66")), 1.35, Qt::SolidLine,
                        Qt::RoundCap, Qt::RoundJoin));
    QPainterPath shape;
    switch (action)
    {
    case Action::Check:
        shape.moveTo(1.5, 8.5);
        shape.lineTo(5, 8.5);
        shape.lineTo(7, 4.5);
        shape.lineTo(9, 11.5);
        shape.lineTo(11, 8.5);
        shape.lineTo(14.5, 8.5);
        break;
    case Action::Files:
        shape.moveTo(2, 5.5);
        shape.lineTo(2, 4);
        shape.lineTo(6, 4);
        shape.lineTo(7.5, 5.5);
        shape.lineTo(14, 5.5);
        shape.lineTo(14, 12.5);
        shape.lineTo(2, 12.5);
        shape.closeSubpath();
        break;
    case Action::Restart:
        shape.arcMoveTo(2.5, 3, 11, 11, 140);
        shape.arcTo(2.5, 3, 11, 11, 140, 290);
        shape.moveTo(10, 2.4);
        shape.lineTo(12.9, 3.7);
        shape.lineTo(13.7, 1.4);
        break;
    case Action::Shutdown:
        shape.arcMoveTo(2.7, 3.6, 10.6, 10.6, 120);
        shape.arcTo(2.7, 3.6, 10.6, 10.6, 120, 300);
        shape.moveTo(8, 1.5);
        shape.lineTo(8, 7.3);
        break;
    }
    painter.drawPath(shape);
    painter.end();
    return QIcon(image);
}

void ConfigureDialog(QDialog& dialog, const QString& title)
{
    dialog.setWindowTitle(title);
    dialog.setMinimumWidth(380);
    dialog.setWindowFlag(Qt::WindowContextHelpButtonHint, false);
}

QDialogButtonBox* DialogActions(QDialog& dialog, const QString& accept)
{
    auto* buttons = new QDialogButtonBox(&dialog);
    auto* submit = buttons->addButton(accept, QDialogButtonBox::AcceptRole);
    submit->setObjectName(QStringLiteral("dialogSubmit"));
    submit->setProperty("primary", true);
    submit->setDefault(true);
    buttons->addButton(QStringLiteral("取消"), QDialogButtonBox::RejectRole);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    return buttons;
}
} // namespace

MainWindow::MainWindow(const QString& settingsFile)
    : store_(settingsFile), devices_(store_.Load())
{
    BuildUi();
    ddns_ = new AliDdns(this);
    ddns_->onStatus = [this](const QString& text) { ddnsStatus_->setText(text); };
    ddnsStatus_->setText(ddns_->Status());
    RebuildList({});
    QTimer::singleShot(0, this, &MainWindow::StartLocalServer);
}

bool MainWindow::nativeEvent(const QByteArray& type, void* message, qintptr* result)
{
    return SuppressWindowResize(message, result) || QMainWindow::nativeEvent(type, message, result);
}

MainWindow::~MainWindow()
{
    delete monitor_.data();
    if (server_ && server_->state() != QProcess::NotRunning)
    {
        server_->disconnect(this);
        server_->write("stop\n");
        server_->closeWriteChannel();
        if (!server_->waitForFinished(5000))
        {
            server_->kill();
            server_->waitForFinished(2000);
        }
    }
}

void MainWindow::StartLocalServer()
{
    server_ = new QProcess(this);
    server_->setProcessChannelMode(QProcess::MergedChannels);
    server_->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->flags |= CREATE_NO_WINDOW;
    });
    connect(server_, &QProcess::readyReadStandardOutput, this, &MainWindow::ReadServerOutput);
    connect(server_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        serverStatus_->setText(QStringLiteral("本机服务启动失败：%1").arg(server_->errorString()));
        serverStatus_->show();
    });
    connect(server_, &QProcess::finished, this, [this](int, QProcess::ExitStatus) {
        serverReady_ = false;
        pairingCode_->clear();
        tlsFingerprint_->clear();
        refreshPairing_->setEnabled(false);
        serverStatus_->setText(QStringLiteral("本机服务已停止，请关闭占用 9527 端口的程序后重新打开客户端"));
        serverStatus_->show();
        for (auto& device : devices_)
            if ((device.host == QStringLiteral("127.0.0.1") || device.host == QStringLiteral("::1")) &&
                device.port == 9527)
            {
                device.testResult.clear();
                device.testedAt = {};
            }
        RefreshDevice();
    });
    const QDir application(QCoreApplication::applicationDirPath());
    auto path = application.absoluteFilePath(QStringLiteral("../Server.exe"));
    if (!QFileInfo::exists(path))
        path = application.filePath(QStringLiteral("Server.exe"));
    server_->start(path, {QStringLiteral("9527"), QStringLiteral("::"), QStringLiteral("--managed")});
}

void MainWindow::ReadServerOutput()
{
    serverOutput_ += server_->readAllStandardOutput();
    qsizetype newline;
    while ((newline = serverOutput_.indexOf('\n')) >= 0)
    {
        const auto line = QString::fromUtf8(serverOutput_.first(newline)).trimmed();
        serverOutput_.remove(0, newline + 1);
        static const QRegularExpression code(QStringLiteral("^\\[监控\\] 配对码 ([0-9A-F]{32})$"));
        const auto match = code.match(line);
        if (match.hasMatch())
        {
            pairingCode_->setText(match.captured(1));
            refreshPairing_->setEnabled(serverReady_);
        }
        else if (line.startsWith(QStringLiteral("TLS_CERT ")))
        {
            tlsFingerprint_->setText(QStringLiteral("TLS 指纹  %1").arg(line.mid(9)));
            pairingCode_->setToolTip(QStringLiteral("TLS 证书 SHA-256 指纹\n%1").arg(line.mid(9)));
        }
        else if (line == QStringLiteral("READY"))
        {
            serverReady_ = true;
            serverStatus_->clear();
            serverStatus_->hide();
            refreshPairing_->setEnabled(!pairingCode_->text().isEmpty());
        }
        else if (line.startsWith(QStringLiteral("ERROR ")))
        {
            refreshPairing_->setEnabled(serverReady_);
            QMessageBox::warning(this, QStringLiteral("刷新配对码"), line.mid(6));
        }
    }
}

void MainWindow::BuildUi()
{
    setWindowTitle(QStringLiteral("Remote Minimal"));
    resize(980, 650);
    setMinimumSize(980, 650);
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    auto* panel = new QWidget;
    setCentralWidget(panel);
    auto* shell = new QHBoxLayout(panel);
    shell->setContentsMargins(0, 0, 0, 0);
    shell->setSpacing(0);

    auto* sidebar = new QWidget;
    sidebar->setObjectName(QStringLiteral("sidebar"));
    sidebar->setFixedWidth(212);
    auto* menu = new QVBoxLayout(sidebar);
    menu->setContentsMargins(14, 21, 14, 16);
    menu->setSpacing(10);
    auto* sidebarHeader = new QHBoxLayout;
    auto* label = new QLabel(QStringLiteral("我的设备"));
    label->setObjectName(QStringLiteral("sectionLabel"));
    sidebarHeader->addWidget(label);
    sidebarHeader->addStretch();
    count_ = new QLabel;
    count_->setObjectName(QStringLiteral("deviceCount"));
    sidebarHeader->addWidget(count_);
    menu->addLayout(sidebarHeader);
    list_ = new QListWidget;
    list_->setObjectName(QStringLiteral("deviceList"));
    list_->setAccessibleName(QStringLiteral("我的设备"));
    list_->setFrameShape(QFrame::NoFrame);
    list_->setItemDelegate(new DeviceRow(list_));
    list_->setMouseTracking(true);
    list_->setUniformItemSizes(true);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* local = new QPushButton(QStringLiteral("本地电脑"));
    local->setObjectName(QStringLiteral("watchLocal"));
    local->setToolTip(QStringLiteral("保存并选中本机服务端 127.0.0.1:9527"));
    menu->addWidget(local);
    menu->addWidget(list_);
    auto* add = new QPushButton(QStringLiteral("＋  添加设备"));
    add->setObjectName(QStringLiteral("addDevice"));
    menu->addWidget(add);
    menu->addStretch();
    auto* ddns = new QPushButton(QStringLiteral("阿里云 DDNS 设置"));
    ddns->setObjectName(QStringLiteral("ddnsSettings"));
    menu->addWidget(ddns);
    ddnsStatus_ = new QLabel; ddnsStatus_->setWordWrap(true); ddnsStatus_->setTextFormat(Qt::PlainText);
    ddnsStatus_->setStyleSheet(QStringLiteral("font-size:11px;color:#546967;")); menu->addWidget(ddnsStatus_);
    connect(ddns, &QPushButton::clicked, this, [this] { ddns_->Configure(this); });
    shell->addWidget(sidebar);

    auto* main = new QWidget;
    auto* content = new QVBoxLayout(main);
    content->setContentsMargins(24, 22, 24, 21);
    content->setSpacing(15);
    auto* servicePanel = new QVBoxLayout;
    serverStatus_ = new QLabel;
    serverStatus_->setObjectName(QStringLiteral("localServerStatus"));
    serverStatus_->setWordWrap(true);
    serverStatus_->hide();
    servicePanel->addWidget(serverStatus_);
    auto* pairing = new QHBoxLayout;
    pairing->addWidget(new QLabel(QStringLiteral("本机配对码")));
    pairingCode_ = new QLineEdit;
    pairingCode_->setObjectName(QStringLiteral("localPairingCode"));
    pairingCode_->setReadOnly(true);
    pairingCode_->setPlaceholderText(QStringLiteral("服务启动后显示，可选中复制"));
    pairing->addWidget(pairingCode_, 1);
    refreshPairing_ = new QPushButton(QStringLiteral("刷新配对码"));
    refreshPairing_->setObjectName(QStringLiteral("refreshPairing"));
    refreshPairing_->setEnabled(false);
    refreshPairing_->setToolTip(QStringLiteral("生成并保存新配对码，后续连接需要新码；已建立的监控继续运行"));
    connect(refreshPairing_, &QPushButton::clicked, this, [this] {
        if (serverReady_ && server_->write("refresh\n") >= 0)
            refreshPairing_->setEnabled(false);
    });
    pairing->addWidget(refreshPairing_);
    servicePanel->addLayout(pairing);
    tlsFingerprint_ = new QLabel(this);
    tlsFingerprint_->hide();
    tlsFingerprint_->setObjectName(QStringLiteral("localTlsFingerprint"));
    tlsFingerprint_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    tlsFingerprint_->setWordWrap(true);
    tlsFingerprint_->setToolTip(QStringLiteral("首次连接时在控制端核对并信任此 SHA-256 证书指纹"));
    auto fingerprintFont = tlsFingerprint_->font();
    fingerprintFont.setPointSize(9);
    tlsFingerprint_->setFont(fingerprintFont);
    auto* head = new QHBoxLayout;
    auto* titles = new QVBoxLayout;
    titles->setSpacing(3);
    name_ = new QLabel;
    name_->setObjectName(QStringLiteral("deviceName"));
    name_->setTextFormat(Qt::PlainText);
    name_->setWordWrap(true);
    endpoint_ = new QLabel;
    endpoint_->setObjectName(QStringLiteral("endpoint"));
    endpoint_->setTextFormat(Qt::PlainText);
    endpoint_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    endpoint_->setWordWrap(true);
    titles->addWidget(name_);
    titles->addWidget(endpoint_);
    head->addLayout(titles, 1);
    edit_ = new QPushButton(QStringLiteral("编辑设备"));
    edit_->setObjectName(QStringLiteral("editDevice"));
    head->addWidget(edit_, 0, Qt::AlignVCenter);
    content->addLayout(head);

    preview_ = new DevicePreview;
    content->addWidget(preview_, 1);

    auto* footer = new QHBoxLayout;
    auto* statusGroup = new QVBoxLayout;
    statusGroup->setSpacing(2);
    status_ = new QLabel;
    status_->setObjectName(QStringLiteral("connectionResult"));
    status_->setWordWrap(true);
    testNote_ = new QLabel;
    testNote_->setObjectName(QStringLiteral("testNote"));
    testNote_->setWordWrap(true);
    statusGroup->addWidget(status_);
    statusGroup->addWidget(testNote_);
    footer->addLayout(statusGroup, 1);
    test_ = new QPushButton(QStringLiteral("检测连接"));
    test_->setObjectName(QStringLiteral("testConnection"));
    test_->setIcon(ActionIcon(Action::Check));
    files_ = new QPushButton(QStringLiteral("文件传输"));
    files_->setObjectName(QStringLiteral("fileTransferAction"));
    files_->setIcon(ActionIcon(Action::Files));
    restart_ = new QPushButton(QStringLiteral("重启"));
    restart_->setObjectName(QStringLiteral("restartDevice"));
    restart_->setIcon(ActionIcon(Action::Restart));
    shutdown_ = new QPushButton(QStringLiteral("关机"));
    shutdown_->setObjectName(QStringLiteral("shutdownDevice"));
    shutdown_->setIcon(ActionIcon(Action::Shutdown));
    auto* actions = new QWidget;
    actions->setObjectName(QStringLiteral("deviceActions"));
    auto* actionRow = new QHBoxLayout(actions);
    actionRow->setContentsMargins(4, 2, 4, 2);
    actionRow->setSpacing(2);
    for (auto* action : {test_, files_, restart_, shutdown_})
    {
        if (actionRow->count())
        {
            auto* divider = new QFrame;
            divider->setObjectName(QStringLiteral("actionDivider"));
            divider->setFixedSize(1, 17);
            actionRow->addWidget(divider, 0, Qt::AlignVCenter);
        }
        action->setProperty("deviceAction", true);
        actionRow->addWidget(action);
    }
    footer->addWidget(actions);
    content->addLayout(footer);
    content->addLayout(servicePanel);
    shell->addWidget(main, 1);

    connect(add, &QPushButton::clicked, this, [this] { EditDevice(false); });
    connect(local, &QPushButton::clicked, this, [this] { WatchLocal(); });
    connect(edit_, &QPushButton::clicked, this, [this] { EditDevice(true); });
    connect(list_, &QListWidget::currentItemChanged, this, [this] { RefreshDevice(); });
    connect(test_, &QPushButton::clicked, this, &MainWindow::Detect);
    connect(preview_, &QAbstractButton::clicked, this, &MainWindow::OpenMonitor);
    connect(files_, &QPushButton::clicked, this, &MainWindow::OpenFiles);
    connect(restart_, &QPushButton::clicked, this, [this] { PowerAction(true); });
    connect(shutdown_, &QPushButton::clicked, this, [this] { PowerAction(false); });
}

void MainWindow::RebuildList(const QUuid& selection)
{
    const QSignalBlocker block(list_);
    list_->clear();
    int row = 0;
    for (const auto& device : std::as_const(devices_))
    {
        auto* item = new QListWidgetItem(device.name, list_);
        item->setData(Qt::UserRole, device.id);
        item->setData(AddressRole, device.host);
        item->setToolTip(device.Endpoint());
        if (device.id == selection)
            row = list_->count() - 1;
    }
    list_->setFixedHeight(int(qMin<qsizetype>(devices_.size(), 6)) * 54 + (devices_.isEmpty() ? 0 : 2));
    list_->setCurrentRow(row);
    count_->setText(QStringLiteral("%1 台").arg(devices_.size()));
    RefreshDevice();
}

Device* MainWindow::Find(const QUuid& id)
{
    for (auto& device : devices_)
        if (device.id == id)
            return &device;
    return nullptr;
}

Device* MainWindow::Selected()
{
    const auto* item = list_->currentItem();
    return item ? Find(item->data(Qt::UserRole).toUuid()) : nullptr;
}

void MainWindow::RefreshDevice()
{
    const auto* device = Selected();
    edit_->setEnabled(device);
    files_->setEnabled(device);
    restart_->setEnabled(device && !powerRequest_);
    shutdown_->setEnabled(device && !powerRequest_);
    test_->setEnabled(device && !probes_.contains(device->id));
    if (!device)
    {
        name_->setText(QStringLiteral("我的设备"));
        endpoint_->clear();
        status_->setText(QStringLiteral("暂无已保存设备"));
        testNote_->clear();
        preview_->Present(QStringLiteral("还没有设备"), QStringLiteral("从左侧选择本地电脑，或添加其他设备。"), false);
        return;
    }

    name_->setText(device->name);
    endpoint_->setText(device->Endpoint());
    if (probes_.contains(device->id))
    {
        test_->setText(QStringLiteral("检测中…"));
        status_->setText(QStringLiteral("正在检测连接"));
        testNote_->clear();
    }
    else
    {
        test_->setText(QStringLiteral("检测连接"));
        status_->setText(device->testResult.isEmpty() ? QStringLiteral("未检测") :
            QStringLiteral("上次检测：%1").arg(device->testResult));
        testNote_->setText(device->testedAt.isValid() ?
            device->testedAt.toLocalTime().toString(QStringLiteral("MM-dd HH:mm")) :
            QStringLiteral("点击「检测连接」手动检查"));
    }

    if (probes_.contains(device->id))
        preview_->Present(QStringLiteral("正在检测连接"), QStringLiteral("等待服务端响应。"), false);
    else if (device->testResult == QStringLiteral("可达"))
        preview_->Present(QStringLiteral("可以连接"), QStringLiteral("点击画面，打开独立的监控控制窗口。"), true);
    else if (device->testResult.isEmpty())
        preview_->Present(QStringLiteral("等待检测"), QStringLiteral("点击下方「检测连接」，确认设备可达。"), false);
    else
        preview_->Present(QStringLiteral("暂不可连接"), QStringLiteral("检查服务端和地址后，再检测一次。"), false);
}

void MainWindow::EditDevice(bool existing)
{
    const auto* current = existing ? Selected() : nullptr;
    if (existing && !current)
        return;
    const QUuid id = current ? current->id : QUuid::createUuid();
    QDialog dialog(this);
    ConfigureDialog(dialog, existing ? QStringLiteral("编辑设备") : QStringLiteral("添加设备"));
    auto* form = new QFormLayout(&dialog);
    form->setContentsMargins(19, 18, 19, 17);
    form->setVerticalSpacing(12);
    QLineEdit name(current ? current->name : QString(), &dialog);
    QLineEdit host(current ? current->host : QString(), &dialog);
    QSpinBox port(&dialog);
    name.setObjectName(QStringLiteral("deviceAlias"));
    host.setObjectName(QStringLiteral("deviceHost"));
    port.setObjectName(QStringLiteral("devicePort"));
    name.setMaxLength(48);
    host.setMaxLength(253);
    name.setPlaceholderText(QStringLiteral("例如：家里电脑"));
    host.setPlaceholderText(QStringLiteral("例如：pc.example.com 或 IPv4 / IPv6"));
    port.setRange(1, 65535);
    port.setValue(current ? current->port : 9527);
    form->addRow(QStringLiteral("设备名称"), &name);
    form->addRow(QStringLiteral("IP 地址 / 域名"), &host);
    form->addRow(QStringLiteral("端口"), &port);
    if (current) {
        auto* forget = new QPushButton(QStringLiteral("忘记此设备已保存的配对码"));
        form->addRow(forget);
        connect(forget, &QPushButton::clicked, &dialog, [&, forget] {
            ForgetPairing(*current); forget->setText(QStringLiteral("已忘记，下次操作时重新输入")); forget->setEnabled(false);
        });
    }
    QLabel error(&dialog);
    error.setStyleSheet(QStringLiteral("color:#a43b30;"));
    error.setWordWrap(true);
    error.hide();
    form->addRow(&error);
    auto* buttons = DialogActions(dialog, QStringLiteral("保存设备"));
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto alias = name.text().trimmed();
        const auto address = Device::NormalizeAddress(host.text());
        if (alias.isEmpty() || address.isEmpty())
        {
            error.setText(alias.isEmpty() ? QStringLiteral("请输入设备名称。") :
                QStringLiteral("请输入 IPv4、IPv6 或域名，端口单独填写。本地链路 IPv6 需要接口编号。"));
            error.show();
            (alias.isEmpty() ? &name : &host)->setFocus();
            return;
        }
        QList<Device> pending = devices_;
        bool endpointChanged = false;
        if (existing)
        {
            for (auto& device : pending)
            {
                if (device.id != id)
                    continue;
                endpointChanged = device.host != address || device.port != port.value();
                device.name = alias;
                device.host = address;
                device.port = quint16(port.value());
                if (endpointChanged)
                {
                    device.testedAt = {};
                    device.testResult.clear();
                }
                break;
            }
        }
        else
            pending.append(Device{id, alias, address, quint16(port.value()), {}, {}});
        if (!store_.Save(pending))
        {
            error.setText(QStringLiteral("无法写入本地设备配置。"));
            error.show();
            return;
        }

        devices_ = std::move(pending);
        if (endpointChanged)
        {
            if (auto* probe = probes_.take(id))
            {
                probe->disconnect(this);
                delete probe;
            }
            if (monitor_ && monitor_->DeviceId() == id)
                monitor_->close();
        }
        RebuildList(id);
        dialog.accept();
    });
    name.setFocus();
    dialog.exec();
}

void MainWindow::Detect()
{
    auto* device = Selected();
    if (!device || probes_.contains(device->id))
        return;
    const auto id = device->id;
    auto* probe = new ConnectionProbe(this);
    probes_.insert(id, probe);
    connect(probe, &ConnectionProbe::Completed, this, [this, id, probe](const QString& result) {
        probes_.remove(id);
        probe->deleteLater();
        if (auto* device = Find(id))
        {
            device->testedAt = QDateTime::currentDateTime();
            device->testResult = result;
            RefreshDevice();
        }
    });
    RefreshDevice();
    probe->Start(device->host, device->port);
}

void MainWindow::WatchLocal()
{
    const auto host = QStringLiteral("127.0.0.1");
    constexpr quint16 port = 9527;
    for (const auto& device : std::as_const(devices_))
    {
        if (device.host == host && device.port == port)
        {
            RebuildList(device.id);
            return;
        }
    }

    const Device local{QUuid::createUuid(), QStringLiteral("本地电脑"), host, port, {}, {}};
    auto pending = devices_;
    pending.prepend(local);
    if (!store_.Save(pending))
    {
        QMessageBox::warning(this, QStringLiteral("设备配置"), QStringLiteral("无法保存本地电脑。"));
        return;
    }
    devices_ = std::move(pending);
    RebuildList(local.id);
}

void MainWindow::OpenMonitor()
{
    const auto* device = Selected();
    if (!device || probes_.contains(device->id) || device->testResult != QStringLiteral("可达"))
        return;

    if (monitor_ && monitor_->DeviceId() == device->id)
    {
        monitor_->showNormal();
        monitor_->raise();
        monitor_->activateWindow();
        return;
    }
    if (monitor_ && !monitor_->close())
        return;
    auto* window = new MonitorWindow(*device);
    monitor_ = window;
    window->show();
    QTimer::singleShot(0, window, &MonitorWindow::ConnectDevice);
}

void MainWindow::OpenFiles()
{
    if (const auto* device = Selected())
    {
        FileTransferDialog files(*device, this);
        files.exec();
    }
}

void MainWindow::PowerAction(bool restart)
{
    const auto* device = Selected();
    if (!device || powerRequest_)
        return;
    const auto target = *device;
    const auto action = restart ? QStringLiteral("重启") : QStringLiteral("关机");
    const auto prompt = QStringLiteral("对 %1（%2）执行%3。服务端将在 %4 秒后执行请求，请先保存正在编辑的内容。")
                            .arg(target.name, target.Endpoint(), action).arg(WatchWire::ShutdownDelaySeconds);
    if (QMessageBox::question(this, QStringLiteral("确认%1").arg(action), prompt,
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
    const auto pairing = RememberedPairing(this, target);
    if (!pairing)
        return;
    powerRequest_ = new ShortRequest(this);
    powerRequest_->onPacket = [](const std::string& bytes) {
        return bytes.empty() ? QString() : QStringLiteral("服务端电源回执格式错误");
    };
    powerRequest_->onFinished = [this, action](const QString& error) {
        powerRequest_ = nullptr;
        RefreshDevice();
        QTimer::singleShot(0, this, [this, action, error] {
            if (error.isEmpty())
                QMessageBox::information(this, action, QStringLiteral("服务端已接受%1请求。").arg(action));
            else
            {
                QMessageBox alert(QMessageBox::Warning, action, error, QMessageBox::Ok, this);
                alert.setTextFormat(Qt::PlainText);
                alert.exec();
            }
        });
    };
    RefreshDevice();
    powerRequest_->Start(target.host, target.port, CPacket(restart ? WatchWire::Restart : WatchWire::Shutdown,
                                                          *pairing));
}
