#include "WatchSession.h"
#include "ClientQt/SecureSocket.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include "../Common/H264Codec.h"
#include <chrono>
#include <cwchar>
#include <utility>

#pragma comment(lib, "Ws2_32.lib")

using namespace std::chrono_literals;

namespace
{
class Channel
{
public:
    explicit Channel(const std::atomic<bool>& stopping) : stopping_(stopping) {}
    ~Channel() { socket_.abort(); }

    void Connect(const std::string& host, std::uint16_t port)
    {
        socket_.Connect(QString::fromStdString(host), port);
        if (!socket_.waitForEncrypted(5000) || !socket_.isEncrypted())
            throw L"TLS 连接失败，请先检测连接并确认设备证书";
        socket_.setSocketOption(QAbstractSocket::LowDelayOption, 1);
    }

    void Send(const CPacket& packet)
    {
        const auto bytes = packet.Data();
        if (stopping_ || socket_.write(bytes.data(), qint64(bytes.size())) != qint64(bytes.size()))
            throw L"加密发送失败";
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (socket_.bytesToWrite() || socket_.encryptedBytesToWrite())
        {
            if (stopping_ || std::chrono::steady_clock::now() >= deadline ||
                socket_.state() != QAbstractSocket::ConnectedState)
                throw L"加密发送超时或连接断开";
            socket_.waitForBytesWritten(100);
        }
    }

    CPacket Receive(std::size_t maxPayload)
    {
        const auto deadline = std::chrono::steady_clock::now() + 8s;
        std::string bytes(8, '\0');
        ReadExact(bytes.data(), bytes.size(), deadline);
        const auto length = Protocol::U32(bytes.data() + 2);
        if (Protocol::U16(bytes.data()) != Protocol::Magic || length < 4 || length > maxPayload + 4)
            throw L"监控协议数据无效";
        bytes.resize(length + 6);
        ReadExact(bytes.data() + 8, bytes.size() - 8, deadline);
        CPacket packet;
        std::size_t used = 0;
        if (CPacket::Parse(bytes.data(), bytes.size(), packet, used) != Protocol::ParseResult::Complete)
            throw L"监控协议数据无效";
        if (packet.sCmd == WatchWire::Failure)
        {
            if (packet.strData == "pairing")
                throw L"配对码不正确";
            if (packet.strData == "busy")
                throw L"服务端已有监控会话";
            if (packet.strData == "slow")
                throw L"视频连接发送超时";
            if (packet.strData == "media")
                throw L"服务端无法继续采集或编码";
            throw L"服务端拒绝视频连接";
        }
        return packet;
    }

private:
    using TimePoint = std::chrono::steady_clock::time_point;

    void ReadExact(char* buffer, std::size_t size, TimePoint deadline)
    {
        std::size_t offset = 0;
        while (offset < size)
        {
            if (stopping_ || std::chrono::steady_clock::now() >= deadline ||
                (socket_.state() != QAbstractSocket::ConnectedState && !socket_.bytesAvailable()))
                throw L"监控连接超时或已断开";
            if (!socket_.bytesAvailable())
            {
                socket_.waitForReadyRead(100);
                continue;
            }
            const auto count = socket_.read(buffer + offset, qint64(size - offset));
            if (count <= 0) throw L"加密接收失败";
            offset += std::size_t(count);
        }
    }

    SecureSocket socket_;
    const std::atomic<bool>& stopping_;
};

int HexValue(wchar_t digit)
{
    if (digit >= L'0' && digit <= L'9')
        return digit - L'0';
    if (digit >= L'A' && digit <= L'F')
        return digit - L'A' + 10;
    if (digit >= L'a' && digit <= L'f')
        return digit - L'a' + 10;
    return -1;
}
} // namespace

WatchSession::~WatchSession()
{
    Stop();
}

bool WatchSession::ParsePairing(const wchar_t* text, std::string& token)
{
    const std::wstring digits(text);
    if (digits.size() != 2 * WatchWire::TokenSize)
        return false;
    token.clear();
    for (std::size_t i = 0; i < digits.size(); i += 2)
    {
        const auto high = HexValue(digits[i]), low = HexValue(digits[i + 1]);
        if (high < 0 || low < 0)
            return false;
        token.push_back(static_cast<char>(16 * high + low));
    }
    return true;
}

