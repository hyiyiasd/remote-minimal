#pragma once
#include "../Common/WatchProtocol.h"
#include <functional>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

class WatchSession
{
public:
    struct Frame
    {
        WatchWire::Display display;
        std::vector<unsigned char> bgra;
    };
    struct Update
    {
        std::shared_ptr<const Frame> frame;
        std::wstring status;
        bool running = false;
    };

    using Notify = std::function<bool()>;
    ~WatchSession();
    // notify must queue an asynchronous update and must not reenter WatchSession.
    void Start(std::string host, std::uint16_t port, std::string pairing,
               WatchWire::StreamOptions options, Notify notify);
    void Stop();
    void Submit(std::uint32_t epoch, const MOUSEEV& event);
    void SetStreamOptions(WatchWire::StreamOptions options);
    Update TakeUpdate();
    std::uint64_t DecodedFrameCount() const { return decodedFrames_.load(std::memory_order_relaxed); }
    unsigned CurrentBitrate() const { return currentBitrate_.load(std::memory_order_relaxed); }
    static bool ParsePairing(const wchar_t* text, std::string& token);

private:
    struct Pending
    {
        std::uint32_t epoch;
        MOUSEEV event;
    };

    void RunControl(const std::string& host, std::uint16_t port, const std::string& pairing);
    void RunVideo(const std::string& host, std::uint16_t port, const std::string& attach);
    void Fail(const wchar_t* status);
    void Publish(std::shared_ptr<const Frame> frame, const wchar_t* status);
    void NotifyLocked();

    std::atomic<bool> stopping_{true};
    std::atomic<std::uint64_t> decodedFrames_{0};
    std::atomic<std::uint64_t> receivedFrame_{0};
    std::atomic<unsigned> currentBitrate_{0};
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Pending> pending_;
    WatchWire::StreamOptions requestedOptions_;
    std::thread control_;
    Notify notify_;
    bool notified_ = false;
    Update update_;
};
