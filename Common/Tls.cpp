#include "Tls.h"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <vector>

#pragma comment(lib, "secur32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "advapi32.lib")

namespace TransportTls
{
namespace
{
void Check(bool success, const char* message)
{
    if (!success) throw std::runtime_error(message);
}

PCCERT_CONTEXT ServerCertificate()
{
    HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                    CERT_SYSTEM_STORE_CURRENT_USER, L"MY");
    Check(store != nullptr, "TLS certificate store unavailable");
    struct CloseStore { HCERTSTORE value; ~CloseStore() { CertCloseStore(value, 0); } } close{store};
    auto certificate = CertFindCertificateInStore(store, X509_ASN_ENCODING, 0,
        CERT_FIND_SUBJECT_STR_W, L"RemoteMinimal Local TLS", nullptr);
    if (certificate)
    {
        if (CertVerifyTimeValidity(nullptr, certificate->pCertInfo) == 0)
            return certificate;
        CertFreeCertificateContext(certificate);
    }
    HCRYPTPROV provider = 0;
    constexpr auto container = L"RemoteMinimalTlsIdentity";
    if (!CryptAcquireContextW(&provider, container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, 0))
        Check(GetLastError() == NTE_BAD_KEYSET &&
              CryptAcquireContextW(&provider, container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET),
              "TLS private key unavailable");
    struct ReleaseProvider { HCRYPTPROV value; ~ReleaseProvider() { CryptReleaseContext(value, 0); } } release{provider};
    HCRYPTKEY key = 0;
    if (!CryptGetUserKey(provider, AT_KEYEXCHANGE, &key))
        Check(CryptGenKey(provider, AT_KEYEXCHANGE, 2048u << 16, &key), "TLS key generation failed");
    CryptDestroyKey(key);
    DWORD nameSize = 0;
    Check(CertStrToNameW(X509_ASN_ENCODING, L"CN=RemoteMinimal Local TLS", CERT_X500_NAME_STR,
                        nullptr, nullptr, &nameSize, nullptr), "TLS subject failed");
    std::vector<BYTE> name(nameSize);
    Check(CertStrToNameW(X509_ASN_ENCODING, L"CN=RemoteMinimal Local TLS", CERT_X500_NAME_STR,
                        nullptr, name.data(), &nameSize, nullptr), "TLS subject failed");
    CERT_NAME_BLOB subject{nameSize, name.data()};
    CRYPT_KEY_PROV_INFO keyInfo{};
    keyInfo.pwszContainerName = const_cast<wchar_t*>(container);
    keyInfo.pwszProvName = const_cast<wchar_t*>(MS_ENH_RSA_AES_PROV_W);
    keyInfo.dwProvType = PROV_RSA_AES;
    keyInfo.dwKeySpec = AT_KEYEXCHANGE;
    CRYPT_ALGORITHM_IDENTIFIER signature{const_cast<char*>(szOID_RSA_SHA256RSA), {}};
    SYSTEMTIME expires{};
    GetSystemTime(&expires);
    expires.wYear += 5;
    certificate = CertCreateSelfSignCertificate(provider, &subject, 0, &keyInfo,
                                                &signature, nullptr, &expires, nullptr);
    Check(certificate != nullptr, "TLS certificate generation failed");
    if (!CertAddCertificateContextToStore(store, certificate, CERT_STORE_ADD_REPLACE_EXISTING, nullptr))
    {
        CertFreeCertificateContext(certificate);
        throw std::runtime_error("TLS certificate persistence failed");
    }
    return certificate;
}
}

