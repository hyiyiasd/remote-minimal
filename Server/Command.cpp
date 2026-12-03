#include <algorithm>
#include "Command.h"
#include "../Common/WinUtil.h"
#include <shellapi.h>
#include <cwchar>
#pragma comment(lib, "Shell32.lib")

namespace
{
// 校验客户端的 UTF-8 路径，并转换成 Windows 文件 API 使用的绝对宽字符路径。
std::wstring RequestPath(const CPacket &packet)
{
    if (packet.strData.empty() || packet.strData.find('\0') != std::string::npos)
    {
        throw std::invalid_argument("empty path");
    }
    // FromUtf8 把网络 UTF-8 转为宽字符串，Windows 的 W 结尾文件 API 使用宽字符路径。
    auto path = FromUtf8(packet.strData);
    if (path.size() < 3 || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/'))
    {
        throw std::invalid_argument("absolute drive path required");
    }
    // 第一次 GetFullPathNameW 查询输出缓冲区长度，第二次写入规范化后的完整路径。
    DWORD size = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (!size)
    {
        throw std::invalid_argument("invalid path");
    }
    std::wstring full(size, L'\0');
    DWORD n = GetFullPathNameW(path.c_str(), size, full.data(), nullptr);
    if (!n || n >= size)
    {
        throw std::invalid_argument("invalid path");
    }
    full.resize(n);
    return full;
}
struct FindHandle
{
    HANDLE value;
    ~FindHandle()
    {
        if (value != INVALID_HANDLE_VALUE)
        {
            // FindClose 专门关闭目录枚举句柄，对应前面的 FindFirstFileW。
            FindClose(value);
        }
    }
};
} // 匿名命名空间结束
// ==================== 命令入口：1~9 和 1981 ====================
// 1 盘符，2 目录，3 打开文件，4 下载，9 删除，1981 连接检查。
// request 是客户端请求，reply 是 Process 传入的回包回调。
// 本层只返回业务包和错误码，Error/End 包统一由 EdoyunServer::Process 产生。
DWORD CCommand::ExcuteCommand(const CPacket &request, const Reply &reply)
{
    switch (request.sCmd)
    {
    case 1: {
        if (!request.strData.empty())
        {
            return ERROR_INVALID_DATA;
        }
        // GetLogicalDrives 返回盘符位掩码，第 0 位代表 A，第 2 位代表 C，第 25 位代表 Z。
        DWORD drives = GetLogicalDrives();
        if (!drives)
        {
            return GetLastError();
        }
        std::string result;
        for (int i = 0; i < 26; ++i)
        {
            // 1u 左移 i 位后与掩码相与，非零说明对应盘符存在。
            if (drives & (1u << i))
            {
                if (!result.empty())
                {
                    result += ',';
                }
                // 把盘符位序号转换成字母，返回的数据形如 C,D,F。
                result += char('A' + i);
            }
        }
        if (!reply(CPacket(1, result)))
        {
            return ERROR_OPERATION_ABORTED;
        }
        return ERROR_SUCCESS;
    }
    case 2:
        return MakeDirectorInfo(request, reply);
    case 3: {
        auto path = RequestPath(request);
        auto result = reinterpret_cast<INT_PTR>(
            // ShellExecuteW 按 open 动作交给系统打开文件或启动程序，返回值大于 32 表示提交成功。
            ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        if (result <= 32)
        {
            if (result == SE_ERR_FNF)
            {
                return ERROR_FILE_NOT_FOUND;
            }
            return ERROR_ACCESS_DENIED;
        }
        break;
    }
    case 4:
        return DownloadFile(request, reply);
    case 9: {
        auto path = RequestPath(request);
        // DeleteFileW 删除路径指定的文件，失败时用 GetLastError 取得原因。
        if (!DeleteFileW(path.c_str()))
        {
            return GetLastError();
        }
        break;
    }
    case 1981:
        if (!request.strData.empty())
        {
            return ERROR_INVALID_DATA;
        }
        break;
    default:
        return ERROR_NOT_SUPPORTED;
    }
    if (!reply(CPacket(request.sCmd, nullptr, 0)))
    {
        return ERROR_OPERATION_ABORTED;
    }
    return ERROR_SUCCESS;
}
// ==================== 命令 2：逐个返回指定目录中的子目录和文件 ====================
DWORD CCommand::MakeDirectorInfo(const CPacket &request, const Reply &reply)
{
    auto path = RequestPath(request);
    // GetFileAttributesW 查询路径属性，FILE_ATTRIBUTE_DIRECTORY 位表示它是目录。
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES)
    {
        return GetLastError();
    }
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY))
    {
        return ERROR_DIRECTORY;
    }
    if (path.back() != L'\\')
    {
        path += L'\\';
    }
    // WIN32_FIND_DATAW 保存本次枚举到的名称、属性等信息。
    WIN32_FIND_DATAW info{};
    // FindFirstFileW 用 路径加星号 开始枚举并返回第一个条目，句柄交给 FindHandle 自动回收。
    FindHandle find{FindFirstFileW((path + L"*").c_str(), &info)};
    if (find.value == INVALID_HANDLE_VALUE)
    {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND)
        {
            return ERROR_SUCCESS;
        }
        return e;
    }
    do
    {
        // 跳过表示当前目录和父目录的两个特殊条目，防止界面生成重复层级。
        if (wcscmp(info.cFileName, L".") == 0 || wcscmp(info.cFileName, L"..") == 0)
        {
            continue;
        }
        char directoryFlag = '\0';
        if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            directoryFlag = '\1';
        }
        // 目录包首字节标记是否为子目录，后面追加 UTF-8 名称，客户端据此更新树或文件列表。
        std::string data(1, directoryFlag);
        data += ToUtf8(info.cFileName);
        if (!reply(CPacket(2, data)))
        {
            return ERROR_OPERATION_ABORTED;
        }
        // FindNextFileW 持续取后续条目，结束后 ERROR_NO_MORE_FILES 表示正常枚举完成。
    } while (FindNextFileW(find.value, &info));
    DWORD error = GetLastError();
    if (error == ERROR_NO_MORE_FILES)
    {
        return ERROR_SUCCESS;
    }
    return error;
}
// ==================== 命令 4：先返回文件长度，再按块返回文件内容 ====================
DWORD CCommand::DownloadFile(const CPacket &request, const Reply &reply)
{
    auto path = RequestPath(request);
    // CreateFileW 以只读方式打开已有文件，FILE_FLAG_SEQUENTIAL_SCAN 提示系统顺序读取。
    UniqueHandle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!file.valid())
    {
        return GetLastError();
    }
    LARGE_INTEGER size{};
    // GetFileSizeEx 返回 64 位文件长度，支持超过 4GB 的文件。
    if (!GetFileSizeEx(file.get(), &size))
    {
        return GetLastError();
    }
    std::string header;
    // 第一个下载业务包只携带 8 字节长度，客户端先读它，再按块写入文件内容。
    Protocol::Put64(header, std::uint64_t(size.QuadPart));
    if (!reply(CPacket(4, header)))
    {
        return ERROR_OPERATION_ABORTED;
    }
    char buffer[64 * 1024];
    std::uint64_t remaining = std::uint64_t(size.QuadPart);
    while (remaining)
    {
        DWORD count = 0, wanted = DWORD((std::min)(remaining, std::uint64_t(sizeof(buffer))));
        // ReadFile 同步读取这一块文件数据，count 是实际读到的字节数。
        if (!ReadFile(file.get(), buffer, wanted, &count, nullptr))
        {
            return GetLastError();
        }
        if (!count)
        {
            return ERROR_HANDLE_EOF;
        }
        if (!reply(CPacket(4, buffer, count)))
        {
            return ERROR_OPERATION_ABORTED;
        }
        remaining -= count;
    }
    return ERROR_SUCCESS;
}
