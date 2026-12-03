#include "H264Codec.h"
#include "WatchProtocol.h"
#include <mfapi.h>
#include <mferror.h>
#include <wmcodecdsp.h>
#include <codecapi.h>
#include <algorithm>
#include <cstring>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "wmcodecdspuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "strmiids.lib")

using Microsoft::WRL::ComPtr;

namespace WatchMedia
{
void Check(HRESULT result)
{
    if (FAILED(result))
        throw result;
}

Runtime::Runtime()
{
    Check(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    const HRESULT status = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(status))
    {
        CoUninitialize();
        Check(status);
    }
    started_ = true;
}

Runtime::~Runtime()
{
    if (started_)
    {
        MFShutdown();
        CoUninitialize();
    }
}

namespace
{
ComPtr<IMFMediaType> VideoType(const GUID& subtype, unsigned width, unsigned height, unsigned fps)
{
    ComPtr<IMFMediaType> type;
    Check(MFCreateMediaType(&type));
    Check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    Check(type->SetGUID(MF_MT_SUBTYPE, subtype));
    Check(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, width, height));
    Check(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, fps, 1));
    Check(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
    Check(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
    return type;
}

bool SetCodecProperty(IMFTransform* transform, const GUID& key, ULONG value, VARTYPE type)
{
    ComPtr<ICodecAPI> api;
    if (FAILED(transform->QueryInterface(IID_ICodecAPI, reinterpret_cast<void**>(api.GetAddressOf()))))
        return false;
    VARIANT property{};
    property.vt = type;
    if (type == VT_BOOL)
        property.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    else
        property.ulVal = value;
    return SUCCEEDED(api->SetValue(&key, &property));
}

ComPtr<IMFSample> NewSample(DWORD size, DWORD alignment = 0)
{
    ComPtr<IMFSample> sample;
    ComPtr<IMFMediaBuffer> buffer;
    Check(MFCreateSample(&sample));
    Check(MFCreateAlignedMemoryBuffer(size ? size : 1, alignment ? alignment - 1 : 0, &buffer));
    Check(sample->AddBuffer(buffer.Get()));
    return sample;
}

struct BufferLock
{
    explicit BufferLock(IMFMediaBuffer* value) : buffer(value)
    {
        Check(buffer->Lock(&data, nullptr, &length));
    }
    ~BufferLock() { buffer->Unlock(); }

    IMFMediaBuffer* buffer;
    BYTE* data = nullptr;
    DWORD length = 0;
};

unsigned char Clamp(int value)
{
    return static_cast<unsigned char>(std::clamp(value, 0, 255));
}
} // namespace

void H264Codec::Open(bool encode, unsigned width, unsigned height, unsigned fps, unsigned bitrate)
{
    transform_.Reset();
    width_ = width;
    height_ = height;
    duration_ = WatchWire::FrameDuration(fps);
    encode_ = encode;
    bitrate_ = bitrate;
    const auto& clsid = encode ? CLSID_CMSH264EncoderMFT : CLSID_CMSH264DecoderMFT;
    Check(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&transform_)));
    SetCodecProperty(transform_.Get(), CODECAPI_AVLowLatencyMode, 1, VT_BOOL);
    auto h264 = VideoType(MFVideoFormat_H264, width, height, fps);
    if (encode)
    {
        Check(h264->SetUINT32(MF_MT_AVG_BITRATE, bitrate));
        Check(h264->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Base));
        SetCodecProperty(transform_.Get(), CODECAPI_AVEncMPVGOPSize, fps * 2, VT_UI4);
        SetCodecProperty(transform_.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 0, VT_UI4);
        SetCodecProperty(transform_.Get(), CODECAPI_AVEncCommonQualityVsSpeed, 20, VT_UI4);
        SetCodecProperty(transform_.Get(), CODECAPI_AVEncCommonRateControlMode,
                         eAVEncCommonRateControlMode_PeakConstrainedVBR, VT_UI4);
        SetCodecProperty(transform_.Get(), CODECAPI_AVEncCommonMeanBitRate, bitrate, VT_UI4);
        SetCodecProperty(transform_.Get(), CODECAPI_AVEncCommonMaxBitRate, bitrate + bitrate / 4, VT_UI4);
        Check(transform_->SetOutputType(0, h264.Get(), 0));
        auto nv12 = VideoType(MFVideoFormat_NV12, width, height, fps);
        Check(nv12->SetUINT32(MF_MT_DEFAULT_STRIDE, width));
        Check(transform_->SetInputType(0, nv12.Get(), 0));
    }
    else
    {
        ComPtr<IMFAttributes> attributes;
        if (SUCCEEDED(transform_->GetAttributes(&attributes)))
        {
            attributes->SetUINT32(CODECAPI_AVLowLatencyMode, TRUE);
            attributes->SetUINT32(CODECAPI_AVDecNumWorkerThreads, 1);
        }
        Check(transform_->SetInputType(0, h264.Get(), 0));
        SetDecoderOutput();
    }
    Check(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0));
    Check(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
}