Credentials::Credentials(bool server)
{
    SCHANNEL_CRED config{};
    config.dwVersion = SCHANNEL_CRED_VERSION;
    config.grbitEnabledProtocols = server ? SP_PROT_TLS1_2_SERVER : SP_PROT_TLS1_2_CLIENT;
    config.dwFlags = SCH_USE_STRONG_CRYPTO | SCH_CRED_NO_DEFAULT_CREDS;
    if (server)
    {
        certificate_ = ServerCertificate();
        config.cCreds = 1;
        config.paCred = &certificate_;
    }
    else
        config.dwFlags |= SCH_CRED_MANUAL_CRED_VALIDATION;
    TimeStamp expires{};
    const auto status = AcquireCredentialsHandleW(nullptr, const_cast<wchar_t*>(UNISP_NAME_W),
        server ? SECPKG_CRED_INBOUND : SECPKG_CRED_OUTBOUND, nullptr, &config, nullptr, nullptr, &handle, &expires);
    if (status != SEC_E_OK)
    {
        if (certificate_) CertFreeCertificateContext(certificate_);
        throw std::runtime_error("TLS credentials failed");
    }
}

Credentials::~Credentials()
{
    FreeCredentialsHandle(&handle);
    if (certificate_) CertFreeCertificateContext(certificate_);
}

std::string Credentials::Fingerprint() const
{
    Check(certificate_ != nullptr, "TLS server certificate unavailable");
    std::array<BYTE, 32> hash{};
    DWORD size = static_cast<DWORD>(hash.size());
    Check(CryptHashCertificate2(L"SHA256", 0, nullptr, certificate_->pbCertEncoded,
          certificate_->cbCertEncoded, hash.data(), &size) && size == hash.size(), "TLS fingerprint failed");
    constexpr char hex[] = "0123456789abcdef";
    std::string text;
    for (auto byte : hash) { text += hex[byte >> 4]; text += hex[byte & 15]; }
    return text;
}

Channel::Channel(std::shared_ptr<Credentials> credentials, bool server)
    : credentials_(std::move(credentials)), server_(server) {}

Channel::~Channel()
{
    if (haveContext_) DeleteSecurityContext(&context_);
}

