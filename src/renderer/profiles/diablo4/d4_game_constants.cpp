#include "renderer/profiles/diablo4/d4_game_constants.h"

#include "renderer/profiles/diablo4/d4_light_rig.h"
#include "renderer/profiles/diablo4/d4_weather_light.h"

#include <whiteout/sno/d4/material.h>
#include <whiteout/sno/d4/player.h>
#include <whiteout/sno/d4/shader.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

// Rows first..first + 3 = mᵀ: row k is m's column k, one output component.
template <size_t N>
void PutTransposed(std::array<Vector4f, N>& cb, u32 first, const Matrix44f& m) {
    for (u32 k = 0; k < 4; ++k)
        cb[first + k] = {m.data[0][k], m.data[1][k], m.data[2][k], m.data[3][k]};
}

// Rows 49 and 50: the depth's unprojection into view z, times metresPerUnit.
void PutUnprojection(D4CbStatic& cb, const Matrix44f& projection, f32 metresPerUnit) {
    const f32 s = metresPerUnit;
    const auto& p = projection.data;
    cb[49] = {-p[3][2] * s, -p[2][2], 1.0f / p[0][0], 1.0f / p[1][1]};
    cb[50] = {p[2][3], p[3][3] * s, p[2][0], p[2][1]};
}

// Sky_FillAtmosphereBlock_q's rows 58..71 under weather_default (D4_VFX_PLAN.md,
// V5 round 4), in its float order. Its sky and star settings are empty, so
// every one takes the code's default; the dry weather's fog is grey 166.
void PutAtmosphere(D4CbStatic& cb, const D4GameView& v) {
    constexpr f32 kHaze = 0.0f;
    constexpr f32 kSkyShare = 0.05f;
    constexpr f32 kFogGrey = 166.0f / 255.0f;
    constexpr f32 kHorizonDegrees = 10.0f;
    constexpr f32 kStarDensity = 0.1f, kStarDistance = 0.1f, kStarScale = 0.8f, kStarRandomness = 1.0f;
    // The air's scattering per channel: Rayleigh's, and Mie's at no haze.
    constexpr f32 kRayleigh[3] = {5.8041178e-6f, 1.3561918e-5f, 3.0263685e-5f};
    constexpr f32 kMie[3] = {2.635009e-8f, 3.9808892e-8f, 5.8415086e-8f};

    const f32 haze = kHaze * 249.0f + 1.0f;
    f32 rayleigh[3], mie[3], extinction[3];
    for (u32 c = 0; c < 3; ++c) {
        const f32 m = haze * kMie[c];
        rayleigh[c] = kRayleigh[c] / (m + kRayleigh[c]);
        mie[c] = m / (m + kRayleigh[c]);
        extinction[c] = -(m + kRayleigh[c]);
    }
    const f32 g = (1.0f - kHaze) * 0.2f + 0.75f;
    // The sun's glow (on within 1.7° of it), no cloud shadow offset, and
    // Henyey-Greenstein's (1 - g²) / 4π.
    cb[58] = {2222.1477f, -2221.1477f, 0.0f, (1.0f - g * g) * 0.079577468f};
    cb[59] = {rayleigh[0], rayleigh[1], rayleigh[2], g * -2.0f};
    cb[60] = {mie[0], mie[1], mie[2], g * g + 1.0f};
    // The earth's radius, the air's top (6380 km) squared, and the shell
    // between them, as the code's bit patterns.
    cb[61] = {6371000.0f, 40704399114240.0f, kSkyShare, 114756157440.0f};
    // The fog's colour and the sun's strength scale with its intensity;
    // pathSunIntensityFactor is 1.
    const f32 sun = std::max(v.sunIntensity, 0.0f);
    const f32 fog = std::pow(kFogGrey, 2.2f) * sun;
    cb[62] = {fog, fog, fog, (1.0f * v.sunIntensity) * 4.0f};
    cb[63] = {extinction[0], extinction[1], extinction[2], 1.0f};
    cb[64] = {1.0f, 1.0f, 1.0f, 1.0f};
    cb[65] = {1.0f, 1.0f, 1.0f, 1.0f};
    const f32 horizon = std::sin(kHorizonDegrees * 0.017453292f);
    cb[66] = {horizon, horizon, 5.0f, 0.0f};
    // The sun's colour, shown (67.w, which only a probe capture clears), and
    // the way toward it. The writer's is world space, but every program that
    // reads 68 takes it as view space, so it is that here [inferred: a
    // per-view transform unfound]. 69 is 68 with no sun disc moved, and the
    // scene's fade settled at 1.
    cb[67] = {v.sunTint.x, v.sunTint.y, v.sunTint.z, 1.0f};
    const Vector3f& s = v.sunDir;
    const auto& m = v.view.data;
    Vector3f d{s.x * m[0][0] + s.y * m[1][0] + s.z * m[2][0], s.x * m[0][1] + s.y * m[1][1] + s.z * m[2][1],
               s.x * m[0][2] + s.y * m[1][2] + s.z * m[2][2]};
    const f32 len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (len > 0.0f) {
        cb[68] = {d.x / len, d.y / len, d.z / len, 0.0f};
        cb[69] = {d.x / len, d.y / len, d.z / len, 1.0f};
    } else {
        cb[69].w = 1.0f;
    }
    cb[70] = {1.0f, 1.0f, 1.0f, 1.0f};
    cb[71] = {kStarDensity * -0.5f + 1.0f, kStarDistance * 4000.0f, kStarScale * -4.5f + 5.0f,
              kStarRandomness * 1.2f};
}

} // namespace

