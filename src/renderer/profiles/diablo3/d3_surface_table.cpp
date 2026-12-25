#include "renderer/profiles/diablo3/d3_surface_table.h"

#include "core/draw_list.h"
#include "io/d3/d3_effect_resolver.h"
#include "io/d3/d3_model_adapter.h"
#include "io/d3/d3_sno_cache.h"

#include <whiteout/sno/d3/native/geometry.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo3 {

namespace {

using ::whiteout::flakes::io::D3SubObjectRef;
using ::whiteout::flakes::io::D3TextureRef;

// MaterialColors::dwMaterialFlags, read as render flags ONLY for a sub-object
// whose ShaderMap does not resolve. The engine reads the field's low twelve
// bits as a draw priority (D3DrawPriority) and nothing else; these bits are a
// viewer's guess for the 59 drawn sub-objects with no pass at all.
enum : u32 {
    kMatFlagAlphaBlend = 0x1u,
    kMatFlagAlphaTest = 0x2u,
    kMatFlagTwoSided = 0x4u,
};

using ::whiteout::flakes::io::D3ReadStageArg;
using ::whiteout::flakes::io::D3ReadUvXform;
using ::whiteout::flakes::io::D3SlotIsAlphaMask;
using ::whiteout::flakes::io::D3SlotOfType;
using ::whiteout::flakes::io::D3TextureTypeOf;
using ::whiteout::flakes::io::D3TypeBit;
using ::whiteout::flakes::io::D3UvMode;
using ::whiteout::flakes::io::D3UvTransformIdForType;

using ::whiteout::flakes::io::kD3OpaqueTagChain;

/// The shader-variant tag that turns the light block off -- TAG_VS_LIGHTING,
/// "Enable Lighting", in the tag registry the Windows build ships at
/// 0x148B680. Its neighbours are the five per-type light counts
/// Render_EnsureShaderVariant clamps to 16 (0xA0008 TAG_VS_NUM_POINT_LIGHTS,
/// 0xA0009 spot, 0xA000A directional, 0xA000C cylindrical, 0xA000D
/// point-linear); this one sits just above them and gates the lot.
constexpr u32 kD3TagLightingEnable = 0xA000Fu;

/// `TAG_VS_EDGEALPHA`, "Vertex Alpha Function" -- what `vs_legacy` writes into
/// COLOR0.a. See D3PassState::edgeAlpha for the five shipped values.
constexpr u32 kD3TagEdgeAlpha = 0xA0005u;

/// The tag the back pass of a two-sided pair raises. Measured over all 1,507
/// corpus `.shd`: worth 1 on exactly 12 passes and 0 on 15, and every one of
/// the twelve is pass 1 of a `cloth_*` shader culling CCW against a pass 0
/// culling CW. It is the flip-the-normal switch, which is what the second draw
/// is for -- and the registry agrees to the word: TAG_VS_FLIP_NORMAL_BACKFACE,
/// "Flip Normal (BackFace)".
constexpr u32 kD3TagBackFacePass = 0xA003Du;

/// The tag that selects a `_pma` program's output form -- TAG_VS_PMA_FUNC,
/// "PMA Func" -- 1 = premultiply and invert the alpha, 2 = premultiply and
/// write 1. Measured over the corpus's
/// 1,831 passes: present with value 1 on 43, 2 on 13, 0 on 4, and 55 of those
/// 56 live values sit on a pass whose blend src is 11 (BLENDFACTOR). The two
/// `src == 11` passes that carry no tag are read from the dst instead.
constexpr u32 kD3TagPremultipliedAlpha = 0xA002Bu;

/// The blend factor the engine's own enum reserves for the constant, and the
/// constant `sub_73D580` hard-codes beside it: 0x00FFFFFF -- (1, 1, 1) for the
/// colour and 0 for the alpha.
constexpr u32 kD3BlendFactorConstant = 11u;

/// @brief The premultiplied-alpha mode for a pass, or 0.
///
/// See D3PassState::pmaMode. The dst factor decides between the two forms that
/// carry no tag, because it is what the shipped program is written against:
/// `dst = SRCALPHA` needs the inverted alpha, `dst = INVSRCALPHA` does not.
u32 D3PmaModeOf(const d3n::RenderPass& pass, u32 blendSrc, u32 blendDst) {
    if (blendSrc != kD3BlendFactorConstant)
        return 0;
    for (const auto& t : pass.arShaderParams)
        if (t.dwTagId == kD3TagPremultipliedAlpha && t.dwValue == 2u)
            return 2;
    return blendDst == 5u ? 1u : 3u;
}

/// TAG_VS_TIMER_PERIOD, the float period `randFloat.zw` cycles over.
constexpr u32 kD3TagTimerPeriod = 0xA0004u;

const d3n::ShaderTagMapEntry* FindTag(const d3n::RenderPass& pass, u32 id) {
    for (const auto& t : pass.arShaderParams) {
        if (t.dwTagId == id)
            return &t;
    }
    return nullptr;
}

/// @brief Does this sub-object carry no vertex colour at all?
///
/// The level bake, absent. Stops at the first non-zero: a graded mesh answers
/// on its first vertex and only a genuinely blank one walks the whole array.
bool VertexColorAllBlack(const d3n::SubObject& sub) {
    for (const auto& v : sub.arVertices) {
        const auto c = d3n::vertexColor(v);
        if (c.r != 0 || c.g != 0 || c.b != 0)
            return false;
    }
    return true;
}

i32 TextureIdOf(std::span<const D3TextureRef> textures, i32 sno, bool cube = false) {
    for (usize i = 0; i < textures.size(); ++i) {
        if (textures[i].snoId == sno && textures[i].cube == cube)
            return static_cast<i32>(i);
    }
    return -1;
}

// The verbatim 4x4 of UV mode 1. An all-zero block is what an entry with no
// authored matrix carries, and uploading it would collapse every texture
// coordinate to the origin.
bool UvMatrixOf(const d3n::MaterialTextureEntry& e, Matrix44f& out) {
    const Vector4f rows[4] = {e.vUvRow0, e.vUvRow1, e.vUvRow2, e.vUvRow3};
    bool authored = false;
    for (const Vector4f& v : rows) {
        if (v.x != 0.0f || v.y != 0.0f || v.z != 0.0f || v.w != 0.0f)
            authored = true;
    }
    if (!authored)
        return false;
    out = Matrix44f::identity();
    for (int r = 0; r < 4; ++r) {
        out.data[r][0] = rows[r].x;
        out.data[r][1] = rows[r].y;
        out.data[r][2] = rows[r].z;
        out.data[r][3] = rows[r].w;
    }
    return true;
}

/// @brief The half of a resolved layer that is the same whether it lands in a
///        named slot or in a `Legacy.fx` chain stage: the texture, its
///        addressing and its UV transform.
///
/// @p uvTransformId is the palette entry the transform names when it moves
/// (D3UvTransformIdForType: keyed by the entry, so every binder agrees).
void FillSlotTexture(D3Slot& slot, const d3n::MaterialTextureEntry& entry, i32 type,
                     std::span<const D3TextureRef> textures, const D3PassState& pass,
                     i32 uvTransformId) {
    slot.rawType = type;
    slot.textureId = TextureIdOf(textures, entry.snoTexture.id);
    // UV set 0 always. The two candidate selectors both turned out to be
    // something else — the field at 0x0C is the transform mode and the one at
    // 0x98 a flags word — and nothing recovered picks a set. Reading either as
    // "set 1" would put every D3 diffuse on the wrong coordinates, and D3
    // authors both sets on every vertex, so nothing about the geometry would
    // say so.
    slot.uvSource = 0;
    // The PASS's address modes for this stage, not the entry's flags word: that
    // word's low bits randomise the scroll phase and say nothing about
    // addressing. See D3PassState::WrapBitsFor.
    slot.wrapFlags = pass.WrapBitsFor(type);

    const auto uv = D3ReadUvXform(entry);
    if (uv.mode == D3UvMode::Matrix) {
        UvMatrixOf(entry, slot.uvTransform);
    } else if (uv.mode == D3UvMode::ScaleRotateScroll) {
        slot.uvTransform = D3UvMatrix(uv, 0.0f);
        if (::whiteout::flakes::io::D3UvPublishes(uv))
            slot.uvTransformId = uvTransformId;
    }
    // Modes 3..6 drive the coordinates from an Anim2D frame table, the camera
    // or a bone; none is reproduced, and identity is what an unreproduced one
    // has to be — 49 entries in the whole corpus. `D3UvAffine` now makes the
    // same choice internally, so the two arms above are belt and braces rather
    // than the only guard: the particle path shared the helper without this
    // switch and scrolled 2,221 mode-0 and mode-3 layers on triples the engine
    // reads for mode 2 alone.
}

bool SameStages(const d3n::RenderPass& a, const d3n::RenderPass& b) {
    if (a.arTextureStages.size() != b.arTextureStages.size())
        return false;
    for (usize i = 0; i < a.arTextureStages.size(); ++i) {
        const auto& x = a.arTextureStages[i];
        const auto& y = b.arTextureStages[i];
        if (x.dwTextureType != y.dwTextureType || x.dwAddressU != y.dwAddressU ||
            x.dwAddressV != y.dwAddressV || x.dwAddressW != y.dwAddressW ||
            x.dwFilter != y.dwFilter || x.flMipMapLodBias != y.flMipMapLodBias)
            return false;
    }
    return true;
}

/// Every RenderParams field but the cull mode. Field by field rather than a
/// memcmp: `bAlphaRef` is a byte between two ints, so the struct has padding
/// a comparison must not read.
bool SameRenderParamsButCull(const d3n::RenderParams& a, const d3n::RenderParams& b) {
    return a.dwZWriteEnable == b.dwZWriteEnable && a.dwZFunc == b.dwZFunc &&
           a.flDepthBias == b.flDepthBias && a.flUnknown10 == b.flUnknown10 &&
           a.dwStencilEnable == b.dwStencilEnable && a.dwStencilFunc == b.dwStencilFunc &&
           a.dwStencilRef == b.dwStencilRef && a.dwStencilPass == b.dwStencilPass &&
           a.dwStencilFail == b.dwStencilFail && a.dwStencilZFail == b.dwStencilZFail &&
           a.dwAlphaTestEnable == b.dwAlphaTestEnable && a.dwAlphaFunc == b.dwAlphaFunc &&
           a.bAlphaRef == b.bAlphaRef && a.dwAlphaToCoverage == b.dwAlphaToCoverage &&
           a.dwFogEnable == b.dwFogEnable && a.dwFillMode == b.dwFillMode &&
           a.dwColorWriteEnable == b.dwColorWriteEnable &&
           a.dwAlphaWriteEnable == b.dwAlphaWriteEnable &&
           a.dwAlphaBlendEnable == b.dwAlphaBlendEnable && a.dwBlendOp == b.dwBlendOp &&
           a.dwSrcBlend == b.dwSrcBlend && a.dwDestBlend == b.dwDestBlend &&
           a.dwConstantColor == b.dwConstantColor;
}

bool SameTagsButBackFace(const d3n::RenderPass& a, const d3n::RenderPass& b) {
    std::map<u32, u32> ta, tb;
    for (const auto& t : a.arShaderParams) {
        if (t.dwTagId != kD3TagBackFacePass)
            ta[t.dwTagId] = t.dwValue;
    }
    for (const auto& t : b.arShaderParams) {
        if (t.dwTagId != kD3TagBackFacePass)
            tb[t.dwTagId] = t.dwValue;
    }
    return ta == tb;
}

} // namespace