bool H264Codec::SetBitrate(unsigned bitrate)
{
    if (!encode_ || !transform_ || !bitrate)
        return false;
    const auto peak = bitrate + bitrate / 4;
    auto setMean = [&] {
        return SetCodecProperty(transform_.Get(), CODECAPI_AVEncCommonMeanBitRate, bitrate, VT_UI4);
    };
    auto setPeak = [&] {
        return SetCodecProperty(transform_.Get(), CODECAPI_AVEncCommonMaxBitRate, peak, VT_UI4);
    };
    // Keep the two attributes consistent for implementations that validate each write.
    const bool applied = bitrate < bitrate_ ? setMean() && setPeak() : setPeak() && setMean();
    if (applied)
        bitrate_ = bitrate;
    return applied;
}

void H264Codec::SetDecoderOutput()
{
    for (DWORD index = 0;; ++index)
    {
        ComPtr<IMFMediaType> type;
        Check(transform_->GetOutputAvailableType(0, index, &type));
        GUID format{};
        UINT32 width = 0, height = 0;
        if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &format)) || format != MFVideoFormat_NV12 ||
            FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height)) ||
            width < width_ || width > ((width_ + 15) & ~15u) ||
            height < height_ || height > ((height_ + 15) & ~15u) || (width & 1) || (height & 1))
            continue;

        // H.264 may pad coded dimensions to a macroblock boundary. The display aperture
        // describes which pixels belong to the original capture.
        unsigned x = 0, y = 0;
        if (width != width_ || height != height_)
        {
            MFVideoArea aperture{};
            if (FAILED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE,
                                     reinterpret_cast<UINT8*>(&aperture), sizeof(aperture), nullptr)) ||
                aperture.Area.cx != LONG(width_) || aperture.Area.cy != LONG(height_) ||
                aperture.OffsetX.value < 0 || aperture.OffsetY.value < 0 ||
                aperture.OffsetX.fract || aperture.OffsetY.fract)
                continue;
            x = static_cast<unsigned>(aperture.OffsetX.value);
            y = static_cast<unsigned>(aperture.OffsetY.value);
            if ((x & 1) || (y & 1) || x + width_ > width || y + height_ > height)
                continue;
        }
        if (FAILED(transform_->SetOutputType(0, type.Get(), 0)))
            continue;
        codedWidth_ = width;
        codedHeight_ = height;
        cropX_ = x;
        cropY_ = y;
        if (FAILED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride_)))
            stride_ = width;
        return;
    }
}

