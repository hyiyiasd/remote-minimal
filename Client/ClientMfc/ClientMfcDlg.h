#pragma once
#include <afxdialogex.h>
#include "resource.h"
#include "ClientSocket.h"

class CClientMfcDlg : public CDialogEx
{
  public:
    CClientMfcDlg(CWnd *parent = nullptr);
    enum
    {
        IDD = IDD_CLIENTMFC_DIALOG
    };

  protected:
    void DoDataExchange(CDataExchange *) override;
    BOOL OnInitDialog() override;
    void OnCancel() override;
    void OnOK() override
    {
    }
    DECLARE_MESSAGE_MAP()
    afx_msg void OnSysCommand(UINT nID, LPARAM lParam);
    afx_msg void OnIpnFieldchangedIpaddressServ(NMHDR *, LRESULT *);
    afx_msg void OnPaint();
    afx_msg HCURSOR OnQueryDragIcon();
    afx_msg void OnBnClickedButton1();
    afx_msg void OnDrives();
    afx_msg void OnTreeChanged(NMHDR *, LRESULT *);
    afx_msg void OnTreeClick(NMHDR *, LRESULT *);
    afx_msg void OnRightClick(NMHDR *, LRESULT *);
    afx_msg void OnDownloadFile();
    afx_msg void OnDeleteFile();
    afx_msg void OnRunFile();
    afx_msg void OnWatch();
    afx_msg void OnCancelDownload();
    afx_msg void OnDestroy();
    afx_msg LRESULT OnSendPackAck(WPARAM, LPARAM);

  private:
    HICON m_hIcon = nullptr;
    DWORD address_ = 0x7f000001;
    CString port_ = L"9527";
    CTreeCtrl tree_;
    CListCtrl list_;

    CButton cancel_;
    std::uint64_t connectionRequest_ = 0;
    std::uint64_t drivesRequest_ = 0, directoryRequest_ = 0, downloadRequest_ = 0;
    HTREEITEM directoryParent_ = nullptr;
    bool loadingTree_ = false;
    bool ApplyAddress();
    CString GetPath(HTREEITEM) const;
    CString SelectedFile() const;
    void LoadDirectory();
    void DownloadFinished();
};
