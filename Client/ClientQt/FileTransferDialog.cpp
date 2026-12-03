#include "FileTransferDialog.h"
#include "ShortRequest.h"
#include "PairingDialog.h"
#include "../../Common/WatchProtocol.h"
#include <QTimer>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>
#include <utility>

FileTransferDialog::FileTransferDialog(Device device, QWidget* parent)
    : QDialog(parent), device_(std::move(device))
{
    setObjectName(QStringLiteral("fileTransfer"));
    setWindowTitle(QStringLiteral("%1 · 文件传输").arg(device_.name));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    resize(585, 435);
    auto* layout = new QVBoxLayout(this);
    auto* bar = new QHBoxLayout;
    up_ = new QPushButton(QStringLiteral("上一级"));
    pathLabel_ = new QLabel;
    pathLabel_->setTextFormat(Qt::PlainText);
    pathLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    bar->addWidget(up_);
    bar->addWidget(pathLabel_, 1);
    layout->addLayout(bar);

    list_ = new QListWidget;
    list_->setObjectName(QStringLiteral("remoteFiles"));
    list_->setAccessibleName(QStringLiteral("远程目录内容"));
    layout->addWidget(list_, 1);
    status_ = new QLabel;
    status_->setObjectName(QStringLiteral("transferStatus"));
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    layout->addWidget(status_);
    progress_ = new QProgressBar;
    layout->addWidget(progress_);

    auto* footer = new QHBoxLayout;
    open_ = new QPushButton(QStringLiteral("打开或下载"));
    open_->setObjectName(QStringLiteral("transferOpen"));
    cancel_ = new QPushButton(QStringLiteral("取消任务"));
    auto* close = new QPushButton(QStringLiteral("关闭"));
    footer->addStretch();
    footer->addWidget(open_);
    footer->addWidget(cancel_);
    footer->addWidget(close);
    layout->addLayout(footer);
    connect(up_, &QPushButton::clicked, this, &FileTransferDialog::GoUp);
    connect(open_, &QPushButton::clicked, this, &FileTransferDialog::OpenSelected);
    connect(cancel_, &QPushButton::clicked, this, &FileTransferDialog::Cancel);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(list_, &QListWidget::itemDoubleClicked, this, &FileTransferDialog::OpenSelected);
    connect(list_, &QListWidget::currentItemChanged, this, [this] {
        open_->setEnabled(!active_ && list_->currentItem());
        if (const auto* item = list_->currentItem())
            open_->setText(item->data(Qt::UserRole).toBool() ? QStringLiteral("打开文件夹") :
                                                             QStringLiteral("下载文件"));
    });
    Load({});
}

FileTransferDialog::~FileTransferDialog()
{
    delete active_;
}

void FileTransferDialog::SetBusy(bool busy, bool downloading)
{
    up_->setEnabled(!busy && !path_.isEmpty());
    list_->setEnabled(!busy);
    open_->setEnabled(!busy && list_->currentItem());
    cancel_->setVisible(busy);
    progress_->setVisible(busy && downloading);
}

void FileTransferDialog::Load(QString path)
{
    if (active_)
        return;
    const auto pairing = RememberedPairing(this, device_);
    if (!pairing) return;
    path_ = std::move(path);
    pathLabel_->setText(path_.isEmpty() ? QStringLiteral("远程电脑 · 磁盘") : path_);
    list_->clear();
    status_->setText(QStringLiteral("正在读取…"));
    active_ = new ShortRequest(this);
    SetBusy(true);
    const bool drives = path_.isEmpty();
    active_->onPacket = [this, drives](const std::string& data) -> QString {
        auto append = [this](const QString& name, bool directory) {
            auto* item = new QListWidgetItem(style()->standardIcon(directory ? QStyle::SP_DirIcon :
                                                                               QStyle::SP_FileIcon),
                                             name, list_);
            item->setData(Qt::UserRole, directory);
        };
        if (drives)
        {
            for (const auto& letter : QString::fromStdString(data).split(u','))
            {
                if (letter.size() != 1 || letter[0] < u'A' || letter[0] > u'Z')
                    return QStringLiteral("服务端返回了无效盘符");
                append(letter + QStringLiteral(":\\"), true);
            }
            return {};
        }

        if (data.size() < 2 || (data[0] != 0 && data[0] != 1))
            return QStringLiteral("服务端返回了无效的目录项");
        const auto name = QString::fromUtf8(data.data() + 1, qsizetype(data.size() - 1));
        if (name != QStringLiteral(".") && name != QStringLiteral("..") &&
            !name.contains(u'\\') && !name.contains(u'/') && !name.contains(u':') && !name.contains(QChar(0)))
            append(name, data.front() == 1);
        return {};
    };
    active_->onFinished = [this](const QString& error) {
        const bool rejected = active_->serverError == WatchWire::PairingRejected;
        active_ = nullptr;
        if (!error.isEmpty())
            list_->clear();
        status_->setText(error.isEmpty() ? QStringLiteral("%1 个项目").arg(list_->count()) : error);
        SetBusy(false);
        if (rejected) { ForgetPairing(device_); QTimer::singleShot(0, this, [this] { Load(path_); }); }
    };
    active_->Start(device_.host, device_.port, CPacket(drives ? 1 : 2, path_.toUtf8().toStdString()), *pairing);
}