void WatchSession::Start(std::string host, std::uint16_t port, std::string pairing,
                         WatchWire::StreamOptions options, Notify notify)
{
    Stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        notify_ = std::move(notify);
        requestedOptions_ = options.Valid() ? options : WatchWire::StreamOptions{};
        stopping_ = false;
        update_ = {nullptr, L"正在连接", true};
        NotifyLocked();
    }
    try
    {
        control_ = std::thread([this, host = std::move(host), port, pairing = std::move(pairing)] {
            RunControl(host, port, pairing);
        });
    }
    catch (...)
    {
        Fail(L"无法启动监控线程");
    }
}

void WatchSession::Stop()
{
    stopping_ = true;
    changed_.notify_all();
    if (control_.joinable())
        control_.join();
    decodedFrames_.store(0, std::memory_order_relaxed);
    receivedFrame_.store(0, std::memory_order_relaxed);
    currentBitrate_.store(0, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(mutex_);
    notify_ = {};
    pending_.clear();
    requestedOptions_ = {};
    update_ = {};
    notified_ = false;
}

void WatchSession::Submit(std::uint32_t epoch, const MOUSEEV& event)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (stopping_)
        return;
    if (event.nButton == 4 && !pending_.empty() && pending_.back().event.nButton == 4 &&
        pending_.back().epoch == epoch)
        pending_.back().event = event;
    else if (pending_.size() < 128)
        pending_.push_back({epoch, event});
    else if (event.nButton != 4)
    {
        lock.unlock();
        Fail(L"输入队列已满，监控连接已停止");
        return;
    }
    changed_.notify_one();
}

WatchSession::Update WatchSession::TakeUpdate()
{
    std::lock_guard<std::mutex> lock(mutex_);
    notified_ = false;
    return update_;
}

void WatchSession::SetStreamOptions(WatchWire::StreamOptions options)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!stopping_ && options.Valid())
    {
        requestedOptions_ = options;
        changed_.notify_one();
    }
}

void WatchSession::NotifyLocked()
{
    if (!notified_ && notify_)
        notified_ = notify_();
}

void WatchSession::Publish(std::shared_ptr<const Frame> frame, const wchar_t* status)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_)
        return;
    if (frame)
        decodedFrames_.fetch_add(1, std::memory_order_relaxed);
    update_ = {std::move(frame), status, true};
    NotifyLocked();
}

void WatchSession::Fail(const wchar_t* status)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_.exchange(true))
        return;
    update_ = {nullptr, status, false};
    pending_.clear();
    changed_.notify_all();
    NotifyLocked();
}

