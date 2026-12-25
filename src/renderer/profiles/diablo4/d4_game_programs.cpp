#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/particle/d4/d4_material_anim.h"
#include "renderer/profiles/diablo4/d4_retail_programs.h"

#include <whiteout/sno/d4/appearance.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/material.h>
#include <whiteout/sno/d4/shader.h>
#include <whiteout/sno/sno_reader.h>
#include <whiteout/textures/tex/parser.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <tuple>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

constexpr i32 kSlotRipples = 20;
constexpr i32 kSlotSceneDepth = 39;
constexpr i32 kSlotBlueNoise = 40;
constexpr i32 kSlotNoise = 97;
constexpr i32 kSlotSplitSum = 83;
constexpr i32 kSlotEnvironment = 85;
constexpr i32 kSlotFroxelFog = 134;
constexpr i32 kSlotLocalProbe0 = 146, kSlotLocalProbe1 = 147;
constexpr i32 kSlotPigment = 144;
constexpr i32 kSlotNavmesh = 211;
constexpr i32 kSlotExposure = 151;
constexpr i32 kSlotColorTable = 232;
constexpr i32 kSlotRefraction = 9, kSlotRefractionNormal = 131;

u32 Rd32(std::span<const u8> d, size_t at) {
    u32 v = 0;
    if (at + 4 <= d.size())
        std::memcpy(&v, &d[at], 4);
    return v;
}

struct SigElement {
    std::string name;
    u32 index = 0;
};

// A DXBC container's ISG1 or OSG1 part: 32 bytes an element, the name by offset.
std::vector<SigElement> Signature(std::span<const u8> dxbc, const char tag[4]) {
    std::vector<SigElement> out;
    const u32 parts = Rd32(dxbc, 28);
    for (u32 i = 0; i < parts; ++i) {
        const u32 off = Rd32(dxbc, 32 + 4 * i);
        if (u64(off) + 8 > dxbc.size() || std::memcmp(&dxbc[off], tag, 4) != 0)
            continue;
        const std::span<const u8> p = dxbc.subspan(off + 8, std::min<size_t>(Rd32(dxbc, off + 4), dxbc.size() - off - 8));
        const u32 count = Rd32(p, 0), first = Rd32(p, 4);
        for (u32 e = 0; e < count; ++e) {
            const size_t at = first + 32 * size_t(e);
            const u32 name = Rd32(p, at + 4);
            if (at + 32 > p.size() || name >= p.size())
                break;
            const char* s = reinterpret_cast<const char*>(&p[name]);
            out.push_back({std::string(s, strnlen(s, p.size() - name)), Rd32(p, at + 8)});
        }
    }
    return out;
}

} // namespace

u64 D4ProgramId(std::span<const u8> program) {
    u64 h = 1469598103934665603ull;
    for (u8 b : program)
        h = (h ^ b) * 1099511628211ull;
    return h;
}

std::optional<std::vector<D4GameInput>> D4GameInputs(std::span<const u8> dxbc, std::string* missing) {
    std::vector<D4GameInput> out;
    for (const SigElement& e : Signature(dxbc, "ISG1")) {
        if (e.name.rfind("SV_", 0) == 0)
            continue;
        D4GameInput in{e.name, e.index};
        if (e.name == "POSITION" && e.index == 0)
            in.stream = D4GameStream::Position;
        else if (e.name == "NORMAL" && e.index == 0)
            in.stream = D4GameStream::Normal;
        else if (e.name == "TEXCOORD" && e.index == 0)
            in.stream = D4GameStream::Uv0;
        else if (e.name == "TEXCOORD" && e.index == 1)
            in.stream = D4GameStream::Uv1;
        else if (e.name == "TANGENT" && e.index == 0)
            in.stream = D4GameStream::Tangent;
        else if (e.name == "COLOR" && e.index <= 1)
            in.stream = D4GameStream::Color;
        else if (e.name == "BLENDINDICES" && e.index == 0)
            in.stream = D4GameStream::BoneIndices;
        else if (e.name == "BLENDWEIGHT" && e.index == 0)
            in.stream = D4GameStream::BoneWeights;
        else if (e.name == "TEXCOORD" && e.index >= 2)
            in.stream = D4GameStream::Instance;
        else {
            if (missing)
                *missing = e.name + std::to_string(e.index);
            return std::nullopt;
        }
        out.push_back(std::move(in));
    }
    return out;
}

