#pragma once
#include <afxdialogex.h>

// 仅管理锁屏对话框。窗口线程的创建、消息循环和恢复逻辑集中在 CCommand。
class CLockDialog : public CDialog
{
  public:
    explicit CLockDialog(CWnd *parent = nullptr);
};