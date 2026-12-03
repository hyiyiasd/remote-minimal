#pragma once
#include "Packet.h"
#include <array>

namespace WatchWire
{
enum Command : std::uint16_t
{
    OpenControl = 100,
    ControlReady,
    AttachVideo,
    Input,
    InputAck,
    Ping,
    Pong,
    VideoConfig,
    VideoFrame,
    Stop,
    Failure,
    SetFrameRate,
    FrameRateAck,
    Shutdown,
    Restart,
    SetStreamOptions,
    StreamOptionsAck,
    VideoFeedback,
    VideoFeedbackAck,
    Wheel,
    AuthorizedRequest,
    CheckPairing
};

constexpr std::uint32_t PairingRejected = 1326; // ERROR_LOGON_FAILURE, distinct from file permissions.
constexpr bool IsFileCommand(std::uint16_t command)
{
    return command == 1 || command == 2 || command == 3 || command == 4 || command == 9;
}

inline CPacket AuthorizeFile(const CPacket& request, const std::string& token)
{
    if (!IsFileCommand(request.sCmd) || token.size() != 16 || request.strData.size() > 65518)
        throw std::invalid_argument("invalid authorized file request");
    std::string data = token;
    Protocol::Put16(data, request.sCmd);
    data += request.strData;
    return CPacket(AuthorizedRequest, data);
}

constexpr std::size_t TokenSize = 16;
constexpr std::size_t MaxFrameBytes = 4 * 1024 * 1024;
constexpr std::size_t MaxClientPayload = 64;
inline constexpr std::array<unsigned, 4> FrameRates{30, 60, 90, 120};
constexpr unsigned Fps = FrameRates.front();
constexpr unsigned ShutdownDelaySeconds = 30;
inline constexpr std::array<unsigned, 3> VideoHeights{720, 1080, 1440};
constexpr unsigned MaxWidth = 2560;
constexpr unsigned MaxHeight = 1440;
constexpr unsigned MaxBitrateMbps = 50;
constexpr bool ValidFrameRate(unsigned fps)
{
    for (const auto rate : FrameRates)
        if (rate == fps)
            return true;
    return false;
}

constexpr std::int64_t FrameDuration(unsigned fps) { return 10000000 / fps; }

constexpr bool ValidVideoHeight(unsigned height)
{
    for (const auto choice : VideoHeights)
        if (choice == height)
            return true;
    return false;
}

// At 2560×1440, 90/120 fps exceed the decoder's H.264 Level 5.1 processing limit.
constexpr unsigned MaxFrameRate(unsigned height) { return height == 1440 ? 60 : 120; }

struct StreamOptions
{
    std::uint16_t height = 720;
    std::uint8_t fps = Fps;
    std::uint8_t mbps = 0; // Zero selects a target from the resolution and frame rate.

    bool operator==(const StreamOptions& other) const
    {
        return height == other.height && fps == other.fps && mbps == other.mbps;
    }
    bool operator!=(const StreamOptions& other) const { return !(*this == other); }

    bool Valid() const
    {
        return ValidVideoHeight(height) && ValidFrameRate(fps) && fps <= MaxFrameRate(height) &&
               mbps <= MaxBitrateMbps;
    }

    unsigned Bitrate(unsigned actualFps) const
    {
        const unsigned base = height == 1440 ? 6 : height == 1080 ? 4 : 2;
        return 1000000u * (mbps ? mbps : base * actualFps / Fps);
    }

    std::string Data() const
    {
        std::string data;
        Protocol::Put16(data, height);
        data.push_back(static_cast<char>(fps));
        data.push_back(static_cast<char>(mbps));
        return data;
    }

    static bool Parse(const std::string& data, StreamOptions& options)
    {
        if (data.size() != 4)
            return false;
        options = {Protocol::U16(data.data()), static_cast<std::uint8_t>(data[2]),
                   static_cast<std::uint8_t>(data[3])};
        return options.Valid();
    }
};

struct Display
{
    std::uint32_t epoch = 0;
    std::uint32_t desktopWidth = 0, desktopHeight = 0;
    std::uint32_t width = 0, height = 0;
    std::uint32_t fps = Fps;

    std::string Data() const
    {
        std::string bytes;
        Protocol::Put32(bytes, epoch);
        Protocol::Put32(bytes, desktopWidth);
        Protocol::Put32(bytes, desktopHeight);
        Protocol::Put32(bytes, width);
        Protocol::Put32(bytes, height);
        Protocol::Put32(bytes, fps);
        return bytes;
    }

    static bool Parse(const std::string& bytes, Display& display)
    {
        if (bytes.size() != 24)
            return false;
        display = {Protocol::U32(bytes.data()), Protocol::U32(bytes.data() + 4),
                   Protocol::U32(bytes.data() + 8), Protocol::U32(bytes.data() + 12),
                   Protocol::U32(bytes.data() + 16), Protocol::U32(bytes.data() + 20)};
        return display.epoch && display.desktopWidth && display.desktopWidth <= 32768 &&
               display.desktopHeight && display.desktopHeight <= 32768 &&
               display.width >= 48 && display.width <= MaxWidth && !(display.width & 1) &&
               display.height >= 48 && display.height <= MaxHeight && !(display.height & 1) &&
               ValidFrameRate(display.fps);
    }
};

inline CPacket MakeInput(std::uint64_t seq, std::uint32_t epoch, const MOUSEEV& event)
{
    std::string bytes;
    Protocol::Put64(bytes, seq);
    Protocol::Put32(bytes, epoch);
    bytes += event.Data();
    return CPacket(Input, bytes);
}

inline bool ParseInput(const std::string& bytes, std::uint64_t& seq, std::uint32_t& epoch,
                       MOUSEEV& event)
{
    if (bytes.size() != 24 || !MOUSEEV::Parse(bytes.substr(12), event))
        return false;
    seq = Protocol::U64(bytes.data());
    epoch = Protocol::U32(bytes.data() + 8);
    return seq && epoch && ((event.nButton == 4 && event.nAction == 0) ||
                            (event.nButton <= 2 && event.nAction >= 2));
}
} // namespace WatchWire
