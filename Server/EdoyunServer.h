#pragma once

#include <winsock2.h>
#include <mswsock.h>

#include "../Common/Packet.h"
#include "EdoyunThread.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Command.h"
#include "WatchServer.h"
#include "../Common/Tls.h"
class EdoyunServer;

class EdoyunClient : public std::enable_shared_from_this<EdoyunClient>
{
public:
    EdoyunClient(EdoyunServer* server, SOCKET socket);
    ~EdoyunClient();

    bool Recv();
    bool Send(const CPacket& packet);
    bool TrySendControl(const CPacket& packet);
    bool WaitLiveWritable();
    void SetVideoSendBuffer();
    bool Open() const { return open_.load(); }
    void Finish();
    void Close();

private:
    friend class EdoyunServer;
    friend class WatchServer;
    enum class Role { Initial, Control, Video };
    Role role_ = Role::Initial; // Modified only by the serialized receive path.
    std::atomic<bool> open_{true};
    bool EnqueueLocked(const std::shared_ptr<std::string>& data);

    void CloseLocked();
    bool SendLocked(std::shared_ptr<std::string> data, std::size_t offset = 0);

    EdoyunServer* server_;
    SOCKET socket_;
    std::mutex mutex_;
    std::condition_variable space_;
    std::deque<std::shared_ptr<std::string>> sends_;
    std::size_t queued_ = 0;
    bool finished_ = false;
    std::string received_;
    TransportTls::Channel tls_;
    std::atomic<ULONGLONG> activity_{ 0 };
};

class EdoyunServer
{
public:
    EdoyunServer(const std::string& ip = "::", unsigned short port = 9527);
    ~EdoyunServer();

    bool StartService();
    void StopService();
    void RefreshPairing() { watch_.RefreshPairing(); }
    std::string TlsFingerprint() const { return tls_->Fingerprint(); }
    bool NewAccept();

private:
    friend class EdoyunClient;

    enum class Operation { Accept, Recv, Send };

    struct IoContext : OVERLAPPED
    {
        explicit IoContext(Operation op) : OVERLAPPED{}, operation(op) {}
        ~IoContext();

        Operation operation;
        std::shared_ptr<EdoyunClient> client;
        std::shared_ptr<std::string> data;
        std::size_t offset = 0;
        WSABUF buffer{};

        SOCKET accepted = INVALID_SOCKET;
        char acceptBuffer[2 * (sizeof(sockaddr_storage) + 16)]{};
    };

    EdoyunThreadPool pool_{ 4 };
    CCommand command_;
    WatchServer watch_;
    std::shared_ptr<TransportTls::Credentials> tls_;

    void Worker();
    void Complete(IoContext* context, DWORD bytes, DWORD error);
    void Process(std::shared_ptr<EdoyunClient> client, CPacket packet);
    void ReleaseIo(IoContext* context);
    void Forget(EdoyunClient* client);

    SOCKET listener_ = INVALID_SOCKET;
    HANDLE port_ = nullptr;
    sockaddr_storage address_{};
    int addressLength_ = 0;
    LPFN_ACCEPTEX acceptEx_ = nullptr;
    bool wsa_ = false;
    std::atomic<bool> running_{ false };

    std::mutex listenMutex_;
    bool acceptPending_ = false;

    std::mutex clientsMutex_;
    std::map<EdoyunClient*, std::shared_ptr<EdoyunClient>> clients_;

    std::vector<std::thread> workers_;
    std::mutex pendingMutex_;
    std::atomic<unsigned> pending_{ 0 };
    std::condition_variable pendingDone_;

    std::thread maintenance_;
    std::condition_variable maintenanceWake_;
};
