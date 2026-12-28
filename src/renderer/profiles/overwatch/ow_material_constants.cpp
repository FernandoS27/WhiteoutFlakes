#include "renderer/profiles/overwatch/ow_material_constants.h"

#include "io/ow/ow_material.h"
#include "io/ow/ow_space.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <optional>

namespace whiteout::flakes::renderer::profiles::overwatch {

namespace {

using Desc = io::OwSurfaceDesc;
static_assert(Desc::kMaps == kOwMapSlots);

Vector4f With(const Vector3f& v, f32 w) {
    return {v.x, v.y, v.z, w};
}

/// The shaders' kHair....
f32 HairBits(const io::OwHairDesc& hair) {
    using Roots = io::OwHairDesc::Roots;
    u32 bits = hair.occluded ? 1u : 0u;
    if (hair.roots != Roots::None)
        bits |= hair.roots == Roots::Darken ? 4u : 2u;
    if (hair.fur.on)
        bits |= 8u;
    return static_cast<f32>(bits);
}

void FillHair(OwMaterialConstants& c, const io::OwHairDesc& hair, f32 unitsPerMetre) {
    c.values[0] = hair.fur.on ? hair.fur.highlight : hair.highlights;
    c.values[1] = {hair.surroundings, hair.surroundingsFalloff, hair.noise, hair.surroundingsGloss};
    c.values[2] = With(hair.fur.on ? Vector3f{hair.fur.lean, hair.fur.edge, hair.fur.through} : hair.highlightColor[0],
                       HairBits(hair));
    c.values[3] = With(hair.highlightColor[1], hair.flicker);
    c.values[4] = hair.scatter;
    c.values[5] = {hair.dyes[0].kink, hair.dyes[1].kink, hair.dyes[2].kink, 0.0f};
    for (usize i = 0; i < hair.dyes.size(); ++i) {
        const io::OwHairDesc::Dye& dye = hair.dyes[i];
        for (usize side = 0; side < 2; ++side) {
            c.values[6 + side * 3 + i] = dye.ramps[side].offset;
            c.values[12 + side * 3 + i] = dye.ramps[side].slope;
            c.values[18 + side * 3 + i] = With(dye.highlightColor[side], 0.0f);
        }
        c.values[24 + i] = dye.scatter;
        c.values[27 + i] = dye.weights;
    }
    const io::OwHairDesc::Detail& detail = hair.detail;
    c.values[30] = {detail.repeats, detail.occlusion, detail.highlights, detail.shift};
    c.values[31] = {detail.range[0] * unitsPerMetre, detail.range[1] * unitsPerMetre, hair.glowDrift.x,
                    hair.glowDrift.y};
    c.values[32] = With(hair.rim, hair.rimPower);
}

/// Bits of an unlit surface's switch (ow_material.slang's kSky...).
constexpr u32 kGreyClouds = 1;
constexpr u32 kSmoothed = 2;
constexpr u32 kAir = 4;
constexpr u32 kFarthest = 8;

void FillUnlit(OwMaterialConstants& c, const Desc& desc) {
    const io::OwSkyDesc& sky = desc.sky;
    const io::OwSkyDesc::Clouds& clouds = sky.clouds;
    c.options.z = static_cast<f32>((clouds.grey ? kGreyClouds : 0) | (desc.emissionIsSmoothed ? kSmoothed : 0) |
                                   (sky.hasAir() ? kAir : 0) | (desc.castsShadow ? 0 : kFarthest));
    c.values[0] = With(desc.emissionTint, desc.emissionFacing);
    c.values[1] = {clouds.drift.x, clouds.drift.y, clouds.swing.x, clouds.swing.y};
    c.values[2] = {clouds.swingRate.x, clouds.swingRate.y, clouds.flow, clouds.flowRate};
    c.values[3] = {clouds.sunlight, clouds.sunFocus, sky.starScale, sky.twinkle};
    std::ranges::copy(sky.air, c.values.begin() + 4);
}

/// Bits of a decal's switch (ow_material.slang's kDecal...).
u32 DecalBits(const io::OwDecalDesc& decal) {
    const bool blendsOcclusion = (decal.changes & models::ow::ShaderGroup::kDecalBlendsOcclusion) != 0;
    return (decal.clamps ? 1u : 0u) | (decal.vertexAlpha ? 2u : 0u) | (decal.normalByRed ? 4u : 0u) |
           (decal.reflectsByGloss ? 8u : 0u) | (decal.multiplies() ? 16u : 0u) | (blendsOcclusion ? 32u : 0u);
}

void FillGlass(OwMaterialConstants& c, const io::OwGlassDesc& glass, const std::optional<Vector3f>& glow) {
    c.values[0] = With(glass.reflectance, glass.thickness);
    c.values[1] = {glass.mirrorsFacing.x, glass.mirrorsFacing.y, glass.mirrors ? 1.0f : 0.0f, 0.0f};
    c.values[2] = With(glass.edgeTint, 0.0f);
    c.values[3] = With(glass.edgeLight, 0.0f);
    c.values[4] = glass.edgePaint;
    c.values[5] = {glass.bumpDrift.x, glass.bumpDrift.y, 0.0f, 0.0f};
    for (usize side = 0; side < 2; ++side) {
        c.values[6 + side * 2] = glass.ramps[side].offset;
        c.values[7 + side * 2] = glass.ramps[side].slope;
    }
    c.values[10] = With(glass.paint, glass.kink);
    c.values[11] = With(glow.value_or(Vector3f{0.0f, 0.0f, 0.0f}), static_cast<f32>(glass.team));
    c.values[12].x = glow ? 1.0f : 0.0f;
}

void FillTeam(OwMaterialConstants& c, const io::OwTeamDyes& team) {
    for (usize i = 0; i < team.dyes.size(); ++i) {
        const io::OwTeamDyes::Dye& dye = team.dyes[i];
        Vector4f* rows = &c.dyes[i * 7];
        for (usize side = 0; side < 2; ++side) {
            rows[side * 2] = dye.ramps[side].offset;
            rows[side * 2 + 1] = dye.ramps[side].slope;
        }
        rows[4] = With(dye.shade, dye.kink);
        rows[5] = With(dye.tint, dye.reflectance);
        rows[6] = With(dye.sheen, 0.0f);
    }
}

/// Bits of skin's switch (ow_material.slang's kSkin...).
u32 SkinBits(const Desc& desc) {
    return (desc.curvatureFromColor ? 1u : 0u) | (desc.team.on ? 2u : 0u) | (desc.glowColor ? 4u : 0u);
}

void FillWindow(OwMaterialConstants& c, const io::OwWindowDesc& window) {
    const auto moved = [](const io::OwWindowDesc::Layer& by) {
        return Vector4f{by.depth.x, by.depth.y, by.refraction.x, by.refraction.y};
    };
    c.values[0] = moved(window.room);
    c.values[1] = moved(window.curtain);
    c.values[2] = moved(window.light);
    c.values[3] = With(window.room.tint, window.facing);
    c.values[4] = With(window.curtain.tint, window.lightFacing);
    c.values[5] = {window.room.glow, window.curtain.glow, window.lightByRoom ? 1.0f : 0.0f, 0.0f};
}

void FillLayers(OwMaterialConstants& c, const Desc& desc) {
    const Desc::Layers& layers = desc.layers;
    c.values[2] = {static_cast<f32>(layers.overlay), layers.overlayNormal, layers.brightness, layers.glossFactor};
    c.values[3] = With(io::OwToRenderer(layers.liesToward), layers.glossFactorIsGamma ? 1.0f : 0.0f);
    c.values[4] = {layers.lies.x, layers.lies.y, 0.0f, 0.0f};
}

/// Beside a rim's and the layers' values (ow_own_light.slang).
void FillOwnLight(OwMaterialConstants& c, const Desc& desc) {
    const io::OwOwnLightDesc& own = desc.ownLight;
    c.values[5] = With(own.color, static_cast<f32>(own.of));
    c.values[6] = {own.gloss, own.wraps ? 1.0f : 0.0f, 0.0f, 0.0f};
    if (own.of != io::OwOwnLightDesc::Of::Glints)
        return;
    const auto& [upper, lower] = own.glints;
    // The cube has eight sizes.
    c.values[5].x = (1.0f - own.glintGloss) * 7.0f;
    c.values[5].y = static_cast<f32>((upper.on ? 1 : 0) | (lower.on ? 2 : 0));
    c.values[6] = {upper.ambient, lower.ambient, upper.mirrors, lower.mirrors};
}

void FillPatterns(OwMaterialConstants& c, const Desc& desc, f32 unitsPerMetre) {
    const f32 fades = desc.detailFades * unitsPerMetre;
    c.patternRange = {fades, std::max(desc.detailEnds * unitsPerMetre, fades + 1e-3f * unitsPerMetre),
                      desc.detailByNumber ? 1.0f : 0.0f, 0.0f};
    for (usize i = 0; i < desc.details.size(); ++i) {
        const Desc::Detail& detail = desc.details[i];
        c.patterns[i * 3] = detail.turn;
        c.patterns[i * 3 + 1] = {detail.offset.x, detail.offset.y, static_cast<f32>(detail.layer), 0.0f};
        c.patterns[i * 3 + 2] = With(detail.weights, 0.0f);
    }
}

/// Bits of gear's switch (ow_gear.slang's kGear...).
u32 GearBits(const Desc& desc) {
    const io::OwGearDesc& gear = desc.gear;
    const bool extra = desc.maps[Desc::kGearExtra] && !desc.team.on;
    u32 bits = 0;
    const auto has = [&](u32 bit, bool on) { bits |= on ? bit : 0u; };
    has(1, gear.shimmer != 0.0f || gear.glitter != 0.0f);
    has(2, gear.glitter != 0.0f);
    has(4, gear.relief.on);
    has(8, gear.coat.on && extra && !gear.relief.on && gear.glitter == 0.0f);
    has(16, gear.coat.on);
    has(32, gear.dyed);
    has(64, gear.palette);
    has(128, gear.tintByMap);
    has(256, gear.sheenByMap);
    has(512, gear.oneRim > 0.0f);
    has(1024, desc.glowColor.has_value());
    has(2048, gear.relief.highTimesBase);
    has(4096, !gear.relief.movesNormal);
    has(8192, desc.team.on);
    has(16384, desc.seenThrough.on);
    return bits;
}

void FillGear(OwMaterialConstants& c, const Desc& desc, f32 unitsPerMetre) {
    const io::OwGearDesc& gear = desc.gear;
    for (usize i = 0; i < gear.tints.size(); ++i) {
        const io::OwGearDesc::Tint& tint = gear.tints[i];
        c.values[i] = With(tint.color, tint.power);
        c.values[2 + i] = {tint.glow, tint.more, tint.clothGloss, tint.cloth ? 1.0f : 0.0f};
        c.values[4 + i] = With(tint.sheen, tint.wraps ? 1.0f : 0.0f);
        // A rim is such a tint too, of what turns away.
        if (desc.rim[i].exponent > 0.0f) {
            c.values[i] = With(desc.rim[i].color, desc.rim[i].exponent);
            c.values[2 + i] = {0.0f, 1.0f, 0.0f, 0.0f};
        }
    }
    c.values[6] = {gear.shimmer, gear.shimmerShift, gear.glitter, gear.glitterSharpness};
    c.values[7] = With(gear.glitterColor, static_cast<f32>(GearBits(desc)));
    c.values[8] = gear.glitterMoves;
    const io::OwGearDesc::Relief& relief = gear.relief;
    c.values[9] = {relief.repeats.x, relief.repeats.y, relief.layers.x, relief.layers.y};
    c.values[10] = {relief.depth, relief.glowRise, relief.glow, unitsPerMetre};
    c.values[11] = With(relief.low, 0.0f);
    c.values[12] = With(relief.high, 0.0f);
    c.values[13] = With(desc.glowColor.value_or(Vector3f{0.0f, 0.0f, 0.0f}), 0.0f);
    c.values[14] = gear.coat.turn;
    c.values[15] = {gear.coat.offset.x, gear.coat.offset.y, gear.coat.ownNormal, gear.oneRim};
    const io::OwSeenThroughDesc& seen = desc.seenThrough;
    const auto part = [](const io::OwSeenThroughDesc::Part& by) {
        return Vector4f{by.least, by.facing, static_cast<f32>(by.row), 0.0f};
    };
    c.values[16] = part(seen.times);
    c.values[17] = seen.times.curves;
    c.values[18] = part(seen.plus);
    c.values[19] = seen.plus.curves;
    std::copy_n(gear.dyes.begin(), std::min(gear.dyes.size(), c.dyes.size()), c.dyes.begin());
}

void FillEye(OwMaterialConstants& c, const io::OwEyeDesc& eye, f32 scale) {
    c.values[0] = {scale, eye.depth, eye.refraction, eye.reach};
    c.values[1] = eye.pupil;
    c.values[2] = {eye.pupilStrength, eye.gloss[0], eye.gloss[1], eye.reflectance};
    c.values[3] = {eye.wrap.x, eye.wrap.y, eye.highlight, eye.irisGlow};
}

} // namespace

OwMaterialConstants BuildOwMaterialConstants(const Desc& desc, f32 unitsPerMetre) {
    OwMaterialConstants c;
    const f32 emission = !desc.emits()              ? 0.0f
                         : !desc.emissionIsMask      ? 2.0f
                         : desc.emissionIsLinear     ? 3.0f
                                                     : 1.0f;
    c.head = {static_cast<f32>(desc.kind), static_cast<f32>(desc.opacityFrom), emission, desc.emissionScale};
    f32 kindSwitch = 0.0f;
    if (desc.kind == Desc::Kind::Skin)
        kindSwitch = static_cast<f32>(SkinBits(desc));
    else if (desc.kind == Desc::Kind::Hair)
        kindSwitch = static_cast<f32>(desc.hair.dyeing);
    else if (desc.kind == Desc::Kind::Decal)
        kindSwitch = static_cast<f32>(DecalBits(desc.decal));
    else if (desc.kind == Desc::Kind::Standard)
        kindSwitch = desc.gear.dressed                                                ? 4.0f
                     : desc.window.pane                                               ? 3.0f
                     : desc.layers.upper                                              ? 2.0f
                     : desc.layers.overlay != Desc::Layers::Overlay::None ||
                             desc.maps[Desc::kDetailMask] || desc.maps[Desc::kGlossFactor] ? 1.0f
                                                                                    : 0.0f;
    const f32 occlusion = desc.vertexOcclusion ? 2.0f : desc.baseAlphaIsOcclusion ? 1.0f : 0.0f;
    c.options = {occlusion, desc.shell.reflectance, kindSwitch, static_cast<f32>(desc.packing)};
    for (usize m = 0; m < desc.maps.size(); ++m) {
        const io::OwMap& map = desc.maps[m];
        c.uv[m] = {map.scale.x, map.scale.y, map.offset.x, map.offset.y};
        c.uvSets[m / 4].data[m % 4] = static_cast<f32>(map.uvSet);
    }
    if (desc.kind == Desc::Kind::Standard && desc.window.pane) {
        FillWindow(c, desc.window);
    } else if (desc.kind == Desc::Kind::Standard && desc.gear.dressed) {
        FillGear(c, desc, unitsPerMetre);
    } else if (desc.kind == Desc::Kind::Standard) {
        for (usize i = 0; i < desc.rim.size(); ++i)
            c.values[i] = With(desc.rim[i].color, desc.rim[i].exponent);
        FillLayers(c, desc);
        FillOwnLight(c, desc);
    } else if (desc.kind == Desc::Kind::Glass) {
        FillGlass(c, desc.glass, desc.glowColor);
    } else if (desc.kind == Desc::Kind::Skin) {
        c.values[0] = With(desc.glowColor.value_or(Vector3f{0.0f, 0.0f, 0.0f}), 0.0f);
    } else if (desc.kind == Desc::Kind::Unlit) {
        FillUnlit(c, desc);
    } else if (desc.kind == Desc::Kind::Shell) {
        c.values[0] = {desc.shell.gloss, desc.shell.surroundings, desc.shell.opacity, 0.0f};
    } else if (desc.kind == Desc::Kind::Hair) {
        FillHair(c, desc.hair, unitsPerMetre);
    } else if (desc.kind == Desc::Kind::Eye) {
        FillEye(c, desc.eye, desc.maps[Desc::kBaseColor].scale.x);
    }
    if (desc.team.on)
        FillTeam(c, desc.team);
    if (desc.maps[Desc::kDetailMask])
        FillPatterns(c, desc, unitsPerMetre);
    return c;
}

OwMaterialConstants BuildOwGraphConstants(const io::OwGraphDesc& graph, f32 unitsPerMetre) {
    OwMaterialConstants c;
    c.head = {0.0f, graph.down[2], static_cast<f32>(graph.atOne), 0.0f};
    c.options = {1.0f / unitsPerMetre, graph.down[0], 0.0f, graph.down[1]};
    // The rows run on from the maps' places through all that follows them.
    constexpr usize kFirstRow = offsetof(OwMaterialConstants, uv);
    static_assert(sizeof(OwMaterialConstants) - kFirstRow == io::OwGraphDesc::kRows * sizeof(Vector4f));
    std::memcpy(reinterpret_cast<u8*>(&c) + kFirstRow, graph.rows.data(),
                std::min(graph.rows.size(), io::OwGraphDesc::kRows) * sizeof(Vector4f));
    return c;
}

} // namespace whiteout::flakes::renderer::profiles::overwatch
