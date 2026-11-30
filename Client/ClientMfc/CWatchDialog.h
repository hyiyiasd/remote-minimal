#pragma once
#include <afxdialogex.h>
#include "resource.h"
#include "ClientSocket.h"
#include <atlimage.h>
class CWatchDialog;
class CRemotePicture : public CStatic
{
  public:
    CWatchDialog *owner = nullptr;
    unsigned pressed = 0;
    DECLARE_MESSAGE_MAP()
    afx_msg void OnPaint();
    afx_msg void OnMouseMove(UINT, CPoint);
    afx_msg void OnLButtonDown(UINT, CPoint);
    afx_msg void OnLButtonUp(UINT, CPoint);
    afx_msg void OnLButtonDblClk(UINT, CPoint);
    afx_msg void OnRButtonDown(UINT, CPoint);
    afx_msg void OnRButtonUp(UINT, CPoint);
    afx_msg void OnRButtonDblClk(UINT, CPoint);
    afx_msg void OnMButtonDown(UINT, CPoint);
    afx_msg void OnMButtonUp(UINT, CPoint);
    afx_msg void OnMButtonDblClk(UINT, CPoint);
    void Button(unsigned button, bool down, CPoint);
};
class CWatchDialog : public CDialogEx
{
    friend class CRemotePicture;
    CRemotePicture picture_;
    CImage image_;
    bool pending_ = false, closing_ = false;
    ULONGLONG lastMove_ = 0;
    CPoint lastPoint_{};
    CRect ImageRect() const;

  public:
    explicit CWatchDialog(CWnd *parent = nullptr) : CDialogEx(IDD_DLG_WATCH, parent)
    {
    }
    void Mouse(unsigned button, unsigned action, CPoint, bool clamp = false, HWND target = nullptr);

  protected:
    BOOL OnInitDialog() override;
    void DoDataExchange(CDataExchange *) override;
    void OnOK() override
    {
    }
    void OnCancel() override;
    DECLARE_MESSAGE_MAP()
    afx_msg void OnTimer(UINT_PTR);
    afx_msg void OnLock();
    afx_msg void OnUnlock();
    afx_msg void OnDestroy();
    afx_msg LRESULT OnSendPackAck(WPARAM, LPARAM);
};
