#pragma once
#include "../Common/WatchProtocol.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <vector>

class DesktopCapture
{
public:
    DesktopCapture(std::uint32_t epoch, unsigned resolutionHeight);
    ~DesktopCapture();
    DesktopCapture(const DesktopCapture&) = delete;
    DesktopCapture& operator=(const DesktopCapture&) = delete;

    const WatchWire::Display& Display() const { return display_; }
    // False means DXGI is still waiting for its first desktop update.
    bool Read();
    const std::vector<unsigned char>& Pixels() const { return nv12_; }

private:
    bool OpenDxgi();
    void OpenGdi();
    void Convert(const unsigned char* bgra, unsigned pitch);

    WatchWire::Display display_{};
    std::vector<unsigned char> nv12_;
    std::vector<unsigned> sourceColumns_, sourceRows_;
    bool ready_ = false;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> duplication_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
    HDC memory_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ original_ = nullptr;
    void* dib_ = nullptr;
};
