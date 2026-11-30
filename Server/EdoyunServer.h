#pragma once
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
class EdoyunServer;

class EdoyunClient : public std::enable_shared_from_this<EdoyunClient>
{
public:
    EdoyunClient(EdoyunServer* server, SOCKET socket);
    ~EdoyunClient();

    bool Recv();
    bool Send(const CPacket& packet);
    void Finish();
    void Close();

private:
    friend class EdoyunServer;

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
    std::atomic<ULONGLONG> activity_{ 0 };
};

class EdoyunServer
{
public:
    EdoyunServer(const std::string& ip = "0.0.0.0", unsigned short port = 9527);
    ~EdoyunServer();

    bool StartService();
    void StopService();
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
        char acceptBuffer[2 * (sizeof(sockaddr_in) + 16)]{};
    };

    EdoyunThreadPool pool_{ 4 };
    CCommand command_;

    void Worker();
    void Complete(IoContext* context, DWORD bytes, DWORD error);
    void Process(std::shared_ptr<EdoyunClient> client, CPacket packet);
    void ReleaseIo(IoContext* context);
    void Forget(EdoyunClient* client);

    SOCKET listener_ = INVALID_SOCKET;
    HANDLE port_ = nullptr;
    sockaddr_in address_{};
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