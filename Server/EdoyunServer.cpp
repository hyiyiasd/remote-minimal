#include "EdoyunServer.h"
#include <ws2tcpip.h>
#include <stdexcept>
#include <utility>
#include "../Common/WinUtil.h"
#include <chrono>
#include <cstdio>
#include <charconv>
#pragma comment(lib, "Ws2_32.lib")


EdoyunServer::EdoyunServer(const std::string& ip, unsigned short port)//构造函数 创建对象直接生成 ip port
{
    auto* ipv4 = reinterpret_cast<sockaddr_in*>(&address_);
    if (::InetPtonA(AF_INET, ip.c_str(), &ipv4->sin_addr) == 1) {
        ipv4->sin_family = AF_INET;
        ipv4->sin_port = ::htons(port);
        addressLength_ = sizeof(sockaddr_in);
        return;
    }
    address_ = {};
    auto* ipv6 = reinterpret_cast<sockaddr_in6*>(&address_);
    const auto scope = ip.find('%');
    const auto host = ip.substr(0, scope);
    if (::InetPtonA(AF_INET6, host.c_str(), &ipv6->sin6_addr) != 1)
        throw std::invalid_argument("invalid IPv4 or IPv6 bind address");
    if (scope != std::string::npos) {
        unsigned long index = 0;
        const auto result = std::from_chars(ip.data() + scope + 1, ip.data() + ip.size(), index);
        if (result.ec != std::errc{} || result.ptr != ip.data() + ip.size() || index == 0)
            throw std::invalid_argument("IPv6 scope must be a positive numeric interface index");
        ipv6->sin6_scope_id = index;
    }
    ipv6->sin6_family = AF_INET6;
    ipv6->sin6_port = ::htons(port);
    addressLength_ = sizeof(sockaddr_in6);
}

EdoyunServer::~EdoyunServer()
{
    StopService();
}


