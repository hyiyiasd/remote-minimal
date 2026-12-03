#pragma once
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <winsock2.h>
#include <windows.h>
#include <security.h>
#include <schannel.h>
#include <wincrypt.h>
#include <memory>
#include <string>

namespace TransportTls
{
class Credentials
{
public:
    explicit Credentials(bool server);
    ~Credentials();
    Credentials(const Credentials&) = delete;
    Credentials& operator=(const Credentials&) = delete;
    CredHandle handle{};
    std::string Fingerprint() const;
private:
    PCCERT_CONTEXT certificate_ = nullptr;
};

// Socket I/O remains with the caller so IOCP can keep its existing ownership.
class Channel
{
public:
    Channel(std::shared_ptr<Credentials> credentials, bool server);
    ~Channel();
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;
    bool Ready() const { return ready_; }
    void Feed(const char* bytes, std::size_t size, std::string& outgoing, std::string& plaintext);
    std::string Encrypt(const std::string& plaintext);
    std::string PeerFingerprint();
private:
    std::shared_ptr<Credentials> credentials_;
    CtxtHandle context_{};
    bool server_, haveContext_ = false, ready_ = false;
    std::string pending_;
    SecPkgContext_StreamSizes sizes_{};
};

bool IsPinned(const std::string& endpoint, const std::string& fingerprint);
}