void H264Codec::Push(const void* data, DWORD size, LONGLONG time, const Output& output)
{
    auto sample = NewSample(size);
    ComPtr<IMFMediaBuffer> buffer;
    Check(sample->GetBufferByIndex(0, &buffer));
    {
        BufferLock lock(buffer.Get());
        std::memcpy(lock.data, data, size);
    }
    Check(buffer->SetCurrentLength(size));
    Check(sample->SetSampleTime(time));
    Check(sample->SetSampleDuration(duration_));
    auto status = transform_->ProcessInput(0, sample.Get(), 0);
    if (status == MF_E_NOTACCEPTING)
    {
        Drain(output);
        status = transform_->ProcessInput(0, sample.Get(), 0);
    }
    Check(status);
    Drain(output);
}

void H264Codec::Drain(const Output& output)
{
    for (;;)
    {
        MFT_OUTPUT_STREAM_INFO info{};
        Check(transform_->GetOutputStreamInfo(0, &info));
        ComPtr<IMFSample> sample;
        if (!(info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)))
            sample = NewSample(info.cbSize, info.cbAlignment);
        MFT_OUTPUT_DATA_BUFFER result{};
        result.pSample = sample.Get();
        DWORD flags = 0;
        const auto status = transform_->ProcessOutput(0, 1, &result, &flags);
        if (result.pEvents)
            result.pEvents->Release();
        if (result.pSample != sample.Get())
            sample.Attach(result.pSample);
        if (status == MF_E_TRANSFORM_NEED_MORE_INPUT)
            return;
        if (status == MF_E_TRANSFORM_STREAM_CHANGE && !encode_)
        {
            SetDecoderOutput();
            continue;
        }
        Check(status);
        if (sample)
            output(sample.Get());
    }
}

std::string SampleBytes(IMFSample* sample)
{
    ComPtr<IMFMediaBuffer> buffer;
    Check(sample->ConvertToContiguousBuffer(&buffer));
    BufferLock lock(buffer.Get());
    return std::string(reinterpret_cast<const char*>(lock.data), lock.length);
}

std::vector<unsigned char> H264Codec::DecodePixels(IMFSample* sample) const
{
    const auto width = width_, height = height_;
    auto stride = stride_;
    ComPtr<IMFMediaBuffer> buffer;
    Check(sample->ConvertToContiguousBuffer(&buffer));
    ComPtr<IMF2DBuffer> surface;
    if (SUCCEEDED(buffer.As(&surface)))
    {
        DWORD length = 0;
        Check(surface->GetContiguousLength(&length));
        if (length != codedWidth_ * codedHeight_ * 3 / 2)
            throw E_UNEXPECTED;
        ComPtr<IMFMediaBuffer> contiguous;
        Check(MFCreateMemoryBuffer(length, &contiguous));
        {
            BufferLock destination(contiguous.Get());
            Check(surface->ContiguousCopyTo(destination.data, length));
        }
        Check(contiguous->SetCurrentLength(length));
        buffer = std::move(contiguous);
        stride = codedWidth_;
    }
    BufferLock lock(buffer.Get());
    if (stride < codedWidth_ || stride > 8192 || lock.length < stride * codedHeight_ * 3 / 2)
        throw E_UNEXPECTED;
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * height * 4);
    const BYTE* uv = lock.data + stride * codedHeight_;
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const auto srcX = x + cropX_, srcY = y + cropY_;
            const int luma = (lock.data[srcY * stride + srcX] - 16) * 298;
            const int u = uv[(srcY / 2) * stride + (srcX & ~1u)] - 128;
            const int v = uv[(srcY / 2) * stride + (srcX | 1u)] - 128;
            auto* pixel = &pixels[(static_cast<std::size_t>(y) * width + x) * 4];
            pixel[0] = Clamp((luma + 516 * u + 128) >> 8);
            pixel[1] = Clamp((luma - 100 * u - 208 * v + 128) >> 8);
            pixel[2] = Clamp((luma + 409 * v + 128) >> 8);
            pixel[3] = 255;
        }
    }
    return pixels;
}
} // namespace WatchMedia
