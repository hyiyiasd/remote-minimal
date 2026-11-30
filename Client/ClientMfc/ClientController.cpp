#include "pch.h"
#include "ClientController.h"
#include "ClientSocket.h"
#include "CWatchDialog.h"
#include "../../Common/WinUtil.h"

// 取得共用控制器对象，主窗口由该控制器持有。
CClientController *CClientController::getInstance() // 取得程序共用的控制器，多次调用得到同一个对象
{
    static CClientController controller;
    return &controller;
}

// 应用启动时准备后台网络线程。
void CClientController::InitController() // 初始化控制器时启动后台网络线程，让它准备接收请求
{
    CClientSocket::getInstance()->Start();
}

// 显示主对话框并设置 MFC 主窗口指针，关闭后返回退出结果。
INT_PTR CClientController::Invoke(
    CWnd *&mainWindow) // 设置应用程序的主窗口并显示对话框，窗口关闭后返回对话框的退出结果
{
    mainWindow = &mainDialog_;
    const INT_PTR result = mainDialog_.DoModal();
    mainWindow = nullptr;
    return result;
}

// 把界面参数转交给网络对象保存。
void CClientController::UpdateAddress(DWORD ip,
                                      int port) // 把界面校验过的 IP 和端口转交给网络管理对象保存
{
    CClientSocket::getInstance()->UpdateAddress(ip, port);
}

// target 指定接收结果的窗口；命令和 payload 封装为 CPacket 后交给网络队列。
// 把命令号和参数封装成 CPacket，再交给客户端请求队列。
std::uint64_t CClientController::SendCommandPacket(HWND target, WORD command,
                                                  const std::string &payload)
{
    const CPacket packet(command, payload);
    return CClientSocket::getInstance()->SendPacket(target, packet); // 把这个放入请求队列
}

// 下载时把远程路径放进 packet，把本地路径放进 Request::savePath。
// 选择本地保存位置，同时把远程路径和本地路径分别放到请求包和请求属性中。
std::uint64_t CClientController::DownFile(HWND window, const CString &remote)
{
    CString name = remote.Mid(remote.ReverseFind(L'\\') + 1);
    // CFileDialog 的 FALSE 表示保存对话框，提示覆盖已有文件并返回用户选择的本地路径。
    CFileDialog dialog(FALSE, nullptr, name, OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT,
                       L"所有文件 (*.*)|*.*||", &mainDialog_);
    // DoModal 显示模态窗口，只有用户点保存得到 IDOK 时才继续提交下载。
    if (dialog.DoModal() != IDOK)
    {
        return 0;
    }
    return CClientSocket::getInstance()->SendPacket(
        window, CPacket(4, ToUtf8(std::wstring(remote))), std::wstring(dialog.GetPathName()));
}
// 创建监控对话框，共用同一个网络对象和服务器地址。
void CClientController::StartWatchScreen()
{
    CWatchDialog dialog(&mainDialog_);
    dialog.DoModal();
}
