#include "ShortRequest.h"
#include "../../Common/WatchProtocol.h"
#include <QHostAddress>

ShortRequest::ShortRequest(QObject* parent) : QObject(parent)
{
    timeout_.setSingleShot(true);
    socket_.setReadBufferSize(128 * 1024);
    connect(&timeout_, &QTimer::timeout, this, [this] { Finish(QStringLiteral("连接或响应超时")); });
    socket_.onRejected = [this](const QString& error) { Finish(error); };
    connect(&socket_, &QSslSocket::encrypted, this, [this] {
        if (!socket_.isEncrypted()) return;
        timeout_.start(10000);
        if (socket_.write(request_) != request_.size())
            Finish(QStringLiteral("发送请求失败"));
        request_.clear();
    });
    connect(&socket_, &QTcpSocket::readyRead, this, &ShortRequest::Read);
    connect(&socket_, &QTcpSocket::errorOccurred, this, [this](auto error) {
        if (finished_)
            return;
        // Windows can signal EOF along with the last response bytes.
        if (error == QAbstractSocket::RemoteHostClosedError && socket_.bytesAvailable())
            Read();
        if (!finished_)
            Finish(error == QAbstractSocket::RemoteHostClosedError ?
                QStringLiteral("服务端提前断开") : socket_.errorString());
    });
}

void ShortRequest::Start(const QString& host, quint16 port, const CPacket& request, const std::string& pairing)
{
    command_ = request.sCmd;
    const auto bytes = (WatchWire::IsFileCommand(request.sCmd) ? WatchWire::AuthorizeFile(request, pairing) : request).Data();
    request_ = QByteArray(bytes.data(), qsizetype(bytes.size()));
    timeout_.start(4000);
    socket_.Connect(host, port);
}

void ShortRequest::Read()
{
    if (finished_)
        return;
    timeout_.start(10000);
    pending_.append(socket_.readAll());
    qsizetype offset = 0;
    while (pending_.size() - offset >= 6)
    {
        const auto* bytes = pending_.constData() + offset;
        if (Protocol::U32(bytes + 2) > 64 * 1024 + 4)
            break;
        CPacket packet;
        std::size_t used = 0;
        const auto parsed = CPacket::Parse(bytes, std::size_t(pending_.size() - offset), packet, used);
        if (parsed == Protocol::ParseResult::Incomplete)
        {
            pending_.remove(0, offset);
            return;
        }
        if (parsed == Protocol::ParseResult::Invalid)
            break;
        offset += qsizetype(used);

        if (packet.sCmd == command_)
        {
            received_ = true;
            const auto error = onPacket ? onPacket(packet.strData) : QString();
            if (error.isEmpty())
                continue;
            Finish(error);
            return;
        }
        if (packet.sCmd == Protocol::Error && packet.strData.size() >= 6 &&
            Protocol::U16(packet.strData.data()) == command_)
        {
            const auto status = Protocol::U32(packet.strData.data() + 2);
            serverError = status;
            Finish(status == WatchWire::PairingRejected ? QStringLiteral("配对码已失效，请重新输入") :
                status == 5 ? QStringLiteral("服务端没有访问该文件或操作的权限") :
                                 QStringLiteral("服务端返回错误（%1）").arg(status));
            return;
        }
        if (packet.sCmd == Protocol::End && packet.strData.size() == 2 &&
            Protocol::U16(packet.strData.data()) == command_ && offset == pending_.size() &&
            (received_ || command_ == 2))
        {
            Finish({});
            return;
        }
        break;
    }

    if (pending_.size() - offset < 6)
        pending_.remove(0, offset);
    else
        Finish(QStringLiteral("服务端响应格式错误"));
}

void ShortRequest::Finish(const QString& error)
{
    if (finished_)
        return;
    finished_ = true;
    timeout_.stop();
    socket_.abort();
    auto completed = std::move(onFinished);
    deleteLater();
    if (completed)
        completed(error);
}
