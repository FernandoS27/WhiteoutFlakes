#include "m3_standard_shading.h"

#include "core/mesh_overlay.h"
#include "core/render_detail.h"
#include "core/render_profile.h"
#include "core/surface_table.h"
#include "m3_noise_volume.h"
#include "m3_surface_table.h"
#include "io/m3/m3_model_adapter.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/bls/bls_frame.h"
#include "renderer/camera.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/distortion/distortion_service.h"
#include "renderer/debug/draw_trace_hooks.h"
#include "renderer/mesh_overlay/mesh_overlay_renderer.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/model/render_model.h"
#include "renderer/physics/ground_plane.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/sc2/sc2_unproject.h"
#include "renderer/sc2/sc2_world_vertex.h"
#include "renderer/types.h"
#include "sc2_heroes_profile.h"
#include "sc2_light_rig.h"
#include "sc2_local_lights.h"
#include "sc2_shadow.h"
#include "sc2_team_colors.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

using model::GPUGeoset;
using ::whiteout::m3::BlendMode;
using ::whiteout::m3::MaterialFlag;

namespace {

Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vector3f Normalized(const Vector3f& v, const Vector3f& fallback) {
    const f32 l2 = v.x * v.x + v.y * v.y + v.z * v.z;
    if (l2 < 1e-12f)
        return fallback;
    const f32 inv = 1.0f / std::sqrt(l2);
    return {v.x * inv, v.y * inv, v.z * inv};
}
f32 SrgbToLinear(f32 c) {
    return (c <= 0.04045f) ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

using BF = gfx::BlendFactor;

// m3::BlendMode → blend state (M3_SIMPLE_MATERIAL_DESIGN.md §3). Separate
// alpha factors for the same reason M2's table keeps them: an additive draw
// must not erase the destination alpha a later blend reads.
constexpr gfx::BlendDesc kM3BlendTable[] = {
    // Opaque
    {.enable = false},
    // AlphaBlend
    {.enable = true,
     .srcColor = BF::SrcAlpha,
     .dstColor = BF::InvSrcAlpha,
     .srcAlpha = BF::One,
     .dstAlpha = BF::InvSrcAlpha},
    // Add — colour already carries its intensity.
    {.enable = true,
     .srcColor = BF::One,
     .dstColor = BF::One,
     .srcAlpha = BF::Zero,
     .dstAlpha = BF::One},
    // AlphaAdd
    {.enable = true,
     .srcColor = BF::SrcAlpha,
     .dstColor = BF::One,
     .srcAlpha = BF::Zero,
     .dstAlpha = BF::One},
    // Mod
    {.enable = true,
     .srcColor = BF::DstColor,
     .dstColor = BF::Zero,
     .srcAlpha = BF::DstAlpha,
     .dstAlpha = BF::Zero},
    // Mod2x
    {.enable = true,
     .srcColor = BF::DstColor,
     .dstColor = BF::SrcColor,
     .srcAlpha = BF::DstAlpha,
     .dstAlpha = BF::SrcAlpha},
    // 6: Mod's state; the shader fades the colour (b_iModAlpha). The game's
    // material-to-state map is {0,1,2,3,5,6,5,4} (0x103C2AEA0).
    {.enable = true,
     .srcColor = BF::DstColor,
     .dstColor = BF::Zero,
     .srcAlpha = BF::DstAlpha,
     .dstAlpha = BF::Zero},
    // 7: premultiplied alpha (b_useBlendAdd + b_iModAlpha in the shader).
    {.enable = true,
     .srcColor = BF::One,
     .dstColor = BF::InvSrcAlpha,
     .srcAlpha = BF::One,
     .dstAlpha = BF::InvSrcAlpha},
};

// The game's own states for a screen-space emitter's off-screen target, whose
// alpha the composite cuts: material -> state {0,1,2,3,5,6,5,4}, and each state
// blends alpha with its colour's factors (0x103BCD480), a colour factor reading
// as Zero for alpha (0x103BCD690).
constexpr gfx::BlendDesc kM3ScreenBlendTable[] = {
    {.enable = false},
    {.enable = true,
     .srcColor = BF::SrcAlpha,
     .dstColor = BF::InvSrcAlpha,
     .srcAlpha = BF::SrcAlpha,
     .dstAlpha = BF::InvSrcAlpha},
    {.enable = true, .srcColor = BF::One, .dstColor = BF::One, .srcAlpha = BF::One, .dstAlpha = BF::One},
    {.enable = true,
     .srcColor = BF::SrcAlpha,
     .dstColor = BF::One,
     .srcAlpha = BF::SrcAlpha,
     .dstAlpha = BF::One},
    {.enable = true, .srcColor = BF::DstColor, .dstColor = BF::Zero, .srcAlpha = BF::Zero, .dstAlpha = BF::Zero},
    {.enable = true,
     .srcColor = BF::DstColor,
     .dstColor = BF::SrcColor,
     .srcAlpha = BF::Zero,
     .dstAlpha = BF::SrcAlpha},
    {.enable = true, .srcColor = BF::DstColor, .dstColor = BF::Zero, .srcAlpha = BF::Zero, .dstAlpha = BF::Zero},
    {.enable = true,
     .srcColor = BF::One,
     .dstColor = BF::InvSrcAlpha,
     .srcAlpha = BF::One,
     .dstAlpha = BF::InvSrcAlpha},
};

// sc2_screen_particles.slang's constants.
struct alignas(16) ScreenParticlesCb {
    Vector4f transform[2];
    Vector4f ambientThreshold; // .rgb the ambient (zero unless lit), .w the threshold
    Vector4f mode;             // .x 1 to sample the run's texture
};

bool M3BlendWritesDepth(u8 mode) {
    return static_cast<BlendMode>(mode) == BlendMode::Opaque;
}

// The map alpha a layer draws with this frame: the sample when a track drives
// it (io::M3UvTransformId keys this palette as it does the UV one), its
// surface-table rest otherwise.
f32 LayerMapAlpha(const M3Layer& l, const std::vector<f32>* palette) {
    if (l.uvTransformId >= 0 && palette &&
        static_cast<usize>(l.uvTransformId) < palette->size()) {
        const f32 sampled = (*palette)[static_cast<usize>(l.uvTransformId)];
        if (sampled != model::RenderModel::kNoLayerMapAlpha)
            return sampled;
    }
    return l.mapAlpha;
}

// params0.w's flag bits, as m3_standard.slang reads them. @p vertexColors says
// the vertices carry a colour at all (a geoset's buffer may not).
u32 SurfaceFlagBits(const M3Surface& surf, bool twoSided, bool vertexColors) {
    const bool dblLambert = (surf.materialFlags & static_cast<u32>(MaterialFlag::DoubleLambert)) != 0;
    const bool clampOutput = (surf.materialFlags & static_cast<u32>(MaterialFlag::ClampOutput)) != 0;
    const u32 blend = static_cast<u32>(surf.blendMode);
    // b_iModAlpha = (blend | 1) == 7, b_useBlendAdd = blend 7 (0x102B362F0).
    const bool modAlpha = (blend | 1u) == 7u;
    const bool blendAdd = blend == 7u;
    const bool receives = (surf.materialFlags & static_cast<u32>(MaterialFlag::NoShadowsReceive)) == 0;
    return (dblLambert ? 1u : 0u) | (twoSided ? 2u : 0u) | (surf.dimPerPixel ? 4u : 0u) |
           (surf.envReflect ? 8u : 0u) | (surf.envBlur ? 16u : 0u) | (clampOutput ? 32u : 0u) |
           (modAlpha ? 64u : 0u) | (blendAdd ? 128u : 0u) | (surf.vertexColor ? 256u : 0u) |
           (surf.vertexAlpha ? 512u : 0u) | (vertexColors ? 1024u : 0u) | (receives ? 4096u : 0u) |
           (surf.creep ? 262144u : 0u) | (blend == 2u || blend == 3u || blendAdd ? 524288u : 0u);
}

// params0.w bit 2048: the vertex carries its own tangent and binormal (an
// sc2::M3WorldVertex) rather than a geoset's tangent and handedness.
constexpr u32 kExplicitFrame = 2048u;
// Bit 16384: t12 holds the key cascade, which a transparent surface samples
// at its own position.
constexpr u32 kOwnShadow = 16384u;
// Bit 65536: a projector's splat laid on a geoset (DrawSplatOnGeoset).
constexpr u32 kSplatOnGeoset = 65536u;
// Bit 131072: a projector's splat on the ground, whose box draw hands every
// layer the box UV (splat.fx:229); on a geoset only UV 0 and 1 take it.
constexpr u32 kSplatOnGround = 131072u;

// Bits 8192 and 32768: TransparentLocalLights single-passes the local lights
// into a blended surface, per pixel with specular under PixelForwardLighting
// and per vertex without (the axis builder, 0x102B370DA). Ours are per pixel
// either way; the vertex arm only loses its specular.
u32 ForwardLightBits(const M3Surface& surf) {
    // Hair always takes them (0x102B370D2).
    if ((surf.materialFlags & (static_cast<u32>(MaterialFlag::TransparentLocalLights) |
                               static_cast<u32>(MaterialFlag::HairLayerSorting))) == 0)
        return 0u;
    return 8192u | ((surf.materialFlags & static_cast<u32>(MaterialFlag::PixelForwardLighting)) ? 32768u : 0u);
}

// What a layer's fresnel transform is built against: the camera's right and up
// in world space, and the model's world 3x3 in game units (rows = its axes).
struct FresnelFrame {
    Vector3f right = {1.0f, 0.0f, 0.0f};
    Vector3f up = {0.0f, 0.0f, 1.0f};
    f32 model[3][3] = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};
};

// The camera's axes off @p view (row vectors: its columns are the camera's
// axes in world space), and @p world brought back to game units.
FresnelFrame MakeFresnelFrame(const Matrix44f& view, const Matrix44f& world, f32 worldScale) {
    FresnelFrame f;
    f.right = Normalized({view.data[0][0], view.data[1][0], view.data[2][0]}, f.right);
    f.up = Normalized({view.data[0][1], view.data[1][1], view.data[2][1]}, f.up);
    const f32 inv = worldScale > 0.0f ? 1.0f / worldScale : 1.0f;
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k)
            f.model[r][k] = world.data[r][k] * inv;
    return f;
}

// p_m<L>FresnelTransform (0x1028AD620), as the rows the shader dots the eye
// vector with: D · R(right, rotation.y) · R(up, rotation.x), right-handed
// Rodrigues in radians, plus the translation. Under LAYR 0x10000 the 3x3 is
// W·F·Wᵀ and the translation Wᵀ·t, W the model's axes as columns -- the
// asymmetry is the game's.
void FresnelRows(const M3Layer& l, const FresnelFrame& frame, Vector4f& row0, Vector4f& row1, Vector4f& row2) {
    using M3x3 = std::array<std::array<f32, 3>, 3>;
    const auto rotation = [](const Vector3f& n, f32 a) -> M3x3 {
        const f32 c = std::cos(a), s = std::sin(a), k = 1.0f - c;
        return {{{c + n.x * n.x * k, n.x * n.y * k - n.z * s, n.x * n.z * k + n.y * s},
                 {n.y * n.x * k + n.z * s, c + n.y * n.y * k, n.y * n.z * k - n.x * s},
                 {n.z * n.x * k - n.y * s, n.z * n.y * k + n.x * s, c + n.z * n.z * k}}};
    };
    const auto mul = [](const M3x3& a, const M3x3& b) {
        M3x3 o{};
        for (int r = 0; r < 3; ++r)
            for (int k = 0; k < 3; ++k)
                o[r][k] = a[r][0] * b[0][k] + a[r][1] * b[1][k] + a[r][2] * b[2][k];
        return o;
    };
    M3x3 f = {{{l.fresnelMask.x, 0.0f, 0.0f}, {0.0f, l.fresnelMask.y, 0.0f}, {0.0f, 0.0f, l.fresnelMask.z}}};
    if (l.fresnelRotation.x != 0.0f || l.fresnelRotation.y != 0.0f)
        f = mul(f, mul(rotation(frame.right, l.fresnelRotation.y), rotation(frame.up, l.fresnelRotation.x)));
    Vector3f t = l.fresnelTranslation;
    if ((l.fresnelFlags & 0x4u) != 0) {
        M3x3 w{}, wt{};
        for (int r = 0; r < 3; ++r)
            for (int k = 0; k < 3; ++k) {
                w[r][k] = frame.model[k][r];
                wt[r][k] = frame.model[r][k];
            }
        f = mul(w, mul(f, wt));
        const auto& m = frame.model;
        t = {m[0][0] * t.x + m[0][1] * t.y + m[0][2] * t.z, m[1][0] * t.x + m[1][1] * t.y + m[1][2] * t.z,
             m[2][0] * t.x + m[2][1] * t.y + m[2][2] * t.z};
    }
    row0 = {f[0][0], f[0][1], f[0][2], t.x};
    row1 = {f[1][0], f[1][1], f[1][2], t.y};
    row2 = {f[2][0], f[2][1], f[2][2], t.z};
}

