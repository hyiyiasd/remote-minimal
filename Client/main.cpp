// 控制台入口：读取参数、发起一次请求、显示结果。
#include "CheckConnection.h"

#include <Windows.h>
#include <cstdio>
#include <cstdlib>

namespace {

std::string ToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string out(static_cast<std::size_t>(size), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size,
                          nullptr, nullptr);
    return out;
}

void PrintUsage() {
    std::printf("用法: Client.exe [IP] [端口] [--cmd 命令号] [--timeout 毫秒]\n");
}

}  // 匿名命名空间结束

int main(int argc, char** argv) {
    ::SetConsoleOutputCP(CP_UTF8);

    std::string ip = "127.0.0.1";
    std::uint16_t port = 9527;
    std::uint16_t command = kConnectionCheckCommand;
    std::uint32_t timeoutMs = 10000;
    int positional = 0;  // 已读取的位置参数数量，第一个是 IP，第二个是端口。

    // argv[0] 是程序名，从 argv[1] 开始读取用户输入的参数。
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--cmd" && i + 1 < argc) {
            ++i;  // 移到 --cmd 后面的值。
            const int value = std::atoi(argv[i]);
            command = static_cast<std::uint16_t>(value);
        } else if (arg == "--timeout" && i + 1 < argc) {
            ++i;  // 移到 --timeout 后面的值。
            const int value = std::atoi(argv[i]);
            timeoutMs = static_cast<std::uint32_t>(value);
        } else if (arg == "--help") {
            PrintUsage();
            return 2;
        } else if (positional == 0) {
            ip = arg;
            ++positional;
        } else if (positional == 1) {
            const int value = std::atoi(arg.c_str());
            port = static_cast<std::uint16_t>(value);
            ++positional;
        } else {
            PrintUsage();
            return 2;
        }
    }

    std::printf("[客户端] 正在连接 %s:%u ...\n", ip.c_str(), static_cast<unsigned>(port));

    ConnectionResult result{};
    if (command == kConnectionCheckCommand) {
        result = CheckConnection(ip, port, timeoutMs);
    } else {
        result = SendEmptyRequest(ip, port, command, timeoutMs);
    }

    const std::string messageUtf8 = ToUtf8(result.message);
    std::printf("[客户端] %s\n", messageUtf8.c_str());
    return static_cast<int>(result.status);
}
