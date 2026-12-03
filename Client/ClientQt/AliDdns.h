#pragma once
#include <QObject>
#include <QNetworkAccessManager>
#include <QTimer>
#include <QMap>
#include <QJsonObject>
#include <functional>

class QWidget;
struct DdnsConfig {
    bool enabled = false;
    QString domain, record = QStringLiteral("pc"), interfaceName;
    QString Host() const { return record == QStringLiteral("@") ? domain : record + u'.' + domain; }
};

class AliDdns : public QObject {
public:
    explicit AliDdns(QObject* parent);
    ~AliDdns() override;
    void Configure(QWidget* parent);
    void Update(bool force = false);
    QString Status() const { return status_; }
    std::function<void(const QString&)> onStatus;
    static QString CurrentIpv6(const QString& interfaceName = {});
    static QByteArray SignedParameters(QMap<QString, QString> parameters, const QByteArray& secret,
                                      const QByteArray& method = "POST");
    static QJsonObject FindRecord(const QJsonObject& result, const QString& rr, QString& error);
private:
    void Call(QMap<QString, QString> parameters, std::function<void(const QJsonObject&)> done);
    void Finish(const QString& error, const QString& address = {});
    void Notify(const QString& message);
    QNetworkAccessManager network_;
    QTimer timer_;
    DdnsConfig config_;
    QByteArray accessId_, accessSecret_;
    QString status_, lastAddress_;
    qint64 nextCheck_ = 0, verifiedAt_ = 0;
    unsigned failures_ = 0, generation_ = 0;
    bool busy_ = false;
};
