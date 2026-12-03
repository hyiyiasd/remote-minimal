#pragma once
#include <QSslSocket>
#include <functional>

class SecureSocket : public QSslSocket
{
public:
    explicit SecureSocket(QObject* parent = nullptr);
    void Connect(const QString& host, quint16 port, bool allowNewCertificate = false);
    std::function<void(const QString&)> onRejected;
    std::function<void(bool)> onTrustPrompt;
private:
    bool VerifyPin();
    void Reject(const QString& message);
    QString endpoint_;
    bool allowNewCertificate_ = false;
};
