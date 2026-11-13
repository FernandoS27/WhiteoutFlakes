#include "mcp/base64.h"

namespace whiteout::flakes::mcp {

std::string EncodeBase64(std::span<const u8> bytes) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    usize i = 0;
    for (; i + 3 <= bytes.size(); i += 3) {
        const u32 v = (u32{bytes[i]} << 16) | (u32{bytes[i + 1]} << 8) | bytes[i + 2];
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += kAlphabet[v & 63];
    }
    if (const usize rest = bytes.size() - i; rest > 0) {
        const u32 v = (u32{bytes[i]} << 16) | (rest == 2 ? u32{bytes[i + 1]} << 8 : 0u);
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += rest == 2 ? kAlphabet[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

} // namespace whiteout::flakes::mcp
