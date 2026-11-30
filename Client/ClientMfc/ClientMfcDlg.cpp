
// ClientMfcDlg.cpp: 实现文件
//

#include "pch.h"
#include "framework.h"
#include "ClientMfc.h"
#include "ClientMfcDlg.h"
#include "ClientController.h"
#include "ClientSocket.h"
#include <cwchar>
#include "../../Common/WinUtil.h"
#include <memory>
#ifdef _DEBUG
#define new DEBUG_NEW
#endif

// 用于应用程序“关于”菜单项的 CAboutDlg 对话框

class CAboutDlg : public CDialogEx
{
  public:
    CAboutDlg();

// 对话框数据
#ifdef AFX_DESIGN_TIME
    enum
    {
        IDD = IDD_ABOUTBOX
    };
#endif

  protected:
    virtual void DoDataExchange(CDataExchange *pDX); // DDX/DDV 支持

    // 实现
  protected:
    DECLARE_MESSAGE_MAP()
};

CAboutDlg::CAboutDlg() : CDialogEx(IDD_ABOUTBOX)
{
}

void CAboutDlg::DoDataExchange(CDataExchange *pDX)
{
    CDialogEx::DoDataExchange(pDX);
}

BEGIN_MESSAGE_MAP(CAboutDlg, CDialogEx)
END_MESSAGE_MAP()

// CClientMfcDlg 对话框

CClientMfcDlg::CClientMfcDlg(CWnd *pParent /*=nullptr*/) : CDialogEx(IDD_CLIENTMFC_DIALOG, pParent)
{
    m_hIcon = AfxGetApp()->LoadIcon(IDR_MAINFRAME);
}

// 绑定窗口控件与成员，UpdateData(TRUE) 读输入，FALSE 写回控件。
void CClientMfcDlg::DoDataExchange(CDataExchange *pDX)
{
    CDialogEx::DoDataExchange(pDX);
    // 把 IP 控件四段地址与 DWORD 成员关联，UpdateData 时按这个绑定读写。
    DDX_IPAddress(pDX, IDC_IPADDRESS_SERV, address_);
    // 把端口编辑框与 CString 成员关联。
    DDX_Text(pDX, IDC_EDIT_PORT, port_);
    // 把资源中的控件窗口绑定到对应 MFC 控件对象。
    DDX_Control(pDX, IDC_TREE_DIR, tree_);
    // 把资源中的控件窗口绑定到对应 MFC 控件对象。
    DDX_Control(pDX, IDC_LIST_FILE, list_);
}

BEGIN_MESSAGE_MAP(CClientMfcDlg, CDialogEx)
ON_WM_SYSCOMMAND()
ON_WM_PAINT()
ON_WM_QUERYDRAGICON()
ON_BN_CLICKED(IDC_BUTTON1, &CClientMfcDlg::OnBnClickedButton1)
ON_NOTIFY(IPN_FIELDCHANGED, IDC_IPADDRESS_SERV, &CClientMfcDlg::OnIpnFieldchangedIpaddressServ)
ON_MESSAGE(WM_SEND_PACK_ACK, &CClientMfcDlg::OnSendPackAck)
ON_BN_CLICKED(IDC_BTN_FILEINFO, &CClientMfcDlg::OnDrives)
ON_BN_CLICKED(IDC_BTN_START_WATCH, &CClientMfcDlg::OnWatch)
ON_BN_CLICKED(IDC_BTN_CANCEL_DOWNLOAD, &CClientMfcDlg::OnCancelDownload)
ON_NOTIFY(TVN_SELCHANGED, IDC_TREE_DIR, &CClientMfcDlg::OnTreeChanged)
ON_NOTIFY(NM_CLICK, IDC_TREE_DIR, &CClientMfcDlg::OnTreeClick)
ON_NOTIFY(NM_RCLICK, IDC_LIST_FILE, &CClientMfcDlg::OnRightClick)
ON_COMMAND(ID_DOWNLOAD_FILE, &CClientMfcDlg::OnDownloadFile)
ON_COMMAND(ID_DELETE_FILE, &CClientMfcDlg::OnDeleteFile)
ON_COMMAND(ID_RUN_FILE, &CClientMfcDlg::OnRunFile)
ON_WM_DESTROY()
END_MESSAGE_MAP()

