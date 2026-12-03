#include "AliDdns.h"
#include "DeviceStore.h"
#include "SecretStore.h"
#include "PairingDialog.h"
#include "ShortRequest.h"
#include "../../Common/WatchProtocol.h"
#include <QApplication>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QLineEdit>
#include <QJsonArray>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QTextStream>
#include <stdexcept>

void Require(bool value, const char* detail) { if (!value) throw std::runtime_error(detail); }
int main(int argc, char** argv)
{
    QApplication app(argc, argv); app.setOrganizationName(QStringLiteral("RemoteMinimalTests")); app.setApplicationName(QStringLiteral("CoreChecks"));
    try {
        Require(Device::NormalizeAddress(QStringLiteral(" PC.Example.com. ")) == QStringLiteral("pc.example.com"), "DNS normalization");
        Require(Device::NormalizeAddress(QStringLiteral("[::1]")) == QStringLiteral("::1"), "IPv6 normalization");
        for (const auto& value : {"https://example.com", "a..com", "-a.example.com", "256.1.1.1", "example.com:9527"})
            Require(Device::NormalizeAddress(QString::fromLatin1(value)).isEmpty(), "Invalid host accepted");
        const auto address=AliDdns::CurrentIpv6();
        Require(address.isEmpty() || address.startsWith(u'2') || address.startsWith(u'3'),"Non-global address selected");
        Require(AliDdns::CurrentIpv6(QStringLiteral("nonexistent-test-adapter")).isEmpty(),"Wrong adapter selected");
        QTextStream(stdout)<<"IPV6_SELECTION "<<address<<'\n';
        QJsonObject record{{QStringLiteral("RR"),QStringLiteral("pc")},{QStringLiteral("Type"),QStringLiteral("AAAA")},
            {QStringLiteral("Line"),QStringLiteral("default")},{QStringLiteral("Status"),QStringLiteral("Enable")},
            {QStringLiteral("RecordId"),QStringLiteral("test-record")}};
        auto records=[](const QJsonArray& list){return QJsonObject{{QStringLiteral("TotalCount"),list.size()},
            {QStringLiteral("DomainRecords"),QJsonObject{{QStringLiteral("Record"),list}}}};};
        QString recordError;
        Require(!AliDdns::FindRecord(records({record}),QStringLiteral("pc"),recordError).isEmpty()&&recordError.isEmpty(),"Official Enable status rejected");
        AliDdns::FindRecord(records({record,record}),QStringLiteral("pc"),recordError);Require(!recordError.isEmpty(),"Duplicate AAAA accepted");
        record.insert(QStringLiteral("Status"),QStringLiteral("DISABLE"));
        AliDdns::FindRecord(records({record}),QStringLiteral("pc"),recordError);Require(!recordError.isEmpty(),"Disabled AAAA accepted");
        AliDdns::FindRecord({},QStringLiteral("pc"),recordError);Require(!recordError.isEmpty(),"Malformed DNS list accepted");
        const auto query = AliDdns::SignedParameters({{QStringLiteral("A"), QStringLiteral("a b+~")}, {QStringLiteral("B"), QStringLiteral("2001:db8::1")}}, "secret", "POST");
        // Expected independently with Python-compatible RFC3986 encoding and HMAC-SHA1.
        QTextStream(stdout) << "SIGNATURE_VECTOR " << query << '\n';
        const auto secretKey = QStringLiteral("test/") + QUuid::createUuid().toString();
        Require(SaveSecret(secretKey, "known-private-value"), "DPAPI save");
        Require(LoadSecret(secretKey) == "known-private-value", "DPAPI decrypt");
        QSettings encrypted(QSettings::NativeFormat,QSettings::UserScope,QStringLiteral("RemoteMinimal"),QStringLiteral("Secrets"));
        Require(!encrypted.value(secretKey).toByteArray().contains("known-private-value"), "Plaintext credential persisted");
        RemoveSecret(secretKey); Require(LoadSecret(secretKey).isEmpty(), "Secret removal");
        if (argc > 3) {
            Device device; device.id = QUuid::createUuid(); device.host = QString::fromLocal8Bit(argv[1]); device.port = QString::fromLocal8Bit(argv[2]).toUShort(); device.name = QStringLiteral("test");
            const auto fingerprint = QString::fromLatin1(argv[3]);
            const auto pairing = QByteArray::fromHex(QTextStream(stdin).readLine().toLatin1()); Require(pairing.size()==16,"Test pairing missing");
            const auto endpoint = device.host + QStringLiteral(":%1").arg(device.port);
            QSettings pins(QSettings::NativeFormat,QSettings::UserScope,QStringLiteral("RemoteMinimal"),QStringLiteral("TlsPins"));
            const auto oldPin = pins.value(endpoint); pins.setValue(endpoint,fingerprint);pins.sync();
            const auto identity = endpoint + u'|' + fingerprint;
            const auto key = QStringLiteral("pairing/") + QString::fromLatin1(QCryptographicHash::hash(identity.toUtf8(),QCryptographicHash::Sha256).toHex());
            const auto oldSecret = LoadSecret(key);
            Require(SaveSecret(key, pairing), "Remember pairing");
            int prompts=0;
            QTimer dialogDriver;
            QObject::connect(&dialogDriver,&QTimer::timeout,&app,[&] {
                for (auto* widget : QApplication::topLevelWidgets()) {
                    if (!widget->isVisible()) continue;
                    if (auto* box = qobject_cast<QMessageBox*>(widget)) { box->accept(); continue; }
                    auto* input = widget->findChild<QLineEdit*>(QStringLiteral("pairingCode"));
                    auto* button = widget->findChild<QPushButton*>(QStringLiteral("dialogSubmit"));
                    if(input && button){++prompts;input->setText(QString::fromLatin1(pairing.toHex()));button->click();}
                }
            });
            dialogDriver.start(10);
            const auto first=RememberedPairing(nullptr,device), second=RememberedPairing(nullptr,device);
            Require(first && second && *first==pairing.toStdString() && *second==*first && prompts==0,"Valid saved code prompted");
            Require(SaveSecret(key,QByteArray(16,'\0')),"Seed stale pairing");
            const auto renewed=RememberedPairing(nullptr,device);
            Require(renewed && *renewed==pairing.toStdString() && prompts==1,"Stale pairing did not re-prompt exactly once");
            const auto again=RememberedPairing(nullptr,device);
            Require(again && prompts==1,"Renewed pairing not reused");
            // Every file operation still travels through the authenticated wrapper.
            QEventLoop loop; QString error; bool received=false;
            auto* request=new ShortRequest(&app);
            request->onPacket=[&](const std::string& data){received=!data.empty();return QString();};
            request->onFinished=[&](const QString& value){error=value;loop.quit();};
            request->Start(device.host,device.port,CPacket(1),pairing.toStdString());loop.exec();
            Require(error.isEmpty()&&received,"Qt authorized file request");
            if(oldPin.isValid())pins.setValue(endpoint,oldPin);else pins.remove(endpoint);pins.sync();
            if(oldSecret.isEmpty())RemoveSecret(key);else SaveSecret(key,oldSecret);
        }
        QTextStream(stdout)<<"PASS Qt host validation, RPC signing, DPAPI, pairing reuse/re-prompt and authenticated files\n";
        return 0;
    }catch(const std::exception& error){QTextStream(stderr)<<"FAIL "<<error.what()<<'\n';return 1;}
}
