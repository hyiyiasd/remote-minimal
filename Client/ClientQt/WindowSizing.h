#pragma once
#include <QtGlobal>
#include <windows.h>

// Keep native maximize/restore while blocking interactive border resizing.
inline bool SuppressWindowResize(void* message, qintptr* result)
{
    const auto* event = static_cast<MSG*>(message);
    if (event->message == WM_NCHITTEST)
    {
        const auto hit = DefWindowProcW(event->hwnd, event->message, event->wParam, event->lParam);
        if (hit >= HTLEFT && hit <= HTBOTTOMRIGHT)
        {
            *result = HTBORDER;
            return true;
        }
    }
    if (event->message == WM_SYSCOMMAND && (event->wParam & 0xfff0) == SC_SIZE)
    {
        *result = 0;
        return true;
    }
    return false;
}
