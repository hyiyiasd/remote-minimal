#pragma once
#include "DeviceStore.h"
#include <QHash>
#include <QMainWindow>
#include <QPointer>

class ConnectionProbe;
class QLabel;
class QListWidget;
class QPushButton;
class DevicePreview;
class MonitorWindow;
class ShortRequest;
class QProcess;
class QLineEdit;
class AliDdns;

class MainWindow : public QMainWindow
{
public:
    explicit MainWindow(const QString& settingsFile = {});
    ~MainWindow() override;

protected:
    bool nativeEvent(const QByteArray& type, void* message, qintptr* result) override;

private:
    void BuildUi();
    void RebuildList(const QUuid& selection);
    void RefreshDevice();
    void EditDevice(bool existing);
    void Detect();
    void WatchLocal();
    void OpenMonitor();
    void OpenFiles();
    void PowerAction(bool restart);
    void StartLocalServer();
    void ReadServerOutput();
    Device* Find(const QUuid& id);
    Device* Selected();

    DeviceStore store_;
    QList<Device> devices_;
    QHash<QUuid, ConnectionProbe*> probes_;
    QPointer<MonitorWindow> monitor_;
    ShortRequest* powerRequest_ = nullptr;
    QListWidget* list_ = nullptr;
    QLabel *count_ = nullptr, *name_ = nullptr, *endpoint_ = nullptr, *status_ = nullptr,
           *testNote_ = nullptr;
    QPushButton *edit_ = nullptr, *test_ = nullptr, *files_ = nullptr,
                *restart_ = nullptr, *shutdown_ = nullptr;
    DevicePreview* preview_ = nullptr;
    QProcess* server_ = nullptr;
    QLabel* serverStatus_ = nullptr;
    QLabel* tlsFingerprint_ = nullptr;
    QLineEdit* pairingCode_ = nullptr;
    QPushButton* refreshPairing_ = nullptr;
    QByteArray serverOutput_;
    bool serverReady_ = false;
    AliDdns* ddns_ = nullptr;
    QLabel* ddnsStatus_ = nullptr;
};
