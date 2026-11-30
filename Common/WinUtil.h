#pragma once
#include <windows.h>
#include <string>
#include <stdexcept>
// 把网络 UTF-8 文本转为 Windows 宽字符串，无效编码时抛出参数异常。
inline std::wstring FromUtf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    if (!n) throw std::invalid_argument("invalid UTF-8");
    std::wstring r(n, L'\0'); MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), r.data(), n); return r;
}
// 把 Windows 宽字符串转为网络使用的 UTF-8 字节。
inline std::string ToUtf8(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    if (!n) throw std::invalid_argument("invalid Unicode");
    std::string r(n, '\0'); WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), r.data(), n, nullptr, nullptr); return r;
}
// 把系统错误码转换成人可读的系统错误描述，并附上数值。
inline std::wstring WinError(DWORD code) {
    wchar_t* p = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, reinterpret_cast<wchar_t*>(&p), 0, nullptr);
    std::wstring s = p ? p : L"Unknown error"; if (p) LocalFree(p);
    return s + L" (" + std::to_wstring(code) + L")";
}
// 用对象生命周期管理 Windows 句柄，析构时自动 CloseHandle。
class UniqueHandle {
    HANDLE value_;
public:
    explicit UniqueHandle(HANDLE h = INVALID_HANDLE_VALUE) : value_(h) {}
    ~UniqueHandle() { if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    HANDLE get() const { return value_; }
    bool valid() const { return value_ && value_ != INVALID_HANDLE_VALUE; }
};
