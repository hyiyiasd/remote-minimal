#include "SecretStore.h"
#include <QSettings>
#include <windows.h>
#include <wincrypt.h>

namespace {
QSettings Settings() { return QSettings(QSettings::NativeFormat, QSettings::UserScope,
    QStringLiteral("RemoteMinimal"), QStringLiteral("Secrets")); }
QByteArray Crypt(const QByteArray& value, const QString& key, bool encrypt)
{
    if (value.isEmpty()) return {};
    const auto entropyBytes = key.toUtf8();
    DATA_BLOB input{DWORD(value.size()), reinterpret_cast<BYTE*>(const_cast<char*>(value.constData()))};
    DATA_BLOB entropy{DWORD(entropyBytes.size()), reinterpret_cast<BYTE*>(const_cast<char*>(entropyBytes.constData()))};
    DATA_BLOB output{};
    const auto ok = encrypt ? CryptProtectData(&input, L"Remote Minimal", &entropy, nullptr, nullptr,
        CRYPTPROTECT_UI_FORBIDDEN, &output) : CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr,
        CRYPTPROTECT_UI_FORBIDDEN, &output);
    if (!ok) return {};
    QByteArray result(reinterpret_cast<char*>(output.pbData), qsizetype(output.cbData));
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return result;
}
}
QByteArray LoadSecret(const QString& key) { return Crypt(Settings().value(key).toByteArray(), key, false); }
bool SaveSecret(const QString& key, const QByteArray& value)
{
    const auto encrypted = Crypt(value, key, true);
    if (encrypted.isEmpty()) return false;
    auto settings = Settings(); settings.setValue(key, encrypted); settings.sync();
    return settings.status() == QSettings::NoError;
}
void RemoveSecret(const QString& key) { auto settings = Settings(); settings.remove(key); settings.sync(); }