/// @brief Is this Shaders one TWO-SIDED draw written as two passes?
///
/// A RenderPass has no two-sided cull state — D3DCULL is {none, CW, CCW} and
/// nothing else — so content that wants a sheet lit from both sides ships the
/// same pass twice, the second with the opposite winding and
/// `kD3TagBackFacePass` raised to negate the normal. Twelve corpus shaders do
/// it, all named `cloth_*`, and Tyrael's cape is one of them.
///
/// The test is deliberately narrow: same programs, same stages, same state, same
/// tags, and the two culls covering both windings. Over the corpus's 293
/// multi-pass shaders that fires on exactly those twelve. Every other
/// multi-pass shader varies its program or its stages too, and is a second
/// effect layer this build still does not draw — collapsing one of those would
/// shade the extra layer with the first pass's program.
///
/// Collapsing rather than submitting twice is exact here because
/// `psD3Standard` already flips the normal on `SV_IsFrontFace`: one cull-none
/// draw shades each triangle the way whichever pass would have claimed it. The
/// one thing it does not keep is the order — the client draws every front face
/// before any back face, and a single draw follows the index buffer — which is
/// visible only where a cloth folds over itself and blends against itself.
bool D3IsTwoSidedPassPair(const d3n::Shaders& sh) {
    if (sh.arRenderPasses.size() != 2)
        return false;
    const auto& a = sh.arRenderPasses[0];
    const auto& b = sh.arRenderPasses[1];
    const u32 ca = static_cast<u32>(a.tRenderParams.dwCullMode);
    const u32 cb = static_cast<u32>(b.tRenderParams.dwCullMode);
    if (!((ca == 2 && cb == 3) || (ca == 3 && cb == 2)))
        return false;
    return a.szEffectFile == b.szEffectFile && a.szVertexShaderEntry == b.szVertexShaderEntry &&
           a.szPixelShaderEntry == b.szPixelShaderEntry && a.dwUnknown00 == b.dwUnknown00 &&
           a.dwUnknown04 == b.dwUnknown04 && a.dwPassFlags == b.dwPassFlags &&
           SameStages(a, b) && SameRenderParamsButCull(a.tRenderParams, b.tRenderParams) &&
           SameTagsButBackFace(a, b);
}

