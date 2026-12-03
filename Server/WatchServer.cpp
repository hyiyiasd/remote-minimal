#include "EdoyunServer.h"
#include "AdaptiveBitrate.h"
#include "DesktopCapture.h"
#include "../Common/H264Codec.h"
#include "../Common/WinUtil.h"
#include <bcrypt.h>
#include <chrono>
#include <cstdio>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "advapi32.lib")

namespace
{
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr DWORD Down[] = {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_MIDDLEDOWN};
constexpr DWORD Up[] = {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP};

struct InputEvent
{
    std::uint64_t seq;
    std::uint32_t epoch;
    MOUSEEV mouse;
    int wheelDelta = 0;
};

class VideoDelivery
{
public:
    unsigned Configure(unsigned ceiling, bool automatic, std::uint64_t firstSequence)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        automatic_ = automatic;
        fixed_ = ceiling;
        applied_ = 0;
        minimum_ = firstSequence;
        latest_ = report_ = firstSequence - 1;
        lastObservation_ = {};
        adaptive_.Reset(ceiling);
        return automatic_ ? adaptive_.Target() : fixed_;
    }

    void Applied(unsigned bitrate, std::uint64_t firstSequence = 0)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        applied_ = bitrate;
        if (firstSequence)
        {
            minimum_ = firstSequence;
            latest_ = report_ = firstSequence - 1;
        }
    }

    unsigned Target()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return automatic_ ? adaptive_.Target() : fixed_;
    }

    void Sent(std::uint64_t sequence)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        latest_ = sequence;
        sent_[sequence % sent_.size()] = {sequence, Clock::now()};
    }

    unsigned Report(std::uint64_t sequence)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto now = Clock::now();
        if (!automatic_ || sequence < minimum_ || sequence > latest_ || sequence < report_ ||
            (sequence == report_ && sequence == latest_) ||
            now - lastObservation_ < 700ms)
            return applied_;

        // Server time measures video delivery plus return feedback without synchronizing clocks.
        const auto& sent = sent_[sequence % sent_.size()];
        const bool tooOld = sent.sequence != sequence;
        const auto delay = tooOld ? 3000 : std::chrono::duration_cast<std::chrono::milliseconds>(now - sent.time).count();
        adaptive_.Observe(static_cast<unsigned>(std::clamp<std::int64_t>(delay, 0, 3000)),
                          tooOld || sequence == report_);
        report_ = sequence;
        lastObservation_ = now;
        return applied_;
    }

private:
    struct Stamp { std::uint64_t sequence = 0; Clock::time_point time{}; };
    std::mutex mutex_;
    std::array<Stamp, 512> sent_{};
    AdaptiveBitrate adaptive_;
    Clock::time_point lastObservation_{};
    std::uint64_t minimum_ = 1, latest_ = 0, report_ = 0;
    unsigned fixed_ = 0, applied_ = 0;
    bool automatic_ = false;
};

