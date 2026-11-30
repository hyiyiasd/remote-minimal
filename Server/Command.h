#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <afxwin.h>
#include "resource.h"
#include "../Common/Packet.h"
#include <functional>
#include <mutex>
#include <atomic>

class CCommand
{
  public:
    // 业务回包出口，true 表示已进入该连接的发送队列，实际发送由 IOCP 完成。
    using Reply = std::function<bool(const CPacket &)>;
    CCommand() = default;
    // 销毁时退出锁屏线程并释放鼠标按下状态。
    ~CCommand();
    // 按命令号分发业务，通过 reply 产生业务包，错误码交给服务端 Process 组织 Error/End。
    DWORD ExcuteCommand(const CPacket &request, const Reply &reply);
    // 维护线程定时释放超时的鼠标按下状态，停服时 force=true 全部释放。
    void ReleaseStaleInput(bool force = false);

  private:
    // 命令 2，解析目录路径，按条目调用 reply 返回目录和文件名称。
    DWORD MakeDirectorInfo(const CPacket &request, const Reply &reply);
    // 命令 4，先返回 64 位文件长度，再分块读取文件并调用 reply。
    DWORD DownloadFile(const CPacket &request, const Reply &reply);
    // 命令 6，抓取主屏幕，将 CImage 编码为 PNG 后调用 reply。
    DWORD SendScreen(const Reply &reply);
    // 命令 5，解析按钮、动作和坐标，调用 Windows API 操作鼠标。
    DWORD MouseEvent(const CPacket &request);
    // 命令 7，创建锁屏线程，等待窗口创建结果后返回错误码。
    DWORD LockMachine();
    // 命令 8，设置解锁事件，等待锁屏线程恢复桌面并退出。
    void UnlockMachine();
    // 锁屏线程入口，context 指向所属 CCommand 对象。
    static UINT LockThread(LPVOID context);

    // 以下成员只管理锁屏，不参与 socket 收发。
    std::mutex lockMutex_;
    HANDLE lockThread_ = nullptr; // 用于等待锁屏线程结束，句柄由 CWinThread 对象管理。
    HANDLE unlock_ = nullptr; // 远程解锁事件。
    HANDLE ready_ = nullptr; // 窗口创建完成事件。
    CWinThread *lockWorker_ = nullptr;
    std::atomic<DWORD> lockError_{0};

    // 鼠标请求可能由多个业务线程执行，需要保护按钮状态和最后操作时间。
    std::mutex inputMutex_;
    unsigned heldButtons_ = 0; // 第 0、1、2 位分别表示左、右、中键仍按下。
    ULONGLONG inputTick_ = 0; // 最近一次有效鼠标请求的系统计时，单位毫秒。
};