// Every layer's constants, the one way for geosets and world vertices. A
// template so the draw CB, a private member type, can be passed without being
// named.
template <class DrawCb>
void WriteLayerConstants(DrawCb& c, const M3Surface& surf,
                         assets::TextureAssetManager::ModelScope* textures,
                         const std::vector<model::RenderModel::TexAnimPaletteEntry>* texAnim,
                         const std::vector<f32>* mapAlphas,
                         const std::vector<model::RenderModel::LayerColorEntry>* colors,
                         const FresnelFrame& frame, bool dynamicAo) {
    for (u32 i = 0; i < kM3LayerCount; ++i) {
        const M3Layer& l = surf.layers[i];
        u32 mode = l.mode;
        // The game's own SSAO replaces the painted map: with the `ssao` option
        // on, the axis builder leaves the AO layer out of every lit draw
        // (0x102B3649E), and psssao.fx reads the static AO but never uses it.
        if (dynamicAo && i == kM3LayerAmbientOcclusion)
            mode = 0u;
        // Every other slot degrades gracefully to the white default, but a
        // white texel through the DXT5nm decode is a garbage normal — so a
        // normal layer whose texture has not resolved (still loading, or a
        // corpus with no assets beside it) switches off instead. Flips on by
        // itself the frame the texture lands. The map's ground and creep
        // read as their colour instead of white.
        if (mode == 1 && (i == kM3LayerNormal || (i == 0 && surf.mapGround))) {
            const bool resolved = l.textureId >= 0 && textures &&
                                  textures->Get(l.textureId) != gfx::TextureHandle::Invalid;
            if (!resolved)
                mode = i == kM3LayerNormal ? 0u : 2u;
        }
        // A driven colour, multiply or add replaces the rest this frame.
        Vector4f tint = l.tint;
        Vector4f color = l.color;
        f32 add = l.add;
        if (l.uvTransformId >= 0 && colors && static_cast<usize>(l.uvTransformId) < colors->size()) {
            const auto& e = (*colors)[static_cast<usize>(l.uvTransformId)];
            if (e.driven) {
                tint = {e.multiply, e.multiply, e.multiply, e.multiply};
                color = {e.color[0], e.color[1], e.color[2], e.color[3]};
                add = e.add;
            }
        }
        c.layerTint[i] = tint;
        c.layerColor[i] = color;
        // The environment slot's .y is the blur's mip range. Retail's is
        // p_vEnvioTextureSize.z = floor(log2(max(width, height)))
        // (CMaterial_BindStandardLayers, 0x1028ba180): the bound cube's last
        // level when its chain is whole, which is what this takes.
        f32 addY = 0.0f;
        if (l.cube && surf.envBlur && l.textureId >= 0 && textures)
            addY = static_cast<f32>(std::max(0, textures->MipLevels(l.textureId) - 1));
        c.layerAdd[i] = {add, addY, LayerMapAlpha(l, mapAlphas), l.postScale};
        // Low nibble = UV set; bits 4-5 = which of the four wrap-variant
        // samplers this layer reads through; bit 6 invert, bit 7 clamp.
        // Bits 8-11: the layer's place in the register pool.
        c.layerCtl[i][0] = l.uvSource | ((l.wrapFlags & assets::kSamplerWrapBitsMask) << 4) |
                           ((l.reg != kM3NoRegister ? (l.reg & 0xFu) : 0u) << 8) |
                           (l.invert ? 0x40u : 0u) | (l.clampColor ? 0x80u : 0u);
        c.layerCtl[i][1] = l.channels;
        // 3 a cube, which the sampling loop leaves to the reflection.
        c.layerCtl[i][2] = mode == 1 && l.cube ? 3u : mode;
        // The diffuse slot's .w is its team mode; the decal and emissive slots
        // carry their LayerBlendOp.
        c.layerCtl[i][3] = (i == 0) ? l.teamColorMode : l.blendOp;

        // The layer's UV transform, out of the per-frame palette the source
        // fills (io::M3UvTransformId). A layer whose transform never moves has
        // no entry — that is the common case, and the identity below is what
        // it means.
        // A triplanar layer's pair is its offset and scale (.xyz each), which
        // the adapter always emits; a palette that has none means 0 and 1.
        const bool triplanar = l.uvSource >= static_cast<u8>(M3UvSource::TriPlanarLocal);
        c.layerUvRow0[i] = triplanar ? Vector4f{0.0f, 0.0f, 0.0f, 0.0f} : Vector4f{l.uvScale, 0.0f, 0.0f, 0.0f};
        c.layerUvRow1[i] = triplanar ? Vector4f{1.0f, 1.0f, 1.0f, 0.0f} : Vector4f{0.0f, l.uvScale, 0.0f, 0.0f};
        // A cube's is p_mEnvironmentMapTransform, in three rows.
        Vector4f env[3] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
        if (l.uvTransformId >= 0 && texAnim && static_cast<usize>(l.uvTransformId) < texAnim->size()) {
            const auto& e = (*texAnim)[static_cast<usize>(l.uvTransformId)];
            if (l.cube) {
                if (e.row1[3] != 0.0f)
                    io::M3ComposeEnvTransform({e.row0[0], e.row0[1]}, {e.row1[0], e.row1[1], e.row1[2]},
                                              {e.row0[2], e.row0[3]}, env);
            } else if (triplanar) {
                c.layerUvRow0[i] = {e.row0[0], e.row0[1], e.row0[2], 0.0f};
                c.layerUvRow1[i] = {e.row1[0], e.row1[1], e.row1[2], 0.0f};
            } else {
                c.layerUvRow0[i] = {e.row0[0], e.row0[1], e.row0[3], 0.0f};
                c.layerUvRow1[i] = {e.row1[0], e.row1[1], e.row1[3], 0.0f};
            }
        }

        if (l.cube) {
            c.layerUvRow0[i] = env[0];
            c.layerUvRow1[i] = env[1];
            c.envUvRow2 = env[2];
        }

        // Fresnel. `.w` carries the mode, the saturate arm and the transform's
        // two flags, which keeps the shader to one compare per layer for the
        // 99% that have none.
        const Vector3f& fbs = l.fresnelExponentBiasScale;
        c.layerFresnel[i] = {fbs.x, fbs.y, fbs.z,
                             static_cast<f32>(l.fresnelMode | (l.fresnelSaturate ? 4u : 0u) |
                                              ((l.fresnelFlags & 0x1u) ? 8u : 0u) |
                                              ((l.fresnelFlags & 0x2u) ? 16u : 0u))};
        if (l.fresnelMode != 0 && (l.fresnelFlags & 0x1u) != 0)
            FresnelRows(l, frame, c.layerFresnelRow0[i], c.layerFresnelRow1[i], c.layerFresnelRow2[i]);
    }
    c.envMultipliers = surf.envMultipliers;
    c.normalBlend[0] = surf.normalBlendFactors[0];
    c.normalBlend[1] = surf.normalBlendFactors[1];
}

// CDisplacementMaterial_ApplyForDraw (0x1028B89F8): p_vStrength2D is the DIS_
// strength x the fade x 0.1 over the camera's +596/+600, the view's width and
// height at unit depth (2 tan(fov/2), `0x1027F5ED0`), so the pull is strength x
// 0.1 game units at the surface's depth. Orthographic, they are the view's
// width and height in game units (`0x1027F5750`).
Vector4f DisplaceParams(f32 strength, f32 fade, const Matrix44f& proj, f32 worldScale) {
    const f32 units = proj.data[3][3] != 0.0f ? worldScale : 1.0f;
    return {strength * fade * 0.1f, 0.5f * proj.data[0][0] * units, 0.5f * proj.data[1][1] * units,
            1.0f / M3StandardShading::kDistortionGain};
}

// sc2_reflection_blur.slang's constants.
struct alignas(16) MirrorBlurCb {
    Vector4f axis;      // .xy a tap step in UV, .z tan(angle) x the axis's scale, .w the clip epsilon
    Vector4f plane;     // the mirror plane in the mirror view's LH space
    Vector4f unproject; // the mirror projection's Sc2Unproject
    Vector4f offsets[2];
    Vector4f weights[2];
    Vector4f centre;
};

// The frame's strength of the DIS_ @p surf draws: every shipped one is keyed.
f32 DisplaceStrength(const M3Surface& surf, const model::RenderModel* render) {
    const auto at = static_cast<usize>(surf.displaceIndex);
    if (render && surf.displaceIndex >= 0 && at < render->displaceStrengths.size())
        return render->displaceStrengths[at];
    return surf.displaceStrength;
}

// The format the frame's distortion buffer has.
gfx::Format DistortionFormat(const distortion::DistortionService* ds) {
    return ds ? ds->BufferFormat() : distortion::DistortionService::kBufferFormat;
}

// M3PassData::ground. The scene's copy leaves the grid out, or a model's own
// plane laid at it (a lava or water doodad) would fade against itself; what
// @p counted meets it in the shader, while it shows and the camera is above.
Vector4f SoftGround(RenderService& rs, bool counted) {
    const f32 groundZ = physics::kGroundZ * rs.Pipeline().ActiveProfile().WorldScale();
    const bool shown =
        counted && rs.Settings().ShowGrid() && rs.Pipeline().FrameCamera().GetSource().z > groundZ;
    return {groundZ, shown ? 1.0f : 0.0f, 0.0f, 0.0f};
}

// Every pool register, every draw — which of them survive into the compiled PS
// is Slang's dead-code decision, and binding fewer than it kept is a descriptor
// the runtime never writes (m2_shading.cpp's lesson): white where no layer sits.
void BindLayerTextures(gfx::IGFXCommandList* cmd, const M3Surface& surf,
                       assets::TextureAssetManager::ModelScope* textures,
                       const assets::TextureAssetManager::Defaults& defaults) {
    gfx::TextureHandle pool[kM3RegisterPoolSize];
    for (gfx::TextureHandle& t : pool)
        t = defaults.White;
    gfx::TextureHandle env = defaults.BlackCube;
    for (u32 u = 0; u < kM3LayerCount; ++u) {
        const M3Layer& l = surf.layers[u];
        gfx::TextureHandle tex = gfx::TextureHandle::Invalid;
        if (l.textureId >= 0 && textures)
            tex = textures->Get(l.textureId);
        if (tex == gfx::TextureHandle::Invalid)
            continue;
        if (l.cube)
            env = tex;
        else if (l.reg < kM3RegisterPoolSize)
            pool[l.reg] = tex;
    }
    for (u32 r = 0; r < kM3RegisterPoolSize; ++r)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, kM3RegisterPool[r], pool[r]);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 13, env);
}

// p_mView2UV (0x1028D9E60), from the world rather than the view: the model's
// box onto the unit cube, then the VON_'s scale, its turns about x, y and z,
// and its position, all row vectors as the game composes them. A scale too
// small to span is 0.001 a side, as the game's.
Matrix44f VolumeNoiseToUv(const M3Surface& surf, const model::FrameState::VolumeNoiseState& v,
                          const Matrix44f& world) {
    const Vector3f& lo = surf.volumeBoxMin;
    const Vector3f& e = surf.volumeBoxExtent;
    Matrix44f m = Matrix44f::identity();
    m.data[0][0] = 1.0f / e.x;
    m.data[1][1] = 1.0f / e.y;
    m.data[2][2] = 1.0f / e.z;
    m.data[3][0] = -lo.x / e.x;
    m.data[3][1] = -lo.y / e.y;
    m.data[3][2] = -lo.z / e.z;
    Vector3f scale = v.scale;
    if (scale.x * scale.x + scale.y * scale.y + scale.z * scale.z < 1e-4f)
        scale = {0.001f, 0.001f, 0.001f};
    Matrix44f s = Matrix44f::identity();
    s.data[0][0] = scale.x;
    s.data[1][1] = scale.y;
    s.data[2][2] = scale.z;
    m = m * s;
    const auto turn = [&](f32 angle, u32 a, u32 b, bool negateA) {
        if (angle == 0.0f)
            return;
        const f32 c = std::cos(angle);
        const f32 sn = std::sin(angle);
        Matrix44f r = Matrix44f::identity();
        r.data[a][a] = c;
        r.data[b][b] = c;
        r.data[a][b] = negateA ? -sn : sn;
        r.data[b][a] = negateA ? sn : -sn;
        m = m * r;
    };
    turn(v.rotation.x, 1, 2, false); // [1 0 0; 0 c s; 0 -s c]
    turn(v.rotation.y, 0, 2, true);  // [c 0 -s; 0 1 0; s 0 c]
    turn(v.rotation.z, 0, 1, false); // [c s 0; -s c 0; 0 0 1]
    Matrix44f t = Matrix44f::identity();
    t.data[3][0] = v.position.x;
    t.data[3][1] = v.position.y;
    t.data[3][2] = v.position.z;
    return Matrix44f::inverse(world) * (m * t);
}

// Whether a VON_ draw marches from the eye this frame: the eye taken into the
// model's space, as the game's test (M3VolumeNoiseInside) reads it.
bool VolumeNoiseInside(const M3Surface& surf, const Matrix44f& world, const Vector3f& eye) {
    const Matrix44f m = Matrix44f::inverse(world);
    const Vector3f local{eye.x * m.data[0][0] + eye.y * m.data[1][0] + eye.z * m.data[2][0] + m.data[3][0],
                         eye.x * m.data[0][1] + eye.y * m.data[1][1] + eye.z * m.data[2][1] + m.data[3][1],
                         eye.x * m.data[0][2] + eye.y * m.data[1][2] + eye.z * m.data[2][2] + m.data[3][2]};
    return M3VolumeNoiseInside(surf, local);
}

} // namespace

gfx::BlendDesc M3BlendDesc(u8 mode) {
    return mode < std::size(kM3BlendTable) ? kM3BlendTable[mode] : kM3BlendTable[0];
}

M3StandardShading::~M3StandardShading() {
    // Empty on purpose: every handle belongs to a device RenderPipeline
    // destroys first. ReleaseGpu is the ordered teardown.
}

void M3StandardShading::Init() {
    static_assert(kLayerCount == kM3LayerCount);
    if (initTried_)
        return;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    initTried_ = true;

    using namespace whiteout::flakes::Shaders;
    const gfx::GfxApi api = gfxDev->GetApi();
    auto mk = [&](gfx::ShaderStage stage, const u8* dxbc, usize dxbcN, const u8* spv, usize spvN,
                  const u8* wgsl, usize wgslN, const u8* mtl, usize mtlN) {
        switch (api) {
        case gfx::GfxApi::Vulkan:
            return gfxDev->CreateShader(stage, spv, spvN);
        case gfx::GfxApi::WebGPU:
            return gfxDev->CreateShader(stage, wgsl, wgslN);
        case gfx::GfxApi::Metal:
            return gfxDev->CreateShader(stage, mtl, mtlN);
        default:
            return gfxDev->CreateShader(stage, dxbc, dxbcN);
        }
    };
#define WDX_M3_BLOB(name)                                                                          \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(M3StandardVS));
    vsSkinned_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(M3StandardSkinnedVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3StandardPS));
    psMrt_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3StandardMrtPS));
    psDebug_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3StandardDebugPS));
    psDebugMrt_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3StandardDebugMrtPS));
    psPrepass_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3PrepassPS));
    psCaster_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3CasterPS));
    psDisplace_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3DisplaceOffsetPS));
    psVolumeThickness_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3VolumeThicknessPS));
    psVolumeFog_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3VolumeFogPS));
    psVolumeNoiseBack_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3VolumeNoiseBackPS));
    psVolumeNoise_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3VolumeNoisePS));
    psReflection_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(M3ReflectionPS));
    vsMirrorBlur_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(Sc2ReflectionBlurVS));
    psMirrorBlur_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(Sc2ReflectionBlurPS));
    vsFlare_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(Sc2LensFlareVS));
    psFlare_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(Sc2LensFlarePS));
    vsScreenParticles_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(Sc2ScreenParticlesVS));
    psScreenParticles_ = mk(gfx::ShaderStage::Pixel, WDX_M3_BLOB(Sc2ScreenParticlesPS));
    vsWorld_ =mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(M3WorldVS));
    vsOverlay_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(M3OverlayVS));
    vsOverlaySkinned_ = mk(gfx::ShaderStage::Vertex, WDX_M3_BLOB(M3OverlaySkinnedVS));