D3PassState D3PassStateFor(const d3n::SubObjectAppearance& variant,
                           ::whiteout::flakes::io::D3SnoCache* cache) {
    return D3PassStateFor(io::D3RuntimeMaterial(variant, cache), cache);
}

D3PassState D3PassStateFor(const d3n::UberMaterial& material,
                           ::whiteout::flakes::io::D3SnoCache* cache) {
    const auto shaders = ::whiteout::flakes::io::D3ResolveShaders(material, cache);
    if (!shaders)
        return {};
    return D3PassStateOf(*shaders, ::whiteout::flakes::io::D3ScenePassIndex(*shaders));
}

D3PassState D3PassStateOf(const d3n::Shaders& shadersAsset) {
    return D3PassStateOf(shadersAsset, 0);
}

D3PassState D3PassStateOf(const d3n::Shaders& shadersAsset, u32 passIndex) {
    D3PassState st;
    const auto* shaders = &shadersAsset;
    if (passIndex >= shaders->arRenderPasses.size())
        return st;

    // ONE pass. A multi-pass Shaders draws the same geometry more than once
    // with complementary colour-write masks (Imperius's wings are 1/0 then
    // 0/1), and reproducing that is a submission change, not a state one — so
    // the extra passes are simply not drawn. The one exception is the
    // DISTORTION pass, which the caller resolves separately because it goes to
    // a different render target: see D3Surface::distortion.
    const auto& pass0 = shaders->arRenderPasses[passIndex];
    const auto& r = pass0.tRenderParams;
    st.resolved = true;
    st.renderPhase = pass0.dwUnknown00;
    st.distortion = st.renderPhase == io::kD3RenderPhaseDistortion;
    st.distortionTwoTex = pass0.szPixelShaderEntry == "ps_distortion2tex";
    // RenderParams, whose every field was named off the Windows 2.8.x build's
    // `sub_5717F0` — it hands each one to a single D3D9 setter, so the map is a
    // reading and not a guess. Three fields are decoded and deliberately not
    // applied, for the reasons D3_MATERIAL_AUDIT.md §2.1 gives: the stencil
    // block (`sub_5717F0` never calls the stencil setters at all),
    // `dwAlphaToCoverage` (inert without MSAA, and this build has none) and
    // `dwFogEnable` (there is no fog here).
    st.constantColor = static_cast<u32>(r.dwConstantColor);
    st.cull = static_cast<u32>(r.dwCullMode);
    st.twoSidedPair = D3IsTwoSidedPassPair(*shaders);
    st.depthWrite = r.dwZWriteEnable != 0;
    st.depthFunc = static_cast<u32>(r.dwZFunc);
    st.depthBias = r.flDepthBias;
    st.fillMode = static_cast<u32>(r.dwFillMode);
    st.colorWrite = r.dwColorWriteEnable != 0;
    st.alphaWrite = r.dwAlphaWriteEnable != 0;
    st.alphaTestEnable = r.dwAlphaTestEnable != 0;
    st.alphaFunc = static_cast<u32>(r.dwAlphaFunc);
    st.alphaRef = r.bAlphaRef;
    st.blendEnable = r.dwAlphaBlendEnable != 0;
    st.blendSrc = static_cast<u32>(r.dwSrcBlend);
    st.blendDst = static_cast<u32>(r.dwDestBlend);
    st.pmaMode = D3PmaModeOf(pass0, st.blendSrc, st.blendDst);
    bool sawHole = false;
    for (const auto& stage : pass0.arTextureStages) {
        st.declaredTypes |= D3TypeBit(stage.dwTextureType);
        if (stage.dwTextureType == 0)
            sawHole = true;
        else
            st.stageHole = st.stageHole || sawHole;
        if (st.stageCount < D3PassState::kMaxStages)
            st.stages[st.stageCount++] = {stage.dwTextureType, io::D3StageWrapBits(stage)};
    }
    st.effectFile = pass0.szEffectFile;
    st.pixelEntry = pass0.szPixelShaderEntry;
    // How many texcoord sets the vertex program emits, from its own tag block,
    // and which uv set each one reads. 10 is the engine's "this slot does not
    // exist"; the rest are collected in program-output order, because that is
    // the order the vertex stage emits them in. This count is also the only
    // thing that says whether a flow shader's fourth texture is a second flow
    // map or nothing at all.
    for (u32 i = 0; i < io::kD3StageArgCount; ++i) {
        const auto* tc = FindTag(pass0, io::kD3TagTexcoordFunc + i);
        const u32 code = tc ? tc->dwValue : io::kD3TexcoordDefault[i];
        if (io::D3TexcoordIsLive(code))
            st.texcoordFunc[st.texcoordCount++] = code;
    }
    // The fixed-function stage block. Present on every Legacy.fx pass and on no
    // other family this reproduces, so reading it needs no effect-file test:
    // a pass either carries the tags or it does not. See D3StageArg.
    //
    // The block is indexed by CONTENT stage -- `arTextureStages` position with
    // the scene-depth stage skipped, which only SoftBillboard.fx declares and
    // always first.
    std::vector<i32> content;
    content.reserve(pass0.arTextureStages.size());
    for (usize i = 0; i < pass0.arTextureStages.size(); ++i) {
        if (pass0.arTextureStages[i].dwTextureType != io::kD3TextureTypeSceneDepth)
            content.push_back(pass0.arTextureStages[i].dwTextureType);
    }
    bool colorSeen = false;
    bool alphaSeen = false;
    for (u32 i = 0; i < io::kD3StageArgCount; ++i) {
        const auto* color = FindTag(pass0, io::kD3TagStageColor + i);
        const auto* alpha = FindTag(pass0, io::kD3TagStageAlpha + i);
        if (!color && !alpha)
            continue;
        st.stageArgs = true;
        const u32 cCode = color ? color->dwValue : 0;
        const u32 aCode = alpha ? alpha->dwValue : 0;
        // A gain can sit on a stage past the texture list -- `x1_Death_Orb_am_uv2`
        // parks a x2 on stage 1 of a one-stage pass and its program applies it --
        // so the summary gains are accumulated over the whole block and the
        // channel bits only over the stages that name a type.
        const auto c = D3ReadStageArg(cCode);
        const auto a = D3ReadStageArg(aCode);
        st.colorGain *= c.gain;
        st.alphaGain *= a.gain;
        // A stage with no texture is a chain operation on what is already there:
        // 40 multiplies the vertex colour in at the END, 41 the texture factor,
        // 42 squares, 43 folds in `appearanceFX` (which is 1.0 here).
        if (io::D3StageIsVertexColorOnly(cCode))
            st.colorVcolLast = true;
        if (io::D3StageIsVertexColorOnly(aCode))
            st.alphaVcolLast = true;
        if (io::D3StageIsFactorOnly(cCode))
            st.colorFactorLast = true;
        if (io::D3StageIsFactorOnly(aCode))
            st.alphaFactorLast = true;
        st.erosion = st.erosion || aCode == io::kD3StageAlphaErosion;
        if (c.usesTexture && !colorSeen) {
            colorSeen = true;
            st.colorVcolFirst = io::D3StageTakesVertexColor(cCode);
            st.colorFactorFirst = io::D3StageTakesFactor(cCode);
        }
        if (a.usesTexture && !alphaSeen) {
            alphaSeen = true;
            st.alphaVcolFirst = io::D3StageTakesVertexColor(aCode);
            st.alphaFactorFirst = io::D3StageTakesFactor(aCode);
        }
        if (i < content.size() && st.combineCount < D3PassState::kMaxStages) {
            D3PassState::Combine& cb = st.combines[st.combineCount++];
            cb.type = content[i];
            cb.colorOp = c.replaces  ? io::kD3StageReplace
                         : c.adds    ? io::kD3StageAdd
                         : c.usesTexture ? io::kD3StageModulate
                                     : io::kD3StageSkip;
            cb.alphaOp = a.replaces  ? io::kD3StageReplace
                         : a.adds    ? io::kD3StageAdd
                         : a.usesTexture ? io::kD3StageModulate
                                     : io::kD3StageSkip;
            cb.colorGain = c.gain;
            cb.alphaGain = a.gain;
            cb.colorClamp = c.clamps;
            cb.alphaClamp = a.clamps;
        }
        if (i >= pass0.arTextureStages.size())
            continue;
        const i32 type = pass0.arTextureStages[i].dwTextureType;
        const u64 bit = D3TypeBit(type);
        if (color || alpha)
            st.namedTypes |= bit;
        if (c.modulates)
            st.colorTypes |= bit;
        if (a.modulates)
            st.alphaTypes |= bit;
        if (c.usesTexture)
            st.colorSampledTypes |= bit;
        if (a.usesTexture)
            st.alphaSampledTypes |= bit;
    }
    // The pass's own tag map, which is where the light budget lives:
    // Render_EnsureShaderVariant reads five counts from it (0xA0008 point,
    // 0xA0009 spot, 0xA000A directional, 0xA000C cylindrical, 0xA000D
    // point-linear) and compiles one program per combination. 0xA000F is the
    // switch above those — see D3PassState::lit. Absent means "take the global
    // default", and for this one the default is on.
    for (const auto& t : pass0.arShaderParams) {
        if (t.dwTagId == kD3TagLightingEnable)
            st.lit = t.dwValue != 0;
        // What COLOR0.a is: the vertex attribute, or a facing term the vertex
        // program computes. See D3PassState::edgeAlpha.
        if (t.dwTagId == kD3TagEdgeAlpha)
            st.edgeAlpha = t.dwValue;
        if (t.dwTagId == kD3TagBackFacePass)
            st.flipBackface = t.dwValue != 0;
        if (t.dwTagId == kD3TagTimerPeriod)
            st.timerPeriod = std::bit_cast<f32>(t.dwValue);
    }
    st.lightCaps = D3LightCapsOf(pass0);
    for (const char* fx : {"Scene.fx", "Prop.fx", "Landscape.fx", "Reflection.fx", "Puddle.fx",
                           "InteractiveFog.fx"})
        st.sceneLights = st.sceneLights || pass0.szEffectFile == fx;
    st.irradiance = pass0.szEffectFile == "ActorIrrad.fx";
    st.vertexColorLights = pass0.szEffectFile == "Scene.fx" || pass0.szEffectFile == "Prop.fx";
    st.vertexAlpha = pass0.szEffectFile == "ActorIrrad.fx" ||
                     pass0.szVertexShaderEntry.find("vertalpha") != std::string::npos;
    st.glowLights = pass0.szEffectFile == "ActorIrrad.fx" || pass0.szEffectFile == "Scene.fx";
    return st;
}

