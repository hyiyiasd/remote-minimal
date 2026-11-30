#pragma once
#include <winsock2.h>
#include "../../Common/Packet.h"
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#define WM_SEND_PACK_ACK (WM_APP + 20)
// 业务包、下载进度、请求完成和错误，分别产生一条窗口通知。
struct NetworkResult
{
    enum class Kind
    {
        Packet,
        Progress,
        Done,
        Error
    } kind = Kind::Packet;
    std::uint64_t id = 0;
    std::uint64_t total = 0;
    std::uint64_t completed = 0;
    WORD command = 0;
    CPacket packet;
    DWORD error = 0;
    std::wstring message;
};
class CClientSocket
{
    // 提交时保存地址快照；target/owner 防止结果交给已销毁或重用的窗口。
    struct Request
    {
        HWND target = nullptr;
        std::uint64_t owner = 0;
        std::uint64_t id = 0;
        DWORD ip = 0;
        int port = 0;
        CPacket packet;
        std::wstring savePath;
    };
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<Request> requests_;
    std::map<HWND, std::uint64_t> owners_;
    std::thread thread_;
    bool stopped_ = true;
    bool wsa_ = false;
    std::uint64_t serial_ = 0;
    DWORD ip_ = 0x7f000001;
    int port_ = 9527;
    // 取消方 shutdown，网络线程统一 closesocket。
    SOCKET active_ = INVALID_SOCKET;
    HWND activeTarget_ = nullptr;
    std::uint64_t activeId_ = 0;
    bool Alive(const Request &request);
    void Notify(const Request &request, NetworkResult result);
    void Process(const Request &request);
    void ThreadMain();
    CClientSocket() = default;

  public:
    ~CClientSocket();
    void Start();
    CClientSocket(const CClientSocket &) = delete;
    CClientSocket &operator=(const CClientSocket &) = delete;
    static CClientSocket *getInstance()
    {
        static CClientSocket socket;
        return &socket;
    }
    void RegisterWindow(HWND window);
    void CancelWindow(HWND window);
    void CancelRequest(std::uint64_t id);
    void UpdateAddress(DWORD ip, int port);
    std::uint64_t SendPacket(HWND target, const CPacket &packet,
                             const std::wstring &savePath = {});
    void Shutdown();
};
