#include "edit/commands/reflect_json.h"

#include <whiteout/models/wem/nodes/emitters.h>
#include <whiteout/models/wem/physics/physics.h>

#include <cctype>
#include <cmath>

namespace whiteout::flakes::edit::commands {

namespace wem = ::whiteout::models::wem;

bool InDegrees(const wem::PhysicsJoint& joint, std::string_view name) {
    if (name == "cone")
        return true;
    // A Prismatic joint slides: its limits are distances.
    return (name == "lower" || name == "upper") && joint.kind != wem::JointKind::Prismatic;
}

bool InDegrees(const wem::Wc3ParticleEmitter1Payload&, std::string_view name) {
    // `PRE2`'s latitude is stored in degrees already.
    return name == "longitude" || name == "latitude";
}

namespace reflect_json {

json::Value Number(f64 value) {
    return std::isfinite(value) ? json::Value::number(value) : json::Value::null();
}

std::string Hex(const u8* bytes, usize size) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (usize i = 0; i < size; ++i) {
        out += kDigits[bytes[i] >> 4];
        out += kDigits[bytes[i] & 15];
    }
    return out;
}

bool FromHex(std::string_view text, u8* bytes, usize size) {
    if (text.size() != size * 2)
        return false;
    const auto digit = [](char c) -> i32 {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    for (usize i = 0; i < size; ++i) {
        const i32 hi = digit(text[2 * i]);
        const i32 lo = digit(text[2 * i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        bytes[i] = static_cast<u8>(hi * 16 + lo);
    }
    return true;
}

std::string Join(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names)
        out += (out.empty() ? "" : ", ") + name;
    return out.empty() ? "(none)" : out;
}

bool SameName(std::string_view a, std::string_view b) {
    if (a.size() != b.size())
        return false;
    for (usize i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

bool NumbersOf(const json::Value& given, usize count, f64* out) {
    if (!given.isArray() || given.size() != count)
        return false;
    for (usize i = 0; i < count; ++i) {
        if (!given.at(i).isNumber())
            return false;
        out[i] = given.at(i).asNumber();
    }
    return true;
}

} // namespace reflect_json

} // namespace whiteout::flakes::edit::commands
