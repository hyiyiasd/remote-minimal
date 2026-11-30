#pragma once

#include <cstdint>
#include <string>

inline constexpr std::uint16_t kConnectionCheckCommand = 1981;

class CPacket;

// 数值也是控制台客户端的退出码。
enum class ConnectionStatus {
    Ok = 0,
    ConnectionError = 1,
    BusinessError = 2,
    Disconnected = 3,
    Timeout = 4,
    ProtocolError = 5,
};

struct ConnectionResult {
    ConnectionStatus status;
    std::wstring message;  // 可以直接交给 Unicode 界面显示。
    std::uint32_t errorCode = 0;
};

// 同步执行连接检查。timeoutMs 是单次接收超时，单位为毫秒。
[[nodiscard]] ConnectionResult CheckConnection(const std::string& ip, std::uint16_t port,std::uint32_t timeoutMs = 10000);

// 支持控制台用 --cmd 验证未知命令等场景。
[[nodiscard]] ConnectionResult SendEmptyRequest(const std::string& ip, std::uint16_t port,std::uint16_t command, std::uint32_t timeoutMs);

[[nodiscard]] ConnectionResult SendRequest(const std::string& ip, std::uint16_t port,const CPacket& request, std::uint32_t timeoutMs = 10000);