void WatchSession::RunControl(const std::string& host, std::uint16_t port, const std::string& pairing)
{
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data))
    {
        Fail(L"初始化网络失败");
        return;
    }
    struct WinsockScope
    {
        ~WinsockScope() { WSACleanup(); }
    } winsock;

    std::thread video;
    try
    {
        Channel channel(stopping_);
        channel.Connect(host, port);
        channel.Send(CPacket(WatchWire::OpenControl, pairing));
        auto ready = channel.Receive(WatchWire::MaxClientPayload);
        if (ready.sCmd != WatchWire::ControlReady || ready.strData.size() != WatchWire::TokenSize)
            throw L"服务端监控协议版本不匹配";

        auto apply = [&channel](const WatchWire::StreamOptions& options) {
            const auto data = options.Data();
            channel.Send(CPacket(WatchWire::SetStreamOptions, data));
            const auto ack = channel.Receive(WatchWire::MaxClientPayload);
            if (ack.sCmd != WatchWire::StreamOptionsAck || ack.strData != data)
                throw L"服务端未确认视频设置，请使用新版服务端";
        };
        WatchWire::StreamOptions activeOptions;
        WatchWire::StreamOptions initialOptions;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            initialOptions = requestedOptions_;
        }
        if (initialOptions != activeOptions)
        {
            apply(initialOptions);
            activeOptions = initialOptions;
        }
        video = std::thread([this, host, port, attach = std::move(ready.strData)] {
            RunVideo(host, port, attach);
        });

        std::uint64_t sequence = 0;
        using Clock = std::chrono::steady_clock;
        auto nextFeedback = Clock::now() + 1s;
        while (!stopping_)
        {
            std::unique_lock<std::mutex> lock(mutex_);
            changed_.wait_until(lock, nextFeedback, [&] {
                return stopping_ || !pending_.empty() || requestedOptions_ != activeOptions;
            });
            if (stopping_)
                break;
            if (requestedOptions_ != activeOptions)
            {
                const auto options = requestedOptions_;
                lock.unlock();
                apply(options);
                activeOptions = options;
                currentBitrate_.store(0, std::memory_order_relaxed);
                continue;
            }
            if (Clock::now() >= nextFeedback)
            {
                lock.unlock();
                nextFeedback = Clock::now() + 1s;
                const auto frame = receivedFrame_.load(std::memory_order_relaxed);
                if (!activeOptions.mbps && frame)
                {
                    std::string data;
                    Protocol::Put64(data, frame);
                    channel.Send(CPacket(WatchWire::VideoFeedback, data));
                    const auto reply = channel.Receive(WatchWire::MaxClientPayload);
                    if (reply.sCmd != WatchWire::VideoFeedbackAck || reply.strData.size() != 4)
                        throw L"服务端未确认码率反馈，请检查版本";
                    currentBitrate_.store(Protocol::U32(reply.strData.data()), std::memory_order_relaxed);
                }
                else
                {
                    channel.Send(CPacket(WatchWire::Ping));
                    const auto pong = channel.Receive(WatchWire::MaxClientPayload);
                    if (pong.sCmd != WatchWire::Pong || !pong.strData.empty())
                        throw L"控制心跳响应无效";
                }
                continue;
            }
            if (pending_.empty())
                continue;

            const auto next = pending_.front();
            pending_.pop_front();
            lock.unlock();
            channel.Send(WatchWire::MakeInput(++sequence, next.epoch, next.event));
            const auto ack = channel.Receive(WatchWire::MaxClientPayload);
            if (ack.sCmd != WatchWire::InputAck || ack.strData.size() != 12 ||
                Protocol::U64(ack.strData.data()) != sequence)
                throw L"鼠标事件确认序号不匹配";
            const auto status = Protocol::U32(ack.strData.data() + 8);
            if (status != ERROR_SUCCESS && status != ERROR_RETRY)
                throw L"被控端无法执行鼠标操作";
        }
    }
    catch (const wchar_t* error)
    {
        Fail(error);
    }
    catch (...)
    {
        Fail(L"控制通道异常");
    }
    if (video.joinable())
        video.join();
}

void WatchSession::RunVideo(const std::string& host, std::uint16_t port, const std::string& attach)
{
    try
    {
        WatchMedia::Runtime runtime;
        Channel channel(stopping_);
        channel.Connect(host, port);
        channel.Send(CPacket(WatchWire::AttachVideo, attach));
        WatchMedia::H264Codec decoder;
        WatchWire::Display display{};
        std::uint64_t sequence = 0;
        while (!stopping_)
        {
            const auto packet = channel.Receive(WatchWire::MaxFrameBytes + 16);
            if (packet.sCmd == WatchWire::VideoConfig)
            {
                WatchWire::Display next{};
                if (!WatchWire::Display::Parse(packet.strData, next) || next.epoch != display.epoch + 1)
                    throw L"视频配置无效";
                display = next;
                Publish(nullptr, L"正在等待画面");
                decoder.Open(false, display.width, display.height, display.fps);
                continue;
            }
            if (!display.epoch || packet.sCmd != WatchWire::VideoFrame || packet.strData.size() <= 16 ||
                Protocol::U64(packet.strData.data()) != ++sequence)
                throw L"视频帧序号或格式无效";

            const auto time = Protocol::U64(packet.strData.data() + 8);
            if (time > INT64_MAX)
                throw L"视频时间戳无效";
            receivedFrame_.store(sequence, std::memory_order_relaxed);
            decoder.Push(packet.strData.data() + 16, DWORD(packet.strData.size() - 16),
                         static_cast<LONGLONG>(time), [&](IMFSample* sample) {
                auto frame = std::make_shared<Frame>();
                frame->display = display;
                frame->bgra = decoder.DecodePixels(sample);
                Publish(std::move(frame), L"监控中");
            });
        }
    }
    catch (const wchar_t* error)
    {
        Fail(error);
    }
    catch (HRESULT error)
    {
        wchar_t status[72]{};
        std::swprintf(status, sizeof(status) / sizeof(*status), L"视频解码失败（0x%08lX）", static_cast<unsigned long>(error));
        Fail(status);
    }
    catch (...)
    {
        Fail(L"视频通道异常");
    }
}
