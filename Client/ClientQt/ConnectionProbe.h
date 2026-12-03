#pragma once
#include <QObject>
#include "SecureSocket.h"
#include <QTimer>

class ConnectionProbe : public QObject
{
    Q_OBJECT

public:
    explicit ConnectionProbe(QObject* parent = nullptr);
    void Start(const QString& address, quint16 port);

Q_SIGNALS:
    void Completed(const QString& result);

private:
    void Read();
    void Finish(const QString& result);

    SecureSocket socket_;
    QTimer timeout_;
    QByteArray buffer_;
    bool acknowledged_ = false;
    bool finished_ = false;
};