#undef WDX_M3_BLOB

    // One map per draw → the Vulkan CB ring needs room for a busy frame.
    constexpr u32 kCbRingSlots = 4096;
    drawCb_ = gfxDev->CreateBuffer({
        .size = sizeof(M3DrawCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    debugCb_ = gfxDev->CreateBuffer({
        .size = sizeof(core::DebugViewCbData),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    // Written once per pass; no ring.
    passCb_ = gfxDev->CreateBuffer({
        .size = sizeof(M3PassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    // One draw per ribbon or particle emitter per frame — a small ring covers
    // a scene of effect actors without churning the buffer.
    worldPassCb_ = gfxDev->CreateBuffer({
        .size = sizeof(M3PassCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 256,
    });
    // One write per lens flare drawn.
    flareCb_ = gfxDev->CreateBuffer({
        .size = 2 * sizeof(Vector4f),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kCbRingSlots,
    });
    // Two blur passes per mirror, a few mirrors a frame.
    mirrorBlurCb_ = gfxDev->CreateBuffer({
        .size = sizeof(MirrorBlurCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 64,
    });
    // One composite per screen-space run.
    screenParticlesCb_ = gfxDev->CreateBuffer({
        .size = sizeof(ScreenParticlesCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 64,
    });
}

void M3StandardShading::ReleaseGpu() {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return;
    for (auto& [key, pso] : psos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    psos_.clear();
    for (auto& [key, pso] : worldVertexPsos_) {
        if (pso != gfx::PipelineHandle::Invalid)
            gfxDev->Destroy(pso);
    }
    worldVertexPsos_.clear();
    if (drawCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(drawCb_);
    if (passCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(passCb_);
    if (worldPassCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(worldPassCb_);
    if (debugCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(debugCb_);
    debugCb_ = gfx::BufferHandle::Invalid;
    psDebug_ = gfx::ShaderHandle::Invalid;
    psDebugMrt_ = gfx::ShaderHandle::Invalid;
    psPrepass_ = gfx::ShaderHandle::Invalid;
    psCaster_ = gfx::ShaderHandle::Invalid;
    psDisplace_ = gfx::ShaderHandle::Invalid;
    psVolumeThickness_ = gfx::ShaderHandle::Invalid;
    psVolumeFog_ = gfx::ShaderHandle::Invalid;
    psVolumeNoiseBack_ = gfx::ShaderHandle::Invalid;
    psVolumeNoise_ = gfx::ShaderHandle::Invalid;
    for (const NoiseAtlas& a : noiseAtlases_)
        if (a.texture != gfx::TextureHandle::Invalid)
            gfxDev->Destroy(a.texture);
    noiseAtlases_.clear();
    vsFlare_ = gfx::ShaderHandle::Invalid;
    psFlare_ = gfx::ShaderHandle::Invalid;
    for (const auto& [key, pso] : flarePsos_)
        gfxDev->Destroy(pso);
    flarePsos_.clear();
    if (flareCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(flareCb_);
    flareCb_ = gfx::BufferHandle::Invalid;
    if (flareVb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(flareVb_);
    flareVb_ = gfx::BufferHandle::Invalid;
    flareVbCapacity_ = 0;
    for (gfx::TextureHandle t : volumeTargets_)
        if (t != gfx::TextureHandle::Invalid)
            gfxDev->Destroy(t);
    volumeTargets_.clear();
    volumeSlots_.clear();
    volumeWidth_ = volumeHeight_ = 0;
    psReflection_ = gfx::ShaderHandle::Invalid;
    vsMirrorBlur_ = gfx::ShaderHandle::Invalid;
    psMirrorBlur_ = gfx::ShaderHandle::Invalid;
    if (mirrorBlurPso_ != gfx::PipelineHandle::Invalid)
        gfxDev->Destroy(mirrorBlurPso_);
    mirrorBlurPso_ = gfx::PipelineHandle::Invalid;
    if (mirrorBlurCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(mirrorBlurCb_);
    mirrorBlurCb_ = gfx::BufferHandle::Invalid;
    for (const MirrorBlurTargets& t : mirrorBlurTargets_)
        for (gfx::TextureHandle h : {t.across, t.blurred})
            if (h != gfx::TextureHandle::Invalid)
                gfxDev->Destroy(h);
    mirrorBlurTargets_.clear();
    mirrors_.clear();
    vsScreenParticles_ = gfx::ShaderHandle::Invalid;
    psScreenParticles_ = gfx::ShaderHandle::Invalid;
    for (const auto& [format, pso] : screenParticlesPsos_)
        gfxDev->Destroy(pso);
    screenParticlesPsos_.clear();
    if (screenParticlesCb_ != gfx::BufferHandle::Invalid)
        gfxDev->Destroy(screenParticlesCb_);
    screenParticlesCb_ = gfx::BufferHandle::Invalid;
    for (ScreenParticleTargetSlot& t : screenParticleTargets_) {
        if (t.texture != gfx::TextureHandle::Invalid)
            gfxDev->Destroy(t.texture);
        t = ScreenParticleTargetSlot{};
    }
    drawCb_ = gfx::BufferHandle::Invalid;
    passCb_ = gfx::BufferHandle::Invalid;
    worldPassCb_ = gfx::BufferHandle::Invalid;
    vs_ = gfx::ShaderHandle::Invalid;
    vsSkinned_ = gfx::ShaderHandle::Invalid;
    ps_ = gfx::ShaderHandle::Invalid;
    psMrt_ = gfx::ShaderHandle::Invalid;
    vsWorld_ = gfx::ShaderHandle::Invalid;
    initTried_ = false;
}

bool M3StandardShading::CastsShadow(const M3Surface& surf, f32 modelAlpha, ShadowStage stage) {
    const u8 blend = M3EffectiveBlend(surf, modelAlpha);
    const bool solid = M3BlendWritesDepth(blend) ||
                       (surf.materialFlags & static_cast<u32>(MaterialFlag::TransparentShadows)) != 0;
    if (stage == ShadowStage::Main)
        return solid && (surf.materialFlags & static_cast<u32>(MaterialFlag::NoShadowsCast)) == 0;
    return !solid && blend != static_cast<u8>(BlendMode::Add) && blend != static_cast<u8>(BlendMode::AlphaAdd);
}

bool M3StandardShading::IsAvailable() const {
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid &&
           drawCb_ != gfx::BufferHandle::Invalid && passCb_ != gfx::BufferHandle::Invalid;
}

bool M3StandardShading::SceneWantsSoftDepth() const {
    for (const auto& [handle, actor] : rs_.Scene().Actors().All()) {
        if (!actor)
            continue;
        if (const auto* t = core::SurfaceTableCast<M3SurfaceTable>(actor->render.surfaceTable.get());
            t && t->AnySoft())
            return true;
    }
    return false;
}

const M3StandardShading::NoiseAtlas* M3StandardShading::NoiseAtlasFor(u8 type, f32 amplitude, f32 persistence) {
    const M3Surface::NoiseVolume volume{type, amplitude, persistence};
    if (volume.type != 1 && volume.type != 2)
        return nullptr;
    // The game's cache takes a Perlin volume whose pair is within 1e-4
    // squared (0x1028C0660).
    const auto near = [](f32 a, f32 b) { return (a - b) * (a - b) < 1e-4f; };
    for (const NoiseAtlas& a : noiseAtlases_)
        if (a.type == volume.type &&
            (volume.type == 1 || (near(a.amplitude, volume.amplitude) && near(a.persistence, volume.persistence))))
            return a.texture != gfx::TextureHandle::Invalid ? &a : nullptr;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return nullptr;
    const M3NoiseVolume made =
        volume.type == 1 ? M3RandomNoiseVolume() : M3PerlinNoiseVolume(volume.amplitude, volume.persistence);
    NoiseAtlas a;
    a.type = volume.type;
    a.amplitude = volume.amplitude;
    a.persistence = volume.persistence;
    a.width = made.width;
    a.height = made.height;
    a.depth = made.depth;
    a.columns = M3NoiseAtlasColumns(made.depth);
    const std::vector<u8> pixels = M3NoiseAtlas(made, a.columns);
    gfx::TextureDesc d{};
    d.width = static_cast<i32>(made.width * a.columns);
    d.height = static_cast<i32>(made.height * ((made.depth + a.columns - 1) / a.columns));
    d.format = gfx::Format::R8G8B8A8_UNORM;
    d.usage = gfx::TextureUsage::ShaderResource;
    a.texture = gfxDev->CreateTexture(d, pixels.data());
    noiseAtlases_.push_back(a);
    return a.texture != gfx::TextureHandle::Invalid ? &noiseAtlases_.back() : nullptr;
}

f32 M3StandardShading::VolumeDensity(const M3Surface& surf, const model::RenderModel& render) {
    if (surf.volumeIndex >= 0 && static_cast<usize>(surf.volumeIndex) < render.volumeDensities.size())
        return render.volumeDensities[static_cast<usize>(surf.volumeIndex)];
    return surf.volumeDensity;
}

void M3StandardShading::RenderVolumeThickness(gfx::IGFXCommandList* cmd, gfx::TextureHandle sceneDepth,
                                              const Matrix44f& view, const Matrix44f& proj,
                                              const Vector3f& cameraPos, u32 width, u32 height) {
    volumeSlots_.clear();
    Init();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!cmd || !gfxDev || !IsAvailable() || psVolumeThickness_ == gfx::ShaderHandle::Invalid ||
        sceneDepth == gfx::TextureHandle::Invalid || width == 0 || height == 0)
        return;
    if (width != volumeWidth_ || height != volumeHeight_) {
        for (gfx::TextureHandle t : volumeTargets_)
            if (t != gfx::TextureHandle::Invalid)
                gfxDev->Destroy(t);
        volumeTargets_.clear();
        volumeWidth_ = width;
        volumeHeight_ = height;
    }

    const auto& actors = rs_.Scene().Actors().All();
    const auto& defaults = rs_.Textures().GetDefaults();
    const f32 worldScale = rs_.Pipeline().ActiveProfile().WorldScale();
    bool passWritten = false;
    for (const auto& [handle, actor] : actors) {
        const auto* table =
            actor ? core::SurfaceTableCast<M3SurfaceTable>(actor->render.surfaceTable.get()) : nullptr;
        if (!table || !table->AnyVolume())
            continue;
        render_detail::RenderableView rv;
        render_detail::FillRenderableView(rv, *actor, actors);
        const auto& geosets = actor->render.gpuGeosets;
        for (usize g = 0; g < geosets.size(); ++g) {
            const GPUGeoset& geo = geosets[g];
            if (geo.Hidden() || geo.ib == gfx::BufferHandle::Invalid || geo.indexCount == 0 ||
                geo.geosetAlpha <= 0.0f)
                continue;
            const auto& keys = actor->render.surfaces;
            const u32 surface = geo.surfaceCount > 0 && geo.surfaceBegin < keys.size()
                                    ? keys[geo.surfaceBegin].surface
                                    : static_cast<u32>(g);
            const M3Surface* surf = table->Surface(surface);
            if (!surf || !surf->valid)
                continue;
            // A VON_ seen from outside lays its far side down (NOISY_PASS0);
            // marched from the eye it has none to lay.
            const bool noisy = surf->kind == M3SurfaceKind::VolumeNoise &&
                               !VolumeNoiseInside(*surf, rv.worldTransform, cameraPos);
            if (surf->kind != M3SurfaceKind::Volume && !noisy)
                continue;

            const usize slot = volumeSlots_.size();
            if (slot == volumeTargets_.size()) {
                gfx::TextureDesc d{};
                d.width = static_cast<i32>(width);
                d.height = static_cast<i32>(height);
                d.format = kVolumeThicknessFormat;
                d.usage = gfx::TextureUsage::RenderTarget | gfx::TextureUsage::ShaderResource;
                volumeTargets_.push_back(gfxDev->CreateTexture(d));
            }
            if (volumeTargets_[slot] == gfx::TextureHandle::Invalid)
                return;
            PsoKey key;
            key.rtv = kVolumeThicknessFormat;
            key.layoutId = geo.layoutId;
            key.stride = geo.baseStride;
            key.skinned = ResolveSkinned(rv, geo);
            key.twoSided = true;
            key.pass = noisy ? 8 : 4;
            const gfx::PipelineHandle pso = GetOrBuildPso(key);
            if (pso == gfx::PipelineHandle::Invalid)
                continue;
            if (!passWritten) {
                if (auto* c = static_cast<M3PassCb*>(gfxDev->MapBuffer(passCb_))) {
                    WritePassCb(*c, view, proj, cameraPos,
                                core::ShadesLinearLight(rs_.Pipeline().ActiveProfile()));
                    // Fog the grid cuts, as the terrain would.
                    c->ground = SoftGround(rs_, !mirrorPass_);
                    gfxDev->UnmapBuffer(passCb_);
                }
                passWritten = true;
            }

            // Where a VON_ has no far side, the march runs to the scene.
            const f32 clear[4] = {noisy ? 3.0e38f : 0.0f, 0.0f, 0.0f, 0.0f};
            cmd->BeginRenderPass(volumeTargets_[slot], gfx::TextureHandle::Invalid, clear, 1.0f, 0);
            cmd->SetViewport({0, 0, static_cast<f32>(width), static_cast<f32>(height), 0, 1});
            if (auto* c = static_cast<M3DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
                *c = M3DrawCb{};
                c->world = rv.worldTransform.transpose();
                c->uvTransform = {32767.0f * surf->uvMultiply, surf->uvOffset, 1.0f, 1.0f};
                c->worldParams = {worldScale > 0.0f ? 1.0f / worldScale : 1.0f, 0.0f, 0.0f, 0.0f};
                gfxDev->UnmapBuffer(drawCb_);
            }
            cmd->BindPipeline(pso);
            cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
            cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
            cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, passCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, passCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, drawCb_);
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, drawCb_);
            if (key.skinned)
                cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, geo.bonePaletteCb);
            BindLayerTextures(cmd, *surf, rv.textures, defaults);
            for (u32 w = 0; w <= assets::kSamplerWrapBitsMask; ++w)
                cmd->BindSampler(gfx::ShaderStage::Pixel, w, rs_.Samplers().WrapVariant(w));
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, kSceneDepthRegister, sceneDepth);
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, kScreenMaskRegister, defaults.White);
            cmd->DrawIndexed(geo.indexCount);
            cmd->EndRenderPass();
            volumeSlots_.push_back({&actor->render, static_cast<i32>(g)});
        }
    }
}

std::vector<M3StandardShading::Mirror> M3StandardShading::CollectMirrors(usize limit) const {
    std::vector<Mirror> out;
    const auto& actors = rs_.Scene().Actors().All();
    const f32 worldScale = rs_.Pipeline().LoadTimeProfile().WorldScale();
    for (const auto& [handle, actor] : actors) {
        const auto* table =
            actor ? core::SurfaceTableCast<M3SurfaceTable>(actor->render.surfaceTable.get()) : nullptr;
        if (!table || !table->AnyReflection() || actor->viewCulled || actor->parentVisibility <= 0.0f)
            continue;
        render_detail::RenderableView rv;
        render_detail::FillRenderableView(rv, *actor, actors);
        const auto& geosets = actor->render.gpuGeosets;
        const auto& keys = actor->render.surfaces;
        for (usize g = 0; g < geosets.size(); ++g) {
            const GPUGeoset& geo = geosets[g];
            if (geo.Hidden() || geo.ib == gfx::BufferHandle::Invalid || geo.indexCount == 0 ||
                geo.geosetAlpha <= 0.0f)
                continue;
            const u32 surface = geo.surfaceCount > 0 && geo.surfaceBegin < keys.size()
                                    ? keys[geo.surfaceBegin].surface
                                    : static_cast<u32>(g);
            const M3Surface* surf = table->Surface(surface);
            if (!surf || !surf->valid || surf->kind != M3SurfaceKind::Reflection)
                continue;
            const auto same = [&](const Mirror& m) {
                return m.model == &actor->render && m.record == surf->reflectionIndex;
            };
            if (std::any_of(out.begin(), out.end(), same))
                continue;
            if (out.size() >= limit)
                return out;
            model::FrameState::ReflectionState values;
            if (static_cast<usize>(surf->reflectionIndex) < actor->render.reflections.size())
                values = actor->render.reflections[static_cast<usize>(surf->reflectionIndex)];
            Mirror m;
            m.model = &actor->render;
            m.record = surf->reflectionIndex;
            m.world = rv.worldTransform;
            m.offset = values.offset * worldScale;
            // Without 0x8 the angle is 0 and nothing blurs (`sub_1028CE4A0`).
            if ((surf->reflectionFlags & 0x8u) != 0 && values.blurAngle != 0.0f) {
                m.blurAngle = values.blurAngle;
                m.blurDistance = values.blurDistance;
            }
            m.plane = sc2::Sc2MirrorPlaneOf(m.world, m.offset);
            out.push_back(m);
        }
    }
    return out;
}

void M3StandardShading::BlurMirror(gfx::IGFXCommandList* cmd, Mirror& mirror, usize slot,
                                   gfx::TextureHandle linearDepth, u32 width, u32 height, u32 screenHeight,
                                   const Matrix44f& viewLH, const Matrix44f& projLH) {
    mirror.blurred = gfx::TextureHandle::Invalid;
    Init();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!cmd || !gfxDev || vsMirrorBlur_ == gfx::ShaderHandle::Invalid ||
        psMirrorBlur_ == gfx::ShaderHandle::Invalid || mirrorBlurCb_ == gfx::BufferHandle::Invalid ||
        mirror.image == gfx::TextureHandle::Invalid || linearDepth == gfx::TextureHandle::Invalid || width == 0 ||
        height == 0 || screenHeight == 0)
        return;
    constexpr gfx::Format kFormat = Sc2HeroesProfile::kSceneFormat;
    if (mirrorBlurPso_ == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc d;
        d.vs = vsMirrorBlur_;
        d.ps = psMirrorBlur_;
        d.topology = gfx::PrimitiveTopology::TriangleList;
        d.blend.enable = false;
        d.depthStencil.depthTest = false;
        d.depthStencil.depthWrite = false;
        d.rasterizer.cull = gfx::CullMode::None;
        d.rasterizer.frontCCW = true;
        d.rtvFormat = kFormat;
        mirrorBlurPso_ = gfxDev->CreateGraphicsPipeline(d);
        if (mirrorBlurPso_ == gfx::PipelineHandle::Invalid)
            return;
    }
    if (slot >= mirrorBlurTargets_.size())
        mirrorBlurTargets_.resize(slot + 1);
    MirrorBlurTargets& t = mirrorBlurTargets_[slot];
    if (t.width != width || t.height != height) {
        for (gfx::TextureHandle h : {t.across, t.blurred})
            if (h != gfx::TextureHandle::Invalid)
                gfxDev->Destroy(h);
        t.across = gfxDev->CreateColorTarget(static_cast<i32>(width), static_cast<i32>(height), kFormat);
        t.blurred = gfxDev->CreateColorTarget(static_cast<i32>(width), static_cast<i32>(height), kFormat);
        t.width = width;
        t.height = height;
    }
    if (t.across == gfx::TextureHandle::Invalid || t.blurred == gfx::TextureHandle::Invalid)
        return;

    // Across in the mirror's own texels, then down in the screen's: each pass
    // steps by its own source's size, and the game's scratch between them is
    // screen-sized (`sub_102827450`). The scales are the projection's per axis.
    const sc2::Sc2MirrorBlurKernel kernel = sc2::Sc2MirrorBlur(mirror.blurDistance);
    const f32 tanAngle = std::tan(mirror.blurAngle * (3.14f / 180.0f));
    const Vector4f plane = sc2::Sc2MirrorPlaneInView(viewLH, mirror.plane);
    const f32 epsilon = 0.001f * rs_.Pipeline().LoadTimeProfile().WorldScale();
    const auto pass = [&](gfx::TextureHandle source, gfx::TextureHandle dest, bool across) {
        if (auto* c = static_cast<MirrorBlurCb*>(gfxDev->MapBuffer(mirrorBlurCb_))) {
            *c = MirrorBlurCb{};
            const f32 scale = std::abs(across ? projLH.data[0][0] : projLH.data[1][1]);
            c->axis = {across ? 1.0f / static_cast<f32>(width) : 0.0f,
                       across ? 0.0f : 1.0f / static_cast<f32>(screenHeight), tanAngle * scale, epsilon};
            c->plane = plane;
            const sc2::Sc2Unproject lens = sc2::Sc2UnprojectOf(projLH);
            c->unproject = {lens.x, lens.y, lens.reach, 0.0f};
            for (int k = 0; k < 8; ++k) {
                (&c->offsets[k / 4].x)[k % 4] = kernel.offsets[k];
                (&c->weights[k / 4].x)[k % 4] = kernel.weights[k];
            }
            c->centre = {kernel.centre, 0.0f, 0.0f, 0.0f};
            gfxDev->UnmapBuffer(mirrorBlurCb_);
        }
        constexpr f32 kClear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        cmd->BeginRenderPass(dest, gfx::TextureHandle::Invalid, kClear, 1.0f, 0);
        cmd->SetViewport({0, 0, static_cast<f32>(width), static_cast<f32>(height), 0, 1});
        cmd->BindPipeline(mirrorBlurPso_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, mirrorBlurCb_);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, source);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, linearDepth);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 0, rs_.Samplers().WrapVariant(0u));
        cmd->Draw(3, 0);
        cmd->EndRenderPass();
    };
    pass(mirror.image, t.across, true);
    pass(t.across, t.blurred, false);
    mirror.blurred = t.blurred;
}

gfx::TextureHandle M3StandardShading::ScreenParticleTarget(u32 width, u32 height) {
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev || width == 0 || height == 0)
        return gfx::TextureHandle::Invalid;
    // The view's "Diffuse RT", in the HDR target's format (`sub_10287CE20`).
    const gfx::Format format = rs_.Pipeline().SceneTargetFormat();
    ScreenParticleTargetSlot& t = screenParticleTargets_[mirrorPass_ ? 1 : 0];
    if (t.texture == gfx::TextureHandle::Invalid || t.width != width || t.height != height || t.format != format) {
        if (t.texture != gfx::TextureHandle::Invalid)
            gfxDev->Destroy(t.texture);
        t.texture = gfxDev->CreateColorTarget(static_cast<i32>(width), static_cast<i32>(height), format);
        t.format = format;
        t.width = width;
        t.height = height;
    }
    return t.texture;
}

gfx::TextureHandle M3StandardShading::ScreenParticleTexture(model::Actor& actor, i32 surfaceIndex) const {
    const auto* table = core::SurfaceTableCast<M3SurfaceTable>(actor.render.surfaceTable.get());
    const M3Surface* surf = table ? table->Surface(static_cast<u32>(surfaceIndex)) : nullptr;
    if (!surf || !surf->valid || !actor.render.textures || surf->layers[0].textureId < 0)
        return gfx::TextureHandle::Invalid;
    return actor.render.textures->Get(surf->layers[0].textureId);
}

void M3StandardShading::CompositeScreenParticles(gfx::IGFXCommandList* cmd, gfx::TextureHandle source,
                                                 f32 threshold, bool lit, bool textured,
                                                 gfx::TextureHandle texture, bool wrap,
                                                 const f32 transform[2][4], gfx::Format sceneFormat) {
    Init();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!cmd || !gfxDev || vsScreenParticles_ == gfx::ShaderHandle::Invalid ||
        psScreenParticles_ == gfx::ShaderHandle::Invalid || screenParticlesCb_ == gfx::BufferHandle::Invalid ||
        source == gfx::TextureHandle::Invalid)
        return;
    gfx::PipelineHandle& pso = screenParticlesPsos_[sceneFormat];
    if (pso == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc d;
        d.vs = vsScreenParticles_;
        d.ps = psScreenParticles_;
        d.topology = gfx::PrimitiveTopology::TriangleList;
        // State 1, alpha blending, for colour and alpha alike; no depth.
        d.blend = kM3ScreenBlendTable[1];
        d.depthStencil.depthTest = false;
        d.depthStencil.depthWrite = false;
        d.rasterizer.cull = gfx::CullMode::None;
        d.rasterizer.frontCCW = true;
        d.rtvFormat = sceneFormat;
        pso = gfxDev->CreateGraphicsPipeline(d);
        if (pso == gfx::PipelineHandle::Invalid)
            return;
    }
    if (auto* c = static_cast<ScreenParticlesCb*>(gfxDev->MapBuffer(screenParticlesCb_))) {
        *c = ScreenParticlesCb{};
        for (int r = 0; r < 2; ++r)
            c->transform[r] = {transform[r][0], transform[r][1], transform[r][2], transform[r][3]};
        // p_vParticleAmbientLight: the scene's ambient, as the pass CB lights with it.
        Vector4f ambient{0.0f, 0.0f, 0.0f, 0.0f};
        if (lit) {
            M3PassCb pass;
            WritePassCb(pass, Matrix44f::identity(), Matrix44f::identity(), {0.0f, 0.0f, 0.0f},
                        core::ShadesLinearLight(rs_.Pipeline().ActiveProfile()));
            ambient = pass.ambient;
        }
        c->ambientThreshold = {ambient.x, ambient.y, ambient.z, threshold};
        c->mode = {textured ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
        gfxDev->UnmapBuffer(screenParticlesCb_);
    }
    cmd->BindPipeline(pso);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, screenParticlesCb_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, source);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1,
                            texture != gfx::TextureHandle::Invalid ? texture : rs_.Textures().GetDefaults().Black);
    // Sampler 2 (linear, clamped) for the source; the texture takes 9 (linear,
    // wrapped) in the list's last run and 2 in the others (sub_102972E80).
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, rs_.Samplers().WrapVariant(assets::WrapMode::ClampClamp));
    cmd->BindSampler(gfx::ShaderStage::Pixel, 1,
                     rs_.Samplers().WrapVariant(wrap ? assets::WrapMode::WrapWrap : assets::WrapMode::ClampClamp));
    cmd->Draw(3, 0);
}

bool M3StandardShading::AnyLensFlares() const {
    const auto& actors = rs_.Scene().Actors().All();
    return std::any_of(actors.begin(), actors.end(), [](const auto& entry) {
        const auto& actor = entry.second;
        const auto* table =
            actor ? core::SurfaceTableCast<M3SurfaceTable>(actor->render.surfaceTable.get()) : nullptr;
        return table && !table->LensFlares().empty() && !actor->render.activeLensFlares.empty();
    });
}

void M3StandardShading::DrawLensFlares(gfx::IGFXCommandList* cmd, const Matrix44f& view,
                                       const Matrix44f& proj, const Vector3f& cameraPos, u32 width,
                                       u32 height, gfx::TextureHandle sceneDepth, bool ownPass) {
    // Runs on every frame of every game: only a lit flare pays for Init,
    // which makes every StarCraft II shader.
    if (!AnyLensFlares())
        return;
    const auto& actors = rs_.Scene().Actors().All();
    Init();
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!cmd || !gfxDev || vsFlare_ == gfx::ShaderHandle::Invalid ||
        psFlare_ == gfx::ShaderHandle::Invalid || flareCb_ == gfx::BufferHandle::Invalid || width == 0 ||
        height == 0)
        return;

    // Lay every flare out first, so the frame uploads one buffer.
    struct Batch {
        u32 first = 0;
        u32 count = 0;
        gfx::TextureHandle atlas = gfx::TextureHandle::Invalid;
        gfx::TextureHandle mask = gfx::TextureHandle::Invalid;
        Vector4f light{0, 0, 0, 0};
    };
    std::vector<sc2::Sc2FlareVertex> verts;
    std::vector<Batch> batches;
    const Vector4f axis = DepthCopyViewAxis(view, proj, cameraPos);
    const f32 worldScale = rs_.Pipeline().ActiveProfile().WorldScale();
    const Matrix44f viewProj = view * proj;
    // An orthographic view has no depth in its w, and its eye stands further
    // back than its zoom: a flare fades by the orbit's own distance there.
    const bool parallel = proj.data[3][3] != 0.0f;
    const Vector3f orbitEye = rs_.Pipeline().FrameCamera().GetOrbitSource();
    for (const auto& [handle, actor] : rs_.Scene().Actors().All()) {
        const auto* table =
            actor ? core::SurfaceTableCast<M3SurfaceTable>(actor->render.surfaceTable.get()) : nullptr;
        if (!table || table->LensFlares().empty() || actor->render.activeLensFlares.empty())
            continue;
        for (const auto& st : actor->render.activeLensFlares) {
            if (st.record >= table->LensFlares().size())
                continue;
            const M3SurfaceTable::LensFlare& flare = table->LensFlares()[st.record];
            const auto& p = st.position;
            const auto& m = viewProj.data;
            const f32 cx = p.x * m[0][0] + p.y * m[1][0] + p.z * m[2][0] + m[3][0];
            const f32 cy = p.x * m[0][1] + p.y * m[1][1] + p.z * m[2][1] + m[3][1];
            const f32 cw = p.x * m[0][3] + p.y * m[1][3] + p.z * m[2][3] + m[3][3];
            const f32 ahead = p.x * axis.x + p.y * axis.y + p.z * axis.z + axis.w;
            if ((parallel ? ahead : cw) <= 0.0f)
                continue; // behind the camera
            const f32 depth = parallel ? (p.x - orbitEye.x) * axis.x + (p.y - orbitEye.y) * axis.y +
                                             (p.z - orbitEye.z) * axis.z
                                       : cw;
            sc2::Sc2LensFlareFrame frame;
            frame.ndcX = cx / cw;
            frame.ndcY = cy / cw;
            frame.viewDepth = depth / (worldScale > 0.0f ? worldScale : 1.0f);
            frame.aspect = static_cast<f32>(width) / static_cast<f32>(height);
            frame.intensity = st.intensity * actor->parentVisibility;
            frame.hdr = st.hdr;
            frame.size = st.size;
            frame.color = st.color;
            Batch b;
            b.first = static_cast<u32>(verts.size());
            b.count = sc2::BuildSc2LensFlare(flare.desc, frame, verts);
            if (b.count == 0)
                continue;
            if (flare.atlas >= 0 && actor->render.textures)
                b.atlas = actor->render.textures->Get(flare.atlas);
            if (flare.mask >= 0 && actor->render.textures)
                b.mask = actor->render.textures->Get(flare.mask);
            b.light = {frame.ndcX, frame.ndcY, ahead, sceneDepth != gfx::TextureHandle::Invalid ? 1.0f : 0.0f};
            batches.push_back(b);
        }
    }
    if (batches.empty())
        return;

    const u32 stride = sizeof(sc2::Sc2FlareVertex);
    if (flareVb_ == gfx::BufferHandle::Invalid || verts.size() > flareVbCapacity_) {
        if (flareVb_ != gfx::BufferHandle::Invalid)
            gfxDev->Destroy(flareVb_);
        flareVbCapacity_ = std::max<u32>(static_cast<u32>(verts.size()), 1024u);
        gfx::BufferDesc bd;
        bd.size = stride * flareVbCapacity_;
        bd.usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable;
        bd.ringSlotsHint = 4;
        flareVb_ = gfxDev->CreateBuffer(bd);
    }
    if (void* mapped = gfxDev->MapBuffer(flareVb_)) {
        std::memcpy(mapped, verts.data(), stride * verts.size());
        gfxDev->UnmapBuffer(flareVb_);
    }

    // The pipeline follows the scene pass's attachments, as a transparent's
    // does: alpha-add, no depth, both sides.
    PsoKey key;
    key.rtv = rs_.Pipeline().SceneTargetFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    if (!ownPass) {
        key.dsv = rs_.Pipeline().DepthStencilFormat();
        key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
    }
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    gfx::PipelineHandle& flarePso = flarePsos_[key];
    if (flarePso == gfx::PipelineHandle::Invalid) {
        const gfx::InputElement elements[] = {
            {"POSITION", 0, gfx::Format::R32G32_FLOAT, offsetof(sc2::Sc2FlareVertex, x), 0},
            {"TEXCOORD", 0, gfx::Format::R32G32_FLOAT, offsetof(sc2::Sc2FlareVertex, u), 0},
            {"COLOR", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(sc2::Sc2FlareVertex, r), 0},
        };
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = vsFlare_;
        desc.ps = psFlare_;
        desc.inputLayout = std::span<const gfx::InputElement>(elements);
        desc.inputSlotStrides[0] = stride;
        desc.topology = gfx::PrimitiveTopology::TriangleList;
        desc.blend = M3BlendDesc(static_cast<u8>(BlendMode::AlphaAdd));
        desc.depthStencil.depthTest = false;
        desc.depthStencil.depthWrite = false;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.rtvFormat = key.rtv;
        desc.dsvFormat = key.dsv;
        desc.extraRtvFormats[0] = key.extra0;
        desc.extraRtvFormats[1] = key.extra1;
        desc.extraRtvFormats[2] = key.extra2;
        desc.extraRtvCount = key.extraRtvCount;
        desc.extraColorWrite = false;
        flarePso = gfxDev->CreateGraphicsPipeline(desc);
    }
    if (flarePso == gfx::PipelineHandle::Invalid)
        return;

    const auto& defaults = rs_.Textures().GetDefaults();
    cmd->BindPipeline(flarePso);
    cmd->BindVertexBuffer(0, flareVb_, stride);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, rs_.Samplers().WrapVariant(0));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 2,
                            sceneDepth != gfx::TextureHandle::Invalid ? sceneDepth : defaults.White);
    for (const Batch& b : batches) {
        if (auto* c = static_cast<Vector4f*>(gfxDev->MapBuffer(flareCb_))) {
            c[0] = b.light;
            c[1] = {b.mask != gfx::TextureHandle::Invalid ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
            gfxDev->UnmapBuffer(flareCb_);
        }
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, flareCb_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, flareCb_);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0,
                                b.atlas != gfx::TextureHandle::Invalid ? b.atlas : defaults.White);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1,
                                b.mask != gfx::TextureHandle::Invalid ? b.mask : defaults.White);
        cmd->Draw(b.count, b.first);
    }
}