std::string NewToken()
{
    std::string token(WatchWire::TokenSize, '\0');
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(token.data()),
                        static_cast<ULONG>(token.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        throw std::runtime_error("watch token generation failed");
    return token;
}

constexpr wchar_t PairingKey[] = L"Software\\RemoteMinimal\\Server";

void SavePairing(const std::string& token)
{
    if (RegSetKeyValueW(HKEY_CURRENT_USER, PairingKey, L"PairingToken", REG_BINARY,
                       token.data(), static_cast<DWORD>(token.size())) != ERROR_SUCCESS)
        throw std::runtime_error("cannot save pairing code");
}

std::string LoadPairing()
{
    std::string token(WatchWire::TokenSize, '\0');
    DWORD size = static_cast<DWORD>(token.size());
    const auto result = RegGetValueW(HKEY_CURRENT_USER, PairingKey, L"PairingToken", RRF_RT_REG_BINARY,
                                    nullptr, token.data(), &size);
    if (result == ERROR_SUCCESS && size == token.size())
        return token;
    if (result != ERROR_SUCCESS && result != ERROR_FILE_NOT_FOUND && result != ERROR_MORE_DATA)
        throw std::runtime_error("cannot read pairing code");
    token = NewToken();
    SavePairing(token);
    return token;
}

void PrintPairing(const std::string& token)
{
    std::printf("[监控] 配对码 ");
    for (unsigned char byte : token)
        std::printf("%02X", static_cast<unsigned>(byte));
    std::printf("\n");
    std::fflush(stdout);
}

bool SameToken(const std::string& expected, const std::string& actual)
{
    if (actual.size() != expected.size())
        return false;
    unsigned diff = 0;
    for (std::size_t i = 0; i < expected.size(); ++i)
        diff |= static_cast<unsigned char>(expected[i] ^ actual[i]);
    return diff == 0;
}

bool SendButton(DWORD flags)
{
    INPUT event{};
    event.type = INPUT_MOUSE;
    event.mi.dwFlags = flags;
    return SendInput(1, &event, sizeof(event)) == 1;
}

void ReleaseButtons(unsigned& held)
{
    for (unsigned i = 0; i < 3; ++i)
        if (held & (1u << i))
            SendButton(Up[i]);
    held = 0;
}

DWORD ApplyInput(const InputEvent& event, const WatchWire::Display& display, unsigned& held)
{
    const auto& mouse = event.mouse;
    if (event.epoch != display.epoch ||
        display.desktopWidth != unsigned(GetSystemMetrics(SM_CXSCREEN)) ||
        display.desktopHeight != unsigned(GetSystemMetrics(SM_CYSCREEN)))
    {
        ReleaseButtons(held);
        return ERROR_RETRY;
    }
    if (event.wheelDelta)
    {
        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = MOUSEEVENTF_WHEEL;
        input.mi.mouseData = static_cast<DWORD>(event.wheelDelta);
        return SendInput(1, &input, sizeof(input)) == 1 ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
    }
    if (mouse.ptXY.x < 0 || mouse.ptXY.y < 0 || unsigned(mouse.ptXY.x) >= display.desktopWidth ||
        unsigned(mouse.ptXY.y) >= display.desktopHeight)
        return ERROR_INVALID_PARAMETER;

    const bool moved = SetCursorPos(mouse.ptXY.x, mouse.ptXY.y) != FALSE;
    if (mouse.nButton == 4)
        return moved ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
    const auto mask = 1u << mouse.nButton;
    const bool down = mouse.nAction == 2;
    if (down && !moved)
        return ERROR_ACCESS_DENIED;
    if (!SendButton(down ? Down[mouse.nButton] : Up[mouse.nButton]))
        return ERROR_ACCESS_DENIED;
    if (down)
        held |= mask;
    else
        held &= ~mask;
    return moved ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
}
} // namespace

struct WatchServer::Session
{
    std::shared_ptr<EdoyunClient> control, video;
    std::string attachToken;
    std::deque<InputEvent> inputs;
    std::uint64_t lastSeq = 0;
    WatchWire::Display display{};
    std::atomic<WatchWire::StreamOptions> options{WatchWire::StreamOptions{}};
    VideoDelivery delivery;
};

std::uint32_t WatchServer::RequestPowerAction(const std::string& pairing, bool restart)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_ || !SameToken(pairing_, pairing))
            return WatchWire::PairingRejected;
    }
    if (!ImpersonateSelf(SecurityImpersonation))
        return GetLastError();
    struct Revert { ~Revert() { RevertToSelf(); } } revert;
    HANDLE token = nullptr;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, TRUE, &token))
        return GetLastError();
    UniqueHandle threadToken(token);

    TOKEN_PRIVILEGES privileges{};
    privileges.PrivilegeCount = 1;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &privileges.Privileges[0].Luid))
        return GetLastError();
    SetLastError(ERROR_SUCCESS);
    if (!AdjustTokenPrivileges(threadToken.get(), FALSE, &privileges, 0, nullptr, nullptr))
        return GetLastError();
    if (GetLastError() == ERROR_NOT_ALL_ASSIGNED)
        return ERROR_PRIVILEGE_NOT_HELD;

    wchar_t shutdownMessage[] = L"Remote Minimal 收到已配对的关机请求。";
    wchar_t restartMessage[] = L"Remote Minimal 收到已配对的重启请求。";
    if (!InitiateSystemShutdownExW(nullptr, restart ? restartMessage : shutdownMessage,
                                   WatchWire::ShutdownDelaySeconds, FALSE, restart,
                                   SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED))
        return GetLastError();
    return ERROR_SUCCESS;
}

WatchServer::~WatchServer()
{
    Stop();
}

void WatchServer::Start()
{
    pairing_ = LoadPairing();
    stopping_ = false;
    input_ = std::thread([this] { InputLoop(); });
    video_ = std::thread([this] { VideoLoop(); });
    PrintPairing(pairing_);
}

void WatchServer::RefreshPairing()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_)
        return;
    auto token = NewToken();
    SavePairing(token);
    pairing_ = std::move(token);
    PrintPairing(pairing_);
}

void WatchServer::Stop()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_all();
    if (input_.joinable())
        input_.join();
    if (video_.joinable())
        video_.join();
    session_.reset();
}

bool WatchServer::Reject(const std::shared_ptr<EdoyunClient>& client, const char* reason)
{
    if (!client->Send(CPacket(WatchWire::Failure, std::string(reason))))
        return false;
    client->Finish();
    return true;
}

bool WatchServer::Authorize(const std::string& pairing)
{
    std::lock_guard<std::mutex> lock(mutex_);
    return !stopping_ && SameToken(pairing_, pairing);
}