u32 D4GameTargetCount(std::span<const u8> dxbc) {
    u32 n = 0;
    for (const SigElement& e : Signature(dxbc, "OSG1"))
        n += e.name == "SV_Target";
    return n;
}

const char* D4EngineFallback(i32 slot) {
    switch (slot) {
    case 1: case 11: case 13: case 15: case 17: case 43: case 45:
        return "MidGrey122";
    case 2: case 110:
        return "default_lightmap";
    case 3: case 47: case 48: case 49: case 50: case 51: case 52: case 199: case 212: case 213: case 214:
        return "flat_NM";
    case 54: case 56: case 148:
        return "transparent_black";
    case 62: case 112: case 113: case 114: case 115: case 195: case 218: case 219: case 220:
        return "roughness_default";
    case 63: case 116: case 117: case 118: case 119: case 196:
        return "metalness_default";
    case 65:
        return "skylight_default";
    case 81: case 120: case 121: case 122: case 123: case 215: case 216: case 217:
        return "ao_default";
    case 86: case 192: case 201: case 202: case 203: case 204:
        return "emissive_default";
    case 88: case 108: case 109:
        return "black";
    case 96: case 135:
        return "OpaqueWhite";
    case 104:
        return "translucency_default";
    case 205: case 206: case 207: case 208: case 209:
        return "porosity_default";
    default:
        return nullptr;
    }
}

std::vector<u8> D4NoiseTexels() {
    constexpr i32 kSize = 256;
    // Noise2D_InitTable_q's multiply-with-carry, row-major in [0, 1); the
    // game's x is the milliseconds since boot, its carry 666.
    std::vector<f32> table(kSize * kSize);
    u32 x = 1, c = 666;
    for (f32& t : table) {
        const u64 next = 1791398085ull * x + c;
        x = static_cast<u32>(next);
        c = static_cast<u32>(next >> 32);
        t = static_cast<f32>(x * 0x1p-32);
    }
    const auto at = [&](i32 row, i32 col) { return table[(row & (kSize - 1)) * kSize + (col & (kSize - 1))]; };
    // Noise2D_Bilinear_q, mirrored about 0.
    const auto noise = [&](f32 px, f32 py) {
        const f32 ax = std::fabs(px), ay = std::fabs(py);
        const i32 x0 = static_cast<i32>(ax), y0 = static_cast<i32>(ay);
        const f32 fx = ax - static_cast<f32>(x0), fy = ay - static_cast<f32>(y0);
        return fy * fx * at(y0, x0) + (1.0f - fy) * fx * at(y0 - 1, x0) + fy * (1.0f - fx) * at(y0, x0 - 1) +
               (1.0f - fy) * (1.0f - fx) * at(y0 - 1, x0 - 1);
    };
    std::vector<u8> out(size_t(kSize) * kSize * 4);
    for (i32 r = 0; r < kSize; ++r) {
        for (i32 i = 0; i < kSize; ++i) {
            u8* texel = &out[(size_t(r) * kSize + i) * 4];
            const f32 fi = static_cast<f32>(i), fr = static_cast<f32>(r);
            texel[0] = static_cast<u8>(255.0f * noise(fi - 0.5f, fr - 0.5f));
            texel[1] = static_cast<u8>(255.0f * noise(fi - 0.5f, fr + 0.5f));
            texel[2] = static_cast<u8>(255.0f * noise(fi + 0.5f, fr - 0.5f));
            texel[3] = static_cast<u8>(255.0f * noise(fi + 0.5f, fr + 0.5f));
        }
    }
    return out;
}

