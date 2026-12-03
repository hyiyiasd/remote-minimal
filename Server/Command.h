#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include "../Common/Packet.h"
#include <functional>

class CCommand
{
  public:
    // 业务回包出口，true 表示已进入该连接的发送队列，实际发送由 IOCP 完成。
    using Reply = std::function<bool(const CPacket &)>;
    // 按命令号分发业务，通过 reply 产生业务包，错误码交给服务端 Process 组织 Error/End。
    DWORD ExcuteCommand(const CPacket &request, const Reply &reply);

  private:
    // 命令 2，解析目录路径，按条目调用 reply 返回目录和文件名称。
    DWORD MakeDirectorInfo(const CPacket &request, const Reply &reply);
    // 命令 4，先返回 64 位文件长度，再分块读取文件并调用 reply。
    DWORD DownloadFile(const CPacket &request, const Reply &reply);
};