const M3SurfaceTable* M3StandardShading::TableOf(const render_detail::RenderableView& view) {
    return core::SurfaceTableCast<M3SurfaceTable>(view.surfaceTable);
}

gfx::PipelineHandle M3StandardShading::GetOrBuildPso(const PsoKey& key) {
    if (auto it = psos_.find(key); it != psos_.end())
        return it->second;

    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::PipelineHandle::Invalid;

    // Elements by hand rather than VertexLayoutCache::Subset, because the two
    // UV sets have to arrive as ONE float4 TEXCOORD0 — declaring TEXCOORD1
    // trips the slangc TEXCOORD10 semantic trap m2_combiners.slang documents.
    // The `.m3` UV layers are contiguous 4-byte records, so a 4-channel SNORM
    // element at set 0's offset covers set 1 for free; a one-set model gets a
    // 2-channel element and the shader's .zw defaults to (0, 1).
    //
    // Order is load-bearing: Vulkan, WebGPU and Metal derive shader locations
    // from array position, so each variant's array matches its VS input
    // struct's field order exactly.
    const auto& layouts = rs_.Pipeline().VertexLayouts();
    const auto attrs = layouts.Attributes(key.layoutId);
    auto find = [&](core::VertexSemantic s, u8 idx) -> const core::VertexAttribute* {
        for (const auto& a : attrs)
            if (a.semantic == s && a.semanticIndex == idx)
                return &a;
        return nullptr;
    };
    const auto* pos = find(core::VertexSemantic::Position, 0);
    const auto* nrm = find(core::VertexSemantic::Normal, 0);
    const auto* tan = find(core::VertexSemantic::Tangent, 0);
    const auto* uv0 = find(core::VertexSemantic::TexCoord, 0);
    const auto* wgt = find(core::VertexSemantic::BoneWeights, 0);
    const auto* idx = find(core::VertexSemantic::BoneIndices, 0);
    if (!pos || !nrm || !tan)
        return gfx::PipelineHandle::Invalid;
    if (key.skinned && (!wgt || !idx))
        return gfx::PipelineHandle::Invalid;

    const gfx::Format uvFormat = find(core::VertexSemantic::TexCoord, 1)
                                     ? gfx::Format::R16G16B16A16_SNORM
                                     : gfx::Format::R16G16_SNORM;
    // A UV-less model still has to feed TEXCOORD0 or the input layout is
    // rejected; offset 0 reads position bytes nothing samples.
    const u16 uvOffset = uv0 ? uv0->offset : u16{0};
    // COLOR always, for the same reason: a buffer without colours feeds it the
    // normal's bytes, and the draw's flag bit 1024 says nothing reads them.
    const auto* col = find(core::VertexSemantic::Color, 0);
    const u16 colorOffset = col ? col->offset : nrm->offset;
    // UV sets 2/3 the same way: contiguous after set 1 when present, set 0's
    // bytes (no layer's source reads them) when not.
    const auto* uv2 = find(core::VertexSemantic::TexCoord, 2);
    const gfx::Format uv23Format = find(core::VertexSemantic::TexCoord, 3)
                                       ? gfx::Format::R16G16B16A16_SNORM
                                       : gfx::Format::R16G16_SNORM;
    const u16 uv23Offset = uv2 ? uv2->offset : uvOffset;

    std::vector<gfx::InputElement> elements;
    elements.push_back({"POSITION", 0, pos->format, pos->offset, 0});
    if (key.skinned) {
        elements.push_back({"BLENDWEIGHT", 0, wgt->format, wgt->offset, 0});
        elements.push_back({"BLENDINDICES", 0, idx->format, idx->offset, 0});
    }
    elements.push_back({"NORMAL", 0, nrm->format, nrm->offset, 0});
    elements.push_back({"TEXCOORD", 0, uvFormat, uvOffset, 0});
    elements.push_back({"TANGENT", 0, tan->format, tan->offset, 0});
    elements.push_back({"COLOR", 0, gfx::Format::R8G8B8A8_UNORM, colorOffset, 0});
    elements.push_back({"UVTWO", 0, uv2 ? uv23Format : uvFormat, uv23Offset, 0});

    gfx::GraphicsPipelineDesc desc{};
    desc.vs = key.skinned ? vsSkinned_ : vs_;
    desc.ps = key.debug ? (key.mrt ? psDebugMrt_ : psDebug_) : (key.mrt ? psMrt_ : ps_);
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = key.stride;
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = M3BlendDesc(key.blend);
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = M3BlendWritesDepth(key.blend);
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    if (key.depthOnly || key.pass == 2) {
        desc.blend = {};
        desc.blend.colorWrite = false;
        desc.blend.alphaWrite = false;
        desc.depthStencil.depthWrite = true;
    }
    if (key.pass == 1) {
        desc.ps = psPrepass_;
        desc.blend = {};
        desc.depthStencil.depthWrite = true;
    } else if (key.pass == 2) {
        // The shader only discards, and one that can costs the early depth
        // test: a spot inside a model fills its map many times over.
        desc.ps = key.solid ? gfx::ShaderHandle::Invalid : psCaster_;
    } else if (key.pass == 3) {
        desc.ps = psDisplace_;
        desc.blend = M3BlendDesc(static_cast<u8>(BlendMode::AlphaBlend));
        desc.depthStencil.depthWrite = false;
    } else if (key.pass == 6) {
        // A transparent caster's colour: its own blend over the white clear,
        // RGB only, tested against the main map and never writing it.
        desc.blend.alphaWrite = false;
        desc.depthStencil.depthWrite = false;
    } else if (key.pass == 7) {
        // A REF_ over what the floor drew: ONE/ONE, depth tested, never
        // written (CReflectionMaterial_ApplyForDraw's state 2 and LEQUAL).
        desc.ps = psReflection_;
        desc.depthStencil.depthWrite = false;
    } else if (key.pass == 4 || key.pass == 5) {
        // A VOL_: its signed depths summed into the thickness target, then the
        // fog; neither tests depth (the scene's rides the thickness instead).
        desc.ps = key.pass == 4 ? psVolumeThickness_ : psVolumeFog_;
        if (key.pass == 4)
            desc.blend = {.enable = true,
                          .srcColor = gfx::BlendFactor::One,
                          .dstColor = gfx::BlendFactor::One,
                          .srcAlpha = gfx::BlendFactor::One,
                          .dstAlpha = gfx::BlendFactor::One};
        desc.depthStencil.depthTest = false;
        desc.depthStencil.depthWrite = false;
    } else if (key.pass >= 8 && key.pass <= 10) {
        // A VON_ (CVolumeMaterialNoisy_ApplyForDraw's two passes): its back
        // faces' depth, opaque and untested; then its march, alpha blended,
        // tested LEQUAL and never written. From the eye it tests nothing: the
        // march stops at the scene itself.
        desc.ps = key.pass == 8 ? psVolumeNoiseBack_ : psVolumeNoise_;
        if (key.pass == 8)
            desc.blend = {};
        desc.depthStencil.depthTest = key.pass == 9;
        desc.depthStencil.depthWrite = false;
    }
    // Backface culling except where the material asks for both sides, which is
    // what retail does. Safe to tighten now that the winding is measured rather
    // than assumed: SV_IsFrontFace reports the exterior shell as front-facing
    // for 79-99.7% of a model's pixels under frontCCW, the remainder being the
    // genuinely two-sided thin geometry this flag exists for.
    desc.rasterizer.cull = key.twoSided ? gfx::CullMode::None : gfx::CullMode::Back;
    // A caster lays its far side down, so a lit face never compares against
    // itself.
    if (key.pass == 2 && !key.twoSided)
        desc.rasterizer.cull = gfx::CullMode::Front;
    // A VON_ draws one side a pass: the far one, then the near one from
    // outside, the far one from inside.
    if (key.pass == 8 || key.pass == 10)
        desc.rasterizer.cull = gfx::CullMode::Front;
    else if (key.pass == 9)
        desc.rasterizer.cull = gfx::CullMode::Back;
    // Hair (0x1028B91C0): its solid texels as an opaque, depth and all, then
    // the rest behind and in front, tested LESS so that the solid ones, which
    // lie at the same depth, are not drawn again.
    if (key.hair == static_cast<u8>(render_detail::HairPart::Core)) {
        desc.blend = {};
        desc.depthStencil.depthWrite = true;
        desc.rasterizer.cull = gfx::CullMode::None;
    } else if (key.hair != 0) {
        desc.depthStencil.depthWrite = false;
        desc.depthStencil.depthCompare = gfx::CompareOp::Less;
        desc.rasterizer.cull = key.hair == static_cast<u8>(render_detail::HairPart::Back) ? gfx::CullMode::Front
                                                                                         : gfx::CullMode::Back;
    }
    desc.rasterizer.frontCCW = true;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;
    // The MRT entry really writes SV_Target1..3, and the prepass its normal;
    // everything else declares the attachments only to satisfy the pass and
    // must leave the cleared G-buffer data alone.
    desc.extraColorWrite = key.mrt || key.pass == 1;
    desc.compileInBackground = true;

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    psos_.emplace(key, pso);
    return pso;
}