bool WatchServer::Handle(const std::shared_ptr<EdoyunClient>& client, const CPacket& packet)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (stopping_ || !client->Open())
        return false;

    using namespace WatchWire;
    if (client->role_ == EdoyunClient::Role::Initial)
    {
        if (packet.sCmd == OpenControl)
        {
            if (!SameToken(pairing_, packet.strData))
                return Reject(client, "pairing");
            if (session_)
                return Reject(client, "busy");
            auto session = std::make_shared<Session>();
            session->control = client;
            session->attachToken = NewToken();
            if (!client->Send(CPacket(ControlReady, session->attachToken)))
                return false;
            session_ = std::move(session);
            client->role_ = EdoyunClient::Role::Control;
            changed_.notify_all();
            return true;
        }
        if (packet.sCmd == AttachVideo)
        {
            if (!session_ || !session_->control->Open() || session_->video ||
                !SameToken(session_->attachToken, packet.strData))
                return Reject(client, "attach");
            client->role_ = EdoyunClient::Role::Video;
            client->SetVideoSendBuffer();
            session_->video = client;
            changed_.notify_all();
            return true;
        }
        return false;
    }
    if (!session_ || client != session_->control)
        return false;
    if (packet.sCmd == Ping && packet.strData.empty())
        return client->TrySendControl(CPacket(Pong));
    if (packet.sCmd == SetFrameRate && packet.strData.size() == 1)
    {
        auto options = session_->options.load();
        options.fps = static_cast<std::uint8_t>(packet.strData.front());
        if (!options.Valid())
            return false;
        session_->options.store(options);
        return client->TrySendControl(CPacket(FrameRateAck, packet.strData));
    }
    if (packet.sCmd == SetStreamOptions)
    {
        StreamOptions options;
        if (!StreamOptions::Parse(packet.strData, options))
            return false;
        session_->options.store(options);
        return client->TrySendControl(CPacket(StreamOptionsAck, packet.strData));
    }
    if (packet.sCmd == VideoFeedback && packet.strData.size() == 8)
    {
        std::string data;
        Protocol::Put32(data, session_->delivery.Report(Protocol::U64(packet.strData.data())));
        return client->TrySendControl(CPacket(VideoFeedbackAck, data));
    }
    if (packet.sCmd == WatchWire::Stop && packet.strData.empty())
        return false;
    if ((packet.sCmd != Input && packet.sCmd != Wheel) || session_->inputs.size() >= 64)
        return false;

    InputEvent event{};
    if (packet.sCmd == Wheel)
    {
        if (packet.strData.size() != 16)
            return false;
        event.seq = Protocol::U64(packet.strData.data());
        event.epoch = Protocol::U32(packet.strData.data() + 8);
        event.wheelDelta = static_cast<std::int32_t>(Protocol::U32(packet.strData.data() + 12));
        if (!event.epoch || !event.wheelDelta || event.wheelDelta < -1200 ||
            event.wheelDelta > 1200 || event.wheelDelta % WHEEL_DELTA)
            return false;
    }
    else if (!ParseInput(packet.strData, event.seq, event.epoch, event.mouse))
        return false;
    if (event.seq != session_->lastSeq + 1)
        return false;
    session_->lastSeq = event.seq;
    session_->inputs.push_back(event);
    changed_.notify_all();
    return true;
}

void WatchServer::InputLoop()
{
    unsigned held = 0;
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_)
    {
        auto session = session_;
        if (!session || (session->control->Open() &&
                         (!session->video || session->video->Open()) && session->inputs.empty()))
        {
            changed_.wait_for(lock, 25ms);
            continue;
        }
        if (!session->control->Open() || (session->video && !session->video->Open()))
        {
            const auto video = session->video;
            lock.unlock();
            session->control->Close();
            if (video)
                video->Close();
            ReleaseButtons(held);
            lock.lock();
            session_.reset();
            changed_.notify_all();
            continue;
        }

        const auto event = session->inputs.front();
        session->inputs.pop_front();
        const auto display = session->display;
        lock.unlock();
        try
        {
            const auto status = ApplyInput(event, display, held);
            std::string response;
            Protocol::Put64(response, event.seq);
            Protocol::Put32(response, status);
            // Bound control output even if a client continues writing without reading ACKs.
            if (!session->control->TrySendControl(CPacket(WatchWire::InputAck, response)))
                session->control->Close();
        }
        catch (...)
        {
            session->control->Close();
        }
        lock.lock();
    }
    lock.unlock();
    ReleaseButtons(held);
}