// 建立监听和完成端口，启动业务池、IOCP 工作者和维护线程，投递首次接入。
bool EdoyunServer::StartService()//初始化套接字环境 
{
    if (wsa_) {//wsa表示 有没有成功调用套接字
        return false;
    }
    //初始化套接字
    WSADATA data{};
    const int startupError = ::WSAStartup(MAKEWORD(2, 2), &data);
    if (startupError != 0) {
        return false;
    }
    wsa_ = true;

    listener_ = ::WSASocketW(//创建监听用的套接字
        address_.ss_family,
        SOCK_STREAM,
        IPPROTO_TCP,
        nullptr,
        0,
        WSA_FLAG_OVERLAPPED);

    if (listener_ == INVALID_SOCKET) {
        ::WSACleanup();
        wsa_ = false;
        return false;
    }

    // A wildcard IPv6 listener also accepts IPv4-mapped connections.
    const BOOL exclusive = TRUE;
    DWORD ipv6Only = 0;
    const bool configured =
        ::setsockopt(listener_, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                     reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) == 0 &&
        (address_.ss_family != AF_INET6 ||
        ::setsockopt(listener_, IPPROTO_IPV6, IPV6_V6ONLY,
                     reinterpret_cast<const char*>(&ipv6Only), sizeof(ipv6Only)) == 0);
    const int bindResult = configured ?
        ::bind(listener_, reinterpret_cast<const sockaddr*>(&address_), addressLength_) : SOCKET_ERROR;

    if (bindResult == SOCKET_ERROR || ::listen(listener_, SOMAXCONN) == SOCKET_ERROR) {//错误处理
        // 必须在关闭 socket 前取得错误码，例如 10013 表示端口被系统限制使用。
        const int listenError = ::WSAGetLastError();
        std::printf("[服务端] 绑定或监听端口 %u 失败，Winsock 错误码 %d。\n",
            static_cast<unsigned>(::ntohs(address_.ss_family == AF_INET ?
                reinterpret_cast<const sockaddr_in*>(&address_)->sin_port :
                reinterpret_cast<const sockaddr_in6*>(&address_)->sin6_port)), listenError);
        ::closesocket(listener_);
        listener_ = INVALID_SOCKET;
        ::WSACleanup();
        wsa_ = false;
        return false;
    }
    //拿到AcceptEx的函数地址
    GUID acceptGuid = WSAID_ACCEPTEX; //拿一个唯一的编号
    DWORD bytesReturned = 0;

    const int lookupResult = ::WSAIoctl(//控制 socket 通过它向负责 listener_ 的 TCP/IP 协议栈要AcceptEx 函数的地址
        listener_,
        SIO_GET_EXTENSION_FUNCTION_POINTER,
        &acceptGuid, sizeof(acceptGuid),
        &acceptEx_, sizeof(acceptEx_),
        &bytesReturned,
        nullptr, nullptr);

    if (lookupResult == SOCKET_ERROR) {//失败
        ::closesocket(listener_);
        listener_ = INVALID_SOCKET;
        ::WSACleanup();
        wsa_ = false;
        return false;
    }
    //先创建iocp端口 2关联监听socket
    port_ = ::CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 0);

    HANDLE associatedPort = nullptr;
    if (port_ != nullptr) {
        associatedPort = ::CreateIoCompletionPort(
            reinterpret_cast<HANDLE>(listener_), port_, 1, 0);
    }

    if (associatedPort == nullptr) {
        ::closesocket(listener_);
        listener_ = INVALID_SOCKET;

        if (port_ != nullptr) {
            ::CloseHandle(port_);
            port_ = nullptr;
        }

        acceptEx_ = nullptr;
        ::WSACleanup();
        wsa_ = false;
        return false;
    }
    if (!pool_.Invoke()) {//启动业务线程池
        StopService();
        return false;
    }

    running_ = true;

    try {
        tls_ = std::make_shared<TransportTls::Credentials>(true);
        // 启动两条 IOCP 工作线程。
        for (unsigned int i = 0; i < 2; ++i) {
            workers_.emplace_back([this] {
                Worker();
                });
        }

        // 启动维护线程。
        maintenance_ = std::thread([this] {
            std::unique_lock<std::mutex> waitLock(pendingMutex_);

            while (running_) {
                maintenanceWake_.wait_for(
                    waitLock,
                    std::chrono::seconds(1),
                    [this] {
                        return !running_;
                    });

                if (!running_) {
                    break;
                }

                std::vector<std::shared_ptr<EdoyunClient>> stale;
                {
                    std::lock_guard<std::mutex> lock(clientsMutex_);

                    for (const auto& entry : clients_) {
                        const auto idleTime =
                            ::GetTickCount64() -
                            entry.second->activity_.load();

                        if (idleTime > 30000) {
                            stale.push_back(entry.second);
                        }
                    }
                }

                waitLock.unlock();

                for (const auto& client : stale) {
                    client->Close();
                }


                if (running_) {
                    NewAccept();
                }

                waitLock.lock();
            }
            });

        watch_.Start();
        // 投递第一次异步接入，调用NewAccept
        if (!NewAccept()) {
            StopService();
            return false;
        }
    }
    catch (...) {
        StopService();
        return false;
    }

    return true;
}

// 停止接入、取消连接，等业务和在途 I/O 收尾后再退出工作线程并释放端口。
void EdoyunServer::StopService()//关闭的顺序 可以看看
// 
{
    running_ = false;
    maintenanceWake_.notify_all();

    // 关闭监听，停止接入新连接。
    {
        std::lock_guard<std::mutex> lock(listenMutex_);

        if (listener_ != INVALID_SOCKET) {
            ::closesocket(listener_);
            listener_ = INVALID_SOCKET;
        }
    }

    // 先保存连接对象，再逐个关闭。
    std::vector<std::shared_ptr<EdoyunClient>> clients;
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);

        for (const auto& entry : clients_) {
            clients.push_back(entry.second);
        }
    }

    for (const auto& client : clients) {
        client->Close();
    }

    if (maintenance_.joinable()) {
        maintenance_.join();
    }

    watch_.Stop();

    // 等业务线程退出。
    pool_.Stop();

    // 保留 IOCP 工作者，直到在途操作全部回收。
    {
        std::unique_lock<std::mutex> lock(pendingMutex_);

        pendingDone_.wait(lock, [this] {
            return pending_ == 0;
            });
    }

    // 每条 IOCP 工作线程各收到一条退出通知。
    for (std::size_t i = 0; i < workers_.size(); ++i) {
        ::PostQueuedCompletionStatus(port_, 0, 0, nullptr);
    }

    for (std::thread& worker : workers_) {
        if (worker.joinable()) {
            worker.join();
        }
    }
    workers_.clear();

    if (port_ != nullptr) {
        ::CloseHandle(port_);
        port_ = nullptr;
    }

    acceptEx_ = nullptr;

    if (wsa_) {
        ::WSACleanup();
        wsa_ = false;
    }
}

