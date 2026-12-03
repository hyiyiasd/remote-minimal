#pragma once
#include <QDateTime>
#include <QList>
#include <QSettings>
#include <QString>
#include <QUuid>

struct Device
{
    QUuid id;
    QString name;
    QString host;
    quint16 port = 9527;
    QDateTime testedAt;
    QString testResult;

    QString Endpoint() const;
    static QString NormalizeAddress(QString input);
};

class DeviceStore
{
public:
    explicit DeviceStore(const QString& settingsFile = {});
    QList<Device> Load() const;
    bool Save(const QList<Device>& devices);

private:
    QSettings settings_;
};
