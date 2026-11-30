#include "pch.h"
#include "ClientMfc.h"
#include "CWatchDialog.h"
#include "ClientController.h"
#include "../../Common/WinUtil.h"
#include <algorithm>
#include <memory>
namespace
{
// 将网络图像字节解码成 CImage，解码和绘制都在 UI 线程中进行。
HRESULT Bytes2Image(CImage &image, const std::string &bytes)
{
    if (bytes.empty())
    {
        return E_INVALIDARG;
    }
    IStream *stream = nullptr;
    // 创建可读写内存流，TRUE 表示 Release 时一并回收流占用的内存。
    HRESULT result = ::CreateStreamOnHGlobal(nullptr, TRUE, &stream);
    if (FAILED(result))
    {
        return result;
    }

    ULONG written = 0;
    // Write 把网络收到的 PNG 字节复制进流，并记录实际写入数。
    result = stream->Write(bytes.data(), static_cast<ULONG>(bytes.size()), &written);
    if (SUCCEEDED(result) && written != bytes.size())
    {
        result = E_FAIL;
    }
    LARGE_INTEGER start{};
    if (SUCCEEDED(result))
    {
        // Seek 把读取位置移回开头，供 CImage 从 PNG 文件头开始解码。
        result = stream->Seek(start, STREAM_SEEK_SET, nullptr);
    }
    if (SUCCEEDED(result))
    {
        // CImage 是 ATL 图像类，Destroy 释放上一张位图的资源。
        image.Destroy();
        // Load 从 IStream 识别 PNG 等格式并解码成位图，后续可绘制到窗口。
        result = image.Load(stream);
    }
    // Release 归还 COM 引用，最后一次引用释放时回收流及其内存。
    stream->Release();
    return result;
}
} // 匿名命名空间结束

