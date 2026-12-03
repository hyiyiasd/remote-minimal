#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include "AliDdns.h"
#include "DeviceStore.h"
#include "SecretStore.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageAuthenticationCode>
#include <QMessageBox>
#include <QNetworkInterface>
#include <QNetworkReply>
#include <QPushButton>
#include <QSettings>
#include <QUrl>
#include <QUuid>
#include <algorithm>
#include <cstring>

namespace {
const auto IdKey = QStringLiteral("ddns/aliyun/accessId");
const auto SecretKey = QStringLiteral("ddns/aliyun/accessSecret");
QByteArray Encode(const QByteArray& value) { return QUrl::toPercentEncoding(QString::fromUtf8(value)); }
}

AliDdns::AliDdns(QObject* parent) : QObject(parent)
{
    QSettings settings;
    config_.enabled = settings.value(QStringLiteral("ddns/enabled"), false).toBool();
    config_.domain = settings.value(QStringLiteral("ddns/domain")).toString();
    config_.record = settings.value(QStringLiteral("ddns/record"), QStringLiteral("pc")).toString();
    config_.interfaceName = settings.value(QStringLiteral("ddns/interface")).toString();
    accessId_ = LoadSecret(IdKey); accessSecret_ = LoadSecret(SecretKey);
    timer_.setInterval(60000);
    connect(&timer_, &QTimer::timeout, this, [this] { Update(); });
    timer_.start();
    Notify(config_.enabled ? QStringLiteral("DDNS 等待更新") : QStringLiteral("DDNS 未启用"));
    QTimer::singleShot(0, this, [this] { Update(true); });
}

AliDdns::~AliDdns()
{
    timer_.stop(); ++generation_;
    for (auto* reply : network_.findChildren<QNetworkReply*>()) { reply->disconnect(this); reply->abort(); }
}

QString AliDdns::CurrentIpv6(const QString& interfaceName)
{
    // Prefer the routed adapter and a non-temporary address; do not publish a router WAN address.
    DWORD routedIndex = 0;
    sockaddr_in6 destination{}; destination.sin6_family = AF_INET6;
    InetPtonW(AF_INET6, L"2606:4700:4700::1111", &destination.sin6_addr);
    GetBestInterfaceEx(reinterpret_cast<sockaddr*>(&destination), &routedIndex);
    MIB_UNICASTIPADDRESS_TABLE* table = nullptr;
    if (GetUnicastIpAddressTable(AF_INET6, &table) != NO_ERROR) return {};
    QString best;
    int bestScore = -1;
    for (ULONG index = 0; index < table->NumEntries; ++index) {
        const auto& row = table->Table[index];
        const auto adapter = QNetworkInterface::interfaceFromIndex(int(row.InterfaceIndex));
        if (!(adapter.flags() & QNetworkInterface::IsUp) || !(adapter.flags() & QNetworkInterface::IsRunning) ||
            row.DadState != IpDadStatePreferred || row.SkipAsSource) continue;
        if (!interfaceName.isEmpty() && adapter.name() != interfaceName) continue;
        if (interfaceName.isEmpty() && routedIndex && row.InterfaceIndex != routedIndex) continue;
        Q_IPV6ADDR bytes; std::memcpy(bytes.c, &row.Address.Ipv6.sin6_addr, 16);
        if ((bytes.c[0] & 0xe0) != 0x20) continue; // Global unicast 2000::/3 only.
        int score = row.SuffixOrigin == IpSuffixOriginRandom ? 0 : row.SuffixOrigin == IpSuffixOriginDhcp ? 1 : 2;
        const auto address = QHostAddress(bytes).toString();
        if (score > bestScore || (score == bestScore && address < best)) { best = address; bestScore = score; }
    }
    FreeMibTable(table);
    return best;
}

QByteArray AliDdns::SignedParameters(QMap<QString, QString> parameters, const QByteArray& secret, const QByteArray& method)
{
    parameters.remove(QStringLiteral("Signature"));
    QByteArray canonical;
    for (auto it = parameters.cbegin(); it != parameters.cend(); ++it) {
        if (!canonical.isEmpty()) canonical += '&';
        canonical += Encode(it.key().toUtf8()) + '=' + Encode(it.value().toUtf8());
    }
    const auto signature = QMessageAuthenticationCode::hash(method + "&%2F&" + Encode(canonical),
        secret + '&', QCryptographicHash::Sha1).toBase64();
    return canonical + "&Signature=" + Encode(signature);
}