D3SurfaceTags D3SurfaceTagsOf(std::span<const d3n::TagMapEntry> params) {
    D3SurfaceTags tags;
    for (const auto& t : params) {
        const f32 f = std::bit_cast<f32>(t.dwValue);
        switch (t.dwTagId) {
        case 0x30100u: tags.edgeAlpha = f; break;
        case 0x30101u: tags.edgeGlow = f; break;
        case 0x30102u: tags.normalMapScale = f; break;
        case 0x30405u: tags.hitFlashExponent = f; break;
        case 0x30300u: tags.fxMode = static_cast<i32>(t.dwValue); break;
        case 0x30301u: tags.fxA = f; break;
        case 0x30302u: tags.fxB = f; break;
        case 0x30303u: tags.fxPeriod = f; break;
        default: break;
        }
    }
    return tags;
}

Vector4f D3SurfaceTags::AppearanceFx(f32 seconds) const {
    Vector4f out = {1.0f, 0.0f, 0.0f, 0.0f};
    if (fxMode < 1 || fxMode > 7)
        return out;
    // A negative period runs from the actor's birth, which here is 0. A zero
    // one is a divide the engine takes and a viewer does not.
    const f32 period = std::fabs(fxPeriod);
    f32 frac = 0.0f;
    if (period > 0.0f) {
        const f32 cycles = seconds * (1.0f / period);
        frac = (seconds - static_cast<f32>(static_cast<i32>(cycles)) * period) * (1.0f / period);
    }
    constexpr f32 kTwoPi = 6.28318530718f;
    switch (fxMode) {
    case 1: out.x = (std::sin(frac * kTwoPi) + 1.0f) * 0.5f * fxA + fxB; break;
    case 2: out.x = (fxB - fxA) * frac + fxA; break;
    case 3: out.x = (1.0f - std::pow(frac, fxB)) * fxA; break;
    case 4: out.x = std::pow(1.0f - frac, fxB) * fxA; break;
    case 5: {
        // A sine rise until `b`, then held at its value there and run down
        // linearly — `s - (frac - b) * s`, which does not reach 0 at frac 1.
        if (fxB > frac) {
            out.x = (std::sin(frac * kTwoPi) + 1.0f) * 0.5f * fxA;
        } else {
            const f32 s = (std::sin(fxB * kTwoPi) + 1.0f) * 0.5f;
            out.x = (s - (frac - fxB) * s) * fxA;
        }
        break;
    }
    case 6: {
        // A fresh draw from the engine's generator per call; here a hash of
        // the clock, so a frame (and a trace) is repeatable.
        u32 h = std::bit_cast<u32>(seconds) * 0x9E3779B1u;
        h ^= h >> 16;
        h *= 0x85EBCA6Bu;
        h ^= h >> 13;
        out.x = static_cast<f32>(h) * 2.3283064365386963e-10f * (fxB - fxA) + fxA;
        break;
    }
    case 7:
        out.x = fxA;
        out.y = fxB;
        break;
    default: break;
    }
    return out;
}

