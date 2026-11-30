#pragma once

#include "ClientMfcDlg.h"

#include <cstdint>
#include <string>

class CClientController
{
  public:
    static CClientController *getInstance();

    void InitController();
    INT_PTR Invoke(CWnd *&mainWindow);
    void UpdateAddress(DWORD ip, int port);
    std::uint64_t SendCommandPacket(HWND target, WORD command, const std::string &payload = {});

    std::uint64_t DownFile(HWND window, const CString &remote);
    void StartWatchScreen();

  private:
    CClientController() = default;
    CClientMfcDlg mainDialog_;
};