EdoyunServer::IoContext::~IoContext()
{
    if (accepted != INVALID_SOCKET) {
        ::closesocket(accepted);
    }
}

// 释放一次 I/O 上下文并减少 pending_，归零时唤醒等待停服的线程。
void EdoyunServer::ReleaseIo(IoContext* context) //释放iocp端口
{
    delete context;

    std::lock_guard<std::mutex> lock(pendingMutex_);
    --pending_;
    if (pending_ == 0) {
        pendingDone_.notify_all();
    }
}
// 准备接入上下文和通信 socket，调用 AcceptEx 等待下一条 TCP 连接。
bool EdoyunServer::NewAccept()//准备一个 IoContext 和一个空套接字，向Windows内核投递一次异步的 AcceptEx 连接请求；
{
    std::lock_guard<std::mutex> lock(listenMutex_);
    if (!running_ || listener_ == INVALID_SOCKET || acceptEx_ == nullptr) {
        return false;
    }
    if (acceptPending_) {
        return true;
    }

    IoContext* context = new IoContext(Operation::Accept);
    context->accepted = ::WSASocketW(address_.ss_family, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);

    if (context->accepted == INVALID_SOCKET) {
        delete context;
        return false;
    }

    const DWORD addressLength = static_cast<DWORD>(addressLength_) + 16;
    DWORD bytesReceived = 0;
    ++pending_;
    acceptPending_ = true;

    const BOOL completed = acceptEx_(
        listener_,
        context->accepted,
        context->acceptBuffer,
        0,
        addressLength,
        addressLength,
        &bytesReceived,
        context);

    if (completed == FALSE) {
        const int error = ::WSAGetLastError();
        if (error != WSA_IO_PENDING) {
            acceptPending_ = false;
            ReleaseIo(context);
            return false;
        }
    }

    return true;
}

//------------------------------------------单独的一个client类--------------------------------------------------------------------------------------
EdoyunClient::EdoyunClient(EdoyunServer* server, SOCKET socket)
    : server_(server), socket_(socket), tls_(server->tls_, true), activity_(::GetTickCount64())
{
}

EdoyunClient::~EdoyunClient()
{
    if (socket_ != INVALID_SOCKET) {
        ::closesocket(socket_);
    }
}

// 先取得连接锁，再调用 CloseLocked 完成关闭。
void EdoyunClient::Close()
{
    std::lock_guard<std::mutex> lock(mutex_);
    CloseLocked();
}

// 关闭通信 socket，清理发送队列并唤醒等待空间的业务线程。
void EdoyunClient::CloseLocked()
{
    if (socket_ == INVALID_SOCKET) {
        return;
    }

    const SOCKET socket = socket_;
    socket_ = INVALID_SOCKET;
    open_ = false;
    ::shutdown(socket, SD_BOTH);
    ::closesocket(socket);

    sends_.clear();
    queued_ = 0;
    space_.notify_all();
    server_->Forget(this);
}

// 从连接表移除指定连接，调用者使用 shared_ptr 保证清理期间对象仍存在。
void EdoyunServer::Forget(EdoyunClient* client)
{
    std::lock_guard<std::mutex> lock(clientsMutex_);
    clients_.erase(client);
}

