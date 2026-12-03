#include "DeviceStore.h"
#include <QDir>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QStandardPaths>
#include <QVariantList>
#include <QUrl>
#include <QRegularExpression>

QString Device::Endpoint() const
{
    return (host.contains(u':') ? QStringLiteral("[%1]").arg(host) : host) +
           QStringLiteral(":%1").arg(port);
}

QString Device::NormalizeAddress(QString input)
{
    input = input.trimmed();
    if (input.startsWith(u'[') && input.endsWith(u']'))
        input = input.mid(1, input.size() - 2);
    QHostAddress address;
    if (!address.setAddress(input)) {
        if (input.endsWith(u'.')) input.chop(1);
        const auto domain = QString::fromLatin1(QUrl::toAce(input)).toLower();
        static const QRegularExpression labels(QStringLiteral("^(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\\.)+[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$"));
        static const QRegularExpression numeric(QStringLiteral("^[0-9.]+$"));
        return domain.size() <= 253 && labels.match(domain).hasMatch() && !numeric.match(domain).hasMatch() ? domain : QString();
    }
    if (address.isNull() || address.isMulticast() ||
        address == QHostAddress::AnyIPv4 || address == QHostAddress::AnyIPv6 ||
        address == QHostAddress::Broadcast)
        return {};

    const bool scoped = input.contains(u'%');
    if (scoped && address.protocol() != QAbstractSocket::IPv6Protocol)
        return {};
    if (address.isLinkLocal() && address.protocol() == QAbstractSocket::IPv6Protocol &&
        address.scopeId().isEmpty())
        return {};
    if (scoped)
    {
        const auto scope = address.scopeId();
        bool numeric = false;
        const auto index = scope.toUInt(&numeric);
        if (numeric)
        {
            if (!index)
                return {};
        }
        else
        {
            const int scopeIndex = QNetworkInterface::interfaceIndexFromName(scope);
            if (scopeIndex <= 0)
                return {};
            address.setScopeId(QString::number(scopeIndex));
        }
    }
    return address.toString();
}

DeviceStore::DeviceStore(const QString& settingsFile)
    : settings_(settingsFile.isEmpty() ?
                    QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
                        .filePath(QStringLiteral("devices.ini")) :
                    settingsFile,
                QSettings::IniFormat)
{
}

QList<Device> DeviceStore::Load() const
{
    QList<Device> devices;
    for (const auto& item : settings_.value(QStringLiteral("devices")).toList())
    {
        const auto values = item.toMap();
        Device device;
        device.id = values.value(QStringLiteral("id")).toUuid();
        device.name = values.value(QStringLiteral("name")).toString().trimmed();
        device.host = Device::NormalizeAddress(values.value(QStringLiteral("host")).toString());
        const auto port = values.value(QStringLiteral("port")).toUInt();
        if (device.id.isNull() || device.name.isEmpty() || device.host.isEmpty() ||
            port == 0 || port > 65535)
            continue;
        device.port = static_cast<quint16>(port);
        devices.append(std::move(device));
    }
    return devices;
}

bool DeviceStore::Save(const QList<Device>& devices)
{
    QVariantList items;
    for (const auto& device : devices)
    {
        items.append(QVariantMap{{QStringLiteral("id"), device.id},
                                 {QStringLiteral("name"), device.name},
                                 {QStringLiteral("host"), device.host},
                                 {QStringLiteral("port"), device.port}});
    }
    settings_.setValue(QStringLiteral("devices"), items);
    settings_.sync();
    return settings_.status() == QSettings::NoError;
}
