#pragma once
#include <windows.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>
#include <functional>
#include <string>
#include <vector>

namespace WatchMedia
{
class Runtime
{
public:
    Runtime();
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

private:
    bool started_ = false;
};

// Each instance stays on its own COM-initialized media thread.
class H264Codec
{
public:
    using Output = std::function<void(IMFSample*)>;
    void Open(bool encode, unsigned width, unsigned height, unsigned fps, unsigned bitrate = 0);
    bool SetBitrate(unsigned bitrate);
    void Push(const void* data, DWORD size, LONGLONG time, const Output& output);
    std::vector<unsigned char> DecodePixels(IMFSample* sample) const;

private:
    void SetDecoderOutput();
    void Drain(const Output& output);
    Microsoft::WRL::ComPtr<IMFTransform> transform_;
    bool encode_ = false;
    unsigned width_ = 0, height_ = 0;
    unsigned bitrate_ = 0;
    LONGLONG duration_ = 0;
    unsigned codedWidth_ = 0, codedHeight_ = 0, stride_ = 0;
    unsigned cropX_ = 0, cropY_ = 0;
};

std::string SampleBytes(IMFSample* sample);
void Check(HRESULT result);
} // namespace WatchMedia