void AliDdns::Notify(const QString& message) { status_ = message; if (onStatus) onStatus(message); }

void AliDdns::Finish(const QString& error, const QString& address)
{
    busy_ = false;
    const auto now = QDateTime::currentSecsSinceEpoch();
    if (error.isEmpty()) {
        failures_ = 0; lastAddress_ = address; verifiedAt_ = now; nextCheck_ = now + 60;
        Notify(QStringLiteral("%1 → %2 · 已同步 %3").arg(config_.Host(), address, QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"))));
    } else {
        failures_ = std::min(5u, failures_ + 1);
        nextCheck_ = now + std::min(900u, 60u << (failures_ - 1));
        Notify(QStringLiteral("DDNS：%1（稍后重试）").arg(error));
    }
}

void AliDdns::Call(QMap<QString, QString> parameters, std::function<void(const QJsonObject&)> done)
{
    parameters.insert(QStringLiteral("AccessKeyId"), QString::fromUtf8(accessId_));
    parameters.insert(QStringLiteral("Version"), QStringLiteral("2015-01-09"));
    parameters.insert(QStringLiteral("Format"), QStringLiteral("JSON"));
    parameters.insert(QStringLiteral("SignatureMethod"), QStringLiteral("HMAC-SHA1"));
    parameters.insert(QStringLiteral("SignatureVersion"), QStringLiteral("1.0"));
    parameters.insert(QStringLiteral("SignatureNonce"), QUuid::createUuid().toString(QUuid::WithoutBraces));
    parameters.insert(QStringLiteral("Timestamp"), QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyy-MM-dd'T'HH:mm:ss'Z'")));
    QNetworkRequest request(QUrl(QStringLiteral("https://alidns.aliyuncs.com/")));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(15000);
    auto* reply = network_.post(request, SignedParameters(parameters, accessSecret_));
    const auto generation = generation_;
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, done = std::move(done)] {
        reply->deleteLater();
        if (generation != generation_) return;
        if (reply->bytesAvailable() > 1024 * 1024) { Finish(QStringLiteral("阿里云响应过大")); return; }
        const auto result = QJsonDocument::fromJson(reply->readAll()).object();
        if (!result.value(QStringLiteral("Code")).toString().isEmpty()) {
            // Do not display signed request URLs, AccessKeys, or full provider responses.
            Finish(QStringLiteral("阿里云返回 %1，请检查 RAM 权限、域名和电脑时间").arg(result.value(QStringLiteral("Code")).toString())); return;
        }
        if (reply->error() != QNetworkReply::NoError || result.isEmpty()) {
            Finish(QStringLiteral("阿里云 HTTPS 请求失败，请检查网络和系统时间")); return;
        }
        done(result);
    });
}

QJsonObject AliDdns::FindRecord(const QJsonObject& result, const QString& rr, QString& error)
{
    error.clear();
    const auto records = result.value(QStringLiteral("DomainRecords")).toObject().value(QStringLiteral("Record"));
    if (!records.isArray() || result.value(QStringLiteral("TotalCount")).toInt(-1) < 0) {
        error = QStringLiteral("阿里云记录列表格式无效"); return {};
    }
    if (result.value(QStringLiteral("TotalCount")).toInt() > 100) {
        error = QStringLiteral("该主机记录过多，请使用独立的 DDNS 子域名"); return {};
    }
    QJsonObject record;
    for (const auto& value : records.toArray()) {
        const auto item = value.toObject();
        if (item.value(QStringLiteral("RR")).toString() != rr ||
            item.value(QStringLiteral("Type")).toString().compare(QStringLiteral("AAAA"), Qt::CaseInsensitive) ||
            item.value(QStringLiteral("Line")).toString() != QStringLiteral("default")) continue;
        if (!record.isEmpty()) { error = QStringLiteral("存在多条默认线路 AAAA，请使用独立的 DDNS 主机记录"); return {}; }
        record = item;
    }
    if (!record.isEmpty() && record.value(QStringLiteral("Status")).toString().compare(QStringLiteral("ENABLE"), Qt::CaseInsensitive)) {
        error = QStringLiteral("该 AAAA 记录已禁用，请在阿里云控制台确认"); return {};
    }
    return record;
}

void AliDdns::Update(bool force)
{
    if (!config_.enabled || busy_) return;
    if (accessId_.isEmpty() || accessSecret_.isEmpty() || config_.domain.isEmpty()) {
        Notify(QStringLiteral("DDNS 配置不完整，请打开阿里云 DDNS 设置")); return;
    }
    const auto now = QDateTime::currentSecsSinceEpoch();
    if (!force && now < nextCheck_) return;
    const auto address = CurrentIpv6(config_.interfaceName);
    if (address.isEmpty()) { Finish(QStringLiteral("没有可发布的公网 IPv6 地址")); return; }
    if (!force && address == lastAddress_ && now - verifiedAt_ < 900) return;
    busy_ = true; Notify(QStringLiteral("正在同步 %1…").arg(config_.Host()));
    Call({{QStringLiteral("Action"), QStringLiteral("DescribeSubDomainRecords")},
          {QStringLiteral("SubDomain"), config_.Host()}, {QStringLiteral("DomainName"), config_.domain},
          {QStringLiteral("Type"), QStringLiteral("AAAA")}, {QStringLiteral("PageSize"), QStringLiteral("100")}},
        [this, address](const QJsonObject& result) {
            QString error;
            const auto record = FindRecord(result, config_.record, error);
            if (!error.isEmpty()) { Finish(error); return; }
            if (!record.isEmpty() && QHostAddress(record.value(QStringLiteral("Value")).toString()) == QHostAddress(address)) { Finish({}, address); return; }
            QMap<QString, QString> update{{QStringLiteral("Action"), record.isEmpty() ? QStringLiteral("AddDomainRecord") : QStringLiteral("UpdateDomainRecord")},
                {QStringLiteral("RR"), config_.record}, {QStringLiteral("Type"), QStringLiteral("AAAA")},
                {QStringLiteral("Value"), address}, {QStringLiteral("Line"), QStringLiteral("default")}};
            if (record.isEmpty()) { update.insert(QStringLiteral("DomainName"), config_.domain); update.insert(QStringLiteral("TTL"), QStringLiteral("600")); }
            else { const auto id = record.value(QStringLiteral("RecordId")).toString(); if (id.isEmpty()) { Finish(QStringLiteral("阿里云记录 ID 缺失")); return; } update.insert(QStringLiteral("RecordId"), id); }
            Call(update, [this, address](const QJsonObject& response) {
                if (response.value(QStringLiteral("RecordId")).toString().isEmpty()) Finish(QStringLiteral("阿里云未确认记录变更"));
                else Finish({}, address);
            });
        });
}

void AliDdns::Configure(QWidget* parent)
{
    QDialog dialog(parent); dialog.setWindowTitle(QStringLiteral("阿里云 IPv6 DDNS")); dialog.setMinimumWidth(520);
    auto* form = new QFormLayout(&dialog);
    auto* info = new QLabel(QStringLiteral("自动把本机公网 IPv6 同步到阿里云 AAAA 记录。手机和电脑端填写下方完整域名即可。\n使用仅允许该域名 DNS 查询和修改的 RAM 子账号 AccessKey；密钥使用 Windows 加密保存。"));
    info->setWordWrap(true); form->addRow(info);
    QCheckBox enabled(QStringLiteral("随电脑客户端启动自动更新")); enabled.setChecked(config_.enabled); form->addRow(&enabled);
    QLineEdit domain(config_.domain), record(config_.record), id(QString::fromUtf8(accessId_)), secret;
    domain.setPlaceholderText(QStringLiteral("example.com")); record.setPlaceholderText(QStringLiteral("pc，根域名填 @"));
    id.setEchoMode(QLineEdit::Password); secret.setEchoMode(QLineEdit::Password);
    secret.setPlaceholderText(accessSecret_.isEmpty() ? QStringLiteral("RAM AccessKey Secret") : QStringLiteral("已加密保存，留空保留原值"));
    form->addRow(QStringLiteral("阿里云主域名"), &domain); form->addRow(QStringLiteral("主机记录"), &record);
    form->addRow(QStringLiteral("AccessKey ID"), &id); form->addRow(QStringLiteral("AccessKey Secret"), &secret);
    QComboBox adapter; adapter.addItem(QStringLiteral("自动选择当前 IPv6 出口"), QString());
    for (const auto& item : QNetworkInterface::allInterfaces()) if (item.flags() & QNetworkInterface::IsUp) adapter.addItem(item.humanReadableName(), item.name());
    adapter.setCurrentIndex(std::max(0, adapter.findData(config_.interfaceName))); form->addRow(QStringLiteral("网卡"), &adapter);
    QLabel address(QStringLiteral("当前 IPv6：%1").arg(CurrentIpv6(config_.interfaceName))); address.setTextInteractionFlags(Qt::TextSelectableByMouse); form->addRow(&address);
    QLabel status(status_); status.setWordWrap(true); status.setTextFormat(Qt::PlainText); form->addRow(&status);
    QCheckBox clear(QStringLiteral("清除已保存的阿里云 AccessKey 并停用 DDNS")); form->addRow(&clear);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    form->addRow(buttons); connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        DdnsConfig config; config.enabled = enabled.isChecked() && !clear.isChecked();
        config.domain = Device::NormalizeAddress(domain.text()); config.record = record.text().trimmed().toLower(); config.interfaceName = adapter.currentData().toString();
        const auto normalizedHost = Device::NormalizeAddress(config.Host());
        if (config.enabled && (config.domain.isEmpty() || QHostAddress(config.domain).protocol() != QAbstractSocket::UnknownNetworkLayerProtocol ||
            config.record.isEmpty() || normalizedHost.isEmpty() || config.Host() != normalizedHost)) {
            QMessageBox::warning(&dialog, QStringLiteral("DDNS 配置"), QStringLiteral("请输入有效主域名和主机记录，例如 example.com 与 pc。")); return;
        }
        auto nextId = id.text().trimmed().toUtf8(); auto nextSecret = secret.text().trimmed().toUtf8();
        if (nextSecret.isEmpty()) nextSecret = accessSecret_;
        if (config.enabled && (nextId.isEmpty() || nextSecret.isEmpty())) { QMessageBox::warning(&dialog, QStringLiteral("DDNS 配置"), QStringLiteral("请填写 RAM AccessKey ID 和 Secret。")); return; }
        if (!clear.isChecked() && ((!nextId.isEmpty() && !SaveSecret(IdKey, nextId)) || (!nextSecret.isEmpty() && !SaveSecret(SecretKey, nextSecret)))) {
            QMessageBox::warning(&dialog, QStringLiteral("DDNS 配置"), QStringLiteral("无法加密保存 AccessKey，配置未启用。")); return;
        }
        if (clear.isChecked()) { RemoveSecret(IdKey); RemoveSecret(SecretKey); nextId.clear(); nextSecret.clear(); }
        ++generation_; for (auto* reply : network_.findChildren<QNetworkReply*>()) reply->abort();
        busy_ = false; config_ = config; accessId_ = nextId; accessSecret_ = nextSecret; lastAddress_.clear(); failures_ = 0;
        QSettings settings; settings.setValue(QStringLiteral("ddns/enabled"), config_.enabled); settings.setValue(QStringLiteral("ddns/domain"), config_.domain);
        settings.setValue(QStringLiteral("ddns/record"), config_.record); settings.setValue(QStringLiteral("ddns/interface"), config_.interfaceName); settings.sync();
        Notify(config_.enabled ? QStringLiteral("DDNS 等待更新") : QStringLiteral("DDNS 未启用")); dialog.accept();
        if (config_.enabled) QTimer::singleShot(0, this, [this] { Update(true); });
    });
    auto* refresh = buttons->addButton(QStringLiteral("立即检查"), QDialogButtonBox::ActionRole);
    connect(refresh, &QPushButton::clicked, &dialog, [this, &status, &address] { Update(true); status.setText(status_); address.setText(QStringLiteral("当前 IPv6：%1").arg(CurrentIpv6(config_.interfaceName))); });
    QTimer statusTimer; statusTimer.setInterval(500); connect(&statusTimer, &QTimer::timeout, &dialog, [this, &status] { status.setText(status_); }); statusTimer.start();
    dialog.exec();
}
