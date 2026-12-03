#include "EdoyunServer.h"
#include "../Common/WinUtil.h"

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>

namespace
{
    HANDLE stopEvent = nullptr;

    // 把 Ctrl+C 转成停止事件，由主线程按顺序关闭服务端。
    BOOL WINAPI ConsoleHandler(DWORD event)
    {
        if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) {
            if (stopEvent != nullptr) {
                ::SetEvent(stopEvent);
            }
            return TRUE;
        }

        return FALSE;
    }
}

// 默认监听 9527，也可用 Server.exe 10086 指定端口，绕开本机被占用或保留的端口。
int main(int argc, char* argv[])
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ::SetConsoleOutputCP(CP_UTF8);

    unsigned short port = 9527;
    const bool managed = argc == 4 && std::string(argv[3]) == "--managed";
    if (argc > 3 && !managed) {
        std::printf("用法：Server.exe [端口] [监听 IPv4 或 IPv6 地址] [--managed]\n");
        return 1;
    }
    if (argc >= 2) {
        char* end = nullptr;
        // strtol 将端口文字转换成十进制整数，end 用来检查是否含非数字字符。
        long value = std::strtol(argv[1], &end, 10);
        if (end == argv[1] || *end != '\0' || value < 1 || value > 65535) {
            std::printf("请输入 1 到 65535 之间的端口。\n");
            return 1;
        }
        port = static_cast<unsigned short>(value);
    }

    UniqueHandle stop(::CreateEventW(nullptr,TRUE,FALSE,nullptr));

    if (!stop.valid()) {
        std::printf("[服务端] 创建停止事件失败。\n");
        return 1;
    }

    stopEvent = stop.get();

    if (!::SetConsoleCtrlHandler(ConsoleHandler, TRUE)) {
        stopEvent = nullptr;
        std::printf("[服务端] 注册控制台处理函数失败。\n");
        return 1;
    }

    int result = 0;

    try {
        const char* ip = argc >= 3 ? argv[2] : "::";
        EdoyunServer server(ip, port);

        if (!server.StartService()) {//启动服务
            std::printf("[服务端] 启动失败。\n");
            result = 1;
        }
        else {
            std::printf("TLS_CERT %s\n", server.TlsFingerprint().c_str());
            const auto endpoint = std::string(ip).find(':') != std::string::npos ?
                "[" + std::string(ip) + "]:" + std::to_string(port) :
                std::string(ip) + ":" + std::to_string(port);
            std::printf("[服务端] IOCP 已启动，监听 %s%s，按 Ctrl+C 停止。\n",
                endpoint.c_str(), std::string(ip) == "::" ? "（IPv4 / IPv6 双栈）" : "");
            std::fflush(stdout);

            if (managed) {
                std::printf("READY\n");
                std::fflush(stdout);
                std::string command;
                while (std::getline(std::cin, command) && command != "stop") {
                    if (command == "refresh") {
                        try { server.RefreshPairing(); }
                        catch (const std::exception& error) {
                            std::printf("ERROR %s\n", error.what());
                            std::fflush(stdout);
                        }
                    }
                }
            }
            else {
                ::WaitForSingleObject(stop.get(), INFINITE);//等待停止信号
            }

            server.StopService();
            std::printf("[服务端] 已停止。\n");
        }
    }
    catch (const std::exception& error) {
        std::printf("[服务端] 异常：%s\n", error.what());
        result = 1;
    }

    ::SetConsoleCtrlHandler(ConsoleHandler, FALSE);
    stopEvent = nullptr;

    return result;
}