bool M3StandardShading::ResolveSkinned(const render_detail::RenderableView& view,
                                       const GPUGeoset& geo) const {
    if (geo.bonePaletteCb == gfx::BufferHandle::Invalid)
        return false;
    // A host deform's positions are posed already (the editor's soft bodies).
    if (geo.deformActive)
        return false;
    if (geo.layoutId == core::VertexLayoutCache::kWc3Interleaved)
        return false;
    const auto& layouts = rs_.Pipeline().VertexLayouts();
    if (!layouts.Has(geo.layoutId, core::VertexSemantic::BoneWeights) ||
        !layouts.Has(geo.layoutId, core::VertexSemantic::BoneIndices))
        return false;
    if (view.skinning && view.skinning->UsesPerActorPalette())
        return false;
    return true;
}

bool M3StandardShading::BeginPass(const core::PassContext& ctx,
                                  const render_detail::CollectedDrawLists& lists) {
    (void)lists; // the key light is pass-global; local lights are the deferred pass's job
    Init();
    if (!IsAvailable())
        return false;
    passView_ = ctx.view;
    passProj_ = ctx.projection;
    passCameraPos_ = ctx.cameraPos;
    passSlot_ = ctx.pass;
    passDebug_ = ctx.debug;
    passDebugTarget_ = ctx.debugTarget;

    auto* gfxDev = rs_.Pipeline().Gfx();
    if (auto* c = static_cast<M3PassCb*>(gfxDev->MapBuffer(passCb_))) {
        WritePassCb(*c, passView_, passProj_, passCameraPos_,
                    !ctx.profile || core::ShadesLinearLight(*ctx.profile));
        gfxDev->UnmapBuffer(passCb_);
    }
    return true;
}

void M3StandardShading::WritePassCb(M3PassCb& c, const Matrix44f& view, const Matrix44f& proj,
                                    const Vector3f& camPos, bool linearShading) {
    c = M3PassCb{};
    c.view = view.transpose();
    c.projection = proj.transpose();
    // An orthographic view's lines of sight are parallel: the frame camera's
    // direction, which a shadow caster's own light view does not have.
    const Camera& camera = rs_.Pipeline().FrameCamera();
    c.cameraPosWS = camera.IsOrthographic() ? camera.SightOrigin() : Vector4f{camPos.x, camPos.y, camPos.z, 1.0f};
    c.depthAxis = DepthCopyViewAxis(view, proj, camPos);

    // Authored in display space, and de-gamma'd only for a profile that shades
    // linear light — the same discipline (and budget) as UnlitShading's
    // constants. StarCraft II's game uses them as written. The multiplier
    // applies after: the engine multiplies in shader-constant space, and >1
    // intensities must survive the transfer.
    auto lin = [&](f32 r, f32 g, f32 b, f32 mul) -> Vector4f {
        if (linearShading) {
            r = SrgbToLinear(r);
            g = SrgbToLinear(g);
            b = SrgbToLinear(b);
        }
        return {r * mul, g * mul, b * mul, 0.0f};
    };
    c.teamParams = {1.0f, 1.0f, 0.0f, 0.0f};

    const LightingMode mode = rs_.Settings().GetLightingMode();
    if (mode == LightingMode::Dynamic) {
        // The camera-relative three-quarter key UnlitShading builds, for the
        // same reason: a model being inspected must not go black from half the
        // orbit. Deterministic — the gate poses the camera identically every
        // run. Fills off.
        // A mirror's view is lit as the scene it reflects is.
        const Vector3f eye = mirrorPass_ ? mirrorEye_ : camPos;
        const Vector3f at = mirrorPass_ ? mirrorTarget_ : rs_.Pipeline().FrameCamera().GetTarget();
        const Vector3f fwd =
            Normalized({at.x - eye.x, at.y - eye.y, at.z - eye.z}, {0.0f, 1.0f, 0.0f});
        const Vector3f right = Normalized(Cross(fwd, {0.0f, 0.0f, 1.0f}), {1.0f, 0.0f, 0.0f});
        const Vector3f up = Cross(right, fwd);
        // keyLightDir is the direction the light TRAVELS.
        const Vector3f l = Normalized({fwd.x + 0.45f * right.x - 0.35f * up.x,
                                       fwd.y + 0.45f * right.y - 0.35f * up.y,
                                       fwd.z + 0.45f * right.z - 0.35f * up.z},
                                      {0.0f, 1.0f, 0.0f});
        c.keyLightDir = {l.x, l.y, l.z, 0.0f};
        c.keyLightDiffuse = lin(0.62f, 0.62f, 0.62f, 1.0f);
        c.keyLightSpecular = lin(0.28f, 0.28f, 0.28f, 1.0f);
        c.ambient = lin(0.22f, 0.22f, 0.26f, 1.0f);
        c.ambient.w = 1.0f;
        c.fillLightDir = {0.0f, 0.0f, -1.0f, 0.0f};
        c.fillLightDiffuse = {0.0f, 0.0f, 0.0f, 0.0f};
        c.backLightDir = {0.0f, 0.0f, -1.0f, 0.0f};
        c.backLightDiffuse = {0.0f, 0.0f, 0.0f, 0.0f};
    } else {
        // The game's rigs (sc2_light_rig.h): a tileset's look for InGame, the
        // menu / portrait look for Glue. World-fixed directions, exactly as a
        // unit on a map is lit.
        const Sc2LightRig& rig = rs_.Loader().Sc2LightRigs().Rig(rs_.Settings(), rs_.Scene().Sc2EventLight());
        const f32 diffuse = rig.hdrDiffuseMul;
        c.keyLightDir = {rig.keyDir.x, rig.keyDir.y, rig.keyDir.z, 0.0f};
        c.keyLightDiffuse = lin(rig.keyColor.x, rig.keyColor.y, rig.keyColor.z, rig.keyMul * diffuse);
        c.keyLightSpecular = lin(rig.keySpecColor.x, rig.keySpecColor.y, rig.keySpecColor.z,
                                 rig.keySpecMul * rig.hdrSpecMul);
        c.ambient = lin(rig.ambient.x, rig.ambient.y, rig.ambient.z, rig.hdrAmbientMul);
        c.ambient.w = rig.hdrEmisMul;
        c.fillLightDir = {rig.fillDir.x, rig.fillDir.y, rig.fillDir.z, 0.0f};
        c.fillLightDiffuse =
            lin(rig.fillColor.x, rig.fillColor.y, rig.fillColor.z, rig.fillMul * diffuse);
        c.backLightDir = {rig.backDir.x, rig.backDir.y, rig.backDir.z, 0.0f};
        c.backLightDiffuse =
            lin(rig.backColor.x, rig.backColor.y, rig.backColor.z, rig.backMul * diffuse);

        // The cascade's kernel as the screen mask has it.
        const auto cascade = rs_.Pipeline().FrameKeyShadow();
        if (cascade.map != gfx::TextureHandle::Invalid && cascade.halfExtent > 0.0f) {
            c.worldToShadow = cascade.worldToShadow.transpose();
            c.shadowKernel = {cascade.radius, cascade.bias,
                              1.0f / static_cast<f32>(Sc2ScreenMaskService::kShadowResolution), 0.0f};
        }
    }
    // The map's height fog (psfog.fx), in game units.
    const Sc2LightRigs& rigs = rs_.Loader().Sc2LightRigs();
    const io::Sc2Terrain* terrain = rs_.Settings().Sc2Fog() && mode != LightingMode::Glue &&
                                            passSlot_ != core::PassSlot::ShadowMap
                                        ? rigs.Terrain(rs_.Settings().Sc2TilesetLight(rigs.Heroes()))
                                        : nullptr;
    if (terrain && terrain->fog.enabled) {
        const io::Sc2Fog& fog = terrain->fog;
        c.fogColor = lin(fog.color.x, fog.color.y, fog.color.z, 1.0f);
        c.fogColor.w = 1.0f;
        c.fogShape = {fog.density, fog.falloff, fog.startHeight - io::kSc2StandardHeight,
                      1.0f / rs_.Pipeline().ActiveProfile().WorldScale()};
    }
    WriteLocalLights(c);
}