// CClientMfcDlg 消息处理程序

// 初始化图标、列表和取消按钮，登记主窗口以接收网络结果。
BOOL CClientMfcDlg::OnInitDialog()
{
    CDialogEx::OnInitDialog();

    // 将“关于...”菜单项添加到系统菜单中。

    // IDM_ABOUTBOX 必须在系统命令范围内。
    ASSERT((IDM_ABOUTBOX & 0xFFF0) == IDM_ABOUTBOX);
    ASSERT(IDM_ABOUTBOX < 0xF000);

    CMenu *pSysMenu = GetSystemMenu(FALSE);
    if (pSysMenu != nullptr)
    {
        BOOL bNameValid;
        CString strAboutMenu;
        bNameValid = strAboutMenu.LoadString(IDS_ABOUTBOX);
        ASSERT(bNameValid);
        if (!strAboutMenu.IsEmpty())
        {
            pSysMenu->AppendMenu(MF_SEPARATOR);
            pSysMenu->AppendMenu(MF_STRING, IDM_ABOUTBOX, strAboutMenu);
        }
    }

    // 设置此对话框的图标。  当应用程序主窗口不是对话框时，框架将自动
    //  执行此操作
    SetIcon(m_hIcon, TRUE);  // 设置大图标
    SetIcon(m_hIcon, FALSE); // 设置小图标

    UpdateData(FALSE);
    CClientSocket::getInstance()->RegisterWindow(GetSafeHwnd());
    cancel_.SubclassDlgItem(IDC_BTN_CANCEL_DOWNLOAD, this);
    cancel_.ShowWindow(SW_HIDE);
    // 给报告模式的列表建立文件名列，InsertItem 的文件名显示在这列。
    list_.InsertColumn(0, L"文件名", LVCFMT_LEFT, 340);
    list_.SetExtendedStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);

    return TRUE; // 除非将焦点设置到控件，否则返回 TRUE
}

// 处理系统菜单中的关于项，其余系统命令交给 MFC 默认处理。
void CClientMfcDlg::OnSysCommand(UINT nID, LPARAM lParam)
{
    if ((nID & 0xFFF0) == IDM_ABOUTBOX)
    {
        CAboutDlg dlgAbout;
        dlgAbout.DoModal();
    }
    else
    {
        CDialogEx::OnSysCommand(nID, lParam);
    }
}

// 如果向对话框添加最小化按钮，则需要下面的代码
//  来绘制该图标。  对于使用文档/视图模型的 MFC 应用程序，
//  这将由框架自动完成。

// 最小化时绘制应用图标，普通状态交给对话框默认绘制。
void CClientMfcDlg::OnPaint()
{
    if (IsIconic())
    {
        CPaintDC dc(this); // 用于绘制的设备上下文

        SendMessage(WM_ICONERASEBKGND, reinterpret_cast<WPARAM>(dc.GetSafeHdc()), 0);

        // 使图标在工作区矩形中居中
        int cxIcon = GetSystemMetrics(SM_CXICON);
        int cyIcon = GetSystemMetrics(SM_CYICON);
        CRect rect;
        GetClientRect(&rect);
        int x = (rect.Width() - cxIcon + 1) / 2;
        int y = (rect.Height() - cyIcon + 1) / 2;

        // 绘制图标
        dc.DrawIcon(x, y, m_hIcon);
    }
    else
    {
        CDialogEx::OnPaint();
    }
}

// 当用户拖动最小化窗口时系统调用此函数取得光标
// 显示。
// 向系统返回拖动最小化窗口时显示的图标。
HCURSOR CClientMfcDlg::OnQueryDragIcon()
{
    return static_cast<HCURSOR>(m_hIcon);
}

