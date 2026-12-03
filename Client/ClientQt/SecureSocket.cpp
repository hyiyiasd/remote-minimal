#include "SecureSocket.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QMessageBox>
#include <QSettings>
#include <QSslCertificate>
#include <QSslError>

SecureSocket::SecureSocket(QObject* parent) : QSslSocket(parent)
{
    setProtocol(QSsl::TlsV1_2OrLater);
    setPeerVerifyMode(QSslSocket::VerifyPeer);
    connect(this, &QSslSocket::sslErrors, this, [this](const QList<QSslError>& errors) {
        for (const auto& error : errors)
        {
            if (error.error() != QSslError::SelfSignedCertificate &&
                error.error() != QSslError::SelfSignedCertificateInChain &&
                error.error() != QSslError::HostNameMismatch &&
                error.error() != QSslError::CertificateUntrusted)
            {
                Reject(QStringLiteral("TLS 证书无效：%1").arg(error.errorString()));
                return;
            }
        }
        if (VerifyPin()) ignoreSslErrors(errors);
    });
    // Also pin certificates that already pass the OS trust chain validation.
    connect(this, &QSslSocket::encrypted, this, [this] { VerifyPin(); });
}

void SecureSocket::Connect(const QString& host, quint16 port, bool allowNewCertificate)
{
    endpoint_ = host + QStringLiteral(":%1").arg(port);
    allowNewCertificate_ = allowNewCertificate;
    connectToHostEncrypted(host, port);
}

void SecureSocket::Reject(const QString& message)
{
    abort();
    if (onRejected) onRejected(message);
}

bool SecureSocket::VerifyPin()
{
    const auto certificate = peerCertificate();
    const auto now = QDateTime::currentDateTimeUtc();
    if (certificate.isNull() || now < certificate.effectiveDate() || now > certificate.expiryDate())
    {
        Reject(QStringLiteral("TLS 证书缺失或不在有效期内"));
        return false;
    }
    const auto fingerprint = certificate.digest(QCryptographicHash::Sha256).toHex();
    if (fingerprint.size() != 64)
    {
        Reject(QStringLiteral("无法计算设备证书指纹"));
        return false;
    }
    QSettings pins(QSettings::NativeFormat, QSettings::UserScope,
                   QStringLiteral("RemoteMinimal"), QStringLiteral("TlsPins"));
    const auto saved = pins.value(endpoint_).toString().toLatin1();
    if (saved == fingerprint) return true;
    if (!saved.isEmpty())
    {
        Reject(QStringLiteral("设备证书发生变化，已拒绝连接。请核实设备后清除该地址的旧证书记录。"));
        return false;
    }
    if (!allowNewCertificate_)
    {
        Reject(QStringLiteral("设备证书尚未确认，请先在主页面检测连接并确认指纹"));
        return false;
    }
    const auto message = QStringLiteral("首次连接设备 %1。\n请与目标电脑本机配对码输入框的悬停提示中的 TLS 指纹核对。\n\nSHA-256\n%2\n\n是否信任并保存此设备证书？")
                             .arg(endpoint_, QString::fromLatin1(fingerprint));
    if (onTrustPrompt) onTrustPrompt(true);
    const auto choice = QMessageBox::question(QApplication::activeWindow(), QStringLiteral("确认设备证书"), message,
                                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (onTrustPrompt) onTrustPrompt(false);
    if (choice != QMessageBox::Yes)
    {
        Reject(QStringLiteral("已取消信任设备证书"));
        return false;
    }
    pins.setValue(endpoint_, QString::fromLatin1(fingerprint));
    pins.sync();
    if (pins.status() != QSettings::NoError)
    {
        Reject(QStringLiteral("无法保存设备证书"));
        return false;
    }
    return true;
}