void M3StandardShading::WriteLocalLights(M3PassCb& c) {
    // A transparent takes the scene light's specular multiplier alone, and the
    // highlight whether or not the light asks for one (0x1028A6350, 0x1028A6710).
    const f32 specMul =
        rs_.Loader().Sc2LightRigs().Rig(rs_.Settings(), rs_.Scene().Sc2EventLight()).hdrSpecMul;
    static_assert(kForwardLights == kSc2ForwardOmnis + kSc2ForwardSpots);
    u32 n = 0;
    for (const Sc2LocalLight& l : Sc2ForwardLights(CollectSc2LocalLights(rs_))) {
        c.localPos[n] = {l.position.x, l.position.y, l.position.z, l.end};
        c.localColor[n] = {l.diffuse.x, l.diffuse.y, l.diffuse.z, l.start};
        c.localSpecular[n] = {l.specular.x * specMul, l.specular.y * specMul, l.specular.z * specMul,
                              l.coneCosHot};
        c.localSpot[n] = {l.direction.x, l.direction.y, l.direction.z, l.coneCosFall};
        ++n;
    }
    c.localCount = {static_cast<f32>(n), 0.0f, 0.0f, 0.0f};
}

void M3StandardShading::Draw(const render_detail::DrawItem& item, const core::PassContext& ctx) {
    if (!item.view || item.geoIdx < 0 || !item.view->geosets)
        return;
    const auto& geosets = *item.view->geosets;
    if (static_cast<usize>(item.geoIdx) >= geosets.size())
        return;
    const GPUGeoset& geo = geosets[static_cast<usize>(item.geoIdx)];

    const M3SurfaceTable* table = TableOf(*item.view);
    const M3Surface* surf = table ? table->Surface(item.key.surface) : nullptr;
    if (!surf || !surf->valid)
        return;

    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd)
        return;

    // The AlphaFactor: the geoset's alpha (a composite section's multiplier
    // rides it) times the parent's visibility. Below one it promotes the blend.
    const f32 modelAlpha = geo.geosetAlpha * item.view->parentVisibility;
    // The distortion pass takes the DIS_ surfaces, and only that pass does.
    const bool displace = ctx.pass == core::PassSlot::Distortion;
    if (displace != (surf->kind == M3SurfaceKind::Displacement))
        return;
    // The prepass (D7) takes the surfaces that lay depth; each shadow map its
    // own casters.
    const bool prepass = ctx.pass == core::PassSlot::Normals;
    const bool caster = ctx.pass == core::PassSlot::ShadowMap;
    // Geometry the game shows nobody still casts. Selected in the editor it is
    // drawn, or there would be nothing to see of what is being edited.
    // Creep casts nothing, and off a creep-covered map there is none.
    if (surf->creep && caster)
        return;
    const bool bare = surf->creep && !surf->creepAlone && !rs_.Settings().Sc2Creep();
    if ((surf->hidden || bare) && !caster &&
        !(item.view->model &&
          (core::GeosetMarkOf(item.view->model->geosetMarks, geo.geosetId) & core::kMeshElementSelected) != 0))
        return;
    using render_detail::HairPart;
    const bool lateDepth = item.hair == HairPart::LateDepth;
    if (prepass && !lateDepth && !M3BlendWritesDepth(M3EffectiveBlend(*surf, modelAlpha)))
        return;
    // A DepthPrepass twin is the scene's; its surface casts through the item
    // that draws it.
    if (caster && (item.depthFill == bls::DepthFill::Depth || !CastsShadow(*surf, modelAlpha, shadowStage_)))
        return;
    const bool shadowColor = caster && shadowStage_ == ShadowStage::TransparentColor;
    // A VOL_ draws its fog in the transparent pass, over the thickness its own
    // pass laid down this frame, and nothing else of it draws. A VON_ marches
    // there too, to the far side its pass laid down or, the eye inside it,
    // from the eye, against the scene's depth and its frame's values.
    const bool volume = surf->kind == M3SurfaceKind::Volume;
    const bool noisy = surf->kind == M3SurfaceKind::VolumeNoise;
    const bool inside = noisy && VolumeNoiseInside(*surf, item.view->worldTransform, ctx.cameraPos);
    gfx::TextureHandle thickness = gfx::TextureHandle::Invalid;
    const model::FrameState::VolumeNoiseState* noise = nullptr;
    NoiseAtlas atlases[2];
    if (volume || noisy) {
        if (ctx.pass != core::PassSlot::TransparentScene)
            return;
        if (noisy) {
            const model::RenderModel* render = item.view->model;
            if (!render || ctx.softDepth == gfx::TextureHandle::Invalid || surf->volumeNoiseIndex < 0 ||
                static_cast<usize>(surf->volumeNoiseIndex) >= render->volumeNoises.size())
                return;
            noise = &render->volumeNoises[static_cast<usize>(surf->volumeNoiseIndex)];
            for (u32 k = 0; k < 2; ++k)
                if (const NoiseAtlas* a = NoiseAtlasFor(surf->noiseVolumes[k].type, surf->noiseVolumes[k].amplitude,
                                                        surf->noiseVolumes[k].persistence))
                    atlases[k] = *a;
        }
        if (!inside) {
            for (usize k = 0; k < volumeSlots_.size(); ++k)
                if (volumeSlots_[k].model == item.view->model && volumeSlots_[k].geoIdx == item.geoIdx)
                    thickness = volumeTargets_[k];
            if (thickness == gfx::TextureHandle::Invalid)
                return;
        }
    }
    // A REF_ draws in the scene's colour passes alone, over the mirror the
    // frame rendered for it, and never in a mirror's own view (the game's
    // reflection view leaves list 13 out).
    const bool reflection = surf->kind == M3SurfaceKind::Reflection;
    const Mirror* mirror = nullptr;
    if (reflection) {
        if (mirrorPass_ || (ctx.pass != core::PassSlot::OpaqueColor && ctx.pass != core::PassSlot::GBuffer &&
                            ctx.pass != core::PassSlot::TransparentScene))
            return;
        for (const Mirror& m : mirrors_)
            if (m.model == item.view->model && m.record == surf->reflectionIndex)
                mirror = &m;
        if (!mirror || mirror->image == gfx::TextureHandle::Invalid)
            return;
    }

    PsoKey key;
    key.rtv = rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
    if (prepass) {
        key.rtv = RenderPipeline::kLinearDepthFormat;
        extra[0] = RenderPipeline::kNormalBufferFormat;
        extra[1] = extra[2] = gfx::Format::Unknown;
        key.extraRtvCount = 1;
        key.pass = 1;
    } else if (shadowColor) {
        key.rtv = Sc2ScreenMaskService::kTransparentColorFormat;
        key.dsv = gfx::Format::D32_FLOAT;
        extra[0] = extra[1] = extra[2] = gfx::Format::Unknown;
        key.extraRtvCount = 0;
        key.pass = 6;
    } else if (caster) {
        key.rtv = gfx::Format::Unknown;
        key.dsv = gfx::Format::D32_FLOAT;
        extra[0] = extra[1] = extra[2] = gfx::Format::Unknown;
        key.extraRtvCount = 0;
        key.pass = 2;
        key.solid = M3AlphaRef(*surf, modelAlpha) <= 0.0f;
    } else if (displace) {
        key.rtv = DistortionFormat(rs_.GetDistortionService());
        extra[0] = extra[1] = extra[2] = gfx::Format::Unknown;
        key.extraRtvCount = 0;
        key.pass = 3;
    } else if (volume) {
        key.pass = 5;
    } else if (noisy) {
        key.pass = inside ? 10 : 9;
    } else if (reflection) {
        key.pass = 7;
    }
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    key.layoutId = geo.layoutId;
    key.stride = geo.baseStride;
    key.blend = M3EffectiveBlend(*surf, modelAlpha);
    // A REF_ adds whatever its alpha: the alpha factors scale its distortion.
    if (reflection)
        key.blend = static_cast<u8>(BlendMode::Add);
    key.skinned = ResolveSkinned(*item.view, geo);
    // The transparent depth map is drawn with no culling (pass A).
    key.twoSided = surf->twoSided || (caster && shadowStage_ == ShadowStage::TransparentDepth);
    // The depth half of a DepthPrepass pair: the same shader and alpha test,
    // depth written, no colour.
    key.depthOnly = item.depthFill == bls::DepthFill::Depth;
    if (key.pass == 0)
        key.hair = static_cast<u8>(item.hair);
    // The sidecar entry whenever the sidecar attachment is bound and the
    // surface is opaque. NOT keyed on ctx.pass: the pipeline dispatches the
    // scene block's opaque bucket as OpaqueColor even under a G-buffer
    // profile, and extraRtvCount == 3 already means "the sc2 scene pass" —
    // no other frame binds the fourth attachment. A transparent draw in the
    // same pass stays on the forward entry and writes SV_Target0 alone.
    key.mrt = key.pass == 0 && key.extraRtvCount == 3 && M3BlendWritesDepth(key.blend);
    // A debug view swaps the pixel entry. Only the lighting views keep the
    // sidecar: the deferred lights read it, and the channel views skip them.
    key.debug = !key.depthOnly && key.pass == 0 && passDebug_.debugSurfaces &&
                psDebug_ != gfx::ShaderHandle::Invalid &&
                psDebugMrt_ != gfx::ShaderHandle::Invalid;
    if (key.debug && core::KindOf(passDebug_.surfaceView) != core::DebugViewKind::Lighting)
        key.mrt = false;
    const gfx::PipelineHandle pso = GetOrBuildPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    const bool unshaded =
        (surf->materialFlags & static_cast<u32>(MaterialFlag::Unshaded)) != 0;

    const bool vertexColors =
        rs_.Pipeline().VertexLayouts().Has(geo.layoutId, core::VertexSemantic::Color);
    // A transparent surface lights itself: the screen mask and the deferred
    // local lights are the opaques'.
    const bool transparent = key.pass == 0 && !volume && !M3BlendWritesDepth(key.blend);
    const auto cascade = rs_.Pipeline().FrameKeyShadow();
    const bool ownShadow = transparent && cascade.map != gfx::TextureHandle::Invalid;
    u32 flagBits = SurfaceFlagBits(*surf, key.twoSided, vertexColors) | (ownShadow ? kOwnShadow : 0u) |
                   (transparent ? ForwardLightBits(*surf) : 0u);
    // A shadow's colour is the material lit from the light, unshadowed.
    if (shadowColor)
        flagBits &= ~4096u;
    // A hair's core keeps its opaque texels alone; its other draws, and what a
    // transparent lays for the lens, leave out the empty ones.
    f32 alphaRef = M3AlphaRef(*surf, modelAlpha);
    if (item.hair == HairPart::Core)
        alphaRef = 254.5f / 255.0f;
    else if (item.hair != HairPart::None)
        alphaRef = (std::max)(alphaRef, 1.0f / 255.0f);
    if (auto* c = static_cast<M3DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        c->world = item.view->worldTransform.transpose();
        c->params0 = {alphaRef, unshaded ? 1.0f : 0.0f,
                      surf->specularExponent, static_cast<f32>(flagBits)};
        // The shader samples SNORM (raw/32767); fold the decode back so the
        // authored `uv = i16 * mul + add` comes out. .z rides the material's
        // emissive multiplier (see M3Surface::emissiveMultiplier), .w retail's
        // AlphaFactor (psmaterial.fx:358) — the per-draw coverage scale the
        // alpha-mask layers multiply into. It carries the composite section's
        // multiplier, which the source samples into FrameState::geosetAlphas.
        c->uvTransform = {32767.0f * surf->uvMultiply, surf->uvOffset,
                          surf->emissiveMultiplier, modelAlpha};
        // The instance's palette pair, de-gamma'd like every other authored
        // colour when the profile shades linear light.
        {
            const Sc2TeamColor& tc = ResolveSc2TeamColor(item.view->teamColor);
            const bool linear = !ctx.profile || core::ShadesLinearLight(*ctx.profile);
            auto enc = [&](const Vector3f& v) -> Vector4f {
                if (!linear)
                    return {v.x, v.y, v.z, 0.0f};
                return {SrgbToLinear(v.x), SrgbToLinear(v.y), SrgbToLinear(v.z), 0.0f};
            };
            c->teamDiffuse = enc(tc.diffuse);
            c->teamEmissive = enc(tc.emissive);
        }
        WriteLayerConstants(*c, *surf, item.view->textures, item.view->texAnimPalette,
                            item.view->layerMapAlphaPalette, item.view->layerColorPalette,
                            MakeFresnelFrame(ctx.view, item.view->worldTransform,
                                             ctx.profile ? ctx.profile->WorldScale() : 1.0f),
                            rs_.Settings().AoEnabled());
        // The geoset's colour: white from a file, a host's tint in the editor
        // (a fracture's pieces, a frozen mesh's dimming).
        c->modelTint = {item.view->materialTint.x * geo.geosetColor.x, item.view->materialTint.y * geo.geosetColor.y,
                        item.view->materialTint.z * geo.geosetColor.z, 1.0f};
        const f32 worldScale = ctx.profile ? ctx.profile->WorldScale() : 1.0f;
        const bool soft = surf->depthBlend && ctx.softDepth != gfx::TextureHandle::Invalid;
        c->worldParams = {worldScale > 0.0f ? 1.0f / worldScale : 1.0f,
                          soft ? surf->depthBlendFalloff * worldScale : 0.0f, surf->parallaxHeight, 0.0f};
        if (displace) {
            // worldParams.y: the depth fix (the copy is bound).
            c->worldParams.y = ctx.softDepth != gfx::TextureHandle::Invalid ? 1.0f : 0.0f;
            c->displaceParams =
                DisplaceParams(DisplaceStrength(*surf, item.view->model), modelAlpha, ctx.projection, worldScale);
        }
        // The creep's noise drifts at 0.02 a second (pscreep's height pass).
        if (surf->creep)
            c->displaceParams = {static_cast<f32>(std::max(rs_.Scene().GetAnimationTime(), 0) % 1000000) * 2.0e-5f,
                                 0.0f, 0.0f, 0.0f};
        if (volume)
            c->displaceParams = {item.view->model ? VolumeDensity(*surf, *item.view->model) : surf->volumeDensity,
                                 surf->volumeExponential ? 1.0f : 0.0f, 0.0f, 0.0f};
        if (noisy) {
            c->volumeToUv = VolumeNoiseToUv(*surf, *noise, item.view->worldTransform).transpose();
            c->volumeParams = {noise->density, noise->nearPlane, noise->falloff,
                               inside ? 1.0f : 0.0f};
            c->volumeScroll = {noise->scroll.x, noise->scroll.y, noise->scroll.z, 0.0f};
            for (u32 k = 0; k < 2; ++k) {
                u32* n = c->volumeNoise[k];
                n[0] = n[1] = n[2] = n[3] = 0;
                const M3Layer& map = surf->layers[k == 0 ? kM3LayerAlphaMask : kM3LayerAlphaMask2];
                if (atlases[k].texture != gfx::TextureHandle::Invalid) {
                    n[0] = 2;
                    n[1] = atlases[k].width | (atlases[k].height << 16);
                    n[2] = atlases[k].depth | (atlases[k].columns << 16);
                } else if (map.mode == 1 && map.textureId >= 0 && item.view->textures &&
                           item.view->textures->Get(map.textureId) != gfx::TextureHandle::Invalid) {
                    n[0] = 1;
                }
            }
        }
        if (reflection) {
            model::FrameState::ReflectionState values;
            if (item.view->model && static_cast<usize>(surf->reflectionIndex) < item.view->model->reflections.size())
                values = item.view->model->reflections[static_cast<usize>(surf->reflectionIndex)];
            // The normal map and strength map as the record switches them; the
            // blur, and its mask, where the frame blurred this mirror.
            u32 switches = surf->reflectionFlags & 0x3u;
            if (mirror->blurred != gfx::TextureHandle::Invalid)
                switches |= 0x8u | (surf->reflectionFlags & 0x10u);
            const Vector3f& n = mirror->plane.normal;
            c->reflectNormal = {n.x, n.y, n.z, static_cast<f32>(switches)};
            // p_fDistortionStrength: the strength x the alpha factors x 0.1,
            // over the view's 2tan(fov/2) per axis, the second negated
            // (CReflectionMaterial_ApplyForDraw). The strength is not faded.
            const Vector4f scales = DisplaceParams(values.displacement, modelAlpha, ctx.projection, worldScale);
            c->reflectParams = {values.strength, scales.x * scales.y, -scales.x * scales.z, 0.0f};
            const f32 w = static_cast<f32>(std::max(rs_.Pipeline().Width(), 1));
            const f32 h = static_cast<f32>(std::max(rs_.Pipeline().Height(), 1));
            c->reflectScreen = {w, h, 1.0f / w, 1.0f / h};
        }
        gfxDev->UnmapBuffer(drawCb_);
    }

    // Not in a view that leaves the surfaces to the overlay: See-Through's face
    // pass draws into a target of its own (MeshOverlayRenderer::BeginFacePass).
    if (passDebug_.drawSurfaces)
        cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
    // Both CBs in both stages — Vulkan and WebGPU build one descriptor set per
    // stage from the shared layout, and a declared binding left unbound is a
    // validation error rather than a harmless omission.
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, passCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, drawCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, drawCb_);
    if (key.skinned)
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, geo.bonePaletteCb);
    if (key.debug) {
        if (auto* c = static_cast<core::DebugViewCbData*>(gfxDev->MapBuffer(debugCb_))) {
            *c = core::MakeDebugViewCb(passDebug_, passDebugTarget_, 0, 0, 3.0f);
            gfxDev->UnmapBuffer(debugCb_);
        }
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 3, debugCb_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 3, debugCb_);
    }

    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kSceneDepthRegister,
                            ctx.softDepth != gfx::TextureHandle::Invalid
                                ? ctx.softDepth
                                : rs_.Textures().GetDefaults().White);
    // The mask on the surfaces that lay depth; a transparent one reads the
    // cascade there, or 1 without one.
    const bool masked = key.pass == 0 && M3BlendWritesDepth(key.blend) &&
                        ctx.shadowMask != gfx::TextureHandle::Invalid;
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kScreenMaskRegister,
                            thickness != gfx::TextureHandle::Invalid ? thickness
                            : reflection                             ? mirror->image
                            : masked     ? ctx.shadowMask
                            : ownShadow  ? cascade.map
                                         : rs_.Textures().GetDefaults().White);
    // A REF_'s blurred mirror rides the depth copy's register, which it never reads.
    if (reflection && mirror->blurred != gfx::TextureHandle::Invalid)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, kSceneDepthRegister, mirror->blurred);
    if (passDebug_.drawSurfaces)
        DrawSurface(item, ctx, *surf, geo, key);
    if (!key.depthOnly && key.pass == 0 && (item.hair == HairPart::None || item.hair == HairPart::Front))
        EmitOverlay(item, ctx, key);
}