void Channel::Feed(const char* bytes, std::size_t size, std::string& outgoing, std::string& plaintext)
{
    if (size) pending_.append(bytes, size);
    Check(pending_.size() <= 4 * 1024 * 1024, "TLS input too large");
    while (!ready_ && (!pending_.empty() || (!server_ && !haveContext_)))
    {
        SecBuffer input[] = {{static_cast<unsigned long>(pending_.size()), SECBUFFER_TOKEN, pending_.data()},
                             {0, SECBUFFER_EMPTY, nullptr}};
        SecBufferDesc in{SECBUFFER_VERSION, 2, input};
        SecBuffer token{0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc out{SECBUFFER_VERSION, 1, &token};
        unsigned long attributes = 0;
        TimeStamp expires{};
        SECURITY_STATUS status;
        if (server_)
            status = AcceptSecurityContext(&credentials_->handle, haveContext_ ? &context_ : nullptr,
                &in, ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_CONFIDENTIALITY | ASC_REQ_STREAM |
                ASC_REQ_REPLAY_DETECT | ASC_REQ_SEQUENCE_DETECT, SECURITY_NATIVE_DREP,
                &context_, &out, &attributes, &expires);
        else
            status = InitializeSecurityContextW(&credentials_->handle, haveContext_ ? &context_ : nullptr,
                nullptr, ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_CONFIDENTIALITY | ISC_REQ_STREAM |
                ISC_REQ_REPLAY_DETECT | ISC_REQ_SEQUENCE_DETECT | ISC_REQ_MANUAL_CRED_VALIDATION |
                ISC_REQ_USE_SUPPLIED_CREDS, 0, SECURITY_NATIVE_DREP, pending_.empty() ? nullptr : &in,
                0, &context_, &out, &attributes, &expires);
        if (token.pvBuffer)
        {
            outgoing.append(static_cast<char*>(token.pvBuffer), token.cbBuffer);
            FreeContextBuffer(token.pvBuffer);
        }
        if (status == SEC_E_INCOMPLETE_MESSAGE) return;
        Check(status == SEC_E_OK || status == SEC_I_CONTINUE_NEEDED, "TLS handshake rejected");
        haveContext_ = true;
        const auto extra = input[1].BufferType == SECBUFFER_EXTRA ? input[1].cbBuffer : 0;
        pending_.erase(0, pending_.size() - extra);
        if (status == SEC_E_OK)
        {
            Check(QueryContextAttributesW(&context_, SECPKG_ATTR_STREAM_SIZES, &sizes_) == SEC_E_OK,
                  "TLS stream sizes unavailable");
            ready_ = true;
        }
    }
    while (ready_ && !pending_.empty())
    {
        SecBuffer buffers[] = {{static_cast<unsigned long>(pending_.size()), SECBUFFER_DATA, pending_.data()},
                               {0, SECBUFFER_EMPTY, nullptr}, {0, SECBUFFER_EMPTY, nullptr},
                               {0, SECBUFFER_EMPTY, nullptr}};
        SecBufferDesc desc{SECBUFFER_VERSION, 4, buffers};
        const auto status = DecryptMessage(&context_, &desc, 0, nullptr);
        if (status == SEC_E_INCOMPLETE_MESSAGE) return;
        if (status == SEC_I_CONTEXT_EXPIRED) throw std::runtime_error("TLS peer closed");
        Check(status == SEC_E_OK, "TLS record authentication failed");
        unsigned long extra = 0;
        for (const auto& buffer : buffers)
        {
            if (buffer.BufferType == SECBUFFER_DATA)
                plaintext.append(static_cast<const char*>(buffer.pvBuffer), buffer.cbBuffer);
            if (buffer.BufferType == SECBUFFER_EXTRA) extra = buffer.cbBuffer;
        }
        pending_.erase(0, pending_.size() - extra);
    }
}

std::string Channel::Encrypt(const std::string& plaintext)
{
    Check(ready_, "TLS handshake not complete");
    std::string output;
    for (std::size_t offset = 0; offset < plaintext.size();)
    {
        const auto length = static_cast<unsigned long>((std::min)(plaintext.size() - offset,
                                                                                std::size_t(sizes_.cbMaximumMessage)));
        std::string record(sizes_.cbHeader + length + sizes_.cbTrailer, '\0');
        std::copy_n(plaintext.data() + offset, length, record.data() + sizes_.cbHeader);
        SecBuffer buffers[] = {{sizes_.cbHeader, SECBUFFER_STREAM_HEADER, record.data()},
                               {length, SECBUFFER_DATA, record.data() + sizes_.cbHeader},
                               {sizes_.cbTrailer, SECBUFFER_STREAM_TRAILER, record.data() + sizes_.cbHeader + length},
                               {0, SECBUFFER_EMPTY, nullptr}};
        SecBufferDesc desc{SECBUFFER_VERSION, 4, buffers};
        Check(EncryptMessage(&context_, 0, &desc, 0) == SEC_E_OK, "TLS encryption failed");
        for (unsigned i = 0; i < 3; ++i)
            output.append(static_cast<const char*>(buffers[i].pvBuffer), buffers[i].cbBuffer);
        offset += length;
    }
    return output;
}

std::string Channel::PeerFingerprint()
{
    PCCERT_CONTEXT certificate = nullptr;
    Check(QueryContextAttributesW(&context_, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &certificate) == SEC_E_OK,
          "TLS peer certificate missing");
    std::array<BYTE, 32> hash{};
    DWORD size = static_cast<DWORD>(hash.size());
    const bool hashed = CryptHashCertificate2(L"SHA256", 0, nullptr,
        certificate->pbCertEncoded, certificate->cbCertEncoded, hash.data(), &size);
    CertFreeCertificateContext(certificate);
    Check(hashed && size == hash.size(), "TLS fingerprint failed");
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (auto byte : hash) { result += hex[byte >> 4]; result += hex[byte & 15]; }
    return result;
}

bool IsPinned(const std::string& endpoint, const std::string& fingerprint)
{
    const std::wstring name(endpoint.begin(), endpoint.end());
    wchar_t pin[65]{};
    DWORD size = sizeof(pin);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\RemoteMinimal\\TlsPins", name.c_str(),
                    RRF_RT_REG_SZ, nullptr, pin, &size) != ERROR_SUCCESS)
        return false;
    return std::wstring(fingerprint.begin(), fingerprint.end()) == pin;
}
}