static D4GameTexture SharedTextureFor(const sno::d4::Game& game, const sno::d4::Material& material,
                                      const sno::d4::ShaderPass& pass, i32 slot) {
    using Kind = D4GameTexture::Kind;
    if (slot == kSlotExposure)
        return {Kind::Exposure};
    if (slot == kSlotBlueNoise)
        return {Kind::BlueNoise};
    if (slot == kSlotSceneDepth)
        return {Kind::SceneDepth};
    if (slot == kSlotRipples)
        return {Kind::Ripples};
    if (slot == kSlotFroxelFog)
        return {Kind::Volume};
    if (slot == kSlotPigment)
        return {Kind::Pigment};
    if (slot == kSlotNavmesh)
        return {Kind::Navmesh};
    if (slot == kSlotSplitSum)
        return {Kind::SplitSum};
    if (slot == kSlotEnvironment)
        return {Kind::Environment};
    if (slot == kSlotLocalProbe0 || slot == kSlotLocalProbe1)
        return {Kind::LocalProbe};
    if (pass.layer == 22 || pass.layer == 18) {
        if (slot == kSlotRefraction)
            return {Kind::Refraction};
        if (slot == kSlotRefractionNormal)
            return {Kind::RefractionNormal};
    }
    if (const i32 id = sno::d4::textureFor(material, pass, slot); id >= 0)
        return {Kind::Sno, id};
    if (slot == kSlotNoise)
        return {Kind::Noise};
    if (slot == kSlotColorTable)
        return {Kind::ColorTable};
    if (const char* name = D4EngineFallback(slot))
        if (const sno::TocEntry* e = game.find(sno::SnoGroup::Texture, name))
            return {Kind::Sno, e->snoId};
    // Material_BindFallbackTexture_q (0x140E55A40) binds nothing for the rest
    // (87, 98-100, 105, 149, 150, 240): they read zero.
    return {};
}

D4GameTexture D4GameTextureFor(const sno::d4::Game& game, const sno::d4::Material& material,
                               const sno::d4::ShaderPass& pass, i32 slot) {
    D4GameTexture out = SharedTextureFor(game, material, pass, slot);
    out.persona = D4PersonaTextureOf(material, pass, slot);
    return out;
}

D4EngineSampler D4EngineSamplerOf(i32 id) {
    D4EngineSampler s;
    switch (id) {
    case 0: s.point = true; break;
    case 1: s.point = true, s.clampU = s.clampV = false; break;
    case 2: s.mipPoint = true; break;
    case 3: s.mipPoint = true, s.clampU = s.clampV = false; break;
    case 5: s.clampU = s.clampV = false; break;
    case 6: case 12: s.anisotropic = true; break;
    case 7: case 13: s.anisotropic = true, s.clampU = s.clampV = false; break;
    case 8: s.comparison = true; break;
    case 9: s.point = true; break; // the depth sampler
    case 10: s.mipPoint = true, s.clampV = false; break;
    case 11: s.mipPoint = true, s.clampU = false; break;
    default: break; // 4 and the rest: trilinear clamp
    }
    return s;
}

namespace {

std::vector<u8> ReadBlueNoise(const sno::d4::Game& game) {
    const sno::TocEntry* e = game.find(sno::SnoGroup::Texture, "BlueNoise_0");
    const auto bytes = e ? game.read(*e) : std::nullopt;
    if (!bytes)
        return {};
    textures::tex::Parser parser;
    const auto decoded = parser.parse(bytes->meta, bytes->payload, bytes->paylow, nullptr);
    if (!decoded || decoded->width() != kD4BlueNoiseSize || decoded->height() != kD4BlueNoiseSize)
        return {};
    const textures::Texture flat = decoded->copyAsFormat(textures::PixelFormat::RGBA8);
    const std::span<const u8> level = flat.mipData(0, 0);
    constexpr usize kBytes = static_cast<usize>(kD4BlueNoiseSize) * kD4BlueNoiseSize * 4;
    return level.size() < kBytes ? std::vector<u8>{} : std::vector<u8>(level.begin(), level.begin() + kBytes);
}

} // namespace

