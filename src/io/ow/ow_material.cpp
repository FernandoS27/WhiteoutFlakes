#include "io/ow/ow_material.h"

#include <whiteout/models/ow/model.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <system_error>

namespace whiteout::flakes::io {

namespace ow = ::whiteout::models::ow;

namespace {

ow::Guid FirstOf(const ow::MaterialData& data, std::initializer_list<u32> slots) {
    for (const u32 slot : slots)
        if (const ow::Guid texture = data.texture(slot); texture != 0)
            return texture;
    return 0;
}

} // namespace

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

OwSurfaceDesc OwDescribeMaterial(const ow::Material& material, const ow::MaterialData& data,
                                 u8 hairOpacityUvSet) {
    namespace slots = ow::slots;
    using Desc = OwSurfaceDesc;

    Desc desc;
    desc.baseColor = FirstOf(data, {slots::kBaseColor, slots::kColor, slots::kDiffuseColor,
                                    slots::kIrisColor, slots::kTintMap, slots::kAlbedoSpecular,
                                    slots::kLeafColor, slots::kUnlitColor, slots::kFurColor});
    desc.normal = FirstOf(
        data, {slots::kBaseNormal, slots::kNormal, slots::kNormalMap, slots::kCorneaNormal});
    desc.packed = FirstOf(
        data, {slots::kPacked, slots::kPackedAlt, slots::kPackedDecal, slots::kPackedGlass});
    desc.occlusion = FirstOf(data, {slots::kBaseAo, slots::kAo});
    const bool fur = data.texture(slots::kFurColor) != 0;
    desc.baseAlphaIsOcclusion = (data.texture(slots::kBaseColor) != 0 || fur) && desc.occlusion == 0;
    const bool blended = (material.state & ow::Material::kBlended) != 0;
    const bool effect = (material.state & ow::Material::kEffect) != 0;
    // Leaves and markings painted over a surface both have an opacity map.
    const bool leaves =
        (material.state & ow::Material::kFoliage) != 0 || data.texture(slots::kWindOffset) != 0;

    if (data.texture(slots::kStrandNoise) != 0) {
        desc.kind = Desc::Kind::Hair;
        desc.alpha = Desc::Alpha::Strands;
        desc.opacityFrom = Desc::Opacity::BaseAlpha;
        desc.opacityUvSet = hairOpacityUvSet;
        desc.twoSided = true;
    } else if (fur) {
        desc.kind = Desc::Kind::Hair;
        desc.alpha = Desc::Alpha::Strands;
        desc.opacity = data.texture(slots::kStrandMask);
        desc.opacityFrom = Desc::Opacity::Map;
        desc.opacityUvSet = 1;
        desc.twoSided = true;
        // Its shader has highlights of its own, which are not read.
        desc.hair.highlightColor = {};
    } else if (data.texture(slots::kIrisColor) != 0) {
        desc.kind = Desc::Kind::Eye;
    } else if (data.texture(slots::kSkinColor) != 0 && data.texture(slots::kSkinDiffusion) != 0) {
        desc.kind = Desc::Kind::Skin;
    } else if (data.texture(slots::kTintMap) != 0) {
        desc.kind = Desc::Kind::Glass;
        desc.alpha = Desc::Alpha::Blend;
    } else if (desc.baseColor == 0 && desc.normal == 0 && effect) {
        desc.kind = Desc::Kind::Effect;
        desc.alpha = Desc::Alpha::Blend;
    } else if (desc.baseColor == 0 && desc.normal != 0) {
        desc.kind = Desc::Kind::Shell;
        desc.alpha = Desc::Alpha::Blend;
    } else if (desc.opacity = data.texture(slots::kOpacity); desc.opacity != 0) {
        desc.alpha = leaves ? Desc::Alpha::Cutout : Desc::Alpha::Blend;
        desc.opacityFrom = Desc::Opacity::Map;
        desc.twoSided = leaves;
    } else if (desc.opacity = data.texture(slots::kBaseMask); desc.opacity != 0) {
        desc.alpha = Desc::Alpha::Cutout;
        desc.opacityFrom = Desc::Opacity::Map;
    } else if (blended && !desc.baseAlphaIsOcclusion && desc.baseColor != 0) {
        desc.alpha = Desc::Alpha::Blend;
        desc.opacityFrom = Desc::Opacity::BaseAlpha;
    }

    const auto scalar = [&](u32 id, f32 otherwise) {
        const ow::Constant* constant = data.constant(id);
        return constant && std::isfinite(constant->value[0]) ? constant->value[0] : otherwise;
    };
    const auto uvSet = [&](u32 id, u8 otherwise) {
        const ow::Constant* constant = data.constant(id);
        const u32 set = constant ? constant->integer() : 0;
        return set >= 1 && set <= ow::kMaxUvSets ? static_cast<u8>(set - 1) : otherwise;
    };
    const auto row = [&](u32 id, usize i, Vector4f otherwise) {
        const ow::Constant* constant = data.constant(id);
        if (!constant || constant->size < i * 4 + 3)
            return otherwise;
        const auto* v = &constant->value[i * 4];
        for (usize c = 0; c < 3; ++c)
            if (!std::isfinite(v[c]))
                return otherwise;
        return Vector4f{v[0], v[1], v[2], constant->size >= i * 4 + 4 ? v[3] : otherwise.w};
    };
    const auto color = [&](u32 id, usize i, const Vector3f& otherwise) {
        const Vector4f v = row(id, i, {otherwise.x, otherwise.y, otherwise.z, 0.0f});
        return Vector3f{v.x, v.y, v.z};
    };
    if (desc.kind == Desc::Kind::Hair) {
        OwHairDesc& hair = desc.hair;
        desc.extra = {data.texture(slots::kStrandDirection), data.texture(slots::kStrandNoise),
                      data.texture(slots::kDyeMask)};
        hair.highlights = row(ow::constants::kHairHighlights, 0, hair.highlights);
        for (usize i = 0; i < 2; ++i)
            hair.highlightColor[i] =
                color(ow::constants::kHairHighlightColor[i], 0, hair.highlightColor[i]);
        const Vector4f shape =
            row(ow::constants::kHairShape, 0,
                {0.0f, hair.surroundings, hair.surroundingsFalloff, hair.noise});
        hair.surroundings = shape.y;
        hair.surroundingsFalloff = shape.z;
        hair.noise = shape.w;
        hair.scatter = row(ow::constants::kHairScatter, 0, hair.scatter);
        const Vector4f kinks = row(ow::constants::kDyeKinks, 0, {0.0f, 0.0f, 0.0f, 0.0f});
        using Dyeing = OwHairDesc::Dyeing;
        hair.dyeing = kinks.w <= 0.0f     ? Dyeing::None
                      : kinks.w < 0.5f    ? Dyeing::Whole
                      : desc.extra[2] != 0 ? Dyeing::Mask
                                           : Dyeing::None;
        for (usize i = 0; i < hair.dyes.size(); ++i) {
            OwHairDesc::Dye& dye = hair.dyes[i];
            dye.kink = i == 0 ? kinks.x : i == 1 ? kinks.y : kinks.z;
            for (usize side = 0; side < 2; ++side) {
                dye.ramps[side] = {row(ow::constants::kDyeOffset[side], i, {}),
                                   row(ow::constants::kDyeSlope[side], i, {})};
                dye.highlightColor[side] = color(ow::constants::kDyeHighlightColor[side], i, {});
            }
            dye.scatter = row(ow::constants::kDyeScatter, i, {});
            dye.weights = row(ow::constants::kDyeWeights, i, {});
        }
    } else if (desc.kind == Desc::Kind::Skin) {
        desc.extra = {data.texture(slots::kSkinColor), data.texture(slots::kSkinCurvature),
                      data.texture(slots::kSkinDiffusion)};
        const ow::Constant* from = data.constant(ow::constants::kSkinCurvatureFromColor);
        desc.curvatureFromColor = from && from->integer() == 1;
    } else if (desc.kind == Desc::Kind::Standard) {
        desc.extra[0] = data.texture(slots::kRimMask);
        const ow::Constant* tints = data.constant(ow::constants::kRimTints);
        for (usize i = 0; i < desc.rim.size() && tints && desc.extra[0] != 0; ++i)
            if (tints->value[i] > 0.0f)
                desc.rim[i] = {color(ow::constants::kRimColor[i], 0, {}),
                               scalar(ow::constants::kRimExponent[i], 1.0f)};
        // No tint, no mask to read.
        if (desc.rim[0].exponent <= 0.0f && desc.rim[1].exponent <= 0.0f)
            desc.extra[0] = 0;
    }
    // Baked occlusion has a layout without overlaps, the second.
    const bool baked = data.texture(slots::kBaseAo) != 0 || (leaves && desc.occlusion != 0);
    desc.occlusionUvSet = uvSet(ow::constants::kOcclusionUvSet, baked ? 1 : 0);
    desc.emissionUvSet = uvSet(ow::constants::kEmissiveUvSet, 0);
    desc.emission = data.texture(slots::kBaseEmissive);
    desc.emissionIsMask = desc.emission != 0;
    if (desc.emission == 0)
        desc.emission = FirstOf(data, {slots::kEmissiveMap, slots::kEmissiveColor});
    if (desc.emission != 0)
        desc.emissionScale =
            scalar(ow::constants::kEmissiveScale, scalar(ow::constants::kEmissiveScaleAlt, 1.0f));
    desc.glassReflectance = scalar(ow::constants::kGlassReflectance, desc.glassReflectance);
    if (const ow::Constant* scale = data.constant(ow::constants::kUvScale);
        scale && scale->size >= 2 && scale->value[0] != 0.0f && scale->value[1] != 0.0f)
        desc.uvScale = {scale->value[0], scale->value[1]};
    return desc;
}

} // namespace whiteout::flakes::io