// 为这条连接投递一次 WSARecv，缓冲区及对象活到完成通知被回收。
bool EdoyunClient::Recv()//Recv()和 NewAccept() 几乎一模一样：准备一个 IoContext 快递箱 + 缓冲区，调用 WSARecv 交给 Windows 内核去异步等数据
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (socket_ == INVALID_SOCKET || finished_ || !server_->running_) {
        return false;
    }

    auto context = std::make_unique<EdoyunServer::IoContext>(EdoyunServer::Operation::Recv);//准备快递箱，往快递箱里面填放东西

    context->client = shared_from_this();
    context->data = std::make_shared<std::string>(64 * 1024, '\0');
    context->buffer.buf = context->data->data();
    context->buffer.len = static_cast<ULONG>(context->data->size());

    DWORD flags = 0;//标志位
    DWORD bytes = 0;//立刻收到的字节数

    ++server_->pending_;//防止后台 Worker() 瞬间完成导致计数错乱  pending服务端还有多少次异步 I/O 要回收
    EdoyunServer::IoContext* pendingContext = context.release();

    const int result = ::WSARecv(socket_, &pendingContext->buffer, 1,&bytes, &flags, pendingContext, nullptr);

    if (result == SOCKET_ERROR) {
        const int error = ::WSAGetLastError();
        if (error != WSA_IO_PENDING) {
            server_->ReleaseIo(pendingContext);
            CloseLocked();
            return false;
        }
    }

    return true;
}
// 调用者已持有连接锁，本函数只准备发送上下文并投递 WSASend。
bool EdoyunClient::SendLocked(std::shared_ptr<std::string> data,std::size_t offset)//向原本的客户端发送数据
{
    auto context = std::make_unique<EdoyunServer::IoContext>(EdoyunServer::Operation::Send);

    context->client = shared_from_this();
    context->data = std::move(data);
    context->offset = offset;
    context->buffer.buf = context->data->data() + offset;
    context->buffer.len =static_cast<ULONG>(context->data->size() - offset);

    DWORD bytes = 0;
    ++server_->pending_;

    EdoyunServer::IoContext* pendingContext = context.release();

    const int result = ::WSASend(socket_,&pendingContext->buffer,1,&bytes,0,pendingContext,nullptr);

    if (result == SOCKET_ERROR) {
        const int error = ::WSAGetLastError();
        if (error != WSA_IO_PENDING) {
            server_->ReleaseIo(pendingContext);
            CloseLocked();
            return false;
        }
    }
    return true;
}

// 把业务包序列化后排入本连接的发送队列，空闲时投递队首。
bool EdoyunClient::Send(const CPacket& packet)
{
    auto data = std::make_shared<std::string>(packet.Data());
    std::unique_lock<std::mutex> lock(mutex_);
    space_.wait(lock, [this, &data] {
        return socket_ == INVALID_SOCKET || queued_ + data->size() <= 64 * 1024 * 1024;
        });

    if (socket_ == INVALID_SOCKET || finished_ || !server_->running_) {
        return false;
    }

    try { *data = tls_.Encrypt(*data); }
    catch (...) { CloseLocked(); return false; }
    return EnqueueLocked(data);
}

bool EdoyunClient::TrySendControl(const CPacket& packet)
{
    auto data = std::make_shared<std::string>(packet.Data());
    std::lock_guard<std::mutex> lock(mutex_);
    if (socket_ == INVALID_SOCKET || finished_ || !server_->running_ ||
        queued_ + data->size() > 64 * 1024)
        return false;
    try { *data = tls_.Encrypt(*data); }
    catch (...) { CloseLocked(); return false; }
    return EnqueueLocked(data);
}

bool EdoyunClient::WaitLiveWritable()
{
    std::unique_lock<std::mutex> lock(mutex_);
    return space_.wait_for(lock, std::chrono::milliseconds(1500), [this] {
        return socket_ == INVALID_SOCKET || sends_.empty();
    }) && socket_ != INVALID_SOCKET && !finished_ && server_->running_;
}

void EdoyunClient::SetVideoSendBuffer()
{
    std::lock_guard<std::mutex> lock(mutex_);
    constexpr int size = 64 * 1024;
    if (socket_ != INVALID_SOCKET)
        setsockopt(socket_, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&size), sizeof(size));
}

bool EdoyunClient::EnqueueLocked(const std::shared_ptr<std::string>& data)
{
    const bool idle = sends_.empty();
    sends_.push_back(data);
    queued_ += data->size();
    if (idle) {
        return SendLocked(data);
    }
    return true;
}

// 标记所有响应已经入队，队列排空后关闭连接。
void EdoyunClient::Finish()
{
    std::lock_guard<std::mutex> lock(mutex_);
    finished_ = true;

    if (sends_.empty()) {
        CloseLocked();
    }
}

//--------------------到这里-----------------------------------------------------------------------