std::shared_ptr<const D4GameLightPrograms> BuildD4GameLightPrograms(const sno::d4::Game& game, std::string* why) {
    auto out = std::make_shared<D4GameLightPrograms>();
    std::string reason;
    const auto read = [&](const char* name, D4GameScreenProgram& p) {
        const sno::TocEntry* e = game.find(sno::SnoGroup::Shader, name);
        const auto shader = e ? game.shader(e->snoId) : std::nullopt;
        auto file = e ? game.parse(e->snoId) : nullptr;
        if (!shader || shader->passes.empty() || shader->passes[0].perms.empty() || !file) {
            reason = std::string("no shader ") + name;
            return false;
        }
        p.vs = sno::d4::shaderProgram(*file, 0, 0, 0);
        p.ps = sno::d4::shaderProgram(*file, 0, 0, 1);
        p.slots = shader->passes[0].perms[0].programs[1].slots;
        p.samplers = shader->passes[0].perms[0].programs[1].samplers;
        out->files.push_back(std::move(file));
        if (p.vs.empty() || p.ps.empty()) {
            reason = std::string("no program in ") + name;
            return false;
        }
        return true;
    };
    if (!read("ibl_splitsum_generate", out->splitSum) || !read("gbuffer_light_ibl_env", out->iblEnv) ||
        !read("gbuffer_light_ibl_env_sh", out->iblEnvSh) || !read("gbuffer_light_dir_shadow_cascade", out->sun) ||
        !read("gbuffer_light_monster_cyl", out->character) || !read("gbuffer_light_point", out->point) ||
        !read("gbuffer_light_spot", out->spot) || !read("gbuffer_light_capsule", out->capsule) ||
        !read("PostFX ToneMap DisplayMap", out->display)) {
        if (why)
            *why = reason;
        return nullptr;
    }
    if (!read("v15 PostFX Distortion", out->distortion) || !read("PostFX Distortion Copy", out->distortionCopy) ||
        !read("PostFX Object Motion Blur", out->motionBlur) ||
        !read("PostFX Motion Blur Dilate", out->motionBlurDilate))
        std::fprintf(stderr, "[d4] no distortion or motion blur: %s\n", reason.c_str());
    {
        constexpr const char* kClut = "PostFX Build CLUT BT709";
        const sno::TocEntry* e = game.find(sno::SnoGroup::Shader, kClut);
        const auto shader = e ? game.shader(e->snoId) : std::nullopt;
        auto file = e ? game.parse(e->snoId) : nullptr;
        if (!shader || shader->passes.empty() || shader->passes[0].perms.empty() || !file) {
            if (why)
                *why = std::string("no shader ") + kClut;
            return nullptr;
        }
        out->clut.cs = sno::d4::shaderProgram(*file, 0, 0, 2);
        out->clut.slots = shader->passes[0].perms[0].programs[2].slots;
        out->clut.samplers = shader->passes[0].perms[0].programs[2].samplers;
        out->files.push_back(std::move(file));
        if (out->clut.cs.empty()) {
            if (why)
                *why = std::string("no program in ") + kClut;
            return nullptr;
        }
    }
    // The table's level 0, raw: 64³ texels of 8 bytes.
    constexpr usize kLutBytes = 64 * 64 * 64 * 8;
    const sno::TocEntry* lut = game.find(sno::SnoGroup::Texture, "postfx_identity_lut");
    const auto bytes = lut ? game.read(*lut) : std::nullopt;
    const std::vector<u8>* level = bytes ? (bytes->payload.empty() ? &bytes->paylow : &bytes->payload) : nullptr;
    if (!level || level->size() < kLutBytes) {
        if (why)
            *why = "no postfx_identity_lut";
        return nullptr;
    }
    out->identityLut.assign(level->begin(), level->begin() + kLutBytes);
    out->blueNoise = ReadBlueNoise(game);
    if (out->blueNoise.empty())
        std::fprintf(stderr, "[d4] no blue noise: the dithers cut at their middle\n");
    if (const auto av = sno::d4::readAvRenderSettings(game)) {
        const auto& [albedo, rim, scatter] = std::tie(av->hairAlbedo, av->hairRim, av->hairScatter);
        out->lightSettings = {av->translucencyNormalOffset,
                              {albedo[0], albedo[1], albedo[2], albedo[3]},
                              {rim[0], rim[1], rim[2], rim[3]},
                              {scatter[0], scatter[1], 0.0f, 0.0f}};
        out->taaOpaque = av->taaOpaque;
        out->taaTransparent = av->taaTransparent;
    }
    return out;
}

