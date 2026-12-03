#include "DesktopCapture.h"
#include "../Common/H264Codec.h"
#include <algorithm>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;

DesktopCapture::DesktopCapture(std::uint32_t epoch, unsigned resolutionHeight)
{
    const auto width = static_cast<unsigned>(GetSystemMetrics(SM_CXSCREEN));
    const auto height = static_cast<unsigned>(GetSystemMetrics(SM_CYSCREEN));
    if (width < 48 || height < 48 || width > 32768 || height > 32768)
        throw E_INVALIDARG;

    const auto resolutionWidth = resolutionHeight * 16 / 9;
    const double scale = (std::min)({1.0, double(resolutionWidth) / width,
                                   double(resolutionHeight) / height});
    display_ = {epoch, width, height, (std::max)(48u, unsigned(width * scale) & ~1u),
                (std::max)(48u, unsigned(height * scale) & ~1u)};
    nv12_.resize(display_.width * display_.height * 3 / 2);
    const bool dxgi = OpenDxgi();
    sourceColumns_.resize(display_.width);
    sourceRows_.resize(display_.height);
    // Geometry is fixed until this capture object is recreated. Avoid per-pixel division in Read.
    const auto srcWidth = dxgi ? width : display_.width;
    const auto srcHeight = dxgi ? height : display_.height;
    for (unsigned x = 0; x < display_.width; ++x)
        sourceColumns_[x] = (x * srcWidth / display_.width) * 4;
    for (unsigned y = 0; y < display_.height; ++y)
        sourceRows_[y] = y * srcHeight / display_.height;
    if (!dxgi)
        OpenGdi();
}

DesktopCapture::~DesktopCapture()
{
    if (original_)
        SelectObject(memory_, original_);
    if (bitmap_)
        DeleteObject(bitmap_);
    if (memory_)
        DeleteDC(memory_);
}

bool DesktopCapture::OpenDxgi()
{
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        return false;
    for (UINT a = 0;; ++a)
    {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(a, &adapter)))
            return false;
        for (UINT o = 0;; ++o)
        {
            ComPtr<IDXGIOutput> output;
            if (FAILED(adapter->EnumOutputs(o, &output)))
                break;
            DXGI_OUTPUT_DESC desc{};
            if (FAILED(output->GetDesc(&desc)) || !desc.AttachedToDesktop ||
                desc.DesktopCoordinates.left || desc.DesktopCoordinates.top)
                continue;
            if (desc.Rotation != DXGI_MODE_ROTATION_IDENTITY ||
                desc.DesktopCoordinates.right != LONG(display_.desktopWidth) ||
                desc.DesktopCoordinates.bottom != LONG(display_.desktopHeight))
                return false;

            ComPtr<IDXGIOutput1> output1;
            ComPtr<ID3D11Device> device;
            if (FAILED(output.As(&output1)) ||
                FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                         D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                         D3D11_SDK_VERSION, &device, nullptr, &context_)) ||
                FAILED(output1->DuplicateOutput(device.Get(), &duplication_)))
                return false;

            D3D11_TEXTURE2D_DESC texture{};
            texture.Width = display_.desktopWidth;
            texture.Height = display_.desktopHeight;
            texture.MipLevels = texture.ArraySize = texture.SampleDesc.Count = 1;
            texture.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            texture.Usage = D3D11_USAGE_STAGING;
            texture.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&texture, nullptr, &staging_)))
            {
                duplication_.Reset();
                return false;
            }
            return true;
        }
    }
}

void DesktopCapture::OpenGdi()
{
    HDC memory = CreateCompatibleDC(nullptr);
    if (!memory)
        throw E_FAIL;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = LONG(display_.width);
    info.bmiHeader.biHeight = -LONG(display_.height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    HBITMAP bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &dib_, nullptr, 0);
    const auto original = bitmap ? SelectObject(memory, bitmap) : nullptr;
    if (!original || original == HGDI_ERROR)
    {
        if (bitmap)
            DeleteObject(bitmap);
        DeleteDC(memory);
        throw E_FAIL;
    }
    memory_ = memory;
    bitmap_ = bitmap;
    original_ = original;
    SetStretchBltMode(memory_, COLORONCOLOR);
}

bool DesktopCapture::Read()
{
    if (display_.desktopWidth != unsigned(GetSystemMetrics(SM_CXSCREEN)) ||
        display_.desktopHeight != unsigned(GetSystemMetrics(SM_CYSCREEN)))
        throw DXGI_ERROR_ACCESS_LOST;

    if (!duplication_)
    {
        HDC screen = GetDC(nullptr);
        if (!screen)
            throw E_FAIL;
        const bool ok = StretchBlt(memory_, 0, 0, display_.width, display_.height, screen, 0, 0,
                                   display_.desktopWidth, display_.desktopHeight, SRCCOPY | CAPTUREBLT);
        GdiFlush();
        ReleaseDC(nullptr, screen);
        if (!ok)
            throw E_FAIL;
        Convert(static_cast<const unsigned char*>(dib_), display_.width * 4);
        return true;
    }

    DXGI_OUTDUPL_FRAME_INFO info{};
    ComPtr<IDXGIResource> resource;
    const auto status = duplication_->AcquireNextFrame(2, &info, &resource);
    if (status == DXGI_ERROR_WAIT_TIMEOUT)
        return ready_;
    WatchMedia::Check(status);
    struct ReleaseFrame
    {
        IDXGIOutputDuplication* duplication;
        ~ReleaseFrame() { duplication->ReleaseFrame(); }
    } release{duplication_.Get()};
    if (ready_ && !info.LastPresentTime.QuadPart)
        return true;

    ComPtr<ID3D11Texture2D> texture;
    WatchMedia::Check(resource.As(&texture));
    context_->CopyResource(staging_.Get(), texture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    WatchMedia::Check(context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped));
    Convert(static_cast<const unsigned char*>(mapped.pData), mapped.RowPitch);
    context_->Unmap(staging_.Get(), 0);
    ready_ = true;
    return true;
}

void DesktopCapture::Convert(const unsigned char* bgra, unsigned pitch)
{
    const auto outWidth = display_.width, outHeight = display_.height;
    auto* yPlane = nv12_.data();
    auto* uvPlane = yPlane + outWidth * outHeight;
    for (unsigned y = 0; y < outHeight; y += 2)
    {
        const unsigned char* rows[] = {bgra + sourceRows_[y] * pitch,
                                       bgra + sourceRows_[y + 1] * pitch};
        for (unsigned x = 0; x < outWidth; x += 2)
        {
            int red = 0, green = 0, blue = 0;
            for (unsigned dy = 0; dy < 2; ++dy)
            {
                const auto* row = rows[dy];
                for (unsigned dx = 0; dx < 2; ++dx)
                {
                    const auto* p = row + sourceColumns_[x + dx];
                    yPlane[(y + dy) * outWidth + x + dx] =
                        static_cast<unsigned char>((66 * p[2] + 129 * p[1] + 25 * p[0] + 128) / 256 + 16);
                    blue += p[0];
                    green += p[1];
                    red += p[2];
                }
            }
            const auto uv = (y / 2) * outWidth + x;
            uvPlane[uv] = static_cast<unsigned char>((-38 * red - 74 * green + 112 * blue + 512 + 131072) / 1024);
            uvPlane[uv + 1] = static_cast<unsigned char>((112 * red - 94 * green - 18 * blue + 512 + 131072) / 1024);
        }
    }
}