void WatchServer::VideoLoop()
{
    std::shared_ptr<Session> previous;
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_)
    {
        changed_.wait(lock, [&] {
            return stopping_ || (session_ && session_ != previous && session_->video);
        });
        if (stopping_)
            break;
        auto session = session_;
        auto video = session->video;
        previous = session;
        lock.unlock();
        try
        {
            Stream(session, video);
        }
        catch (HRESULT error)
        {
            if (!video->Open() || !session->control->Open())
            {
                video->Close();
                lock.lock();
                continue;
            }
            std::fprintf(stderr, "[监控] 视频结束 HRESULT=0x%08lX\n", static_cast<unsigned long>(error));
            try
            {
                if (video->TrySendControl(CPacket(WatchWire::Failure,
                                                 error == HRESULT_FROM_WIN32(ERROR_TIMEOUT) ?
                                                     std::string("slow") : std::string("media"))))
                    video->Finish();
                else
                    video->Close();
            }
            catch (...)
            {
                video->Close();
            }
        }
        catch (...)
        {
            video->Close();
        }
        lock.lock();
    }
}

void WatchServer::Stream(const std::shared_ptr<Session>& session,
                         const std::shared_ptr<EdoyunClient>& video)
{
    WatchMedia::Runtime runtime;
    std::uint32_t epoch = 0;
    std::uint64_t frameSequence = 0;
    const auto started = Clock::now();
    while (video->Open() && session->control->Open())
    {
        const auto options = session->options.load();
        DesktopCapture capture(++epoch, options.height);
        WatchMedia::H264Codec encoder;
        auto display = capture.Display();
        unsigned activeBitrate = 0;
        // Older drivers or Media Foundation builds can reject a high-rate encoding format.
        for (auto rate = WatchWire::FrameRates.rbegin(); rate != WatchWire::FrameRates.rend(); ++rate)
        {
            if (*rate > options.fps)
                continue;
            try
            {
                activeBitrate = session->delivery.Configure(options.Bitrate(*rate), !options.mbps,
                                                             frameSequence + 1);
                encoder.Open(true, display.width, display.height, *rate, activeBitrate);
                session->delivery.Applied(activeBitrate);
                display.fps = *rate;
                break;
            }
            catch (HRESULT)
            {
                if (*rate == WatchWire::Fps)
                    throw;
            }
        }
        if (!video->WaitLiveWritable())
            throw HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        const auto sendConfig = [&] {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                session->display = display;
            }
            return video->Send(CPacket(WatchWire::VideoConfig, display.Data()));
        };
        if (!sendConfig())
            return;

        const auto interval = 1000000us / display.fps;
        auto nextFrame = Clock::now();
        while (video->Open() && session->control->Open() && session->options.load() == options)
        {
            std::this_thread::sleep_until(nextFrame);
            if (!video->WaitLiveWritable())
                throw HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            if (session->options.load() != options)
                break;
            const auto bitrate = session->delivery.Target();
            if (bitrate != activeBitrate)
            {
                if (encoder.SetBitrate(bitrate))
                    session->delivery.Applied(bitrate);
                else
                {
                    encoder.Open(true, display.width, display.height, display.fps, bitrate);
                    display.epoch = ++epoch;
                    if (!sendConfig())
                        return;
                    session->delivery.Applied(bitrate, frameSequence + 1);
                }
                activeBitrate = bitrate;
            }
            const auto now = Clock::now();
            nextFrame += interval;
            // Keep a steady cadence without trying to send a burst of late frames.
            if (nextFrame <= now)
                nextFrame = now + interval;
            try
            {
                if (!capture.Read())
                    continue;
            }
            catch (HRESULT error)
            {
                if (error != DXGI_ERROR_ACCESS_LOST && error != DXGI_ERROR_DEVICE_REMOVED &&
                    error != DXGI_ERROR_DEVICE_RESET)
                    throw;
                std::this_thread::sleep_for(100ms);
                break;
            }
            const auto& pixels = capture.Pixels();
            const LONGLONG time = std::chrono::duration_cast<std::chrono::nanoseconds>(now - started).count() / 100;
            encoder.Push(pixels.data(), static_cast<DWORD>(pixels.size()), time, [&](IMFSample* sample) {
                auto bytes = WatchMedia::SampleBytes(sample);
                if (bytes.empty() || bytes.size() > WatchWire::MaxFrameBytes)
                    throw E_UNEXPECTED;
                LONGLONG pts = time;
                sample->GetSampleTime(&pts);
                std::string payload;
                Protocol::Put64(payload, ++frameSequence);
                Protocol::Put64(payload, static_cast<std::uint64_t>(pts));
                payload += bytes;
                if (!video->WaitLiveWritable())
                    throw HRESULT_FROM_WIN32(ERROR_TIMEOUT);
                if (!options.mbps)
                    session->delivery.Sent(frameSequence);
                if (!video->Send(CPacket(WatchWire::VideoFrame, payload)))
                    throw HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            });
        }
    }
}
