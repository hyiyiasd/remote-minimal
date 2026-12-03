#pragma once
#include "DeviceStore.h"
#include <QDialog>
#include <QSaveFile>
#include <memory>

class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class ShortRequest;

class FileTransferDialog : public QDialog
{
public:
    explicit FileTransferDialog(Device device, QWidget* parent);
    ~FileTransferDialog() override;

private:
    void Load(QString path);
    void OpenSelected();
    void Download(const QString& name);
    void GoUp();
    void Cancel();
    void SetBusy(bool busy, bool downloading = false);

    Device device_;
    QString path_;
    ShortRequest* active_ = nullptr;
    std::unique_ptr<QSaveFile> download_;
    quint64 bytes_ = 0, total_ = 0;
    bool haveLength_ = false;
    QListWidget* list_ = nullptr;
    QLabel *pathLabel_ = nullptr, *status_ = nullptr;
    QPushButton *up_ = nullptr, *open_ = nullptr, *cancel_ = nullptr;
    QProgressBar* progress_ = nullptr;
};