void FillD4GameStatic(D4CbStatic& cb, const D4GameView& v) {
    // The scene programs compose their instance's world with these.
    PutTransposed(cb, 34, v.view);
    PutTransposed(cb, 38, v.prevView);
    PutTransposed(cb, 42, Matrix44f::inverse(v.view));
    PutTransposed(cb, 72, v.projection);
    PutTransposed(cb, 80, v.prevProjection);
    // The texture-LOD scale of every SampleGrad, 1 at full resolution.
    cb[107] = {1.0f, 1.0f, 1.0f, 0.0f};

    // [inferred] 10.y, a counter of four beside the phase, which no program here reads.
    const D4TemporalFrame& t = v.temporal;
    cb[10] = {static_cast<f32>(t.phase), static_cast<f32>(t.phase & 3u), 0.0f, 0.0f};
    cb[52] = {t.jitter.x, t.jitter.y, t.prevJitter.x, t.prevJitter.y};

    // CBStatic_FillPerView_q's view rows (D4_EXACT_SHADERS_PLAN.md P33): the eye,
    // and the target's size from DrawCtx_SetTargetSize_q.
    const Matrix44f inv = Matrix44f::inverse(v.view);
    cb[48] = {inv.data[3][0], inv.data[3][1], inv.data[3][2], 1.0f};
    cb[54] = {D4Daytime(v.timeOfDay) ? 1.0f : 0.0f, 0.0f, 0.0f, v.timeOfDay};
    if (v.width > 0.0f && v.height > 0.0f)
        cb[47] = {1.0f / v.width, 1.0f / v.height, v.width, v.height};
    // [inferred] The viewport within the target (its writer unfound): all of it.
    cb[46] = {1.0f, 0.0f, 1.0f, 0.0f};
    // Each pass's programs unproject its depth in its own units.
    PutUnprojection(cb, v.projection, 1.0f);
    // WorldView_Init_q's start; no Helltide's water tint; SubObjectGfx_Init_q's
    // named globals, no name matching (the lookup returns 0).
    cb[13] = {0.5f, 0.5f, 0.0f, 0.0f};
    cb[56] = {1.0f, 1.0f, 1.0f, 1.0f};
    const u32 none[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    std::memcpy(&cb[109], none, sizeof none);
    // The weather's sun is the viewer's, the one the lights pass draws.
    PutAtmosphere(cb, v);
}

void FillD4GameLightStatic(D4CbStatic& cb, const D4GameView& v, f32 metresPerUnit, bool shadowed,
                           const D4LightSettings& settings) {
    cb = {};
    FillD4GameStatic(cb, v);
    cb[0].z = settings.translucencyNormalOffset;
    // The diffuse, specular and transmission scales: xmmword_142933470.
    cb[2] = {1.0f, 1.0f, 1.0f, 1.0f};
    // The ambient scale; the skin wrap and the split sum's n.v bias off (their
    // debug byte's and lighting+1132's defaults unread [inferred]).
    cb[3] = {1.0f, 0.0f, 0.0f, 0.0f};
    // Hair: row 6 the code's.
    cb[6] = {1.0f, 1.0f, 1.0f, 1.0f};
    cb[7] = settings.hairAlbedo;
    cb[8] = settings.hairRim;
    cb[9] = settings.hairScatter;
    PutUnprojection(cb, v.projection, metresPerUnit);
    // 1 - the shadow's strength: none without a map. No cloud layers.
    cb[53] = {0.0f, shadowed ? 0.0f : 1.0f, 0.0f, 0.0f};
}

void D4ToGameUnits(Matrix44f& view, Matrix44f& projection, f32 units) {
    const f32 k = 1.0f / std::max(units, 1e-6f);
    for (u32 c = 0; c < 4; ++c) {
        view.data[3][c] *= c < 3 ? k : 1.0f;
        projection.data[3][c] *= k;
    }
}

Matrix44f D4WorldInGameUnits(Matrix44f world, f32 units) {
    const f32 k = 1.0f / std::max(units, 1e-6f);
    for (auto& row : world.data)
        for (u32 c = 0; c < 3; ++c)
            row[c] *= k;
    return world;
}

void FillD4GameAmbientSh(D4CbCommon& cb, const D4LightRig& rig) {
    std::copy(rig.ambient.begin(), rig.ambient.end(), cb.begin() + 45);
}

void FillD4GameObject(D4CbCommon& cb, const Matrix44f& world, const Matrix44f& prevWorld, const D4GameView& v) {
    const Matrix44f wv = world * v.view;
    PutTransposed(cb, 56, wv);
    PutTransposed(cb, 48, prevWorld * v.prevView);
    // CBCommon_FillPerObject_q: Wᵀ and its inverse; ActorDraw_SetActorConstants_q:
    // the object's position.
    PutTransposed(cb, 2, world);
    PutTransposed(cb, 52, Matrix44f::inverse(world));
    cb[78] = {world.data[3][0], world.data[3][1], world.data[3][2], 0.0f};
    // DrawCtx_SetWorldMatrix_q: the adjugate over the determinant, rows in
    // order, so a normal leaves as n' = rows · n.
    const auto& m = wv.data;
    const f32 c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1];
    const f32 c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2];
    const f32 c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
    const f32 det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
    if (std::fabs(det) <= 1e-20f) {
        cb[6] = {1.0f, 0.0f, 0.0f, 0.0f};
        cb[7] = {0.0f, 1.0f, 0.0f, 0.0f};
        cb[8] = {0.0f, 0.0f, 1.0f, 0.0f};
        return;
    }
    const f32 r = 1.0f / det;
    cb[6] = {c00 * r, (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * r, (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * r, 0.0f};
    cb[7] = {c01 * r, (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * r, (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * r, 0.0f};
    cb[8] = {c02 * r, (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * r, (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * r, 0.0f};
}

D4GameMaterialRows BuildD4GameMaterialRows(const sno::d4::Material& material, const sno::d4::ShaderPass& pass,
                                           const sno::d4::ShaderPerm& perm, const Vector3f& boundsMin,
                                           const Vector3f& boundsMax, const std::map<std::string, f32>& scalars) {
    D4GameMaterialRows out;
    // DrawItem_SetMaterialConstants_q: scalars from float 40, vectors from row 36.
    auto* floats = reinterpret_cast<f32*>(out.common.data());
    for (size_t i = 0; i < pass.scalars.size() && 40 + i < 36 * 4; ++i) {
        const std::string& name = pass.scalars[i].name;
        const auto it = scalars.find(name);
        floats[40 + i] = it != scalars.end() ? it->second
                                             : sno::d4::valueFor(material, pass, name).value_or(Vector4f{}).x;
    }
    for (size_t j = 0; j < pass.vectors.size() && 36 + j < 70; ++j)
        out.common[36 + j] = sno::d4::valueFor(material, pass, pass.vectors[j].name).value_or(Vector4f{});
    out.common[70].w = 1.0f;
    // DrawItem_TexAnimFrames_q's row for a slot with no flipbook.
    out.common[72] = out.common[73] = {1.0f, 1.0f, 1.0f, 0.0f};
    // [inferred] xmmword_142933100 is 1/255 (§10.1 open item 10).
    out.common[71].w = pass.state.alphaTest ? static_cast<f32>(pass.state.alphaRef) / 255.0f : 0.0f;

    out.appearance[8] = {boundsMin.x, boundsMin.y, boundsMin.z, 0.0f};
    out.appearance[9] = {boundsMax.x, boundsMax.y, boundsMax.z, 0.0f};
    // DrawItem_SetMaterialConstants_q: the box's largest half-extent and its
    // centre. The vertex-animation texture's frame (6.x, 7.x) and frame count
    // (6.w) rest at 0, its first frame.
    const Vector3f half = (boundsMax - boundsMin) * 0.5f;
    const f32 radius = std::max({half.x, half.y, half.z});
    const Vector3f centre = (boundsMin + boundsMax) * 0.5f;
    out.appearance[6] = {0.0f, -radius, radius, 0.0f};
    out.appearance[7] = {0.0f, centre.x, centre.y, centre.z};
    // CBAppearance_WriteVirtualTexture_q with no virtual texture resident: a
    // 256-texel tile with a 4-texel border, off.
    const u32 tile = 0x00040100u;
    out.appearance[11] = {1.0f, 1.0f, 0.0f, 0.0f};
    std::memcpy(&out.appearance[11].z, &tile, 4);
    for (u32 k = 0; k < 8; ++k)
        (&out.appearance[14 + k / 4].x)[k % 4] = static_cast<f32>(material.detailMaps[k]);

    // CBMatTex_Upload_q: a slot the material sets no texture for is identity.
    for (size_t k = 0; k < perm.uvSlots.size() && k < kD4CbMatTexRows / 4; ++k) {
        std::array<Vector3f, 2> m{Vector3f{1, 0, 0}, Vector3f{0, 1, 0}};
        if (const sno::d4::MaterialTexture* tx = material.texture(perm.uvSlots[k]))
            m = sno::d4::uvMatrix(*tx);
        for (u32 r = 0; r < 2; ++r)
            out.matTex[4 * k + r] = {m[r].x, m[r].y, 0.0f, m[r].z};
    }
    return out;
}

void FillD4GameLook(D4CbAppearance& cb, f32 time, bool lookTwoSided) {
    cb[5].x = cb[5].y = time;
    // [not traced] Its 4 bit, from the draw item's own state (+36 & 1).
    const u32 flags = lookTwoSided ? 2u : 0u;
    cb[10] = {};
    std::memcpy(&cb[10].y, &flags, 4);
}

void FillD4GameActor(D4CbActor& cb, const D4ActorAppearance& look, u8 druidForm, const Vector4f& effect,
                     f32 dissolve) {
    // CBActor_WriteDefaultActorParams_q: no tint, no hit flash, the overlay
    // whole; 5..7 (no highlight) and 10..12 (no clip volume) stay 0.
    cb[1] = {0.0f, 0.0f, 0.0f, 1.0f};
    cb[2] = {1.0f, 1.0f, 1.0f, 1.0f};
    cb[3] = {0.0f, 1.0f, 0.0f, 0.0f};
    cb[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    // ActorGfx+572 (the tendrils' reach; ActorGfx_Init_q's 1), and no
    // animated texture's frames.
    cb[0] = {dissolve, 0.0f, 0.0f, 0.0f};
    // ActorGfx+796: ActorGfx_Create_q's (1, 1, 1, r), r a random [0, 1) fixed
    // per actor, [my call] 0 for every actor alike.
    cb[58] = effect;
    // No heraldry: xmmword_1429327F0 in each row; row 68's 1.
    for (u32 r = 63; r <= 67; ++r)
        cb[r] = {0.5f, 0.5f, 1.0f, 0.0f};
    cb[68] = {1.0f, 0.0f, 0.0f, 0.0f};
    // The skin's HSV shift with no persona: the inline PersonaSkinColor's.
    cb[19] = {0.0f, 0.0f, 0.0f, 1.0f};
    for (u32 k = 0; k < look.dye.size(); ++k)
        cb[26 + k] = look.dye[k];
    cb[56] = look.roughness[0];
    cb[57] = look.roughness[1];
    // No tint colour (all ones), and a druid's form at rest (param 108, from
    // the draw record DrawRecord_BuildForSubObject_q fills): the form, the
    // change complete, and 10 s with no change begun.
    const u32 allOnes = 0xFFFFFFFFu;
    std::memcpy(&cb[61].z, &allOnes, 4);
    cb[61].w = -1.0f;
    cb[62] = {static_cast<f32>(druidForm), 1.0f, 10.0f, 0.0f};
}

void FillD4GameActorData(D4CbActor& cb, const sno::d4::Game& game, const sno::d4::ShaderPass& pass) {
    // CBActor_WriteBBEFormulas_q: lane i is the pass's formula i, which
    // ScalarFormula_Evaluate_q gives its default with no actor to read.
    const std::vector<sno::d4::ScalarFormula> formulas = sno::d4::readScalarFormulas(game);
    f32 lanes[4] = {};
    for (size_t i = 0; i < pass.bbeFormulas.size() && i < 4; ++i)
        for (const sno::d4::ScalarFormula& f : formulas)
            if (f.nameHash == pass.bbeFormulas[i].hash)
                lanes[i] = f.defaultValue;
    cb[59] = {lanes[0], lanes[1], lanes[2], lanes[3]};

    // SubObjectGfx_Init_q's fallbacks, as an actor with no persona draws them.
    const auto fallback = sno::d4::readCustomizationFallbacks(game);
    if (!fallback)
        return;
    // Hair: rgbaColors as packed RGBA in both rows (rgbaColors2 is a persona's).
    const auto packed = [](const std::array<u8, 4>& c) {
        const u32 bits = u32(c[0]) | u32(c[1]) << 8 | u32(c[2]) << 16 | u32(c[3]) << 24;
        f32 f;
        std::memcpy(&f, &bits, 4);
        return f;
    };
    const auto& hair = fallback->hairColors;
    cb[8] = cb[9] = {packed(hair[0]), packed(hair[1]), packed(hair[2]), fallback->hairInfluence};
    // Eyes: the iris colours to linear with a 2.2 power; 16.x is 3 with no persona.
    const auto linear = [](const std::array<u8, 4>& c) {
        const auto l = [](u8 b) { return std::pow(f32(b) / 255.0f, 2.2f); };
        return Vector4f{l(c[0]), l(c[1]), l(c[2]), l(c[3])};
    };
    const sno::d4::CustomizationFallbacks::Eye& e = fallback->eye;
    cb[13] = linear(e.irisInner);
    cb[14] = linear(e.irisOuter);
    cb[15] = {e.irisBrightness, e.irisRotation, e.irisRoughness, e.irisShadowIntensity};
    cb[16] = {3.0f, e.irisEmissiveStrength, e.limbusBlur, e.limbusBrightness};
    cb[17] = {e.limbusThickness, e.scleraRednessAmount, e.scleraRednessRotation, e.scleraBrightness};
    cb[18] = {e.scleraRoughness, e.scleraEmissiveStrength, e.pupilSize, 0.0f};
    // The marking's paint, and no makeup.
    const sno::d4::CustomizationFallbacks::Marking& m = fallback->marking;
    cb[20] = {m.tattoo ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
    for (u32 k = 0; k < 3; ++k)
        cb[21 + k] = m.paint[k];
    cb[24] = {0.0f, m.roughness, m.metalness, 0.5f};
    cb[25] = {};
}

void FillD4GameOther(D4CbOther& cb, const Matrix44f& view, f32 time) {
    // Water_PackWaveRows_q over SceneLighting_SetDefaults_q's four waves: no
    // amplitude, so a flat surface.
    cb[32] = cb[33] = cb[34] = {1.0f, 1.0f, 1.0f, 1.0f};
    cb[36] = {0.5f, 0.5f, 0.5f, 0.5f};
    // Water_ShoreDefaults_q; 39.z the clock [inferred], 40.w never written.
    cb[38] = {5.0f, 0.4f, 0.045f, 0.0f};
    cb[39] = {0.35f, 0.35f, time, 4.0f};
    cb[40] = {2.5980762f, 1.4142135f, 0.5f, 0.0f};
    // CBAppearance_WriteVirtualTexture_q with none resident: the identity's
    // world under the view, so its lookup is saturate(world.xy).
    PutTransposed(cb, 42, Matrix44f::inverse(view));
    // [my call] The force-sim map's projection onto the empty tile's one texel
    // at depth 1: zero rows divide 0 by 0 in its lookup, and a viewer binds
    // the map as zero, no push.
    cb[46] = {0.0f, 0.0f, 0.0f, 0.5f};
    cb[47] = {0.0f, 0.0f, 0.0f, 0.5f};
    cb[49] = {0.0f, 0.0f, 0.0f, 1.0f};
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
