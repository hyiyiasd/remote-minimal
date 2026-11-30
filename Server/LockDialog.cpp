#include "Command.h"
#include "LockDialog.h"

// 将类对象绑定到 Server.rc 中的锁屏窗口资源。
CLockDialog::CLockDialog(CWnd *parent) : CDialog(IDD_DIALOG_INFO, parent)
{
}