namespace {

/// The half of a surface that is the same for every pass of it: the material's
/// colours and flags, the fallback state they imply, and the rigid bit.
void FillMaterial(D3Surface& s, const d3n::SubObject& sub, const d3n::UberMaterial& mat) {
    s.rigid = sub.arVertexInfluences.empty();
    const auto& colors = mat.tColors;
    s.colors = colors;
    s.diffuse = colors.vDiffuse;
    s.specular = colors.vSpecular;
    s.emissive = colors.vEmissive;
    s.ambient = colors.vAmbient;
    // Raw, with no invented default: 99.4% of shipped materials leave this at
    // 0, which the engine reads as a SpecularPower of 1 (D3SpecularPower).
    s.shininess = colors.flShininess;
    s.materialFlags = static_cast<u32>(colors.dwMaterialFlags);
    s.priority = io::D3DrawPriority(colors);
    s.alphaBlend = (s.materialFlags & kMatFlagAlphaBlend) != 0;
    s.twoSided = (s.materialFlags & kMatFlagTwoSided) != 0;
    s.alphaTestThreshold = (s.materialFlags & kMatFlagAlphaTest) != 0 ? (1.0f / 255.0f) : 0.0f;
}

/// The pass @p p of @p sh applied to @p s: the render state the RenderPass
/// carries, which overrides the material flags wherever it resolves.
void ApplyPass(D3Surface& s, const d3n::SubObject& sub, const d3n::Shaders& sh, u32 p) {
    s.pass = D3PassStateOf(sh, p);
    s.passIndex = p;
    s.shadersSno = sh.dwSnoId;
    s.shadersName = sh.szName;
    s.program = io::D3ProgramKeyFor(sh, p);
    s.alphaBlend = s.pass.blendEnable;
    s.twoSided = s.pass.cull == 1;
    // Three fields, not one. `sub_5717F0` passes (0, 0) to the alpha-func
    // setter when the enable is clear, so a pass carrying a reference with the
    // test off tests nothing -- 194 shipped passes do exactly that.
    s.alphaTestFunc = s.pass.alphaTestEnable ? s.pass.alphaFunc : 0u;
    s.alphaTestThreshold =
        s.pass.alphaTestEnable ? static_cast<f32>(s.pass.alphaRef) * (1.0f / 255.0f) : 0.0f;
    // An unlit pass takes the vertex colour AS its light — but only where there
    // is one to take. See D3Surface::unlit.
    s.unlit = !s.pass.lit && !VertexColorAllBlack(sub);
}

/// The stages the retail programs bind, `Render_ResolveMaterialTextureStages`'
/// rule: the register is the stage's position, the texture the entry of the
/// stage's type where the material owns one, a core asset otherwise, and
/// `matTex[stage]` the bound entry's transform.
void FillStageBindings(D3Surface& t, const d3n::RenderPass& pass, const d3n::UberMaterial& mat,
                       std::span<const D3TextureRef> textures, usize g) {
    t.stages.clear();
    t.stages.reserve(pass.arTextureStages.size());
    for (const auto& st : pass.arTextureStages) {
        D3StageBinding b;
        b.type = st.dwTextureType;
        b.wrapBits = io::D3StageWrapBits(st);
        b.filter = static_cast<u32>(st.dwFilter);
        b.lodBias = st.flMipMapLodBias;
        b.cube = io::D3TypeIsCube(b.type);
        b.core = io::D3CoreTextureForType(b.type);
        if (b.type != 0 && io::D3TypeOwnsTexture(b.type)) {
            for (const d3n::MaterialTextureEntry& e : mat.arTextures) {
                if (D3TextureTypeOf(e) != b.type)
                    continue;
                b.textureId = TextureIdOf(textures, e.snoTexture.id, b.cube);
                const auto uv = D3ReadUvXform(e);
                if (uv.mode == D3UvMode::Matrix) {
                    // An unauthored mode-1 block uploads as the zeros it is.
                    if (!UvMatrixOf(e, b.uvTransform))
                        b.uvTransform = Matrix44f{};
                } else if (uv.mode == D3UvMode::ScaleRotateScroll) {
                    b.uvTransform = D3UvMatrix(uv, 0.0f);
                }
                if (io::D3UvPublishes(uv))
                    b.uvTransformId = io::D3UvTransformIdForType(g, b.type);
                break;
            }
        }
        // A pass whose stages bind the material is drawable by its retail
        // programs even where no fallback slot takes those types (the banner's).
        if (b.textureId >= 0)
            t.valid = true;
        t.stages.push_back(b);
    }
}

/// The layer set of ONE pass for the fallback shading -- the named slots and,
/// where the pass runs the fixed-function combiner, the chain.
void FillLayers(D3Surface& t, const d3n::UberMaterial& mat, std::span<const D3TextureRef> textures,
                usize g) {
    for (const d3n::MaterialTextureEntry& entry : mat.arTextures) {
        const i32 type = D3TextureTypeOf(entry);

        // The pass decides which entries are LIVE: a material routinely carries
        // types the bound program never asks for — Cain's book ships a lightmap
        // its `actor2_opaque_glow_skin` pass does not declare — and binding one
        // is a term the original never applies. Only where the pass resolved:
        // without one there is no stage list to consult and every entry stands.
        if (t.pass.resolved && t.pass.declaredTypes != 0 &&
            (t.pass.declaredTypes & D3TypeBit(type)) == 0)
            continue;

        const D3SlotKind kind = D3SlotOfType(type);
        if (kind == D3SlotKind::Count)
            continue;
        // The fallback samples no cube; the irradiance stays its documented
        // default until the shader takes one.
        if (kind == D3SlotKind::Irradiance)
            continue;
        // The glow map only where its family agrees on what to do with it --
        // unless the pass states it per stage, which is the shipped answer and
        // outranks the rule. Imperius's wings are exactly that case:
        // `Legacy.fx`, and their type 6 MULTIPLIES the chain.
        if (kind == D3SlotKind::Emissive && t.pass.resolved && !t.pass.stageArgs &&
            !t.pass.glowLights)
            continue;
        // 12/14/19 are alpha masks only where they sit BESIDE a base map. A pass
        // that declares one of them and no type 1 is a Legacy-family pass using
        // its own numbering, where the same id is the base map. Measured: 147
        // mask entries land in a pass that also declares type 1, 13 in one that
        // does not.
        if (D3SlotIsAlphaMask(kind) && t.pass.resolved && !t.pass.stageArgs &&
            (t.pass.declaredTypes & D3TypeBit(1)) == 0)
            continue;

        D3Slot& slot = t.slots[static_cast<u32>(kind)];
        if (slot.textureId >= 0)
            continue; // a type never repeats inside a material, so this is a re-entry
        FillSlotTexture(slot, entry, type, textures, t.pass, io::D3UvTransformIdForType(g, type));
        // Which channels the surface takes from this sample. Stated only by a
        // pass that carries the stage block; zero everywhere else, and the
        // shader keeps the slot's family default.
        if (t.pass.stageArgs) {
            slot.channels = static_cast<u8>(
                ((t.pass.colorTypes & D3TypeBit(type)) != 0 ? kD3ChannelRgb : 0) |
                ((t.pass.alphaTypes & D3TypeBit(type)) != 0 ? kD3ChannelAlpha : 0));
        }
        if (slot.textureId >= 0)
            t.valid = true;
    }

    // ---- and the other shape: the `Legacy.fx` chain ---------------------------
    //
    // Built ALONGSIDE the slots rather than instead of them, because the slots
    // are what a fallback needs: a chain whose textures have not landed yet
    // still has to draw something. The shading model picks between them on
    // `chainCount`.
    //
    // Order is `combines`' order, which is the pass's declaration order with the
    // scene-depth stage dropped — the same indexing the tag block uses, so stage
    // i's ops and stage i's texture come from the same i.
    //
    // `ps_legacy` and not `Legacy.fx`: the family has 28 pixel entry points over
    // its 855 corpus passes and only that one IS the combiner.
    // `ps_legacy_Malthael_wings_flow` warps its coordinates by a pair of flow
    // maps before it samples anything, and running his four wing layers as a
    // plain chain thinned them to threads.
    if (t.pass.resolved && t.pass.stageArgs && t.pass.effectFile == "Legacy.fx" &&
        t.pass.pixelEntry == "ps_legacy") {
        for (u32 i = 0; i < t.pass.combineCount && i < kD3MaxChainStages; ++i) {
            const auto& cb = t.pass.combines[i];
            D3Slot& stage = t.chain[i];
            t.chainCount = i + 1;
            stage.colorOp = cb.colorOp;
            stage.alphaOp = cb.alphaOp;
            stage.colorGain = cb.colorGain;
            stage.alphaGain = cb.alphaGain;
            stage.colorClamp = cb.colorClamp;
            stage.alphaClamp = cb.alphaClamp;
            // A type-0 hole binds nothing and its ops are clear, so it stays in
            // the chain as a no-op rather than shifting every stage after it
            // onto the wrong texture.
            if (cb.type == 0)
                continue;
            for (const d3n::MaterialTextureEntry& entry : mat.arTextures) {
                if (D3TextureTypeOf(entry) != cb.type)
                    continue;
                FillSlotTexture(stage, entry, cb.type, textures, t.pass,
                                io::D3UvTransformIdForType(g, cb.type));
                break;
            }
            if (stage.textureId >= 0)
                t.valid = true;
        }
        // A chain that bound nothing is not a chain. Falls back to the slots.
        bool any = false;
        for (u32 i = 0; i < t.chainCount; ++i)
            any = any || t.chain[i].textureId >= 0;
        if (!any)
            t.chainCount = 0;
    }

    // ---- and the third shape: `Distortion.fx::ps_distortion2tex` -------------
    //
    // Six instructions, no combine block read, and the block is there to ignore
    // -- `prop_transparent_distortion_gloss_vertalpha` ships one. So the two
    // stages are SYNTHESISED from the pass's own declaration order:
    //
    //     out.rgb = texLayer0(uv0).rgb + texLayer1(uv1).rgb - 0.5
    //     out.a   = COLOR0.w
    //
    // Replace then add, with neither stage touching the alpha. The `- 0.5` is
    // `D3PassState::distortionTwoTex` and lives in the shader.
    if (t.pass.resolved && t.pass.distortionTwoTex) {
        t.chainCount = 0;
        for (u32 i = 0; i < t.pass.stageCount && i < kD3MaxChainStages; ++i) {
            const i32 type = t.pass.stages[i].type;
            D3Slot& stage = t.chain[i];
            stage.colorOp = (i == 0) ? io::kD3StageReplace : io::kD3StageAdd;
            stage.alphaOp = io::kD3StageSkip;
            t.chainCount = i + 1;
            if (type == 0)
                continue;
            for (const d3n::MaterialTextureEntry& entry : mat.arTextures) {
                if (D3TextureTypeOf(entry) != type)
                    continue;
                FillSlotTexture(stage, entry, type, textures, t.pass,
                                io::D3UvTransformIdForType(g, type));
                break;
            }
            if (stage.textureId >= 0)
                t.valid = true;
        }
        // The alpha is COLOR0.w and nothing else.
        t.pass.alphaVcolFirst = true;
        t.pass.alphaVcolLast = false;
        t.pass.alphaFactorFirst = false;
        t.pass.alphaFactorLast = false;
        t.pass.alphaGain = 1.0f;
    }
}

/// One draw: the material, the pass and both of its layer forms.
D3Surface PassSurface(const d3n::SubObject& sub, const d3n::UberMaterial& mat,
                      const D3SurfaceTags& tags, const d3n::Shaders* sh, u32 p,
                      std::span<const D3TextureRef> textures, usize g) {
    D3Surface s;
    s.geoset = static_cast<u32>(g);
    s.tags = tags;
    FillMaterial(s, sub, mat);
    if (sh) {
        ApplyPass(s, sub, *sh, p);
        FillStageBindings(s, sh->arRenderPasses[p], mat, textures, g);
    }
    FillLayers(s, mat, textures, g);
    return s;
}

} // namespace