BEGIN_MESSAGE_MAP(CRemotePicture, CStatic)
ON_WM_PAINT()
ON_WM_MOUSEMOVE()
ON_WM_LBUTTONDOWN()
ON_WM_LBUTTONUP()
ON_WM_LBUTTONDBLCLK()
ON_WM_RBUTTONDOWN()
ON_WM_RBUTTONUP()
ON_WM_RBUTTONDBLCLK()
ON_WM_MBUTTONDOWN()
ON_WM_MBUTTONUP()
ON_WM_MBUTTONDBLCLK()
END_MESSAGE_MAP()
// 填充背景后，将解码的 CImage 按比例绘制到控件。
void CRemotePicture::OnPaint()
{
    // CPaintDC 封装 BeginPaint/EndPaint，提供本次窗口重绘使用的绘图上下文。
    CPaintDC dc(this);
    CRect rect;
    // 取得控件内部可绘制区域，不包含窗口边框。
    GetClientRect(&rect);
    // 先把背景填成深色，图像等比缩放后四周可能留边。
    dc.FillSolidRect(rect, RGB(24, 24, 24));
    if (owner && !owner->image_.IsNull())
    {
        CRect image = owner->ImageRect();
        // StretchBlt 把 CImage 按目标矩形缩放绘制，SRCCOPY 表示直接复制图像颜色。
        owner->image_.StretchBlt(dc, image.left, image.top, image.Width(), image.Height(), SRCCOPY);
    }
}
// 将移动消息转交给监控窗口，拖拽时允许坐标限制到图像边缘。
void CRemotePicture::OnMouseMove(UINT, CPoint point)
{
    if (owner)
    {
        owner->Mouse(4, 0, point, pressed != 0);
    }
}
// 维护按下按钮掩码和鼠标捕获，生成按下/释放命令。
void CRemotePicture::Button(unsigned button, bool down, CPoint point)
{
    if (!owner || owner->image_.IsNull() || (down && !owner->ImageRect().PtInRect(point)))
    {
        return;
    }
    if (down)
    {
        pressed |= 1u << button;
        // 捕获鼠标后，拖出图像控件仍能接收释放消息，防止丢失拖拽结束事件。
        SetCapture();
    }
    else
    {
        if (!(pressed & (1u << button)))
        {
            return;
        }
        pressed &= ~(1u << button);
        if (!pressed)
        {
            // 所有按钮都松开后，把鼠标消息分发恢复为系统默认方式。
            ReleaseCapture();
        }
    }
    owner->Mouse(button, down ? 2 : 3, point, !down);
}
// 左键按下，按钮编号 0。
void CRemotePicture::OnLButtonDown(UINT, CPoint p)
{
    Button(0, true, p);
}
// 左键释放，结束相应按下状态。
void CRemotePicture::OnLButtonUp(UINT, CPoint p)
{
    Button(0, false, p);
}
// 双击的第二次按下消息仍交给按钮状态处理。
void CRemotePicture::OnLButtonDblClk(UINT, CPoint p)
{
    Button(0, true, p);
}
// 右键按下，按钮编号 1。
void CRemotePicture::OnRButtonDown(UINT, CPoint p)
{
    Button(1, true, p);
}
// 右键释放。
void CRemotePicture::OnRButtonUp(UINT, CPoint p)
{
    Button(1, false, p);
}
// 处理右键双击对应的再次按下。
void CRemotePicture::OnRButtonDblClk(UINT, CPoint p)
{
    Button(1, true, p);
}
// 中键按下，按钮编号 2。
void CRemotePicture::OnMButtonDown(UINT, CPoint p)
{
    Button(2, true, p);
}
// 中键释放。
void CRemotePicture::OnMButtonUp(UINT, CPoint p)
{
    Button(2, false, p);
}
// 处理中键双击对应的再次按下。
void CRemotePicture::OnMButtonDblClk(UINT, CPoint p)
{
    Button(2, true, p);
}
BEGIN_MESSAGE_MAP(CWatchDialog, CDialogEx)
ON_WM_TIMER()
ON_WM_DESTROY()
ON_BN_CLICKED(IDC_BTN_LOCK, &CWatchDialog::OnLock)
ON_BN_CLICKED(IDC_BTN_UNLOCK, &CWatchDialog::OnUnlock)
ON_MESSAGE(WM_SEND_PACK_ACK, &CWatchDialog::OnSendPackAck)
END_MESSAGE_MAP()
// 把监控图像控件绑定到 picture_，由其接收绘制和鼠标消息。
void CWatchDialog::DoDataExchange(CDataExchange *data)
{
    CDialogEx::DoDataExchange(data);
    DDX_Control(data, IDC_WATCH, picture_);
}
// 登记监控窗口并启动 200ms 定时器，用于按完成节奏请求屏幕图像。
BOOL CWatchDialog::OnInitDialog()
{
    CDialogEx::OnInitDialog();
    picture_.owner = this;
    // SS_OWNERDRAW 让自定义控件绘图，SS_NOTIFY 让它产生鼠标通知。
    picture_.ModifyStyle(SS_TYPEMASK, SS_OWNERDRAW | SS_NOTIFY);
    CClientSocket::getInstance()->RegisterWindow(m_hWnd);
    // 定时器约每 200ms 触发 OnTimer，是否发下一帧还由 pending_ 控制。
    SetTimer(1, 200, nullptr);
    return TRUE;
}
// 保持远端图像宽高比，计算在本地图像控件中居中显示的矩形。
CRect CWatchDialog::ImageRect() const
{
    CRect rect;
    picture_.GetClientRect(&rect);
    if (image_.IsNull() || rect.IsRectEmpty())
    {
        return {};
    }
    // 宽度和高度分别计算可用比例，选择较小值以保证整张图像完整显示。
    double scale = (std::min)(double(rect.Width()) / image_.GetWidth(),
                              double(rect.Height()) / image_.GetHeight());
    int width = int(image_.GetWidth() * scale), height = int(image_.GetHeight() * scale);
    return CRect((rect.Width() - width) / 2, (rect.Height() - height) / 2,
                 (rect.Width() + width) / 2, (rect.Height() + height) / 2);
}
// 将本地显示坐标还原为远端主屏坐标，再序列化为命令 5。
void CWatchDialog::Mouse(unsigned button, unsigned action, CPoint point, bool clamp, HWND target)
{
    if (image_.IsNull() || closing_)
    {
        return;
    }
    CRect rect = ImageRect();
    if (rect.IsRectEmpty() || (!clamp && !rect.PtInRect(point)))
    {
        return;
    }
    if (button == 4 && GetTickCount64() - lastMove_ < 30)
    {
        return;
    }
    if (button == 4)
    {
        lastMove_ = GetTickCount64();
    }
    point.x = (std::max)(rect.left, (std::min)(point.x, rect.right - 1));
    point.y = (std::max)(rect.top, (std::min)(point.y, rect.bottom - 1));
    lastPoint_ = point;
    MOUSEEV event;
    event.nButton = static_cast<std::uint16_t>(button);
    event.nAction = static_cast<std::uint16_t>(action);
    // 本地坐标先减去图像左上角，再按远端像素数除以本地显示尺寸进行换算。
    event.ptXY.x = int(std::int64_t(point.x - rect.left) * image_.GetWidth() / rect.Width());
    event.ptXY.y = int(std::int64_t(point.y - rect.top) * image_.GetHeight() / rect.Height());
    CClientController::getInstance()->SendCommandPacket(target ? target : m_hWnd, 5, event.Data());
}
// 上一帧收到 Done 后才提交命令 6，限制同时在途的截图请求。
void CWatchDialog::OnTimer(UINT_PTR timer)
{
    if (timer == 1 && !pending_ && !closing_)
    {
        pending_ = CClientController::getInstance()->SendCommandPacket(m_hWnd, 6) != 0;
    }
    CDialogEx::OnTimer(timer);
}
// 接收图像包并解码绘制，遇到截图错误时停止自动取帧。
LRESULT CWatchDialog::OnSendPackAck(WPARAM, LPARAM data)
{
    std::unique_ptr<NetworkResult> result(reinterpret_cast<NetworkResult *>(data));
    if (!result)
    {
        return 0;
    }
    if (result->kind == NetworkResult::Kind::Error)
    {
        if (result->command == 6)
        {
            pending_ = false;
            // 移除自动截图定时器，停止继续产生新的屏幕请求。
            KillTimer(1);
        }
        SetWindowText((L"远程监控 — " + result->message).c_str());
        return 0;
    }
    if (result->kind == NetworkResult::Kind::Done && result->command == 6)
    {
        pending_ = false;
    }
    if (result->kind == NetworkResult::Kind::Packet && result->command == 6)
    {
        if (FAILED(Bytes2Image(image_, result->packet.strData)))
        {
            // 移除自动截图定时器，停止继续产生新的屏幕请求。
            KillTimer(1);
            SetWindowText(L"远程监控 — 图片解码失败");
        }
        else
        {
            // 标记图像控件需要重绘，随后 MFC 调用 CRemotePicture::OnPaint。
            picture_.Invalidate(FALSE);
            SetWindowText(L"远程监控");
        }
    }
    return 0;
}
// 提交命令 7，请服务端创建锁屏窗口。
void CWatchDialog::OnLock()
{
    CClientController::getInstance()->SendCommandPacket(m_hWnd, 7);
}
// 提交命令 8，请服务端发出解锁事件。
void CWatchDialog::OnUnlock()
{
    CClientController::getInstance()->SendCommandPacket(m_hWnd, 8);
}
// 关闭监控前停止定时器，并补发已按下鼠标按钮的释放请求。
void CWatchDialog::OnCancel()
{
    // 移除自动截图定时器，停止继续产生新的屏幕请求。
    KillTimer(1);
    for (unsigned b = 0; b < 3; ++b)
    {
        if (picture_.pressed & (1u << b))
        {
            Mouse(b, 3, lastPoint_, true, GetParent()->GetSafeHwnd());
        }
    }
    picture_.pressed = 0;
    closing_ = true;
    CDialogEx::OnCancel();
}
// 注销监控窗口、取消其网络请求并释放位图。
void CWatchDialog::OnDestroy()
{
    closing_ = true;
    // 移除自动截图定时器，停止继续产生新的屏幕请求。
    KillTimer(1);
    CClientSocket::getInstance()->CancelWindow(m_hWnd);
    image_.Destroy();
    CDialogEx::OnDestroy();
}
