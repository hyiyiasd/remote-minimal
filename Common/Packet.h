#pragma once
// 第 0 步：协议。
// 这一层只做两件事：把 CPacket 序列化成字节、把字节还原成 CPacket。
// 它不碰 socket、不碰界面，所以可以单独测试。

#include <cstdint>
#include <stdexcept>
#include <string>

namespace Protocol {

constexpr std::size_t MaxPayload = 32 * 1024 * 1024;  // 数据区上限 32MB
constexpr std::uint16_t Magic = 0xfeff;               // 包开头的两个字节，小端写出是 FF FE
constexpr std::uint16_t End = 0xfffe;                 // 保留：这段响应结束了
constexpr std::uint16_t Error = 0xffff;               // 保留：这次请求失败了

// 按小端顺序读取 2 字节整数，调用方先确认缓冲区长度足够。
inline std::uint16_t U16(const char* p) {
    return static_cast<std::uint16_t>(static_cast<unsigned char>(p[0]) |
                                      (static_cast<unsigned char>(p[1]) << 8));
}
// 按小端顺序读取 4 字节整数，组合两个 16 位部分。
inline std::uint32_t U32(const char* p) {
    return U16(p) | (static_cast<std::uint32_t>(U16(p + 2)) << 16);
}
// 下载首包的文件长度使用 64 位整数。
inline std::uint64_t U64(const char* p) {
    return U32(p) | (static_cast<std::uint64_t>(U32(p + 4)) << 32);
}
// 按小端顺序把 16 位整数追加到网络字节串。
inline void Put16(std::string& s, std::uint16_t v) {
    s.push_back(static_cast<char>(v));
    s.push_back(static_cast<char>(v >> 8));
}
// 按小端顺序追加 32 位整数。
inline void Put32(std::string& s, std::uint32_t v) {
    Put16(s, static_cast<std::uint16_t>(v));
    Put16(s, static_cast<std::uint16_t>(v >> 16));
}
// 按小端顺序追加 64 位整数，用于下载首包的文件长度。
inline void Put64(std::string& s, std::uint64_t v) {
    Put32(s, static_cast<std::uint32_t>(v));
    Put32(s, static_cast<std::uint32_t>(v >> 32));
}

enum class ParseResult { Incomplete, Complete, Invalid };

}  // 协议命名空间结束

// 一个包在网络上长这样：
//   [魔数 2B][长度 4B][命令号 2B][数据 N B][校验 2B]
//   长度 = 命令号 2 + 数据 N + 校验 2 = N + 4
//   整包 = 长度 + 6
class CPacket {
public:
    std::uint16_t sCmd = 0;
    std::string strData;

    CPacket() = default;
    explicit CPacket(std::uint16_t cmd, const std::string& data = {})
        : sCmd(cmd), strData(data) {
        if (strData.size() > Protocol::MaxPayload) throw std::length_error("payload too large");
    }

    // 文件分块和屏幕 PNG 直接来自内存缓冲区，按实际字节数复制到包的数据区。
    CPacket(std::uint16_t cmd, const void* data, std::size_t size)
        : sCmd(cmd)
    {
        if (size > Protocol::MaxPayload || (size != 0 && data == nullptr)) {
            throw std::invalid_argument("invalid payload");
        }
        if (size != 0) {
            strData.assign(static_cast<const char*>(data), size);
        }
    }

    // 序列化：把对象变成能 send 出去的字节
    std::string Data() const {
        if (strData.size() > Protocol::MaxPayload) throw std::length_error("payload too large");
        std::string out;
        out.reserve(strData.size() + 10);
        Protocol::Put16(out, Protocol::Magic);
        Protocol::Put32(out, static_cast<std::uint32_t>(strData.size() + 4));
        Protocol::Put16(out, sCmd);
        out += strData;
        std::uint16_t sum = 0;
        for (unsigned char c : strData) sum = static_cast<std::uint16_t>(sum + c);
        Protocol::Put16(out, sum);
        return out;
    }

    // 解析：从一段字节里切出一个包。
    // consumed 返回"这次吃掉了多少字节"，剩下的留给下一次解析（处理半包/粘包）。
    static Protocol::ParseResult Parse(const char* data, std::size_t size, CPacket& out,
                                       std::size_t& consumed) {
        consumed = 0;
        if (size < 2) return Protocol::ParseResult::Incomplete;          // 连魔数都不够
        if (Protocol::U16(data) != Protocol::Magic) return Protocol::ParseResult::Invalid;
        if (size < 6) return Protocol::ParseResult::Incomplete;          // 头不够，读不到长度
        const std::uint32_t length = Protocol::U32(data + 2);
        if (length < 4 || length > Protocol::MaxPayload + 4) return Protocol::ParseResult::Invalid;
        const std::size_t total = static_cast<std::size_t>(length) + 6;
        if (size < total) return Protocol::ParseResult::Incomplete;      // 数据还没到齐
        std::uint16_t sum = 0;
        for (std::size_t i = 8; i + 2 < total; ++i) {                    // 只对数据区求和
            sum = static_cast<std::uint16_t>(sum + static_cast<unsigned char>(data[i]));
        }
        if (sum != Protocol::U16(data + total - 2)) return Protocol::ParseResult::Invalid;
        out.sCmd = Protocol::U16(data + 6);
        out.strData.assign(data + 8, length - 4);
        consumed = total;
        return Protocol::ParseResult::Complete;
    }
};

// 命令 5 的鼠标数据，按字段序列化以避免内存对齐差异。
struct MOUSEEV {
    std::uint16_t nAction = 0;
    std::uint16_t nButton = 4;
    struct {
        std::int32_t x = 0;
        std::int32_t y = 0;
    } ptXY;

    // 固定写出动作 2 字节、按钮 2 字节、横纵坐标各 4 字节，共 12 字节。
    std::string Data() const {
        std::string bytes;
        Protocol::Put16(bytes, nAction);
        Protocol::Put16(bytes, nButton);
        Protocol::Put32(bytes, static_cast<std::uint32_t>(ptXY.x));
        Protocol::Put32(bytes, static_cast<std::uint32_t>(ptXY.y));
        return bytes;
    }

    // 从 12 字节鼠标请求恢复动作、按钮和坐标，同时拒绝未知枚举值。
    static bool Parse(const std::string& bytes, MOUSEEV& event)
    {
        if (bytes.size() != 12) {
            return false;
        }
        event.nAction = Protocol::U16(bytes.data());
        event.nButton = Protocol::U16(bytes.data() + 2);
        event.ptXY.x = static_cast<std::int32_t>(Protocol::U32(bytes.data() + 4));
        event.ptXY.y = static_cast<std::int32_t>(Protocol::U32(bytes.data() + 8));
        return event.nAction <= 3 && (event.nButton <= 2 || event.nButton == 4);
    }
};