std::unique_ptr<D3SurfaceTable>
BuildD3SurfaceTable(const d3n::Appearances& app, u32 lookIndex,
                    std::span<const D3TextureRef> textures, std::span<const D3SubObjectRef> emitted,
                    ::whiteout::flakes::io::D3SnoCache* cache, std::span<const u32> lookByGeoset,
                    D3TypeCensus* census) {
    auto table = std::make_unique<D3SurfaceTable>();
    auto& surfaces = table->Surfaces();
    auto& draws = table->Draws();
    surfaces.resize(emitted.size());
    // A hardpoint is authored in model space, so its translation is where it
    // sits at bind; every hero's `HP_light` is a root one anyway.
    if (const i32 hp = io::d3::FindD3Hardpoint(app, "HP_light"); hp >= 0)
        table->SetHeroLight(app.arHardpoints[static_cast<usize>(hp)].tTransform.vTranslation);
    if (const i32 hp = io::d3::FindD3Hardpoint(app, "HP_head"); hp >= 0)
        table->SetHeadLight(app.arHardpoints[static_cast<usize>(hp)].tTransform.vTranslation);

    std::map<i32, usize> typeCounts;
    usize unmatched = 0;
    usize pastCap = 0;

    for (usize g = 0; g < emitted.size(); ++g) {
        const d3n::GeoSet& set = (emitted[g].geoSet == 0) ? app.tGeoSet0 : app.tGeoSet1;
        if (emitted[g].index >= set.arSubObjects.size())
            continue;
        const d3n::SubObject& sub = set.arSubObjects[emitted[g].index];
        surfaces[g].geoset = static_cast<u32>(g);
        surfaces[g].rigid = sub.arVertexInfluences.empty();

        const u32 look = (g < lookByGeoset.size()) ? lookByGeoset[g] : lookIndex;
        const d3n::SubObjectAppearance* variant = io::D3VariantFor(app, sub, look);
        if (!variant) {
            // A name that finds no material is content, not a bug: the surface
            // stays invalid and the actor keeps the unlit fallback for it.
            ++unmatched;
            continue;
        }

        // The material the engine builds, once, for every consumer below — the
        // pass state and the textures come from the same one.
        const d3n::UberMaterial mat = io::D3RuntimeMaterial(*variant, cache);
        const D3SurfaceTags tags = D3SurfaceTagsOf(variant->arShaderParams);
        for (const d3n::MaterialTextureEntry& entry : mat.arTextures)
            ++typeCounts[D3TextureTypeOf(entry)];
        // Every entry, not the first twelve. The matTex0..11 ceiling bounds the
        // engine's texture *matrices*, and a shipped material routinely carries
        // more entries than that. Counted, not dropped.
        if (mat.arTextures.size() > kD3MaxTextureStages)
            pastCap += mat.arTextures.size() - kD3MaxTextureStages;

        const auto opaque = io::D3ResolveShaders(mat, cache, false);
        if (!opaque || opaque->arRenderPasses.empty()) {
            // No pass: the material flags and the slot rule stand, one draw.
            surfaces[g] = PassSurface(sub, mat, tags, nullptr, 0, textures, g);
            draws.push_back(surfaces[g]);
            continue;
        }

        // Every pass of the Shaders draws, each as its own item (a two-sided
        // cloth is two of them, CW then CCW). A fade swaps the whole asset for
        // the translucent chain's; where that resolves to the same asset its
        // passes simply keep drawing, and where it resolves to nothing the
        // engine skips the sub-object while it fades.
        const auto faded = io::D3ResolveShaders(mat, cache, true);
        const bool sameFade = faded && faded->dwSnoId == opaque->dwSnoId;
        const usize first = draws.size();
        for (u32 p = 0; p < opaque->arRenderPasses.size(); ++p) {
            D3Surface d = PassSurface(sub, mat, tags, opaque.get(), p, textures, g);
            d.fade = sameFade ? D3FadeRole::Always : D3FadeRole::OpaqueOnly;
            draws.push_back(std::move(d));
        }
        if (faded && !sameFade) {
            for (u32 p = 0; p < faded->arRenderPasses.size(); ++p) {
                D3Surface d = PassSurface(sub, mat, tags, faded.get(), p, textures, g);
                d.fade = D3FadeRole::FadedOnly;
                draws.push_back(std::move(d));
            }
        }

        // The draws a sub-object makes beside its own (`ActorModel_DrawVisual`
        // W:0x88AAE0): a depth prepass in phase 21 while fully opaque, and a
        // ghost's z-pass. They write depth alone, so they draw with nothing
        // bound.
        const io::D3ProgramKey mainProgram = draws[first + io::D3ScenePassIndex(*opaque)].program;
        const auto extra = [&](const std::shared_ptr<const d3n::Shaders>& sh, D3FadeRole role) {
            if (!sh)
                return;
            for (u32 p = 0; p < sh->arRenderPasses.size(); ++p) {
                D3Surface d = PassSurface(sub, mat, tags, sh.get(), p, textures, g);
                d.valid = true;
                d.fade = role;
                d.depthFor = true;
                d.depthForProgram = mainProgram;
                draws.push_back(std::move(d));
            }
        };
        const usize mainEnd = draws.size();
        if (const auto prepass =
                io::D3ResolvePrepass(mat, *opaque, !sub.arVertexInfluences.empty(), cache)) {
            for (usize k = first; k < mainEnd; ++k)
                draws[k].prepassed = true;
            extra(prepass, D3FadeRole::OpaqueOnly);
        }
        extra(io::D3ResolveShadersTag(mat, cache, io::kD3TagGhostZPass), D3FadeRole::Always);

        // The summary: the opaque scene pass, its two-sided pair folded back
        // into one statement, and its phase-3 pass beside it.
        D3Surface& s = surfaces[g];
        s = draws[first + io::D3ScenePassIndex(*opaque)];
        s.fade = D3FadeRole::Always;
        s.twoSided = s.pass.cull == 1 || s.pass.twoSidedPair;
        if (const i32 di = io::D3DistortionPassIndex(*opaque); di >= 0) {
            const D3Surface& d = draws[first + static_cast<usize>(di)];
            if (d.valid)
                s.distortion = std::make_shared<D3Surface>(d);
        }
    }

    if (census) {
        census->counts.assign(typeCounts.begin(), typeCounts.end());
        census->unmatchedMaterials = unmatched;
        census->entriesPastStageCap = pastCap;
    }
    return table;
}