// 从界面读取 IP 和端口并校验，通过后更新网络对象的默认地址。
bool CClientMfcDlg::ApplyAddress()
{
    if (!UpdateData(TRUE))
    {
        return false;
    }
    wchar_t *end = nullptr;
    long value = wcstol(port_, &end, 10);
    if (end == port_.GetString() || port_.IsEmpty() || *end || value < 1 || value > 65535 ||
        !address_ || address_ == 0xffffffff)
    {
        MessageBox(L"请输入有效的 IPv4 地址和 1～65535 范围内的端口。", L"连接参数",
                   MB_ICONWARNING);
        return false;
    }
    CClientController::getInstance()->UpdateAddress(address_, int(value));
    return true;
}
// 1981 的 Done/Error 才恢复按钮，避免重复检查挤入请求队列。
// 提交命令 1981 并暂时禁用按钮，收到 Done 或 Error 后恢复。
void CClientMfcDlg::OnBnClickedButton1()
{
    if (connectionRequest_ != 0 || !ApplyAddress())
    {
        return;
    }
    connectionRequest_ = CClientController::getInstance()->SendCommandPacket(m_hWnd, 1981);
    if (connectionRequest_ == 0)
    {
        MessageBox(L"无法提交连接检查请求。", L"连接检查");
        return;
    }
    GetDlgItem(IDC_BUTTON1)->EnableWindow(FALSE);
}
// ==================== 盘符、目录、文件操作 ====================
// 取消过期目录请求、清空旧显示，再提交命令 1 获取服务端盘符。
void CClientMfcDlg::OnDrives()
{
    if (!ApplyAddress())
    {
        return;
    }
    if (drivesRequest_)
    {
        CClientSocket::getInstance()->CancelRequest(drivesRequest_);
    }
    if (directoryRequest_)
    {
        CClientSocket::getInstance()->CancelRequest(directoryRequest_);
    }
    directoryRequest_ = 0;
    directoryParent_ = nullptr;
    loadingTree_ = true;
    tree_.DeleteAllItems();
    loadingTree_ = false;
    list_.DeleteAllItems();
    drivesRequest_ = CClientController::getInstance()->SendCommandPacket(m_hWnd, 1);
    if (!drivesRequest_)
    {
        MessageBox(L"请求队列已满，请稍后重试。", L"文件浏览");
    }
}
// 沿目录树父节点向上拼接远程绝对路径，供目录及文件命令使用。
CString CClientMfcDlg::GetPath(HTREEITEM item) const
{
    CString path;
    while (item)
    {
        path = tree_.GetItemText(item) + L"\\" + path;
        item = tree_.GetParentItem(item);
    }
    return path;
}
// 把当前选中目录路径和列表中的文件名组合成远程文件路径。
CString CClientMfcDlg::SelectedFile() const
{
    int item = list_.GetSelectionMark();
    HTREEITEM parent = tree_.GetSelectedItem();
    if (item < 0 || !parent)
    {
        return {};
    }
    return GetPath(parent) + list_.GetItemText(item, 0);
}
// 提交命令 2，并记录对应树节点与请求号，后续只接受最新结果。
void CClientMfcDlg::LoadDirectory()
{
    if (loadingTree_ || downloadRequest_ || !ApplyAddress())
    {
        return;
    }
    HTREEITEM item = tree_.GetSelectedItem();
    if (!item)
    {
        return;
    }
    if (directoryRequest_)
    {
        CClientSocket::getInstance()->CancelRequest(directoryRequest_);
    }
    loadingTree_ = true;
    while (HTREEITEM child = tree_.GetChildItem(item))
    {
        tree_.DeleteItem(child);
    }
    loadingTree_ = false;
    list_.DeleteAllItems();
    directoryParent_ = item;
    directoryRequest_ = CClientController::getInstance()->SendCommandPacket(
        m_hWnd, 2, ToUtf8(std::wstring(GetPath(item))));
}
// 用户切换选中目录时加载该目录。
void CClientMfcDlg::OnTreeChanged(NMHDR *, LRESULT *result)
{
    *result = 0;
    LoadDirectory();
}
// 再次点击当前目录时刷新，支持删除文件后的重新查询。
void CClientMfcDlg::OnTreeClick(NMHDR *, LRESULT *result)
{
    *result = 0;
    if (downloadRequest_)
    {
        return;
    }
    CPoint point;
    GetCursorPos(&point);
    tree_.ScreenToClient(&point);
    HTREEITEM item = tree_.HitTest(point);
    if (item && item == tree_.GetSelectedItem())
    {
        LoadDirectory();
    }
}
// 选中鼠标所在文件，并弹出下载、删除、打开文件菜单。
void CClientMfcDlg::OnRightClick(NMHDR *, LRESULT *result)
{
    *result = 0;
    if (downloadRequest_)
    {
        return;
    }
    CPoint screen;
    GetCursorPos(&screen);
    CPoint point = screen;
    list_.ScreenToClient(&point);
    int item = list_.HitTest(point);
    if (item < 0)
    {
        return;
    }
    list_.SetItemState(item, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    list_.SetSelectionMark(item);
    // 加载资源中的右键菜单，再由 TrackPopupMenu 在光标处显示。
    CMenu menu;
    if (menu.LoadMenu(IDR_MENU_RCLICK) && menu.GetSubMenu(0))
    {
        menu.GetSubMenu(0)->TrackPopupMenu(TPM_LEFTALIGN | TPM_RIGHTBUTTON, screen.x, screen.y,
                                           this);
    }
}
// 向控制器提交下载，下载期间禁用会改变路径和地址的控件。
void CClientMfcDlg::OnDownloadFile()
{
    CString path = SelectedFile();
    if (path.IsEmpty() || downloadRequest_ || connectionRequest_ || !ApplyAddress())
    {
        return;
    }
    downloadRequest_ = CClientController::getInstance()->DownFile(m_hWnd, path);
    if (!downloadRequest_)
    {
        return;
    }
    for (int id : {IDC_TREE_DIR, IDC_LIST_FILE, IDC_BTN_FILEINFO, IDC_BTN_START_WATCH, IDC_BUTTON1,
                   IDC_EDIT_PORT, IDC_IPADDRESS_SERV})
    {
        GetDlgItem(id)->EnableWindow(FALSE);
    }
    cancel_.ShowWindow(SW_SHOW);
    SetWindowText(L"ClientMfc — 正在下载");
}
// 清除下载编号、隐藏取消按钮，并恢复控件和窗口标题。
void CClientMfcDlg::DownloadFinished()
{
    downloadRequest_ = 0;
    cancel_.ShowWindow(SW_HIDE);
    SetWindowText(L"ClientMfc");
    for (int id : {IDC_TREE_DIR, IDC_LIST_FILE, IDC_BTN_FILEINFO, IDC_BTN_START_WATCH, IDC_BUTTON1,
                   IDC_EDIT_PORT, IDC_IPADDRESS_SERV})
    {
        GetDlgItem(id)->EnableWindow(TRUE);
    }
}
// 请求网络层取消该次下载，同时恢复界面。
void CClientMfcDlg::OnCancelDownload()
{
    if (downloadRequest_)
    {
        CClientSocket::getInstance()->CancelRequest(downloadRequest_);
    }
    DownloadFinished();
}
// 确认选中文件后提交命令 9，服务端成功结束后刷新目录。
void CClientMfcDlg::OnDeleteFile()
{
    CString path = SelectedFile();
    if (path.IsEmpty() || !ApplyAddress())
    {
        return;
    }
    if (MessageBox(L"确定删除远程文件？\n" + path, L"删除文件", MB_YESNO | MB_ICONQUESTION) !=
        IDYES)
    {
        return;
    }
    CClientController::getInstance()->SendCommandPacket(m_hWnd, 9, ToUtf8(std::wstring(path)));
}
// 提交命令 3，请服务端使用系统默认打开方式打开远程文件。
void CClientMfcDlg::OnRunFile()
{
    CString path = SelectedFile();
    if (!path.IsEmpty() && ApplyAddress())
    {
        CClientController::getInstance()->SendCommandPacket(m_hWnd, 3, ToUtf8(std::wstring(path)));
    }
}
// 读取当前地址后打开监控窗口，下载期间暂不打开。
void CClientMfcDlg::OnWatch()
{
    if (!downloadRequest_ && ApplyAddress())
    {
        CClientController::getInstance()->StartWatchScreen();
    }
}
// 所有结果都回到 UI 线程：先匹配请求号，再按 Packet/Progress/Done/Error 分发。
// 在 UI 线程匹配请求号，再按数据包、进度、完成或错误更新界面。
LRESULT CClientMfcDlg::OnSendPackAck(WPARAM, LPARAM data)
{
    // 接管 Notify 通过 LPARAM 交出的结果对象，函数结束时自动 delete。
    std::unique_ptr<NetworkResult> result(reinterpret_cast<NetworkResult *>(data));
    if (!result)
    {
        return 0;
    }
    if (result->command == 1981 && result->id != connectionRequest_)
    {
        return 0;
    }
    if (result->command == 1 && result->id != drivesRequest_)
    {
        return 0;
    }
    if (result->command == 2 && result->id != directoryRequest_)
    {
        return 0;
    }
    if (result->command == 4 && result->id != downloadRequest_)
    {
        return 0;
    }
    if (result->kind == NetworkResult::Kind::Error)
    {
        if (result->command == 1981)
        {
            connectionRequest_ = 0;
            GetDlgItem(IDC_BUTTON1)->EnableWindow(TRUE);
        }
        if (result->command == 4)
        {
            DownloadFinished();
        }
        if (result->command == 1)
        {
            drivesRequest_ = 0;
        }
        if (result->command == 2)
        {
            directoryRequest_ = 0;
        }
        MessageBox(result->message.c_str(), L"操作失败", MB_ICONERROR);
        return 0;
    }
    // 进度结果携带总长度和已写入长度，交给窗口标题显示。
    if (result->kind == NetworkResult::Kind::Progress)
    {
        CString title;
        title.Format(L"正在下载：%llu / %llu 字节", result->completed, result->total);
        SetWindowText(title);
        return 0;
    }
    // Done 表示整个响应已结束，可以恢复按钮或允许请求下一帧。
    if (result->kind == NetworkResult::Kind::Done)
    {
        switch (result->command)
        {
        case 1:
            drivesRequest_ = 0;
            break;
        case 2:
            directoryRequest_ = 0;
            tree_.Expand(directoryParent_, TVE_EXPAND);
            break;
        case 3:
            MessageBox(L"远程文件已打开。", L"操作完成");
            break;
        case 4:
            DownloadFinished();
            MessageBox(L"文件下载完成。", L"操作完成");
            break;
        case 9:
            LoadDirectory();
            break;
        case 1981:
            connectionRequest_ = 0;
            GetDlgItem(IDC_BUTTON1)->EnableWindow(TRUE);
            MessageBox(L"连接正常。", L"连接检查");
            break;
        }
        return 0;
    }
    try
    {
        if (result->command == 1)
        {
            loadingTree_ = true;
            tree_.DeleteAllItems();
            for (char drive : result->packet.strData)
            {
                if (drive >= 'A' && drive <= 'Z')
                {
                    CString name;
                    name.Format(L"%c:", wchar_t(drive));
                    // InsertItem 创建目录树节点，插入空子节点可让目录先显示展开按钮。
                    HTREEITEM item = tree_.InsertItem(name);
                    tree_.InsertItem(L"", item);
                }
            }
            loadingTree_ = false;
        }
        else if (result->command == 2)
        {
            // 目录项首字节是目录标记，剩余内容是 UTF-8 文件名。
            auto &payload = result->packet.strData;
            if (payload.size() < 2 || (payload[0] != 0 && payload[0] != 1))
            {
                throw std::invalid_argument("directory entry");
            }
            auto name = FromUtf8(payload.substr(1));
            if (payload[0])
            {
                // InsertItem 创建目录树节点，插入空子节点可让目录先显示展开按钮。
                HTREEITEM item = tree_.InsertItem(name.c_str(), directoryParent_);
                tree_.InsertItem(L"", item);
            }
            else
            {
                list_.InsertItem(list_.GetItemCount(), name.c_str());
            }
        }
    }
    catch (...)
    {
        loadingTree_ = false;
        MessageBox(L"目录响应无效。", L"协议错误", MB_ICONERROR);
    }
    return 0;
}
// 关闭主窗口前取消下载，再交给 MFC 结束对话框。
void CClientMfcDlg::OnCancel()
{
    if (downloadRequest_)
    {
        OnCancelDownload();
    }
    CDialogEx::OnCancel();
}
// 主窗口销毁前注销网络登记，阻止旧结果继续送达。
void CClientMfcDlg::OnDestroy()
{
    CClientSocket::getInstance()->CancelWindow(m_hWnd);
    CDialogEx::OnDestroy();
}

// 处理 IP 控件字段变更通知，实际校验在提交请求时执行。
void CClientMfcDlg::OnIpnFieldchangedIpaddressServ(NMHDR *, LRESULT *result)
{
    *result = 0;
}
