#include "io/ow/ow_material.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <system_error>

namespace whiteout::flakes::io {

Vector3f OwDyedColor(const OwHairDesc& hair, const Vector3f& color, const Vector3f& mask) {
    using Dyeing = OwHairDesc::Dyeing;
    const auto dyed = [&](const OwHairDesc::Dye& dye) {
        const OwHairDesc::Ramp& ramp = dye.ramps[color.y > dye.kink ? 1 : 0];
        const f32 t = std::clamp(color.y * ramp.slope.w + ramp.offset.w, 0.0f, 1.0f);
        return Vector3f{t * ramp.slope.x + ramp.offset.x, t * ramp.slope.y + ramp.offset.y,
                        t * ramp.slope.z + ramp.offset.z};
    };
    if (hair.dyeing == Dyeing::None)
        return color;
    if (hair.dyeing == Dyeing::Whole)
        return dyed(hair.dyes[0]);
    Vector3f out = color;
    const f32 weights[3] = {mask.x, mask.y, mask.z};
    for (usize i = 0; i < 3; ++i) {
        const Vector3f to = dyed(hair.dyes[i]);
        out = {out.x + (to.x - out.x) * weights[i], out.y + (to.y - out.y) * weights[i],
               out.z + (to.z - out.z) * weights[i]};
    }
    return out;
}

namespace {

// The numbers of a dye's text, in their order.
template <class Hair, class Visit>
void VisitDyes(Hair& hair, Visit visit) {
    for (auto& dye : hair.dyes) {
        visit(dye.kink);
        for (auto& ramp : dye.ramps)
            for (auto* row : {&ramp.offset, &ramp.slope})
                visit(row->x), visit(row->y), visit(row->z), visit(row->w);
    }
}
constexpr usize kDyeNumbers = 3 * 17;

// A number by its bits: exact, and the same in every locale.
std::string BitsText(f32 value) {
    char text[12];
    std::snprintf(text, sizeof(text), " %08x", std::bit_cast<u32>(value));
    return text;
}
/// BitsText's nine characters at @p at, which goes on past them.
bool ReadBits(const char*& at, f32& value) {
    u32 bits = 0;
    const auto [end, error] = std::from_chars(at + 1, at + 9, bits, 16);
    const bool good = *at == ' ' && error == std::errc() && end == at + 9;
    value = std::bit_cast<f32>(bits);
    at += 9;
    return good && std::isfinite(value);
}

} // namespace

std::string OwDyeText(const OwHairDesc& hair) {
    if (hair.dyeing == OwHairDesc::Dyeing::None)
        return {};
    std::string out = hair.dyeing == OwHairDesc::Dyeing::Whole ? "whole" : "mask";
    VisitDyes(hair, [&](f32 value) { out += BitsText(value); });
    return out;
}

OwHairDesc OwDyeOfText(std::string_view text) {
    OwHairDesc hair;
    const usize head = text.find(' ');
    const std::string_view how = text.substr(0, head);
    if ((how != "whole" && how != "mask") || text.size() != how.size() + kDyeNumbers * 9)
        return {};
    bool good = true;
    const char* at = text.data() + how.size();
    VisitDyes(hair, [&](f32& value) { good = ReadBits(at, value) && good; });
    if (!good)
        return {};
    hair.dyeing = how == "whole" ? OwHairDesc::Dyeing::Whole : OwHairDesc::Dyeing::Mask;
    return hair;
}

std::string OwRimText(const std::array<OwSurfaceDesc::RimTint, 2>& rim) {
    if (rim[0].exponent <= 0.0f && rim[1].exponent <= 0.0f)
        return {};
    std::string out;
    for (const OwSurfaceDesc::RimTint& tint : rim)
        for (const f32 value : {tint.color.x, tint.color.y, tint.color.z, tint.exponent})
            out += BitsText(value);
    return out;
}

std::array<OwSurfaceDesc::RimTint, 2> OwRimOfText(std::string_view text) {
    std::array<OwSurfaceDesc::RimTint, 2> rim;
    if (text.size() != rim.size() * 4 * 9)
        return {};
    bool good = true;
    const char* at = text.data();
    for (OwSurfaceDesc::RimTint& tint : rim)
        for (f32* value : {&tint.color.x, &tint.color.y, &tint.color.z, &tint.exponent})
            good = ReadBits(at, *value) && good;
    return good ? rim : std::array<OwSurfaceDesc::RimTint, 2>{};
}

OwRimParts OwRimPartsOf(f32 power) {
    if (!(power > 0.0f))
        return {};
    // Over the disc a sphere is seen as, each facing c counts 2c. The means of
    // the weight, of g = (1 - c)^2, of g^2 and of the weight times g:
    constexpr f32 kEdge = 1.0f / 6.0f, kEdgeSquared = 1.0f / 15.0f;
    const f32 mean = power / (power + 2.0f);
    const f32 both = kEdge - 4.0f / ((power + 2.0f) * (power + 3.0f) * (power + 4.0f));
    const f32 edge = (both - mean * kEdge) / (kEdgeSquared - kEdge * kEdge);
    return {mean, mean - edge * kEdge, edge};
}

} // namespace whiteout::flakes::io
