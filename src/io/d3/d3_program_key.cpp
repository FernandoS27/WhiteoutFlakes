#include "io/d3/d3_program_key.h"

#include <whiteout/sno/d3/native/types.h>

#include <cstdio>
#include <cstring>

namespace whiteout::flakes::io {

namespace d3n = ::whiteout::sno::d3::native;

namespace {

// Dumped from the registry at Win 0x148B680 (D3_RENDER_AUDIT/pipeline/tag_registry.json).
constexpr D3ShaderTagInfo kRegistry[] = {
    {0xA0002U, 27, 0x00000000U, "TAG_VS_ENABLE_SKINNING"},
    {0xA0003U, 2, 0x00000003U, "TAG_VS_NUM_BONE_WEIGHTS"},
    {0xA0005U, 55, 0x00000000U, "TAG_VS_EDGEALPHA"},
    {0xA0006U, 27, 0x00000000U, "TAG_VS_LIGHTMAP"},
    {0xA000AU, 2, 0x00000000U, "TAG_VS_NUM_DIRECTIONAL_LIGHTS"},
    {0xA0008U, 2, 0x00000001U, "TAG_VS_NUM_POINT_LIGHTS"},
    {0xA0009U, 2, 0x00000000U, "TAG_VS_NUM_SPOT_LIGHTS"},
    {0xA000CU, 2, 0x00000001U, "TAG_VS_NUM_CYLINDRICAL_LIGHTS"},
    {0xA000DU, 2, 0x00000007U, "TAG_VS_NUM_POINT_LINEAR_LIGHTS"},
    {0xA0007U, 27, 0x00000001U, "TAG_VS_ENABLE_FOGGING"},
    {0xA0004U, 0, 0x3F800000U, "TAG_VS_TIMER_PERIOD"},
    {0xA000EU, 62, 0x00000000U, "TAG_VS_MATERIAL_FUNC"},
    {0xA000FU, 27, 0x00000001U, "TAG_VS_LIGHTING"},
    {0xA0022U, 27, 0x00000000U, "TAG_VS_GLOSSY"},
    {0xA0023U, 27, 0x00000000U, "TAG_VS_TINT"},
    {0xA0024U, 27, 0x00000000U, "TAG_VS_MASK"},
    {0xA0025U, 27, 0x00000000U, "TAG_VS_SHADOW_SELF"},
    {0xA0026U, 27, 0x00000000U, "TAG_VS_GLOW"},
    {0xA0027U, 0, 0x3DCCCCCDU, "TAG_VS_FRESNEL_BIAS"},
    {0xA0028U, 0, 0x40A00000U, "TAG_VS_FRESNEL_POWER"},
    {0xA000BU, 2, 0x00000004U, "TAG_VS_NUM_WAVES"},
    {0xA0010U, 61, 0x00000001U, "TAG_VS_TEXCOORD0_FUNC"},
    {0xA0011U, 61, 0x00000001U, "TAG_VS_TEXCOORD1_FUNC"},
    {0xA0012U, 61, 0x00000001U, "TAG_VS_TEXCOORD2_FUNC"},
    {0xA0013U, 61, 0x00000008U, "TAG_VS_TEXCOORD3_FUNC"},
    {0xA0014U, 61, 0x0000000AU, "TAG_VS_TEXCOORD4_FUNC"},
    {0xA0015U, 61, 0x0000000AU, "TAG_VS_TEXCOORD5_FUNC"},
    {0xA0016U, 63, 0x00000000U, "TAG_VS_PS0C_FUNC"},
    {0xA0017U, 63, 0x00000000U, "TAG_VS_PS1C_FUNC"},
    {0xA0018U, 63, 0x00000000U, "TAG_VS_PS2C_FUNC"},
    {0xA0019U, 63, 0x00000000U, "TAG_VS_PS3C_FUNC"},
    {0xA001AU, 63, 0x00000000U, "TAG_VS_PS4C_FUNC"},
    {0xA001BU, 63, 0x00000000U, "TAG_VS_PS5C_FUNC"},
    {0xA001CU, 63, 0x00000000U, "TAG_VS_PS0A_FUNC"},
    {0xA001DU, 63, 0x00000000U, "TAG_VS_PS1A_FUNC"},
    {0xA001EU, 63, 0x00000000U, "TAG_VS_PS2A_FUNC"},
    {0xA001FU, 63, 0x00000000U, "TAG_VS_PS3A_FUNC"},
    {0xA0020U, 63, 0x00000000U, "TAG_VS_PS4A_FUNC"},
    {0xA0021U, 63, 0x00000000U, "TAG_VS_PS5A_FUNC"},
    {0xA0029U, 2, 0x00000000U, "TAG_VS_SHADER_MODEL"},
    {0xA002AU, 27, 0x00000000U, "TAG_VS_USES_SHADOWS"},
    {0xA002BU, 64, 0x00000000U, "TAG_VS_PMA_FUNC"},
    {0xA002CU, 27, 0x00000000U, "TAG_VS_CLOTH"},
    {0xA002DU, 27, 0x00000000U, "TAG_VS_CLOTH_SINGLE_SIDED"},
    {0xA002EU, 27, 0x00000000U, "TAG_VS_FLOAT_TEX_COORD"},
    {0xA002FU, 27, 0x00000000U, "TAG_VS_HERO_TINT"},
    {0xA0030U, 27, 0x00000000U, "TAG_VS_ENABLE_DEFORM"},
    {0xA0031U, 27, 0x00000000U, "TAG_VS_WEATHER_SCALES_DEFORM"},
    {0xA0032U, 27, 0x00000000U, "TAG_VS_DIFF_ALPHA_IS_GLOSS"},
    {0xA0033U, 2, 0x00000000U, "TAG_VS_SHADOW_ENABLED"},
    {0xA0034U, 2, 0x00000000U, "TAG_VS_SHADOW_TECHNIQUE"},
    {0xA0035U, 2, 0x00000000U, "TAG_VS_ALPHATESTFUNC"},
    {0xA0036U, 65, 0x00000001U, "TAG_VS_VB_FORMAT"},
    {0xA0037U, 27, 0x00000000U, "TAG_VS_USES_TANGENTS"},
    {0xA0038U, 2, 0x00000000U, "TAG_VS_TRANSPARENT_ALPHA_TO_ONE"},
    {0xA0039U, 27, 0x00000001U, "TAG_VS_MESH_LIGHTING"},
    {0xA003AU, 2, 0x00000000U, "TAG_VS_ALPHA_TO_COVERAGE"},
    {0xA003BU, 27, 0x00000000U, "TAG_VS_ENABLE_NEAR_FADE_IN"},
    {0xA003CU, 27, 0x00000000U, "TAG_VS_PERPIXEL_LIGHTING"},
    {0xA003DU, 27, 0x00000000U, "TAG_VS_FLIP_NORMAL_BACKFACE"},
    {0xA003EU, 27, 0x00000000U, "TAG_VS_SSAO"},
    {0xA003FU, 27, 0x00000000U, "TAG_VS_EARLY_DEPTH_STENCIL"},
    {0xA0040U, 140, 0xFFFFFFFFU, "TAG_VS_OUTPUT_FORMAT"},
};
static_assert(sizeof(kRegistry) / sizeof(kRegistry[0]) == 63);

constexpr u32 kTagShaderModel = 0xA0029;
constexpr u32 kTagUsesShadows = 0xA002A;
constexpr u32 kTagShadowEnabled = 0xA0033;
constexpr u32 kTagShadowTechnique = 0xA0034;
constexpr u32 kTagAlphaTestFunc = 0xA0035;

void Mix(u32& a, u32& b, u32& c) {
    a = (a - b - c) ^ (c >> 13);
    b = (b - c - a) ^ (a << 8);
    c = (c - a - b) ^ (b >> 13);
    a = (a - b - c) ^ (c >> 12);
    b = (b - c - a) ^ (a << 16);
    c = (c - a - b) ^ (b >> 5);
    a = (a - b - c) ^ (c >> 3);
    b = (b - c - a) ^ (a << 10);
    c = (c - a - b) ^ (b >> 15);
}

const d3n::ShaderTagMapEntry* FindTag(const d3n::RenderPass& pass, u32 id) {
    for (const auto& t : pass.arShaderParams)
        if (t.dwTagId == id)
            return &t;
    return nullptr;
}

} // namespace

std::span<const D3ShaderTagInfo> D3ShaderTagRegistry() {
    return kRegistry;
}

u32 D3Lookup2(std::string_view key, u32 initval) {
    const auto* k = reinterpret_cast<const u8*>(key.data());
    u32 len = static_cast<u32>(key.size());
    u32 a = 0x9E3779B9u, b = 0x9E3779B9u, c = initval;
    while (len >= 12) {
        a += k[0] | (u32{k[1]} << 8) | (u32{k[2]} << 16) | (u32{k[3]} << 24);
        b += k[4] | (u32{k[5]} << 8) | (u32{k[6]} << 16) | (u32{k[7]} << 24);
        c += k[8] | (u32{k[9]} << 8) | (u32{k[10]} << 16) | (u32{k[11]} << 24);
        Mix(a, b, c);
        k += 12;
        len -= 12;
    }
    // The engine adds the length LEFT after the 12-byte blocks where Jenkins'
    // lookup2 adds the whole length; the two agree below 12 bytes only.
    c += len;
    switch (len) {
    case 11: c += u32{k[10]} << 24; [[fallthrough]];
    case 10: c += u32{k[9]} << 16; [[fallthrough]];
    case 9: c += u32{k[8]} << 8; [[fallthrough]];
    case 8: b += u32{k[7]} << 24; [[fallthrough]];
    case 7: b += u32{k[6]} << 16; [[fallthrough]];
    case 6: b += u32{k[5]} << 8; [[fallthrough]];
    case 5: b += k[4]; [[fallthrough]];
    case 4: a += u32{k[3]} << 24; [[fallthrough]];
    case 3: a += u32{k[2]} << 16; [[fallthrough]];
    case 2: a += u32{k[1]} << 8; [[fallthrough]];
    case 1: a += k[0]; break;
    default: break;
    }
    Mix(a, b, c);
    return c;
}

std::string D3ProgramDefines(const d3n::RenderPass& pass, bool vertexShader,
                             const D3EngineConfig& config) {
    // The "Set Internally" tags (`sub_5785B0`) win over whatever the pass
    // authored; the alpha-test function is the pass's own render state.
    const auto& rp = pass.tRenderParams;
    const auto* usesShadows = FindTag(pass, kTagUsesShadows);
    const bool shadowsOn = config.shadows && usesShadows && usesShadows->dwValue != 0;
    auto internalValue = [&](u32 id, u32& out) {
        switch (id) {
        case kTagShaderModel: out = config.shaderModel; return true;
        case kTagAlphaTestFunc:
            out = rp.dwAlphaTestEnable ? static_cast<u32>(rp.dwAlphaFunc) : 0u;
            return true;
        case kTagShadowEnabled: out = shadowsOn ? 1u : 0u; return true;
        case kTagShadowTechnique: out = shadowsOn ? config.shadowTechnique : 0u; return true;
        default: return false;
        }
    };

    std::string out;
    out.reserve(2048);
    char line[160];
    for (const auto& r : kRegistry) {
        // Shadows are a pixel-only axis: the VS list skips both tags.
        if (vertexShader && (r.id == kTagShadowEnabled || r.id == kTagShadowTechnique))
            continue;
        u32 raw = r.defaultValue;
        if (!internalValue(r.id, raw))
            if (const auto* t = FindTag(pass, r.id))
                raw = t->dwValue;
        if (r.type == 0 || r.type == 1) {
            f32 f;
            std::memcpy(&f, &raw, sizeof f);
            std::snprintf(line, sizeof line, "// %s = %f\n", r.name, static_cast<double>(f));
        } else if (r.type == 27) {
            std::snprintf(line, sizeof line, "// %s = %d\n", r.name, raw ? 1 : 0);
        } else {
            std::snprintf(line, sizeof line, "// %s = %d\n", r.name, static_cast<i32>(raw));
        }
        out += line;
    }
    out += "// TAG_VS_MAX_BONES_PER_PASS = 45\n";
    return out;
}

D3ProgramKey D3ProgramKeyFor(const d3n::Shaders& shaders, u32 pass, const D3EngineConfig& config) {
    D3ProgramKey key;
    if (pass >= shaders.arRenderPasses.size())
        return key;
    const auto& p = shaders.arRenderPasses[pass];
    auto hash = [&](bool vs) {
        u32 h = D3Lookup2(vs ? "VS" : "PS", 0);
        h = D3Lookup2(p.szEffectFile, h);
        h = D3Lookup2(vs ? p.szVertexShaderEntry : p.szPixelShaderEntry, h);
        return D3Lookup2(D3ProgramDefines(p, vs, config), h);
    };
    key.psHash = hash(false);
    key.vsHash = hash(true);
    return key;
}

std::string D3CompiledShaderPath(std::string_view shadersName, u32 hash, bool vertexShader) {
    char tail[32];
    std::snprintf(tail, sizeof tail, "_%08X.%s", hash, vertexShader ? "vscod" : "pscod");
    std::string out = "Windows\\CompiledShader\\";
    out += shadersName;
    out += tail;
    return out;
}

} // namespace whiteout::flakes::io