core::SurfaceClass D3ClassifySurface(const D3Surface& surface) {
    core::SurfaceClass c;
    // A phase-3 pass computes a screen-space offset, not a colour, and draws
    // into the distortion buffer instead of the scene. A summary names its
    // phase-3 pass through `distortion`; a draw IS one or is not.
    c.visible = surface.valid && D3SurfaceDrawsToScene(surface);
    c.needsDistortion = surface.distortion != nullptr || (surface.valid && surface.pass.distortion);
    // The phase decides the list, not the blend: a shipped body pass is
    // blend (5, 6) with an alpha test and depth write, and draws in phase 5 with
    // the rest of the solid geometry, while 147 phase-6 passes blend AND write
    // depth and still belong after it.
    const i32 rank = D3DrawRank(surface);
    if (rank < 0 && !surface.pass.distortion)
        c.visible = false;
    if (rank >= render_detail::kD3FirstTransparentRank)
        c.blend = core::BlendClass::Transparent;
    else if (surface.alphaTestThreshold > 0.0f)
        c.blend = core::BlendClass::AlphaKey;
    else
        c.blend = core::BlendClass::Opaque;
    return c;
}

i32 D3DrawRank(const D3Surface& surface) {
    if (!surface.pass.resolved) {
        // No RenderPass: blended geometry that cannot be depth-resolved is the
        // transparent phase, everything else the opaque one.
        const bool sorted = surface.alphaBlend && !surface.pass.depthWrite;
        return render_detail::D3PhaseRank(sorted ? 6 : 5);
    }
    return render_detail::D3PhaseRank(surface.pass.renderPhase);
}

i32 D3DrawPlane(const D3Surface& surface) {
    return render_detail::D3SortPlane(D3DrawRank(surface), surface.priority);
}

i16 D3DrawSortOrder(const D3Surface& surface) {
    return surface.prepassed ? render_detail::kD3SortPrepassed : i16{0};
}

} // namespace whiteout::flakes::renderer::profiles::diablo3