void M3StandardShading::EmitOverlay(const render_detail::DrawItem& item,
                                    const core::PassContext& ctx, const PsoKey& key) {
    auto& overlay = rs_.Pipeline().MeshOverlay();
    if (!overlay.WantsGeoset(ctx.pass, *item.view, item.geoIdx, false))
        return;
    mesh_overlay::OverlayDraw d;
    d.view = item.view;
    d.geoIdx = item.geoIdx;
    d.vs = key.skinned ? vsOverlaySkinned_ : vsOverlay_;
    d.cbSlot = 3;
    d.target.rtv = key.rtv;
    d.target.extra[0] = key.extra0;
    d.target.extra[1] = key.extra1;
    d.target.extra[2] = key.extra2;
    d.target.extraCount = key.extraRtvCount;
    d.target.dsv = key.dsv;
    overlay.Emit(rs_.Pipeline().Gfx()->GetImmediateContext(), d);
}

void M3StandardShading::DrawSurface(const render_detail::DrawItem& item,
                                    const core::PassContext& ctx, const M3Surface& surface,
                                    const GPUGeoset& geo, const PsoKey& key) {
    const M3Surface* surf = &surface;
    auto* cmd = rs_.Pipeline().Gfx()->GetImmediateContext();
    // Every texture slot, every draw — which of them survive into the
    // compiled PS is Slang's dead-code decision, and binding fewer than it
    // kept is a descriptor the runtime never writes (m2_shading.cpp's
    // lesson). Samplers are the four wrap VARIANTS, not one per layer: the
    // D3D12 root signature budgets four per stage, and four states is all
    // that exists — the layer picks its slot in the CB.
    BindLayerTextures(cmd, *surf, item.view->textures, rs_.Textures().GetDefaults());
    // A VON_'s generated noise volumes, over the white its maps' registers got.
    if (surf->kind == M3SurfaceKind::VolumeNoise)
        for (u32 k = 0; k < 2; ++k)
            if (const NoiseAtlas* a = NoiseAtlasFor(surf->noiseVolumes[k].type, surf->noiseVolumes[k].amplitude,
                                                    surf->noiseVolumes[k].persistence))
                cmd->BindShaderResource(gfx::ShaderStage::Pixel, kM3RegisterPool[k + 1], a->texture);
    for (u32 w = 0; w <= assets::kSamplerWrapBitsMask; ++w)
        cmd->BindSampler(gfx::ShaderStage::Pixel, w, rs_.Samplers().WrapVariant(w));

    // G1 hook, after the PSO resolved and the CB was written.
    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::M3Standard);
        d.blendClass = static_cast<u8>(item.key.blend);
        d.streamMask = debug::kStreamBase;
        d.surface = static_cast<i32>(item.key.surface);
        d.matFlags = static_cast<i32>(surf->materialFlags);
        d.filterMode = static_cast<i32>(surf->blendMode);
        // Clamped to the trace record's width, which is a cross-profile file
        // format — widening it would invalidate every recorded baseline, and
        // the slots past it (gloss, the second alpha mask) are not what a
        // draw-order diff is looking at.
        for (u32 u = 0; u < kLayerCount && u < static_cast<u32>(debug::kTraceTexSlots); ++u)
            d.texIds[u] = surf->layers[u].textureId;
        d.psoKey = debug::TracePsoKey({
            .psPermute = static_cast<u32>(key.blend) | (key.mrt ? 0x100u : 0u) |
                         (key.skinned ? 0x200u : 0u),
            .vertexLayout = key.layoutId,
            .extraRtvCount = key.extraRtvCount,
        });
        d.palettePath = key.skinned ? 2 : 0;
        d.paletteSlots = (key.skinned && item.view->skinning)
                             ? item.view->skinning->GeosetPaletteSize(geo.geosetId)
                             : 0;
        debug::RecordUnlitDraw(d, *item.view, geo, ctx);
    }

    cmd->DrawIndexed(geo.indexCount);
}

gfx::PipelineHandle M3StandardShading::GetOrBuildWorldVertexPso(const WorldVertexPsoKey& key) {
    if (auto it = worldVertexPsos_.find(key); it != worldVertexPsos_.end())
        return it->second;
    auto* gfxDev = rs_.Pipeline().Gfx();
    if (!gfxDev)
        return gfx::PipelineHandle::Invalid;

    // sc2::M3WorldVertex, in vsM3World's field order (Vulkan, WebGPU and Metal
    // take locations from array position). The whole shading frame rides
    // along, so a lit, normal-mapped or fresnel particle shades against its
    // own frame rather than the eye vector. One TEXCOORD, never TEXCOORD1 (the
    // slangc semantic trap m2_combiners.slang documents).
    using sc2::M3WorldVertex;
    const gfx::InputElement elements[] = {
        {"POSITION", 0, gfx::Format::R32G32B32_FLOAT, offsetof(M3WorldVertex, position), 0},
        {"NORMAL", 0, gfx::Format::R32G32B32_FLOAT, offsetof(M3WorldVertex, normal), 0},
        {"TANGENT", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(M3WorldVertex, tangent), 0},
        {"BINORMAL", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(M3WorldVertex, binormal), 0},
        {"COLOR", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(M3WorldVertex, color), 0},
        {"TEXCOORD", 0, gfx::Format::R32G32B32A32_FLOAT, offsetof(M3WorldVertex, uv), 0},
    };

    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vsWorld_;
    desc.ps = key.displace ? psDisplace_ : ps_; // the full material PS — same layer stack a geoset gets
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[0] = sizeof(M3WorldVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = M3BlendDesc(key.displace ? static_cast<u8>(BlendMode::AlphaBlend) : key.blend);
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = !key.displace && M3BlendWritesDepth(key.blend);
    if (key.screenList != 0) {
        // sub_102976500: the material's state with the depth write cleared, and
        // list 15's colour mask cut to alpha.
        desc.blend = key.blend < std::size(kM3ScreenBlendTable) ? kM3ScreenBlendTable[key.blend]
                                                               : kM3ScreenBlendTable[0];
        desc.blend.colorWrite = key.screenList != 15;
        desc.depthStencil.depthWrite = false;
    }
    // GetOrBuildPso's passes 2 and 6.
    if (key.shadow == 1) {
        desc.ps = psCaster_;
        desc.blend = {};
        desc.blend.colorWrite = false;
        desc.blend.alphaWrite = false;
        desc.depthStencil.depthWrite = true;
    } else if (key.shadow == 2) {
        desc.blend.alphaWrite = false;
        desc.depthStencil.depthWrite = false;
    }
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    desc.rasterizer.cull = key.twoSided ? gfx::CullMode::None : gfx::CullMode::Back;
    desc.rasterizer.frontCCW = true;
    desc.rtvFormat = key.rtv;
    desc.dsvFormat = key.dsv;
    desc.extraRtvFormats[0] = key.extra0;
    desc.extraRtvFormats[1] = key.extra1;
    desc.extraRtvFormats[2] = key.extra2;
    desc.extraRtvCount = key.extraRtvCount;
    // Declared only to satisfy the scene pass' attachment set; the forward
    // PS writes SV_Target0 alone and must leave the G-buffer cleared,
    // exactly as a transparent geoset draw does (Draw's key.mrt == false arm).
    desc.extraColorWrite = false;
    desc.compileInBackground = true;

    const auto pso = gfxDev->CreateGraphicsPipeline(desc);
    worldVertexPsos_.emplace(key, pso);
    return pso;
}

void M3StandardShading::DrawWorldVertices(model::Actor& actor, i32 surfaceIndex,
                                          gfx::BufferHandle vb, i32 vertexOffset, i32 vertexCount,
                                          const bls::FrameInputs& frame, M3WorldVertexKind kind,
                                          i32 emitterId, bool forceUnshaded, bool distortion,
                                          u8 screenList, bool localLights, bool caster) {
    Init();
    if (vsWorld_ == gfx::ShaderHandle::Invalid || ps_ == gfx::ShaderHandle::Invalid ||
        vertexCount <= 0 || vb == gfx::BufferHandle::Invalid)
        return;

    const auto* table = core::SurfaceTableCast<M3SurfaceTable>(actor.render.surfaceTable.get());
    const M3Surface* surf = table ? table->Surface(static_cast<u32>(surfaceIndex)) : nullptr;
    if (!surf || !surf->valid)
        return;
    if (distortion != (surf->kind == M3SurfaceKind::Displacement))
        return;

    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd)
        return;

    WorldVertexPsoKey key;
    key.rtv = rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    // A composite section's row fades by its multiplier, and is not drawn at zero.
    f32 modelAlpha = actor.parentVisibility;
    if (surf->weightSlot >= 0 && static_cast<usize>(surf->weightSlot) < actor.render.compositeWeights.size()) {
        const f32 weight = actor.render.compositeWeights[static_cast<usize>(surf->weightSlot)];
        if (weight <= 0.0f)
            return;
        modelAlpha *= weight;
    }
    if (caster && !CastsShadow(*surf, modelAlpha, shadowStage_))
        return;
    key.blend = M3EffectiveBlend(*surf, modelAlpha);
    // Dual-sided regardless of the material's TwoSided flag, and for both
    // producers: a camera-facing billboard flips winding as the camera orbits,
    // and a ribbon tube's far wall faces away, so a single-sided cull drops
    // half of it (the "wrong winding" look). Draw cull-none, as the WC3 paths
    // already do — `FromParticleDesc` sets kDisableCull on EVERY particle and
    // the ribbon takes dl.twoSided; the shader's back-face normal flip
    // (params0.w bit 2, keyed on this) then lights both walls. Ribbon.fx:532
    // calls planar ribbons dual-sided.
    key.twoSided = true;
    if (distortion) {
        key.rtv = DistortionFormat(rs_.GetDistortionService());
        key.extra0 = key.extra1 = key.extra2 = gfx::Format::Unknown;
        key.extraRtvCount = 0;
        key.displace = true;
    } else if (caster) {
        const bool colored = shadowStage_ == ShadowStage::TransparentColor;
        key.rtv = colored ? Sc2ScreenMaskService::kTransparentColorFormat : gfx::Format::Unknown;
        key.dsv = gfx::Format::D32_FLOAT;
        key.extra0 = key.extra1 = key.extra2 = gfx::Format::Unknown;
        key.extraRtvCount = 0;
        key.shadow = colored ? 2 : 1;
    } else if (screenList != 0) {
        key.extra0 = key.extra1 = key.extra2 = gfx::Format::Unknown;
        key.extraRtvCount = 0;
        key.screenList = screenList;
    }
    const gfx::PipelineHandle pso = GetOrBuildWorldVertexPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    // Its own pass CB, so the interleaved draw never disturbs passCb_ that a
    // later geoset transparent draw still reads. It carries the SAME lighting
    // rig — a lit strip or particle must light, not shade against zero and go
    // black (which is exactly what an empty CB did).
    if (auto* c = static_cast<M3PassCb*>(gfxDev->MapBuffer(worldPassCb_))) {
        Vector3f eye = rs_.Pipeline().FrameCamera().GetSource();
        if (caster) {
            const Matrix44f back = Matrix44f::inverse(frame.view);
            eye = {back.data[3][0], back.data[3][1], back.data[3][2]};
        }
        WritePassCb(*c, frame.view, frame.projection, eye,
                    core::ShadesLinearLight(rs_.Pipeline().ActiveProfile()));
        // A ribbon or a particle meets the grid as it would the terrain; a
        // splat is laid on it.
        c->ground = SoftGround(rs_, kind != M3WorldVertexKind::Splat && !mirrorPass_ && !caster);
        gfxDev->UnmapBuffer(worldPassCb_);
    }

    const bool unshaded =
        forceUnshaded || (surf->materialFlags & static_cast<u32>(MaterialFlag::Unshaded)) != 0;
    const gfx::TextureHandle sceneDepth =
        caster ? gfx::TextureHandle::Invalid : rs_.Pipeline().FrameSoftDepth();
    // A lit one stands in the key's shadow, as a transparent geoset does. The
    // colour a caster throws is lit without it.
    const auto cascade = rs_.Pipeline().FrameKeyShadow();
    const bool ownShadow = !caster && !distortion && screenList == 0 && cascade.map != gfx::TextureHandle::Invalid;
    u32 flagBits = SurfaceFlagBits(*surf, surf->twoSided, true) | (ownShadow ? kOwnShadow : 0u) |
                   (localLights ? ForwardLightBits(*surf) : 0u);
    if (caster)
        flagBits &= ~4096u;

    if (auto* c = static_cast<M3DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        *c = M3DrawCb{};
        c->world = Matrix44f::identity(); // the stream is world-space already
        // The material decides shading, exactly as a geoset, unless the caller
        // forced it off — Unshaded and the flag bits ride through so a lit ribbon
        // lights and an emissive one glows.
        // The back-face flip is the material's TwoSided; the cull stays off.
        // Never in the G-buffer, so never under the deferred lights either.
        c->params0 = {M3AlphaRef(*surf, modelAlpha), unshaded ? 1.0f : 0.0f, surf->specularExponent,
                      static_cast<f32>(flagBits | kExplicitFrame |
                                       (kind == M3WorldVertexKind::Splat ? kSplatOnGround : 0u))};
        // No SNORM fold for the uv (.x/.y unused by this VS); .z the
        // emissive multiplier, .w the AlphaFactor coverage (parent visibility).
        c->uvTransform = {1.0f, 0.0f, surf->emissiveMultiplier, modelAlpha};
        {
            const bool linear = core::ShadesLinearLight(rs_.Pipeline().ActiveProfile());
            const Sc2TeamColor& tc = ResolveSc2TeamColor(actor.teamColor);
            auto enc = [&](const Vector3f& v) -> Vector4f {
                if (!linear)
                    return {v.x, v.y, v.z, 0.0f};
                return {SrgbToLinear(v.x), SrgbToLinear(v.y), SrgbToLinear(v.z), 0.0f};
            };
            c->teamDiffuse = enc(tc.diffuse);
            c->teamEmissive = enc(tc.emissive);
        }
        // The full material layer stack, exactly as the geoset path: a strip
        // takes the same UV TRS every other layer does, so the wings' -90° and
        // its animated scroll land where the artist authored them.
        WriteLayerConstants(*c, *surf, actor.render.textures.get(), &actor.render.texAnimPalette,
                            &actor.render.layerMapAlphaPalette, &actor.render.layerColorPalette,
                            MakeFresnelFrame(frame.view, actor.ScaledWorldTransform(),
                                             rs_.Pipeline().ActiveProfile().WorldScale()),
                            rs_.Settings().AoEnabled());
        c->modelTint = {actor.materialTint.x, actor.materialTint.y, actor.materialTint.z, 1.0f};
        const f32 worldScale = rs_.Pipeline().ActiveProfile().WorldScale();
        const bool soft = surf->depthBlend && sceneDepth != gfx::TextureHandle::Invalid;
        c->worldParams = {worldScale > 0.0f ? 1.0f / worldScale : 1.0f,
                          soft ? surf->depthBlendFalloff * worldScale : 0.0f, 0.0f, 0.0f};
        if (distortion) {
            c->worldParams.y = sceneDepth != gfx::TextureHandle::Invalid ? 1.0f : 0.0f;
            c->displaceParams =
                DisplaceParams(DisplaceStrength(*surf, &actor.render), modelAlpha, frame.projection, worldScale);
        }
        gfxDev->UnmapBuffer(drawCb_);
    }

    cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, vb, sizeof(sc2::M3WorldVertex));
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, worldPassCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, worldPassCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, drawCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, drawCb_);

    const auto& defaults = rs_.Textures().GetDefaults();
    BindLayerTextures(cmd, *surf, actor.render.textures.get(), defaults);
    for (u32 w = 0; w <= assets::kSamplerWrapBitsMask; ++w)
        cmd->BindSampler(gfx::ShaderStage::Pixel, w, rs_.Samplers().WrapVariant(w));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kSceneDepthRegister,
                            sceneDepth != gfx::TextureHandle::Invalid ? sceneDepth : defaults.White);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kScreenMaskRegister, ownShadow ? cascade.map : defaults.White);

    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::M3Standard);
        d.blendClass = static_cast<u8>(M3ClassifySurface(*surf, modelAlpha).blend);
        d.streamMask = debug::kStreamBase;
        d.surface = surfaceIndex;
        d.matFlags = static_cast<i32>(surf->materialFlags);
        d.filterMode = static_cast<i32>(surf->blendMode);
        d.vertexCount = vertexCount;
        d.actor.rootActor = debug::TraceRootOrdinal(rs_.Scene().Actors().All(), actor.handle);
        d.actor.role = static_cast<u8>(actor.role);
        d.actor.treeDepth = static_cast<u8>(actor.treeDepth);
        d.actor.emitterId = emitterId;
        for (u32 u = 0; u < kLayerCount && u < static_cast<u32>(debug::kTraceTexSlots); ++u)
            d.texIds[u] = surf->layers[u].textureId;
        // 0x400 is the ribbon marker the baselines were recorded with, so it
        // stays put and the particle takes the next bit up. Without one the
        // two producers hash identically whenever they share a blend mode.
        const u32 kindBit = kind == M3WorldVertexKind::Ribbon     ? 0x400u
                            : kind == M3WorldVertexKind::Particle ? 0x800u
                                                                  : 0x1000u;
        d.psoKey = debug::TracePsoKey({
            .psPermute = static_cast<u32>(key.blend) | kindBit,
            .extraRtvCount = key.extraRtvCount,
        });
        debug::RecordProducerDraw(d);
    }

    cmd->Draw(vertexCount, vertexOffset);
}