void FileTransferDialog::OpenSelected()
{
    const auto* item = list_->currentItem();
    if (!item || active_)
        return;
    const QString name = item->text();
    if (item->data(Qt::UserRole).toBool())
        Load(path_.isEmpty() ? name : path_ + name + u'\\');
    else
        Download(name);
}

void FileTransferDialog::GoUp()
{
    if (!path_.isEmpty())
    {
        const auto slash = path_.lastIndexOf(u'\\', path_.size() - 2);
        Load(slash < 0 ? QString() : path_.left(slash + 1));
    }
}

void FileTransferDialog::Download(const QString& name)
{
    const auto pairing = RememberedPairing(this, device_);
    if (!pairing) return;
    const auto destination = QFileDialog::getSaveFileName(this, QStringLiteral("保存下载文件"), name);
    if (destination.isEmpty())
        return;
    download_ = std::make_unique<QSaveFile>(destination);
    if (!download_->open(QIODevice::WriteOnly))
    {
        status_->setText(download_->errorString());
        download_.reset();
        return;
    }

    bytes_ = total_ = 0;
    haveLength_ = false;
    progress_->setRange(0, 100);
    progress_->setValue(0);
    status_->setText(QStringLiteral("正在下载 %1").arg(name));
    active_ = new ShortRequest(this);
    SetBusy(true, true);
    active_->onPacket = [this](const std::string& data) -> QString {
        if (!haveLength_)
        {
            if (data.size() != 8)
                return QStringLiteral("服务端没有返回有效的文件长度");
            total_ = Protocol::U64(data.data());
            haveLength_ = true;
            return {};
        }
        if (data.empty() || quint64(data.size()) > total_ - bytes_)
            return QStringLiteral("收到的文件数据超过预期长度");
        if (download_->write(data.data(), qint64(data.size())) != qint64(data.size()))
            return download_->errorString();
        bytes_ += quint64(data.size());
        progress_->setValue(total_ == 0 ? 100 : int(100.0 * double(bytes_) / double(total_)));
        return {};
    };
    active_->onFinished = [this](const QString& error) {
        const bool rejected = active_->serverError == WatchWire::PairingRejected;
        active_ = nullptr;
        auto message = error;
        if (message.isEmpty() && (!haveLength_ || total_ != bytes_))
            message = QStringLiteral("下载不完整");
        if (message.isEmpty() && !download_->commit())
            message = download_->errorString();
        download_.reset();
        status_->setText(message.isEmpty() ? QStringLiteral("下载完成") : message);
        SetBusy(false);
        if (rejected) { ForgetPairing(device_); QTimer::singleShot(0, this, [this] { Load(path_); }); }
    };
    active_->Start(device_.host, device_.port, CPacket(4, (path_ + name).toUtf8().toStdString()), *pairing);
}

void FileTransferDialog::Cancel()
{
    const bool listing = !download_;
    delete active_;
    active_ = nullptr;
    download_.reset();
    if (listing)
        list_->clear();
    status_->setText(QStringLiteral("已取消"));
    SetBusy(false);
}
