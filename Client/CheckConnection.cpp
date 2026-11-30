#include "CheckConnection.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <memory>

#include "../Common/Packet.h"

#pragma comment(lib, "ws2_32.lib")

namespace {

struct WinsockCleanup {
    ~WinsockCleanup() { ::WSACleanup(); }
};

struct SocketCleanup {
    SOCKET socket;
    ~SocketCleanup() { ::closesocket(socket); }
};

// 控制台客户端的错误描述工具，用 FormatMessageW 查询系统错误文字。
std::wstring SysMessage(DWORD code) {
    LPWSTR raw = nullptr;
    const DWORD length = ::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                              FORMAT_MESSAGE_IGNORE_INSERTS,
                                          nullptr, code, 0, reinterpret_cast<LPWSTR>(&raw), 0, nullptr);
    if (!length || !raw) return L"未知错误";

    const std::unique_ptr<wchar_t, decltype(&::LocalFree)> message(raw, ::LocalFree);
    std::wstring text(message.get(), length);
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ')) {
        text.pop_back();
    }
    return text;
}

// 把状态、提示、系统错误码组合成控制台使用的 ConnectionResult。
ConnectionResult WindowsFailure(ConnectionStatus status, const wchar_t* message, std::uint32_t code) {
    return {status, std::wstring(message) + L"（错误码 " + std::to_wstring(code) + L"）：" +
                        SysMessage(code), code};
}

// 循环调用 send，直到请求全部字节提交或出现发送错误。
bool SendAll(SOCKET socket, const std::string& bytes) {
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const int sent = ::send(socket, bytes.data() + offset,
                                static_cast<int>(bytes.size() - offset), 0);
        if (sent <= 0) return false;
        offset += static_cast<std::size_t>(sent);
    }
    return true;
}

// 控制台入口接收并解析回包，检查 Error/End，返回本次请求的状态。
ConnectionResult ReceiveResponse(SOCKET socket, std::uint16_t command, std::uint32_t timeoutMs) {
    std::string buffer;
    char chunk[64 * 1024];
    bool gotResponse = false;

    for (;;) {
        std::size_t consumed = 0;
        CPacket response;
        const auto parsed = CPacket::Parse(buffer.data(), buffer.size(), response, consumed);
        if (parsed == Protocol::ParseResult::Invalid) {
            return {ConnectionStatus::ProtocolError, L"协议错误：数据非法"};
        }
        if (parsed == Protocol::ParseResult::Complete) {
            buffer.erase(0, consumed);

            if (response.sCmd == Protocol::Error) {
                if (response.strData.size() < 6 || Protocol::U16(response.strData.data()) != command) {
                    return {ConnectionStatus::ProtocolError, L"协议错误：Error 包对不上请求"};
                }
                const auto code = Protocol::U32(response.strData.data() + 2);
                return WindowsFailure(ConnectionStatus::BusinessError, L"业务错误", code);
            }

            if (response.sCmd == Protocol::End) {
                if (response.strData.size() != 2 || Protocol::U16(response.strData.data()) != command) {
                    return {ConnectionStatus::ProtocolError, L"协议错误：End 包对不上请求"};
                }
                if (command == kConnectionCheckCommand && !gotResponse) {
                    return {ConnectionStatus::ProtocolError, L"协议错误：只收到 End，缺少连接检查响应"};
                }
                return {ConnectionStatus::Ok, L"成功：收到完整的响应（业务包 + End）"};
            }

            if (response.sCmd != command) {
                return {ConnectionStatus::ProtocolError,
                        L"协议错误：收到意料之外的命令号 " + std::to_wstring(response.sCmd)};
            }
            gotResponse = true;
            continue;
        }

        // 缓冲区里的包还不完整，再向 socket 收一段字节。
        const int received = ::recv(socket, chunk, sizeof(chunk), 0);
        if (received == 0) {
            return {ConnectionStatus::Disconnected,
                    std::wstring(L"对端断开，没等到 End（收到过业务包：") +
                        (gotResponse ? L"是）" : L"否）")};
        }
        if (received == SOCKET_ERROR) {
            const int code = ::WSAGetLastError();
            if (code == WSAETIMEDOUT) {
                return {ConnectionStatus::Timeout,
                        L"等待超时（" + std::to_wstring(timeoutMs) + L" 毫秒）", WSAETIMEDOUT};
            }
            return WindowsFailure(ConnectionStatus::Disconnected, L"接收失败", code);
        }
        buffer.append(chunk, static_cast<std::size_t>(received));
    }
}

}  // 匿名命名空间结束

// 控制台连接检查的便捷入口，构造命令 1981。
ConnectionResult CheckConnection(const std::string& ip, std::uint16_t port, std::uint32_t timeoutMs) {
    return SendEmptyRequest(ip, port, kConnectionCheckCommand, timeoutMs);
}

// 控制台构造一个空数据区请求，再复用 SendRequest。
ConnectionResult SendEmptyRequest(const std::string& ip, std::uint16_t port,
                                  std::uint16_t command, std::uint32_t timeoutMs) {
    return SendRequest(ip, port, CPacket(command), timeoutMs);
}

// 控制台的一次短连接收发过程，MFC 的完整业务过程集中在 CClientSocket::Process。
ConnectionResult SendRequest(const std::string& ip, std::uint16_t port,const CPacket& request, std::uint32_t timeoutMs) {
    WSADATA wsa{};
    const int startupError = ::WSAStartup(MAKEWORD(2, 2), &wsa);
    if (startupError != 0) {
        return WindowsFailure(ConnectionStatus::ConnectionError, L"WSAStartup 失败", startupError);
    }
    const WinsockCleanup winsock;

    const SOCKET socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == INVALID_SOCKET) {
        return WindowsFailure(ConnectionStatus::ConnectionError, L"socket 失败", ::WSAGetLastError());
    }
    const SocketCleanup connection{socket};

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = ::htons(port);
    if (::InetPtonA(AF_INET, ip.c_str(), &address.sin_addr) != 1) {
        return {ConnectionStatus::ConnectionError, L"IP 格式不对，请输入 IPv4 地址"};
    }
    if (::connect(socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR) {
        return WindowsFailure(ConnectionStatus::ConnectionError, L"连不上", ::WSAGetLastError());
    }

    const DWORD receiveTimeout = timeoutMs;
    if (::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&receiveTimeout),
                     sizeof(receiveTimeout)) == SOCKET_ERROR) {
        return WindowsFailure(ConnectionStatus::ConnectionError, L"设置接收超时失败", ::WSAGetLastError());
    }
    if (!SendAll(socket, request.Data())) {
        return WindowsFailure(ConnectionStatus::ConnectionError, L"发送失败", ::WSAGetLastError());
    }

    auto result = ReceiveResponse(socket, request.sCmd, timeoutMs);
    if (result.status == ConnectionStatus::Ok) ::shutdown(socket, SD_BOTH);
    return result;
}