// 等待并取出 IOCP 完成通知，恢复上下文，交给 Complete，再回收上下文。
void EdoyunServer::Worker()//从完成端口取 incontext的任务  然后废除快递包
{
    for (;;) {
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        OVERLAPPED* overlapped = nullptr;

        const BOOL succeeded = ::GetQueuedCompletionStatus(port_, &bytes, &key, &overlapped, INFINITE);

        DWORD error = ERROR_SUCCESS;
        if (succeeded == FALSE) {
            error = ::GetLastError();
        }

        if (overlapped == nullptr) {
            return;
        }

        IoContext* context = static_cast<IoContext*>(overlapped);

        try {
            Complete(context, bytes, error);//关键点
        }
        catch (...) {
            if (context->client) {
                context->client->Close();
            }
        }

        ReleaseIo(context);
    }
}

// 按 Accept/Recv/Send 推进接入、收包解析或发送队列，完整请求交给业务池。
void EdoyunServer::Complete(IoContext* context, DWORD bytes, DWORD error)//负责处理已经完成的io，处理结果，然后再给worker回收上下文
{//enum class Operation { Accept, Recv, Send };分支1：接入一个新客户端  分支2：接收数据  分支3：发送数据
    if (context->operation == Operation::Accept) {//分支1：之前投递的 AcceptEx() 完成了，拿到了一个新连接。
        {
            std::lock_guard<std::mutex> lock(listenMutex_);
            acceptPending_ = false;
        }

        if (error == ERROR_SUCCESS && running_) {
            const SOCKET socket = context->accepted;
            bool updated = false;

            {
                std::lock_guard<std::mutex> lock(listenMutex_);
                if (running_) {
                    const int result = ::setsockopt(socket, SOL_SOCKET, SO_UPDATE_ACCEPT_CONTEXT,reinterpret_cast<const char*>(&listener_),sizeof(listener_));
                    updated = (result == 0);
                }
            }

            if (updated && ::CreateIoCompletionPort(//把新客户端套接字绑定到 IOCP，并交接所有权
                reinterpret_cast<HANDLE>(socket), port_, 1, 0) != nullptr) {
                auto client = std::make_shared<EdoyunClient>(this, socket);
                context->accepted = INVALID_SOCKET;

                bool inserted = false;
                {
                    std::lock_guard<std::mutex> lock(clientsMutex_);
                    if (running_ && clients_.size() < 64) {
                        clients_.emplace(client.get(), client);
                        inserted = true;
                    }
                }

                if (inserted) {
                    client->Recv();
                }
                else {
                    client->Close();
                }
                // 接收模块会在这里给已登记的连接投递第一次 Recv()。
            }
        }

        if (running_ && !NewAccept()) {
            ::OutputDebugStringW(L"AcceptEx repost failed\n");
        }
        return;
    }
    //分支2；之前投递的 WSARecv() 完成了，工作线程拿到了接收结果。
    const auto client = context->client;
    if (error != ERROR_SUCCESS || bytes == 0 || !running_) {
        client->Close();
        return;
    }

    client->activity_ = ::GetTickCount64();

    if (context->operation == Operation::Recv) {
        auto& buffer = client->received_;
        try {
            std::string outgoing, plaintext;
            {
                std::lock_guard<std::mutex> lock(client->mutex_);
                if (!client->open_) return;
                client->tls_.Feed(context->data->data(), bytes, outgoing, plaintext);
                if (!outgoing.empty() &&
                    !client->EnqueueLocked(std::make_shared<std::string>(std::move(outgoing))))
                    return;
            }
            buffer += plaintext;
        }
        catch (...) {
            client->Close();
            return;
        }
        std::size_t offset = 0;
        while (offset < buffer.size()) {
            const auto* data = buffer.data() + offset;
            const auto available = buffer.size() - offset;
            if (available < 8)
                break;
            const auto command = Protocol::U16(data + 6);
            const bool watch = client->role_ != EdoyunClient::Role::Initial ||
                               command == WatchWire::OpenControl || command == WatchWire::AttachVideo;
            const auto limit = command == WatchWire::AuthorizedRequest ? std::size_t(65536) :
                watch || command == WatchWire::Shutdown || command == WatchWire::Restart ||
                command == WatchWire::CheckPairing ? WatchWire::MaxClientPayload : Protocol::MaxPayload;
            if (Protocol::U32(data + 2) > limit + 4) {
                client->Close();
                return;
            }

            CPacket packet;
            std::size_t used = 0;
            const auto result = CPacket::Parse(data, available, packet, used);
            if (result == Protocol::ParseResult::Invalid) {
                client->Close();
                return;
            }
            if (result == Protocol::ParseResult::Incomplete)
                break;

            offset += used;
            if (watch) {
                if (!watch_.Handle(client, packet)) {
                    client->Close();
                    return;
                }
            } else {
                if (offset != buffer.size() || !pool_.DispatchWorker([this, client, packet] {
                    Process(client, packet);
                })) {
                    client->Close();
                }
                return;
            }
        }
        buffer.erase(0, offset);
        client->Recv();
    }else if (context->operation == Operation::Send) {//分支3：当前包没有发完 就按照偏移继续发送
        std::lock_guard<std::mutex> lock(client->mutex_);

        if (client->socket_ == INVALID_SOCKET) {
            return;
        }

        const std::size_t offset = context->offset + bytes;

        if (offset < context->data->size()) {
            client->SendLocked(context->data, offset);
            return;
        }

        client->queued_ -= context->data->size();
        client->sends_.pop_front();
        client->space_.notify_all();

        if (!client->sends_.empty()) {
            client->SendLocked(client->sends_.front());
        }
        else if (client->finished_) {
            client->CloseLocked();
        }
    }
  
}