void M3StandardShading::DrawSplatOnGeoset(model::Actor& actor, i32 surfaceIndex, model::Actor& receiver,
                                          i32 geoIdx, const Matrix44f& toBox, f32 alpha, f32 fadeScale,
                                          const bls::FrameInputs& frame) {
    Init();
    if (!IsAvailable())
        return;
    const auto* table = core::SurfaceTableCast<M3SurfaceTable>(actor.render.surfaceTable.get());
    const M3Surface* surf = table ? table->Surface(static_cast<u32>(surfaceIndex)) : nullptr;
    const auto& geosets = receiver.render.gpuGeosets;
    if (!surf || !surf->valid || surf->kind != M3SurfaceKind::Standard || geoIdx < 0 ||
        static_cast<usize>(geoIdx) >= geosets.size())
        return;
    const GPUGeoset& geo = geosets[static_cast<usize>(geoIdx)];
    if (geo.ib == gfx::BufferHandle::Invalid || geo.indexCount == 0)
        return;
    const auto* receiverTable = core::SurfaceTableCast<M3SurfaceTable>(receiver.render.surfaceTable.get());
    const auto& keys = receiver.render.surfaces;
    const M3Surface* host = receiverTable && geo.surfaceCount > 0 && geo.surfaceBegin < keys.size()
                                ? receiverTable->Surface(keys[geo.surfaceBegin].surface)
                                : nullptr;
    auto* gfxDev = rs_.Pipeline().Gfx();
    auto* cmd = gfxDev ? gfxDev->GetImmediateContext() : nullptr;
    if (!cmd || !host)
        return;

    render_detail::RenderableView rv;
    render_detail::FillRenderableView(rv, receiver, rs_.Scene().Actors().All());
    f32 modelAlpha = alpha * actor.parentVisibility;
    if (surf->weightSlot >= 0 && static_cast<usize>(surf->weightSlot) < actor.render.compositeWeights.size())
        modelAlpha *= actor.render.compositeWeights[static_cast<usize>(surf->weightSlot)];
    if (modelAlpha <= 0.0f)
        return;

    PsoKey key;
    key.rtv = rs_.Pipeline().SceneTargetFormat();
    key.dsv = rs_.Pipeline().DepthStencilFormat();
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    key.extraRtvCount = rs_.Pipeline().SceneExtraRtvFormats(extra);
    key.extra0 = extra[0];
    key.extra1 = extra[1];
    key.extra2 = extra[2];
    key.layoutId = geo.layoutId;
    key.stride = geo.baseStride;
    // A projector row takes vertex alpha, so its blend is never opaque and the
    // surface's own depth is tested, not rewritten.
    key.blend = M3EffectiveBlend(*surf, modelAlpha);
    key.skinned = ResolveSkinned(rv, geo);
    const gfx::PipelineHandle pso = GetOrBuildPso(key);
    if (pso == gfx::PipelineHandle::Invalid)
        return;

    const Matrix44f& view = frame.view;
    if (auto* c = static_cast<M3PassCb*>(gfxDev->MapBuffer(worldPassCb_))) {
        WritePassCb(*c, view, frame.projection, rs_.Pipeline().FrameCamera().GetSource(),
                    core::ShadesLinearLight(rs_.Pipeline().ActiveProfile()));
        gfxDev->UnmapBuffer(worldPassCb_);
    }
    const auto cascade = rs_.Pipeline().FrameKeyShadow();
    const bool ownShadow = cascade.map != gfx::TextureHandle::Invalid;
    const bool unshaded = (surf->materialFlags & static_cast<u32>(MaterialFlag::Unshaded)) != 0;
    const f32 worldScale = rs_.Pipeline().ActiveProfile().WorldScale();
    if (auto* c = static_cast<M3DrawCb*>(gfxDev->MapBuffer(drawCb_))) {
        *c = M3DrawCb{};
        c->world = rv.worldTransform.transpose();
        // The receiver's vertex colour never reaches the splat: model.fx's
        // is (1, 1, 1, depth fade), which the shader takes from splatU.w.
        c->params0 = {M3AlphaRef(*surf, modelAlpha), unshaded ? 1.0f : 0.0f, surf->specularExponent,
                      static_cast<f32>(SurfaceFlagBits(*surf, false, false) | kSplatOnGeoset |
                                       (ownShadow ? kOwnShadow : 0u) | ForwardLightBits(*surf))};
        c->uvTransform = {32767.0f * host->uvMultiply, host->uvOffset, surf->emissiveMultiplier, modelAlpha};
        {
            const bool linear = core::ShadesLinearLight(rs_.Pipeline().ActiveProfile());
            const Sc2TeamColor& tc = ResolveSc2TeamColor(actor.teamColor);
            auto enc = [&](const Vector3f& v) -> Vector4f {
                if (!linear)
                    return {v.x, v.y, v.z, 0.0f};
                return {SrgbToLinear(v.x), SrgbToLinear(v.y), SrgbToLinear(v.z), 0.0f};
            };
            c->teamDiffuse = enc(tc.diffuse);
            c->teamEmissive = enc(tc.emissive);
        }
        WriteLayerConstants(*c, *surf, actor.render.textures.get(), &actor.render.texAnimPalette,
                            &actor.render.layerMapAlphaPalette, &actor.render.layerColorPalette,
                            MakeFresnelFrame(view, rv.worldTransform, worldScale),
                            rs_.Settings().AoEnabled());
        c->modelTint = {actor.materialTint.x, actor.materialTint.y, actor.materialTint.z, 1.0f};
        c->worldParams = {worldScale > 0.0f ? 1.0f / worldScale : 1.0f, 0.0f, 0.0f, 0.0f};
        c->splatBox = toBox.transpose();
        // The box's U axis: toBox's first column, a similarity's inverse.
        const Vector3f u =
            Normalized({toBox.data[0][0], toBox.data[1][0], toBox.data[2][0]}, Vector3f{1.0f, 0.0f, 0.0f});
        c->splatU = {u.x, u.y, u.z, fadeScale};
        gfxDev->UnmapBuffer(drawCb_);
    }

    const auto& defaults = rs_.Textures().GetDefaults();
    cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, geo.Stream(core::StreamId::Base), geo.baseStride);
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, worldPassCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, worldPassCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 1, drawCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, drawCb_);
    if (key.skinned)
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, geo.bonePaletteCb);
    BindLayerTextures(cmd, *surf, actor.render.textures.get(), defaults);
    for (u32 w = 0; w <= assets::kSamplerWrapBitsMask; ++w)
        cmd->BindSampler(gfx::ShaderStage::Pixel, w, rs_.Samplers().WrapVariant(w));
    const gfx::TextureHandle sceneDepth = rs_.Pipeline().FrameSoftDepth();
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kSceneDepthRegister,
                            sceneDepth != gfx::TextureHandle::Invalid ? sceneDepth : defaults.White);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, kScreenMaskRegister, ownShadow ? cascade.map : defaults.White);

    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::M3Standard);
        d.blendClass = static_cast<u8>(M3ClassifySurface(*surf, modelAlpha).blend);
        d.streamMask = debug::kStreamBase;
        d.surface = surfaceIndex;
        d.matFlags = static_cast<i32>(surf->materialFlags);
        d.filterMode = static_cast<i32>(surf->blendMode);
        d.vertexCount = static_cast<i32>(geo.indexCount);
        d.actor.rootActor = debug::TraceRootOrdinal(rs_.Scene().Actors().All(), actor.handle);
        d.actor.role = static_cast<u8>(actor.role);
        d.actor.treeDepth = static_cast<u8>(actor.treeDepth);
        for (u32 u = 0; u < kLayerCount && u < static_cast<u32>(debug::kTraceTexSlots); ++u)
            d.texIds[u] = surf->layers[u].textureId;
        d.psoKey = debug::TracePsoKey({
            .psPermute = static_cast<u32>(key.blend) | 0x2000u,
            .vertexLayout = key.layoutId,
            .extraRtvCount = key.extraRtvCount,
        });
        debug::RecordProducerDraw(d);
    }
    cmd->DrawIndexed(geo.indexCount);
}

core::SurfaceClass M3StandardShading::Classify(const render_detail::RenderableView& view,
                                               const GPUGeoset& geo) const {
    (void)view;
    (void)geo;
    // Only reached for a geoset with no surface range (table build failed).
    return {.visible = true, .blend = core::BlendClass::Opaque, .needsDepthFill = false};
}

core::SurfaceClass M3StandardShading::ClassifySurface(const render_detail::RenderableView& view,
                                                      const GPUGeoset& geo, u32 surface) const {
    const M3SurfaceTable* table = TableOf(view);
    const M3Surface* s = table ? table->Surface(surface) : nullptr;
    if (!s)
        return {.visible = false};
    // The same alpha Draw promotes the blend by, so a fading opaque surface
    // sorts with the transparents it now is.
    core::SurfaceClass c = M3ClassifySurface(*s, geo.geosetAlpha * view.parentVisibility);
    // A later composite section rides its first section's opaque bucket while
    // that one draws opaque, at full alpha. It keeps its own blend, so it is
    // drawn after the first in geoset order and writes no depth.
    if (c.visible && c.blend == core::BlendClass::Transparent && s->opaqueBucket) {
        f32 leadAlpha = view.parentVisibility;
        if (s->compositeLead >= 0 && view.geosets &&
            static_cast<usize>(s->compositeLead) < view.geosets->size())
            leadAlpha *= (*view.geosets)[static_cast<usize>(s->compositeLead)].geosetAlpha;
        if (leadAlpha >= 1.0f) {
            c.blend = core::BlendClass::Opaque;
            c.needsDepthTwin = false;
        }
    }
    return c;
}

core::VertexNeeds M3StandardShading::Needs(u32 surface) const {
    (void)surface;
    // Four UV sets: a layer may map UV 2 or 3 (M3UvSourceFor); a mesh with
    // fewer simply has fewer.
    return core::VertexNeeds{.position = true,
                             .normal = true,
                             .tangent = true,
                             .uvSets = 4,
                             .boneWeights = true};
}

i32 M3StandardShading::SelectLights(bls::FrameInputs& frame, const bls::LightingContext& lighting,
                                    const Matrix44f& viewMat, const Vector3f& surfaceWS) const {
    (void)frame;
    (void)lighting;
    (void)viewMat;
    (void)surfaceWS;
    // The key light is pass-global (BeginPass writes it); local lights reach
    // pixels through the deferred pass, never the WC3 palette.
    return 0;
}

core::EmitMask M3StandardShading::Emits(u32 surface, core::PassSlot pass) const {
    (void)surface;
    if (pass == core::PassSlot::ShadowMap || pass == core::PassSlot::DepthPrepass)
        return core::EmitMask::Depth;
    if (pass == core::PassSlot::GBuffer) {
        return core::EmitMask::Color | core::EmitMask::Depth | core::EmitMask::LinearDepth |
               core::EmitMask::Normal | core::EmitMask::Diffuse | core::EmitMask::Specular |
               core::EmitMask::SpecPower;
    }
    return core::EmitMask::DefaultColor;
}

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes
