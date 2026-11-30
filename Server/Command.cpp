#include <algorithm>
#include "Command.h"
#include "LockDialog.h"
#include "../Common/WinUtil.h"
#include <atlimage.h>
#include <shlwapi.h>
#include <vector>
#pragma comment(lib, "Shlwapi.lib")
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
// 销毁命令处理器时退出锁屏线程，并释放仍保持按下的鼠标按钮。
CCommand::~CCommand()
{
    UnlockMachine();
    ReleaseStaleInput(true);
}
// ==================== 命令入口：1~9 和 1981 ====================
// 1 盘符，2 目录，3 打开文件，4 下载，5 鼠标，6 截图，7 锁屏，8 解锁，9 删除，1981 连接检查。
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
    case 5: {
        DWORD error = MouseEvent(request);
        if (error)
        {
            return error;
        }
        break;
    }
    case 6:
        if (!request.strData.empty())
        {
            return ERROR_INVALID_DATA;
        }
        return SendScreen(reply);
    case 7: {
        if (!request.strData.empty())
        {
            return ERROR_INVALID_DATA;
        }
        DWORD error = LockMachine();
        if (error)
        {
            return error;
        }
        break;
    }
    case 8:
        if (!request.strData.empty())
        {
            return ERROR_INVALID_DATA;
        }
        UnlockMachine();
        break;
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
// ==================== 命令 6：屏幕截图 -> CImage -> PNG 字节 -> 业务包 ====================
DWORD CCommand::SendScreen(const Reply &reply)
{
    // COM 初始化是按线程进行的，业务线程要先初始化才能使用截图编码所需的流。
    HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct ComScope
    {
        HRESULT hr;
        ~ComScope()
        {
            if (SUCCEEDED(hr))
            {
                CoUninitialize();
            }
        }
    } scope{com};
    if (FAILED(com))
    {
        return DWORD(com);
    }
    // GetDC(nullptr) 取得桌面设备上下文，可把屏幕像素复制到内存位图。
    HDC source = ::GetDC(nullptr);
    if (!source)
    {
        return ERROR_INVALID_HANDLE;
    }
    // GetSystemMetrics 查询主屏幕宽高，截图和鼠标坐标使用同一个主屏幕范围。
    int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    // CImage 是 ATL 图像封装类，管理内存位图，支持像素绘制以及 PNG 等格式的保存。
    CImage image;
    // Create 分配宽乘高、每像素 32 位的位图内存，失败时要释放先前取得的桌面 DC。
    if (!image.Create(width, height, 32))
    {
        // 释放桌面设备上下文，与 GetDC(nullptr) 配对。
        ::ReleaseDC(nullptr, source);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    // GetDC 取得位图的绘图上下文，后面的 BitBlt 会把屏幕像素写进这张图。
    HDC target = image.GetDC();
    // BitBlt 复制屏幕像素到位图，SRCCOPY 表示直接复制，CAPTUREBLT 包含部分分层窗口。
    BOOL copied = BitBlt(target, 0, 0, width, height, source, 0, 0, SRCCOPY | CAPTUREBLT);
    // ReleaseDC 结束对图像绘图上下文的使用，与 image.GetDC 配对。
    image.ReleaseDC();
    // 释放桌面设备上下文，与 GetDC(nullptr) 配对。
    ::ReleaseDC(nullptr, source);
    if (!copied)
    {
        return ERROR_GEN_FAILURE;
    }
    IStream *raw = nullptr;
    // CreateStreamOnHGlobal 创建基于内存的 IStream，TRUE 表示流释放时自动释放其内存。
    HRESULT result = CreateStreamOnHGlobal(nullptr, TRUE, &raw);
    if (FAILED(result))
    {
        return DWORD(result);
    }
    struct StreamScope
    {
        IStream *p;
        ~StreamScope()
        {
            p->Release();
        }
    } stream{raw};
    // Save 将位图编码成 PNG 写入内存流，网络发送的是 PNG 字节。
    result = image.Save(raw, Gdiplus::ImageFormatPNG);
    if (FAILED(result))
    {
        return DWORD(result);
    }
    STATSTG stat{};
    // IStream::Stat 查询编码后流的长度，确定本次 PNG 业务包实际占多少字节。
    result = raw->Stat(&stat, STATFLAG_NONAME);
    if (FAILED(result))
    {
        return DWORD(result);
    }
    if (stat.cbSize.QuadPart > Protocol::MaxPayload)
    {
        return ERROR_FILE_TOO_LARGE;
    }
    HGLOBAL memory = nullptr;
    // GetHGlobalFromStream 取得内存流使用的 HGLOBAL 内存句柄。
    result = GetHGlobalFromStream(raw, &memory);
    if (FAILED(result))
    {
        return DWORD(result);
    }
    // GlobalLock 把内存句柄转换成可读地址，复制进协议包后调用 GlobalUnlock。
    const void *bytes = GlobalLock(memory);
    if (!bytes)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    CPacket packet(6, bytes, std::size_t(stat.cbSize.QuadPart));
    // 解除对流内存的锁定，CPacket 已经拥有图像数据副本。
    GlobalUnlock(memory);
    if (!reply(packet))
    {
        return ERROR_OPERATION_ABORTED;
    }
    return ERROR_SUCCESS;
}
// ==================== 命令 5：解析鼠标动作并提交给本机输入系统 ====================
DWORD CCommand::MouseEvent(const CPacket &request)
{
    std::lock_guard<std::mutex> lock(inputMutex_);
    MOUSEEV mouse;
    if (!MOUSEEV::Parse(request.strData, mouse))
    {
        return ERROR_INVALID_DATA;
    }
    // GetSystemMetrics 查询主屏幕宽高，截图和鼠标坐标使用同一个主屏幕范围。
    int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    if (mouse.ptXY.x < 0 || mouse.ptXY.y < 0 || mouse.ptXY.x >= width || mouse.ptXY.y >= height)
    {
        return ERROR_INVALID_PARAMETER;
    }
    // SetCursorPos 将本机鼠标指针移动到客户端传来的主屏幕坐标。
    if (!SetCursorPos(mouse.ptXY.x, mouse.ptXY.y))
    {
        return GetLastError();
    }
    inputTick_ = GetTickCount64();
    if (mouse.nButton == 4)
    {
        return ERROR_SUCCESS;
    }
    const DWORD down[] = {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_MIDDLEDOWN};
    const DWORD up[] = {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP};
    INPUT input[4]{};
    // 动作 0 为单击，1 为双击，2 为按下，3 为释放。
    int count = 2;
    if (mouse.nAction == 1)
    {
        count = 4;
    }
    else if (mouse.nAction >= 2)
    {
        count = 1;
    }
    for (int i = 0; i < count; ++i)
    {
        input[i].type = INPUT_MOUSE;
        if (mouse.nAction == 2)
        {
            input[i].mi.dwFlags = down[mouse.nButton];
        }
        else if (mouse.nAction == 3)
        {
            input[i].mi.dwFlags = up[mouse.nButton];
        }
        else if (i % 2 == 0)
        {
            input[i].mi.dwFlags = down[mouse.nButton];
        }
        else
        {
            input[i].mi.dwFlags = up[mouse.nButton];
        }
    }
    // SendInput 把鼠标按下或释放事件交给 Windows 输入系统，返回实际插入的事件数。
    if (SendInput(count, input, sizeof(INPUT)) != UINT(count))
    {
        return ERROR_ACCESS_DENIED;
    }
    if (mouse.nAction == 2)
    {
        // 用位掩码记住仍按下的按钮，断开或超时后可以补发释放。
        heldButtons_ |= 1u << mouse.nButton;
    }
    if (mouse.nAction == 3)
    {
        heldButtons_ &= ~(1u << mouse.nButton);
    }
    return ERROR_SUCCESS;
}
// 防止客户端断开时遗留鼠标按下状态，按超时或停服要求补发释放事件。
void CCommand::ReleaseStaleInput(bool force)
{
    std::lock_guard<std::mutex> lock(inputMutex_);
    if (!heldButtons_ || (!force && GetTickCount64() - inputTick_ < 10000))
    {
        return;
    }
    const DWORD up[] = {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP};
    for (unsigned i = 0; i < 3; ++i)
    {
        if (heldButtons_ & (1u << i))
        {
            INPUT input{};
            input.type = INPUT_MOUSE;
            input.mi.dwFlags = up[i];
            // 只补发一个释放事件，避免客户端异常退出后服务端一直处于拖拽状态。
            SendInput(1, &input, sizeof(input));
        }
    }
    heldButtons_ = 0;
}
// ==================== 命令 7：启动独立的 MFC 锁屏窗口线程 ====================
DWORD CCommand::LockMachine()
{
    std::lock_guard<std::mutex> lock(lockMutex_);
    if (lockThread_ && WaitForSingleObject(lockThread_, 0) == WAIT_TIMEOUT)
    {
        return ERROR_SUCCESS;
    }
    if (lockWorker_)
    {
        delete lockWorker_;
        lockWorker_ = nullptr;
    }
    if (unlock_)
    {
        CloseHandle(unlock_);
    }
    if (ready_)
    {
        CloseHandle(ready_);
    }
    lockThread_ = nullptr;
    // 手动复位事件：UnlockMachine 设置它后，锁屏线程会退出等待并恢复桌面状态。
    unlock_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    // 另一个事件用于确认锁屏窗口已经创建成功，业务线程最多等待 5 秒。
    ready_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!unlock_ || !ready_)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    lockError_ = ERROR_SUCCESS;
    CWinThread *thread = AfxBeginThread(LockThread, this, THREAD_PRIORITY_NORMAL, 0, CREATE_SUSPENDED);
        // AfxBeginThread 创建 MFC 工作线程，先挂起以便设置对象和句柄的管理方式。
     
    if (!thread)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    // 关闭 MFC 的线程对象自动删除，统一由 UnlockMachine 等待并删除。
    thread->m_bAutoDelete = FALSE;
    lockWorker_ = thread;
    lockThread_ = thread->m_hThread;
    // 准备好线程对象后才恢复运行，线程入口为 LockThread(this)。
    thread->ResumeThread();
    // WaitForSingleObject 等待锁屏线程的创建结果，避免窗口未就绪便确认成功。
    if (WaitForSingleObject(ready_, 5000) != WAIT_OBJECT_0)
    {
        SetEvent(unlock_);
        return ERROR_TIMEOUT;
    }
    return lockError_;
}
// ==================== 命令 8：通知锁屏线程退出并回收其资源 ====================
void CCommand::UnlockMachine()
{
    std::lock_guard<std::mutex> lock(lockMutex_);
    if (unlock_)
    {
        SetEvent(unlock_);
    }
    if (lockThread_)
    {
        // 等待锁屏线程退出后再删除 CWinThread 和关闭事件句柄。
        WaitForSingleObject(lockThread_, INFINITE);
        delete lockWorker_;
        lockWorker_ = nullptr;
        lockThread_ = nullptr;
    }
    if (unlock_)
    {
        CloseHandle(unlock_);
        unlock_ = nullptr;
    }
    if (ready_)
    {
        CloseHandle(ready_);
        ready_ = nullptr;
    }
}
// 锁屏线程自己的窗口消息循环，同时等待远程解锁事件和本地退出按键。
UINT CCommand::LockThread(LPVOID context)
{
    auto self = static_cast<CCommand *>(context);
    CLockDialog dialog;
    // Create 创建非模态对话框，后面的循环自行处理该线程的窗口消息。
    if (!dialog.Create(IDD_DIALOG_INFO))
    {
        self->lockError_ = ERROR_INVALID_WINDOW_HANDLE;
        SetEvent(self->ready_);
        return 1;
    }
    RECT previousClip{};
    // 先保存原来的鼠标活动范围，退出时恢复。
    GetClipCursor(&previousClip);
    // FindWindowW 按窗口类名找到任务栏，并保存原可见状态。
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    bool visible = taskbar && IsWindowVisible(taskbar);
    // SetWindowPos 将锁屏窗口置顶并铺满主屏幕。
    dialog.SetWindowPos(&CWnd::wndTopMost, 0, 0, GetSystemMetrics(SM_CXSCREEN),
                        GetSystemMetrics(SM_CYSCREEN), SWP_SHOWWINDOW);
    if (visible)
    {
        ::ShowWindow(taskbar, SW_HIDE);
    }
    ShowCursor(FALSE);
    RECT clip{0, 0, 1, 1};
    // ClipCursor 临时限制鼠标活动范围，退出路径会恢复之前保存的范围。
    ClipCursor(&clip);
    SetEvent(self->ready_);//关键点：给事件信号 那边收到信号后返回
    bool done = false;
    while (!done)
    {
        // 同时等待解锁事件和窗口消息，有消息时分发，有解锁信号时退出。
        DWORD wait = MsgWaitForMultipleObjects(1, &self->unlock_, FALSE, INFINITE, QS_ALLINPUT);
        if (wait != WAIT_OBJECT_0 + 1)
        {
            break;
        }
        MSG msg{};
        // PeekMessageW 取出线程消息，TranslateMessage/DispatchMessageW 将它交给窗口处理。
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT ||
                (msg.message == WM_KEYDOWN && (msg.wParam == 'A' || msg.wParam == VK_ESCAPE)))
            {
                done = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    // 退出锁屏时恢复鼠标范围、光标显示和任务栏的原可见状态。
    ClipCursor(&previousClip);
    ShowCursor(TRUE);
    if (visible)
    {
        ::ShowWindow(taskbar, SW_SHOW);
    }
    dialog.DestroyWindow();
    return 0;
}
