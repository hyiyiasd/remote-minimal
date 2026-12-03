#pragma once
#include <QByteArray>
#include <QString>

// Windows current-user DPAPI; plaintext secrets never enter the settings file.
QByteArray LoadSecret(const QString& key);
bool SaveSecret(const QString& key, const QByteArray& value);
void RemoveSecret(const QString& key);