namespace {

// @p material's draw under its shader's pass @p passIndex.
std::shared_ptr<D4GameMaterial> BuildPass(const sno::d4::Game& game, const sno::d4::Material& material,
                                          const sno::d4::Shader& shader, u32 passIndex, D4Family family,
                                          const Vector3f& boundsMin, const Vector3f& boundsMax, std::string* why) {
    const auto fail = [&](std::string reason) -> std::shared_ptr<D4GameMaterial> {
        if (why)
            *why = std::move(reason);
        return nullptr;
    };
    const sno::d4::ShaderPass& pass = shader.passes[passIndex];
    const sno::d4::ShaderPerm* perm = pass.perm(sno::d4::permutationFlags(material, pass));
    if (!perm)
        return fail("no permutation");
    auto out = std::make_shared<D4GameMaterial>();
    out->file = game.parse(shader.snoId);
    out->shaderSno = shader.snoId;
    out->pass = passIndex;
    out->perm = static_cast<u32>(perm - pass.perms.data());
    out->layer = pass.layer;
    out->family = family;
    if (!out->file)
        return fail("no shader file");
    out->vs = sno::d4::shaderProgram(*out->file, passIndex, out->perm, 0);
    out->ps = sno::d4::shaderProgram(*out->file, passIndex, out->perm, 1);
    if (out->vs.empty() || out->ps.empty())
        return fail("no program");
    out->vsProgram = D4ProgramId(out->vs);
    out->psProgram = D4ProgramId(out->ps);
    out->meshUvs = D4RetailReadsMeshUvs(out->vsProgram);
    out->tree = D4RetailReadsTree(out->vsProgram);
    // A particle's or a trail's vertex is the game's record, which the CPU
    // builds as the game does (kD4RetailGameStreams), not the adapter's.
    if (!D4ReadsEffectRecord(family)) {
        std::string missing;
        auto inputs = D4GameInputs(out->vs, &missing);
        if (!inputs)
            return fail("no stream for " + missing);
        out->inputs = std::move(*inputs);
    }
    out->instanced = std::any_of(out->inputs.begin(), out->inputs.end(),
                                 [](const D4GameInput& in) { return in.stream == D4GameStream::Instance; });
    out->targets = D4GameTargetCount(out->ps);
    out->uvSlots = perm->uvSlots;
    out->flipbookSlots = perm->flipbookSlots;
    for (const sno::d4::UsedValue& v : pass.scalars)
        out->scalarValues.push_back(v.value);
    for (const sno::d4::UsedValue& v : pass.vectors)
        out->vectorValues.push_back(v.value);
    out->rows = BuildD4GameMaterialRows(material, pass, *perm, boundsMin, boundsMax);
    FillD4GameActorData(out->rows.actor, game, pass);
    for (const i32 slot : perm->programs[1].slots)
        out->textures.push_back(D4GameTextureFor(game, material, pass, slot));
    out->samplers = perm->programs[1].samplers;
    for (const i32 slot : perm->programs[0].slots)
        out->vsTextures.push_back(D4GameTextureFor(game, material, pass, slot));
    out->vsSamplers = perm->programs[0].samplers;
    out->cull = pass.state.cull;
    out->depthWrite = pass.state.depthWrite;
    out->depthFunc = pass.state.depthFunc;
    out->depthBias = static_cast<i32>(pass.state.depthBias);
    out->slopeBias = pass.state.slopeBias;
    out->colorWrite = pass.state.blend.empty() ||
        std::any_of(pass.state.blend.begin(), pass.state.blend.end(),
                    [](const sno::d4::BlendTarget& b) { return b.writeMask != 0; });
    for (usize i = 0; i < std::min(pass.state.blend.size(), out->blends.size()); ++i) {
        out->blends[i] = D4BlendOf(pass.state.blend[i]);
        out->blended = out->blended || out->blends[i].enable;
    }
    out->prePass = D4DrawsAtPrePassDepth(pass);
    const sno::d4::StencilState& st = pass.state.stencil;
    out->stencil = {st.enable,      st.ref,           st.readMask,           st.writeMask,
                    st.front.func, st.front.fail, st.front.depthFail, st.front.pass};
    return out;
}

} // namespace

