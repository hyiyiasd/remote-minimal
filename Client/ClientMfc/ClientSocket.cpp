#include "pch.h"
#include "ClientSocket.h"
#include "../../Common/WinUtil.h"
#include <memory>
#include <vector>
#include <algorithm>
#pragma comment(lib, "Ws2_32.lib")

// ==================== 1. 启动、停止与窗口登记 ====================
// 保留现有程序的显式 Start 入口，收发实现统一放在本文件。
// 启动唯一的客户端网络线程，Winsock 初始化成功后才允许请求入队。
void CClientSocket::Start()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (thread_.joinable())
    {
        return;
    }
    if (!wsa_)
    {
        WSADATA data{};
        const int error = ::WSAStartup(MAKEWORD(2, 2), &data);
        if (error != 0)
        {
            throw std::runtime_error("Winsock initialization failed");
        }
        wsa_ = true;
    }
    stopped_ = false;
    try
    {
        thread_ = std::thread([this] {
            ThreadMain();
        });
    }
    catch (...)
    {
        stopped_ = true;
        throw;
    }
}
CClientSocket::~CClientSocket()
{
    Shutdown();
    if (wsa_)
    {
        WSACleanup();
    }
}
// 应用退出时取消当前收发，唤醒队列并等待后台线程结束。
// 取消当前收发、清空等待请求并等待网络线程结束，用于应用退出。
void CClientSocket::Shutdown()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopped_ = true;
        requests_.clear();
        owners_.clear();
        if (active_ != INVALID_SOCKET)
        {
            shutdown(active_, SD_BOTH);
        }
    }
    ready_.notify_all();
    if (thread_.joinable())
    {
        thread_.join();
    }
}
// 同一个 HWND 重新登记会得到新的 owner，旧请求无法把结果交给新窗口。
// 登记接收结果的窗口和登记代号，支持主窗口与监控窗口共用网络线程。
void CClientSocket::RegisterWindow(HWND window)
{
    std::lock_guard<std::mutex> lock(mutex_);
    owners_[window] = ++serial_;
}
// 窗口销毁前：注销、取消其请求，并回收已经排入消息队列的结果。
// 注销窗口、取消其请求并回收待处理结果，避免向销毁后的窗口交付数据。
void CClientSocket::CancelWindow(HWND window)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        owners_.erase(window);
        requests_.erase(std::remove_if(requests_.begin(), requests_.end(),
                                       [window](const Request &r) {
                                           return r.target == window;
                                       }),
                        requests_.end());
        if (activeTarget_ == window && active_ != INVALID_SOCKET)
        {
            activeId_ = 0;
            shutdown(active_, SD_BOTH);
        }
    }
    MSG message{};
    while (PeekMessageW(&message, window, WM_SEND_PACK_ACK, WM_SEND_PACK_ACK, PM_REMOVE))
    {
        delete reinterpret_cast<NetworkResult *>(message.lParam);
    }
}
// 目录切换、取消下载时，可单独取消一个请求，保留其他窗口的请求。
// 按编号取消单个请求，用于目录切换和取消下载。
void CClientSocket::CancelRequest(std::uint64_t id)
{
    std::lock_guard<std::mutex> lock(mutex_);
    requests_.erase(std::remove_if(requests_.begin(), requests_.end(),
                                   [id](const Request &r) {
                                       return r.id == id;
                                   }),
                    requests_.end());
    if (activeId_ == id && active_ != INVALID_SOCKET)
    {
        activeId_ = 0;
        shutdown(active_, SD_BOTH);
    }
}
// 保存界面确认的 IP 和端口，SendPacket 会把它们复制为请求快照。
void CClientSocket::UpdateAddress(DWORD ip, int port)
{
    std::lock_guard<std::mutex> lock(mutex_);
    ip_ = ip;
    port_ = port;
}
// ==================== 2. 提交请求 ====================
// 封装并排队一次请求，返回编号供窗口匹配结果，失败返回 0。
std::uint64_t CClientSocket::SendPacket(HWND target, const CPacket &packet,
                                        const std::wstring &path)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto owner = owners_.find(target);
    if (stopped_ || owner == owners_.end() || port_ < 1 || port_ > 65535 || ip_ == 0 ||
        ip_ == 0xffffffff || requests_.size() >= 128)
    {
        return 0;
    }
    Request request;
    request.target = target;
    request.owner = owner->second;
    request.id = ++serial_;
    request.ip = ip_;
    request.port = port_;
    request.packet = packet;
    request.savePath = path;
    if (packet.sCmd == 5 && packet.strData.size() == 12 &&
        Protocol::U16(packet.strData.data() + 2) == 4 && !requests_.empty())
    {
        auto &last = requests_.back();
        if (last.target == target && last.packet.sCmd == 5 && last.packet.strData.size() == 12 &&
            Protocol::U16(last.packet.strData.data() + 2) == 4)
        {
            last = request;
            ready_.notify_one();
            return request.id;
        }
    }
    requests_.push_back(request);
    ready_.notify_one();
    return request.id;
}
// 在连接、发送、接收和下载提交前检查请求是否仍然有效。
// 核对服务状态、活动请求号和窗口登记代号，决定是否继续处理。
bool CClientSocket::Alive(const Request &request)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto owner = owners_.find(request.target);
    return !stopped_ && activeId_ == request.id && owner != owners_.end() &&
           owner->second == request.owner;
}
// ==================== 3. 把结果交给发起请求的窗口 ====================
// 为结果补上命令号和请求号，通过 PostMessage 把结果所有权交给窗口。
void CClientSocket::Notify(const Request &request, NetworkResult result)
{
    result.id = request.id;
    result.command = request.packet.sCmd;
    auto data = std::make_unique<NetworkResult>(std::move(result));
    for (;;)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto owner = owners_.find(request.target);
            if (stopped_ || activeId_ != request.id || owner == owners_.end() ||
                owner->second != request.owner)
            {
                return;
            }
            if (PostMessageW(request.target, WM_SEND_PACK_ACK, 0,
                             reinterpret_cast<LPARAM>(data.get())))
            {
                data.release();
                return;
            }
            // 窗口消息队列满时稍后重试，保证目录条目能够完整交给界面。
            if (GetLastError() != ERROR_NOT_ENOUGH_QUOTA)
            {
                return;
            }
        }
        Sleep(2);
    }
}
// ==================== 4. 后台循环：取队首 -> Process -> 关闭 socket ====================
// 后台线程循环取队首，调用 Process，处理异常后统一关闭该次 socket。
void CClientSocket::ThreadMain()
{
    for (;;)
    {
        Request request;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            ready_.wait(lock, [this] {
                return stopped_ || !requests_.empty();
            });
            if (stopped_)
            {
                return;
            }
            request = std::move(requests_.front());
            requests_.pop_front();
            activeTarget_ = request.target;
            activeId_ = request.id;
        }
        try
        {
            Process(request);
        }
        catch (DWORD error)
        {
            NetworkResult r;
            r.kind = NetworkResult::Kind::Error;
            r.error = error;
            r.message = WinError(error);
            Notify(request, std::move(r));
        }
        catch (...)
        {
            NetworkResult r;
            r.kind = NetworkResult::Kind::Error;
            r.error = ERROR_INVALID_DATA;
            r.message = L"响应数据无效或资源不足";
            Notify(request, std::move(r));
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (active_ != INVALID_SOCKET)
            {
                closesocket(active_);
                active_ = INVALID_SOCKET;
            }
            activeTarget_ = nullptr;
            activeId_ = 0;
        }
    }
}
// ==================== 5. 一次请求的完整网络过程 ====================
// 调用者是 ThreadMain() 的后台网络线程，request 来自它刚取出的请求队列。
// 阅读顺序：检查请求 -> 建连接 -> 发请求 -> 收字节拆包 -> 处理回包 -> 通知完成。
// 普通业务包通过 Notify() 交给窗口，下载内容在这里分块写盘。
// throw DWORD(...) 把错误交回 ThreadMain()，由它生成错误通知并统一关闭 socket。
// 处理一个短连接请求，从连接发包一直到收到 End 或发生错误。
void CClientSocket::Process(const Request &request)
{
    // ---------- 阶段 1：检查请求，创建并登记本次使用的通信 socket ----------
    // 请求可能在排队期间被取消，目标窗口也可能已经关闭，失效时直接结束。
    if (!Alive(request))
    {
        return;
    }
    SOCKET socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == INVALID_SOCKET)
    {
        throw DWORD(WSAGetLastError());
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // 记录活动 socket，让 CancelRequest()/CancelWindow()/Shutdown() 能打断收发。
        // 本函数结束或抛出异常后，ThreadMain() 负责 closesocket()。
        active_ = socket;
    }

    // ---------- 阶段 2：连接请求保存的服务端地址 ----------
    // 先使用非阻塞模式发起 connect，等待期间每 100ms 检查取消，最长等待 3 秒。
    u_long nonblocking = 1;
    if (ioctlsocket(socket, FIONBIO, &nonblocking) == SOCKET_ERROR)
    {
        throw DWORD(WSAGetLastError());
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    // 使用提交请求时保存的地址快照，界面之后修改 IP/端口不会影响本次请求。
    address.sin_addr.s_addr = htonl(request.ip);
    address.sin_port = htons(static_cast<u_short>(request.port));
    if (connect(socket, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == SOCKET_ERROR)
    {
        int error = WSAGetLastError();
        // 非阻塞 connect 返回“正在进行”时继续等待，其他错误立即交给上层。
        if (error != WSAEWOULDBLOCK && error != WSAEINPROGRESS)
        {
            throw DWORD(error);
        }
        ULONGLONG start = GetTickCount64();
        bool connected = false;
        while (Alive(request) && GetTickCount64() - start < 3000)
        {
            fd_set writable, failed;
            FD_ZERO(&writable);
            FD_ZERO(&failed);
            FD_SET(socket, &writable);
            FD_SET(socket, &failed);
            timeval timeout{0, 100000};
            // 等待连接结果，select 返回后还要用 SO_ERROR 确认是否连接成功。
            int result = select(0, nullptr, &writable, &failed, &timeout);
            if (result == SOCKET_ERROR)
            {
                throw DWORD(WSAGetLastError());
            }
            if (result > 0)
            {
                int size = sizeof(error);
                if (getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error),
                               &size))
                {
                    throw DWORD(WSAGetLastError());
                }
                if (error)
                {
                    throw DWORD(error);
                }
                connected = true;
                break;
            }
        }
        if (!Alive(request))
        {
            return;
        }
        if (!connected)
        {
            throw DWORD(WSAETIMEDOUT);
        }
    }

    // ---------- 阶段 3：连接成功后，切回阻塞收发并设置超时 ----------
    // 后续 recv() 可以阻塞这个后台线程，MFC 窗口线程仍然继续处理消息。
    // 10000 表示单次收发操作的等待超时，不是整个下载的总时长。
    nonblocking = 0;
    if (ioctlsocket(socket, FIONBIO, &nonblocking) == SOCKET_ERROR)
    {
        throw DWORD(WSAGetLastError());
    }
    DWORD timeout = 10000;
    if (setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char *>(&timeout),
                   sizeof(timeout)) == SOCKET_ERROR ||
        setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<char *>(&timeout),
                   sizeof(timeout)) == SOCKET_ERROR)
    {
        throw DWORD(WSAGetLastError());
    }
    // ---------- 阶段 4：序列化并发送完整请求 ----------
    // Data() 把命令号、业务参数和协议头等组织成网络字节。
    // send() 可能只接受部分字节，offset 记录已经交给系统的数量。
    std::string wire = request.packet.Data();
    std::size_t offset = 0;
    while (offset < wire.size() && Alive(request))
    {
        int sent = send(socket, wire.data() + offset, int(wire.size() - offset), 0);
        if (sent <= 0)
        {
            throw DWORD(WSAGetLastError());
        }
        offset += sent;
    }
    if (!Alive(request))
    {
        return;
    }
    // ---------- 阶段 5：准备响应状态，下载请求额外准备临时文件 ----------
    // total 是服务端声明的文件总字节数，written 是已写入本地的字节数。
    // header 表示已收到下载长度首包，response 表示已收到业务包。
    // ended 只有在收到合法 End 后才设为 true。
    std::wstring temporary;
    HANDLE file = INVALID_HANDLE_VALUE;
    std::uint64_t total = 0, written = 0;
    bool header = false, response = false, ended = false;
    struct DownloadGuard
    {
        HANDLE &file;
        std::wstring &temporary;
        ~DownloadGuard()
        {
            // 函数返回或抛出异常时都会执行，负责收回未提交的下载资源。
            if (file != INVALID_HANDLE_VALUE)
            {
                CloseHandle(file);
            }
            if (!temporary.empty())
            {
                DeleteFileW(temporary.c_str());
            }
        }
    } guard{file, temporary};
    if (request.packet.sCmd == 4)
    {
        // 命令 4 是下载，savePath 是控制器让用户选择的本地保存位置。
        if (request.savePath.empty())
        {
            throw DWORD(ERROR_INVALID_NAME);
        }
        temporary = request.savePath + L".download-" + std::to_wstring(GetCurrentProcessId()) +
                    L"-" + std::to_wstring(request.id);
        // 使用独立临时路径，等响应完整后再替换最终文件。
        file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            temporary.clear();
            throw DWORD(GetLastError());
        }
    }
    // ---------- 阶段 6：阻塞接收字节，再从累计缓冲区拆出协议包 ----------
    // chunk 保存本次 recv 的字节，buffered 保存尚未组成完整包的累计字节。
    // 外层循环继续收数据，内层循环处理一次收到的多个包。
    std::string buffered;
    char chunk[64 * 1024];
    ULONGLONG progressTick = 0;
    while (!ended && Alive(request))
    {
        // 服务端暂时没有数据时停在这里，数据到达、超时、断开或取消后返回。
        int n = recv(socket, chunk, sizeof(chunk), 0);
        if (n == SOCKET_ERROR)
        {
            throw DWORD(WSAGetLastError());
        }
        if (!n)
        {
            // 对方关闭了连接，但我们尚未收到 End，因此响应尚未完成。
            throw DWORD(ERROR_CONNECTION_ABORTED);
        }
        buffered.append(chunk, n);
        std::size_t consumed = 0;
        while (consumed < buffered.size())
        {
            CPacket packet;
            std::size_t used = 0;
            auto parsed = CPacket::Parse(buffered.data() + consumed, buffered.size() - consumed,
                                         packet, used);
            if (parsed == Protocol::ParseResult::Incomplete)
            {
                // 半包：保留剩余字节，跳出拆包循环，再去 recv 接收后半段。
                break;
            }
            if (parsed == Protocol::ParseResult::Invalid)
            {
                throw DWORD(ERROR_INVALID_DATA);
            }
            consumed += used;

            // ---------- 阶段 7.1：错误包，核对命令号并取出服务端错误码 ----------
            // 抛给 ThreadMain() 后，它会向窗口发送 Kind::Error 结果。
            if (packet.sCmd == Protocol::Error)
            {
                if (packet.strData.size() < 6 ||
                    Protocol::U16(packet.strData.data()) != request.packet.sCmd)
                {
                    throw DWORD(ERROR_INVALID_DATA);
                }
                DWORD error = Protocol::U32(packet.strData.data() + 2);
                throw DWORD(error ? error : ERROR_GEN_FAILURE);
            }
            // ---------- 阶段 7.2：结束包，确认本次请求的响应已经完整 ----------
            if (packet.sCmd == Protocol::End)
            {
                // End 数据区必须携带本次请求的命令号，且位于当前缓冲区末尾。
                if (packet.strData.size() != 2 ||
                    Protocol::U16(packet.strData.data()) != request.packet.sCmd ||
                    consumed != buffered.size())
                {
                    throw DWORD(ERROR_INVALID_DATA);
                }
                if (request.packet.sCmd == 4 && (!header || written != total))
                {
                    // 下载即使收到了 End，也必须核对首包和实际文件长度。
                    throw DWORD(ERROR_HANDLE_EOF);
                }
                if (request.packet.sCmd != 2 && !response)
                {
                    // 空目录允许直接返回 End，其他命令必须至少返回一个业务包。
                    throw DWORD(ERROR_INVALID_DATA);
                }
                ended = true;
                break;
            }
            if (packet.sCmd != request.packet.sCmd)
            {
                throw DWORD(ERROR_INVALID_DATA);
            }
            response = true;

            // ---------- 阶段 7.3：业务包，下载数据写盘，其余数据交给窗口 ----------
            if (request.packet.sCmd == 4)
            {
                if (!header)
                {
                    // 下载第一个业务包固定用 8 字节表示文件总长度。
                    if (packet.strData.size() != 8)
                    {
                        throw DWORD(ERROR_INVALID_DATA);
                    }
                    total = Protocol::U64(packet.strData.data());
                    header = true;
                }
                else
                {
                    // 后续业务包是文件内容，累计写入量不能超过声明的总长度。
                    if (packet.strData.empty() || packet.strData.size() > total - written)
                    {
                        throw DWORD(ERROR_INVALID_DATA);
                    }
                    DWORD count = 0;
                    if (!WriteFile(file, packet.strData.data(), DWORD(packet.strData.size()),
                                   &count, nullptr))
                    {
                        throw DWORD(GetLastError());
                    }
                    if (count != packet.strData.size())
                    {
                        throw DWORD(ERROR_DISK_FULL);
                    }
                    written += count;
                }
                if (GetTickCount64() - progressTick >= 100)
                {
                    // 每隔约 100ms 通知一次下载进度，避免窗口消息过多。
                    progressTick = GetTickCount64();
                    NetworkResult r;
                    r.kind = NetworkResult::Kind::Progress;
                    r.total = total;
                    r.completed = written;
                    Notify(request, std::move(r));
                }
            }
            else
            {
                // 盘符、目录、图像和操作确认包保留完整内容。
                // Notify() 补上请求号和命令号，再交给目标窗口的 OnSendPackAck()。
                NetworkResult r;
                r.packet = std::move(packet);
                Notify(request, std::move(r));
            }
        }
        // 已拆出的包从缓冲区移除，半包字节留给下一轮接收。
        buffered.erase(0, consumed);
        if (buffered.size() > Protocol::MaxPayload + 10)
        {
            throw DWORD(ERROR_INVALID_DATA);
        }
    }
    if (!Alive(request) || !ended)
    {
        // 请求失效时结束，局部下载守卫会清理临时文件。
        return;
    }

    // ---------- 阶段 8：下载完成后提交本地文件 ----------
    // 走到这里已经收到合法 End，且上面核对过实际长度等于总长度。
    if (file != INVALID_HANDLE_VALUE)
    {
        if (!FlushFileBuffers(file))
        {
            throw DWORD(GetLastError());
        }
        CloseHandle(file);
        file = INVALID_HANDLE_VALUE;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto owner = owners_.find(request.target);
            if (stopped_ || activeId_ != request.id || owner == owners_.end() ||
                owner->second != request.owner)
            {
                return;
            }
            // 移动成功才清空 temporary，让下载守卫保留最终文件。
            if (!MoveFileExW(temporary.c_str(), request.savePath.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                throw DWORD(GetLastError());
            }
            temporary.clear();
        }
    }
    // ---------- 阶段 9：向窗口通知整个请求处理完成 ----------
    // Packet 表示收到一份业务数据，Done 表示本次请求已完整结束。
    // 窗口据此恢复按钮、完成下载，或允许监控窗口请求下一帧。
    NetworkResult result;
    result.kind = NetworkResult::Kind::Done;
    result.total = total;
    result.completed = written;
    Notify(request, std::move(result));
}
