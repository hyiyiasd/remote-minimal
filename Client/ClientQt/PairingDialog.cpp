#include "PairingDialog.h"
#include "DeviceStore.h"
#include "SecretStore.h"
#include "ShortRequest.h"
#include "../../Common/WatchProtocol.h"
#include <QCryptographicHash>
#include <QSettings>
#include <QProgressDialog>
#include <QMessageBox>
#include <QPointer>
#include "../WatchSession.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

std::optional<std::string> PromptPairing(QWidget* parent, const QString& heading,
                                        const QString& detail, const QString& action)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(heading);
    dialog.setMinimumWidth(390);
    dialog.setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    auto* form = new QVBoxLayout(&dialog);
    form->setContentsMargins(19, 18, 19, 17);
    if (!detail.isEmpty())
    {
        auto* info = new QLabel(detail);
        info->setTextFormat(Qt::PlainText);
        info->setWordWrap(true);
        form->addWidget(info);
    }
    auto* label = new QLabel(QStringLiteral("服务端配对码"));
    auto* input = new QLineEdit;
    input->setObjectName(QStringLiteral("pairingCode"));
    input->setEchoMode(QLineEdit::Password);
    input->setMaxLength(32);
    input->setPlaceholderText(QStringLiteral("输入 32 位十六进制配对码"));
    label->setBuddy(input);
    form->addWidget(label);
    form->addWidget(input);
    auto* error = new QLabel(QStringLiteral("请输入有效的 32 位十六进制配对码。"));
    error->setStyleSheet(QStringLiteral("color:#a43b30;"));
    error->hide();
    form->addWidget(error);

    auto* buttons = new QDialogButtonBox;
    auto* accept = buttons->addButton(action, QDialogButtonBox::AcceptRole);
    buttons->addButton(QStringLiteral("取消"), QDialogButtonBox::RejectRole);
    accept->setObjectName(QStringLiteral("dialogSubmit"));
    accept->setProperty("primary", true);
    accept->setDefault(true);
    form->addWidget(buttons);
    std::string token;
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto text = input->text().trimmed().toStdWString();
        if (WatchSession::ParsePairing(text.c_str(), token))
            dialog.accept();
        else
            error->show();
    });
    input->setFocus();
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return token;
}

namespace {
QString PairingKey(const Device& device)
{
    QSettings pins(QSettings::NativeFormat, QSettings::UserScope, QStringLiteral("RemoteMinimal"), QStringLiteral("TlsPins"));
    const auto endpoint = device.host + QStringLiteral(":%1").arg(device.port);
    const auto identity = endpoint + u'|' + pins.value(endpoint).toString();
    return QStringLiteral("pairing/") + QString::fromLatin1(QCryptographicHash::hash(identity.toUtf8(), QCryptographicHash::Sha256).toHex());
}
}

void ForgetPairing(const Device& device) { RemoveSecret(PairingKey(device)); }

std::optional<std::string> RememberedPairing(QWidget* parent, const Device& device)
{
    const auto key = PairingKey(device);
    auto saved = LoadSecret(key);
    std::string token(saved.constData(), std::size_t(saved.size()));
    for (;;) {
        if (token.size() != WatchWire::TokenSize) {
            auto entered = PromptPairing(parent, QStringLiteral("输入配对码"),
                QStringLiteral("连接 %1（%2）。验证成功后加密保存在本机，配对码失效时才需重新输入。")
                    .arg(device.name, device.Endpoint()), QStringLiteral("验证并记住"));
            if (!entered) return std::nullopt;
            token = std::move(*entered);
        }
        QProgressDialog progress(QStringLiteral("正在验证配对码…"), QStringLiteral("取消"), 0, 0, parent);
        progress.setWindowTitle(QStringLiteral("连接 %1").arg(device.name));
        progress.setMinimumDuration(0);
        progress.setAutoClose(false);
        QString error;
        bool completed = false, rejected = false;
        QPointer<ShortRequest> request = new ShortRequest(&progress);
        request->onFinished = [&](const QString& message) {
            error = message; rejected = request && request->serverError == WatchWire::PairingRejected;
            completed = true; progress.accept();
        };
        request->Start(device.host, device.port, CPacket(WatchWire::CheckPairing, token));
        progress.exec();
        if (request) delete request.data();
        if (!completed) return std::nullopt;
        if (rejected) {
            RemoveSecret(key); token.clear();
            QMessageBox::information(parent, QStringLiteral("重新配对"), QStringLiteral("配对码不正确或已刷新，请输入当前配对码。"));
            continue;
        }
        if (!error.isEmpty()) {
            QMessageBox::warning(parent, QStringLiteral("连接失败"), error);
            return std::nullopt;
        }
        if (!SaveSecret(key, QByteArray(token.data(), qsizetype(token.size()))))
            QMessageBox::warning(parent, QStringLiteral("保存配对码"), QStringLiteral("本次验证成功，但无法加密保存配对码。"));
        return token;
    }
}