i32 D4MediumShader(const sno::d4::Game& game, const sno::d4::ShaderMap& map, u32 state,
                   std::span<const sno::d4::ShaderMapOverrideDef> states) {
    if (state == kD4NoShaderMapState)
        return map.medium;
    const auto def = std::find_if(states.begin(), states.end(), [&](const auto& d) { return d.value == state; });
    if (def == states.end())
        return map.medium;
    const auto own = game.shader(map.medium);
    const auto holds = [&](const auto& list, auto key) {
        return std::any_of(list.begin(), list.end(), [&](const auto& e) { return key(e) == state; });
    };
    if (map.disableEffects) {
        // The map takes no ShaderFX, so the state swaps, unless the shader
        // refuses its ShaderFX: then the game drops the state.
        if (def->hasEffect && own &&
            (own->refusesEffects || holds(own->disabledEffects, [](u32 s) { return s; })))
            return map.medium;
    } else if (def->hasEffect || (own && holds(own->remappedEffects, [](const auto& r) { return r.first; }))) {
        // A ShaderFX, or nothing when the shader refuses it.
        return map.medium;
    }
    for (const sno::d4::ShaderOverride& o : map.overrides)
        if (o.id == state && o.medium >= 0)
            return o.medium;
    return map.medium;
}

std::shared_ptr<const D4GameMaterial> BuildD4GameMaterial(const sno::d4::Game& game, const sno::d4::Material& material,
                                                          i32 shaderId, u32 pass, D4Family family,
                                                          const Vector3f& boundsMin, const Vector3f& boundsMax,
                                                          std::string* why) {
    if (family == D4Family::NotDrawn)
        return nullptr;
    const auto shader = game.shader(shaderId);
    if (!shader || pass >= shader->passes.size()) {
        if (why)
            *why = "no shader";
        return nullptr;
    }
    auto out = BuildPass(game, material, *shader, pass, family, boundsMin, boundsMax, why);
    if (const i32 depth = D4DepthPassOf(*shader, pass); out && depth >= 0)
        out->depthPass =
            BuildPass(game, material, *shader, static_cast<u32>(depth), family, boundsMin, boundsMax, nullptr);
    return out;
}

void MoveD4GameMaterial(const D4GameMaterial& m, const particle::d4::MaterialMotion* motion, D4CbCommon& common,
                        D4CbMatTex& matTex, D4CbActor& actor) {
    if (!motion)
        return;
    auto* floats = reinterpret_cast<f32*>(common.data());
    for (usize i = 0; i < m.scalarValues.size() && 40 + i < 36 * 4; ++i)
        if (const Vector4f* v = motion->ValueOf(m.scalarValues[i]))
            floats[40 + i] = v->x;
    for (usize j = 0; j < m.vectorValues.size() && 36 + j < 70; ++j)
        if (const Vector4f* v = motion->ValueOf(m.vectorValues[j]))
            common[36 + j] = *v;
    for (usize k = 0; k < m.uvSlots.size() && k < kD4CbMatTexRows / 4; ++k)
        if (const auto* t = motion->TextureAt(m.uvSlots[k])) {
            matTex[4 * k] = {t->rows[0], t->rows[1], 0.0f, t->rows[2]};
            matTex[4 * k + 1] = {t->rows[3], t->rows[4], 0.0f, t->rows[5]};
        }
    for (usize f = 0; f < m.flipbookSlots.size() && f < 2; ++f)
        if (const auto* t = motion->TextureAt(m.flipbookSlots[f])) {
            common[72 + f] = t->flipbook;
            (f ? actor[0].z : actor[0].y) = t->frame;
        }
}

std::vector<D4TreeVertex> D4DecodeTreeVertices(const sno::d4::VertexBuffer& vb, u32 first, u32 count) {
    using sno::d4::VertexSemantic;
    std::array<std::vector<Vector4f>, 5> in;
    const VertexSemantic kSemantics[] = {VertexSemantic::Position, VertexSemantic::Uv0, VertexSemantic::Uv1,
                                         VertexSemantic::Uv2, VertexSemantic::Uv3};
    for (usize k = 0; k < in.size(); ++k)
        in[k] = sno::d4::decodeSemantic(vb, kSemantics[k], first, count);
    const auto at = [&](usize k, u32 i) { return i < in[k].size() ? in[k][i] : Vector4f{0.0f, 0.0f, 0.0f, 1.0f}; };
    std::vector<D4TreeVertex> out;
    out.reserve(count);
    for (u32 i = 0; i < count; ++i) {
        const Vector4f t1 = at(2, i);
        out.push_back({at(0, i),
                       at(1, i),
                       {static_cast<u8>(t1.x), static_cast<u8>(t1.y), static_cast<u8>(t1.z), static_cast<u8>(t1.w)},
                       at(3, i),
                       at(4, i)});
    }
    return out;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
