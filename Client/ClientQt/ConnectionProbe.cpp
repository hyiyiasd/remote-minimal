#include "ConnectionProbe.h"
#include "../CheckConnection.h"
#include "../../Common/Packet.h"
#include <QHostAddress>

ConnectionProbe::ConnectionProbe(QObject* parent) : QObject(parent)
{
    timeout_.setSingleShot(true);
    socket_.setReadBufferSize(4096);
    connect(&timeout_, &QTimer::timeout, this, [this] { Finish(QStringLiteral("连接超时")); });
    socket_.onRejected = [this](const QString& error) { Finish(error); };
    socket_.onTrustPrompt = [this](bool active) {
        if (active) timeout_.stop();
        else if (!finished_) timeout_.start(5000);
    };
    connect(&socket_, &QSslSocket::encrypted, this, [this] {
        if (!socket_.isEncrypted()) return;
        const auto bytes = CPacket(kConnectionCheckCommand).Data();
        if (socket_.write(bytes.data(), static_cast<qint64>(bytes.size())) != qint64(bytes.size()))
            Finish(QStringLiteral("发送失败"));
    });
    connect(&socket_, &QTcpSocket::readyRead, this, &ConnectionProbe::Read);
    connect(&socket_, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        switch (error)
        {
        case QAbstractSocket::ConnectionRefusedError: Finish(QStringLiteral("连接被拒绝")); break;
        case QAbstractSocket::SocketTimeoutError: Finish(QStringLiteral("连接超时")); break;
        case QAbstractSocket::RemoteHostClosedError: Finish(QStringLiteral("服务端提前断开")); break;
        default: Finish(QStringLiteral("连接失败")); break;
        }
    });
}

void ConnectionProbe::Start(const QString& address, quint16 port)
{
    timeout_.start(3000);
    socket_.Connect(address, port, true);
}

void ConnectionProbe::Read()
{
    if (finished_)
        return;
    buffer_ += socket_.readAll();
    while (buffer_.size() >= 6)
    {
        if (Protocol::U32(buffer_.constData() + 2) > 1024)
        {
            Finish(QStringLiteral("响应格式错误"));
            return;
        }
        CPacket packet;
        std::size_t used = 0;
        const auto result = CPacket::Parse(buffer_.constData(), std::size_t(buffer_.size()),
                                           packet, used);
        if (result == Protocol::ParseResult::Incomplete)
            return;
        if (result == Protocol::ParseResult::Invalid)
        {
            Finish(QStringLiteral("响应格式错误"));
            return;
        }
        buffer_.remove(0, qsizetype(used));
        if (!acknowledged_ && packet.sCmd == kConnectionCheckCommand && packet.strData.empty())
        {
            acknowledged_ = true;
            continue;
        }
        if (acknowledged_ && packet.sCmd == Protocol::End && packet.strData.size() == 2 &&
            Protocol::U16(packet.strData.data()) == kConnectionCheckCommand && buffer_.isEmpty())
        {
            Finish(QStringLiteral("可达"));
            return;
        }
        Finish(packet.sCmd == Protocol::Error ? QStringLiteral("服务端拒绝请求") :
                                                QStringLiteral("响应格式错误"));
        return;
    }
}

void ConnectionProbe::Finish(const QString& result)
{
    if (finished_)
        return;
    finished_ = true;
    timeout_.stop();
    socket_.abort();
    Q_EMIT Completed(result);
}