// 业务线程执行一次命令，业务回包由回调提交，再组织 Error/End 并结束连接响应。
void EdoyunServer::Process(std::shared_ptr<EdoyunClient> client,CPacket packet)//负责处理一次完整的业务请求它调用 ExcuteCommand() 执行具体命令，出错时组织 Error 包，最后把 End 入队并调用 Finish()，让连接在回包发完后关闭。
{
    if (!running_) {//表示服务端是不是在运行
        client->Close();
        return;
    }
    DWORD error = ERROR_SUCCESS;
    try {
        if (packet.sCmd == WatchWire::AuthorizedRequest) {
            if (packet.strData.size() < 18 || !WatchWire::IsFileCommand(Protocol::U16(packet.strData.data() + 16))) {
                error = ERROR_INVALID_DATA;
            } else {
                const auto pairing = packet.strData.substr(0, WatchWire::TokenSize);
                packet.sCmd = Protocol::U16(packet.strData.data() + 16);
                packet.strData.erase(0, 18);
                if (!watch_.Authorize(pairing))
                    error = WatchWire::PairingRejected;
                else
                    error = command_.ExcuteCommand(packet, [client](const CPacket& response) { return client->Send(response); });
            }
        } else if (WatchWire::IsFileCommand(packet.sCmd)) {
            // Never execute the legacy unauthenticated file endpoints.
            error = WatchWire::PairingRejected;
        } else if (packet.sCmd == WatchWire::CheckPairing) {
            error = watch_.Authorize(packet.strData) ? ERROR_SUCCESS : WatchWire::PairingRejected;
            if (error == ERROR_SUCCESS && !client->Send(CPacket(packet.sCmd)))
                return;
        } else if (packet.sCmd == WatchWire::Shutdown || packet.sCmd == WatchWire::Restart) {
            error = watch_.RequestPowerAction(packet.strData, packet.sCmd == WatchWire::Restart);
            if (error == ERROR_SUCCESS && !client->Send(CPacket(packet.sCmd)))
                return;
        } else {
            error = command_.ExcuteCommand(packet,[client](const CPacket& response) {//前面是要处理的请求，后面参数是回包函数
                return client->Send(response);
            });
        }
    }
    catch (const std::invalid_argument&) {
        error = ERROR_INVALID_DATA;
    }
    catch (...) {
        error = ERROR_NOT_ENOUGH_MEMORY;
    }

    try {
        if (error != ERROR_SUCCESS) {
            std::string data;
            Protocol::Put16(data, packet.sCmd);
            Protocol::Put32(data, error);
            data += ToUtf8(WinError(error));

            if (!client->Send(CPacket(Protocol::Error, data))) {
                client->Close();
                return;
            }
        }

        std::string end;
        Protocol::Put16(end, packet.sCmd);

        if (!client->Send(CPacket(Protocol::End, end))) {
            client->Close();
            return;
        }

        client->Finish();
    }
    catch (...) {
        client->Close();
    }
}
