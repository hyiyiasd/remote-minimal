#pragma once
#include "../Common/WatchProtocol.h"
#include <cstdint>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

class EdoyunClient;

class WatchServer
{
public:
    ~WatchServer();
    void Start();
    void Stop();
    void RefreshPairing();
    bool Authorize(const std::string& pairing);
    bool Handle(const std::shared_ptr<EdoyunClient>& client, const CPacket& packet);
    std::uint32_t RequestPowerAction(const std::string& pairing, bool restart);

private:
    struct Session;
    void InputLoop();
    void VideoLoop();
    void Stream(const std::shared_ptr<Session>& session, const std::shared_ptr<EdoyunClient>& video);
    bool Reject(const std::shared_ptr<EdoyunClient>& client, const char* reason);

    std::mutex mutex_;
    std::condition_variable changed_;
    bool stopping_ = true;
    std::string pairing_;
    std::shared_ptr<Session> session_;
    std::thread input_, video_;
};
