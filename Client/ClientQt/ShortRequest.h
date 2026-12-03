#pragma once
#include "../../Common/Packet.h"
#include <QObject>
#include "SecureSocket.h"
#include <QTimer>
#include <functional>

class ShortRequest : public QObject
{
public:
    explicit ShortRequest(QObject* parent);
    void Start(const QString& host, quint16 port, const CPacket& request, const std::string& pairing = {});
    std::uint32_t serverError = 0;

    std::function<QString(const std::string&)> onPacket;
    std::function<void(const QString&)> onFinished;

private:
    void Read();
    void Finish(const QString& error);

    SecureSocket socket_;
    QTimer timeout_;
    QByteArray pending_, request_;
    std::uint16_t command_ = 0;
    bool received_ = false, finished_ = false;
};
