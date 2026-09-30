#pragma once

// ============================================================================
// World of Warcraft 12.1's projected M2 batches, neither drawn as geometry.
//
// A `flags2 & 2` batch is a box decal (M2_FLAGS_RE.md §5.1a): each frame its
// first four skinned vertices become a box projected down world Z onto
// whatever the stencil says may receive it, textured by a planar map solved
// from three of them. A `flags & 4` batch is a projector (§5.1b): the same map
// over its whole section's bounds, drawn on the receivers' own geometry.
// What is here is the CPU half; m2_decal.slang and m2_projected.slang are the
// pixel halves.
// ============================================================================

#include "gfx/gfx.h"
#include "m2_material.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <optional>
#include <span>

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief One of a decal batch's first four vertices, at rest in model space.
struct M2DecalVertex {
    Vector3f position = {0.0f, 0.0f, 0.0f};
    Vector2f uv = {0.0f, 0.0f}; ///< texcoord 0, with no texture transform
    u8 bones[4] = {0, 0, 0, 0};
    u8 weights[4] = {0, 0, 0, 0};
};

/// @brief The box `sub_141910670` builds, in model units (yards).
struct M2DecalBox {
    Vector3f rasterCentre = {0.0f, 0.0f, 0.0f}; ///< the four vertices' mean
    Vector3f rasterSize = {2.0f, 2.0f, 1.0f};   ///< what the cube is drawn at
    Vector3f clipSize = {1.0f, 1.0f, 1.0f};     ///< centred on the model origin
};

/// @brief World-space texture planes: `u = dot(u.xyz, P) + u.w`.
struct M2DecalPlanes {
    Vector4f u = {1.0f, 0.0f, 0.0f, 0.0f};
    Vector4f v = {0.0f, 1.0f, 0.0f, 0.0f};
};

/// @brief The stencil test the box draws with (`M2SelectSecondaryPassPipelineState`).
struct M2DecalStencil {
    u8 readMask = 0;
    u8 ref = 0;
    gfx::CompareOp compare = gfx::CompareOp::Always;
};

/// @brief The pad 12.1 projects over when the model sets none (`CM2Model+0x740`).
inline constexpr f32 kM2DecalDefaultPad = 4.0f;

/// @brief The terrain's stencil mark, which the grid carries here.
inline constexpr u8 kM2TerrainStencilMark = 0x02;

/// @brief What an opaque M2 writes: class 0's `0x04`, with `0x10` under
///        global 0x8000000 (§3.18). The viewer has no owners for classes 1-3.
inline constexpr u8 M2StencilMark(bool mark10) {
    return static_cast<u8>(0x04 | (mark10 ? 0x10 : 0x00));
}

/// @brief `(s & 6) != 0` with global 0x20000000, so terrain and M2s;
///        `(s & 2) != 0` without, so terrain only.
M2DecalStencil M2DecalStencilFor(bool paintsModels);

/// @brief The Gx blend the box takes: Alpha for M2 blends 0-3, 5 and 6, Add
///        for 4, BlendAdd for 7.
M2Blend M2DecalBlend(M2Blend batchBlend);

/// @brief The decal's fog (`M2DecalData::fogMode`): toward the zone's colour
///        whatever the blend, as `sub_141909910` hands every decal the zone
///        record; premultiplied only when the box blends as BlendAdd; thinned by
///        @p strength (12.1's cb0[23].z). Material 0x2 is not read: the switch is
///        the scene's (`CM2Scene_SubmitDrawLists` copies scene+1707), and the
///        world's scene fogs.
Vector4f M2DecalFog(M2Blend boxBlend, f32 strength);

/// @brief @p v skinned by @p nodes (model space, row vectors), as the
///        client's palette blend does it.
Vector3f SkinM2DecalVertex(const M2DecalVertex& v, std::span<const Matrix44f> nodes);

/// @brief The box from the four skinned vertices @p pm (model units) and the
///        model's pad in yards. Zero extents become 1 before the raster box
///        doubles them, so a flat quad still rasterises.
M2DecalBox BuildM2DecalBox(const std::array<Vector3f, 4>& pm, f32 pad);

/// @brief The planar map from vertices 0-2: @p rel their world positions less
///        the camera's, in yards; @p uv their texcoords; @p camera the camera
///        in renderer units, and @p unitScale renderer units per yard.
///        Returns false, leaving @p planes as they were, where 12.1 keeps the
///        previous frame's; three points level in y give 12.1's identity map.
bool SolveM2DecalPlanes(const std::array<Vector3f, 3>& rel, const std::array<Vector2f, 3>& uv,
                        const Vector3f& camera, f32 unitScale, M2DecalPlanes& planes);

/// @brief A `flags & 4` batch's projector (`0x1418D8CC0`), in yards: its
///        section's bounds, grown by half the pad above and below, and the
///        scale that maps that height onto 0..1.
struct M2Projector {
    Vector3f min = {0.0f, 0.0f, 0.0f};
    Vector3f max = {0.0f, 0.0f, 0.0f};
    f32 zScale = 1.0f; ///< `w = (z - min.z) · zScale`
};

/// @brief The projector over @p points, the section's skinned vertices in
///        world yards; nothing below four points, as 12.1 requires.
std::optional<M2Projector> BuildM2Projector(std::span<const Vector3f> points, f32 pad);

/// @brief 12.1's distance fade (`sub_141ABD310`), from the camera's @p x,
///        @p y and the scene's far clip, all in yards: 1 within 33.3 yards of
///        the bounds, easing out over the last 33.3 before the far clip less
///        66.7. None past that, when the batch is not drawn.
std::optional<f32> M2ProjectorFade(f32 x, f32 y, const M2Projector& projector, f32 farClip);

/// @brief The terrain chunks 12.1 re-renders under a projector, as one
///        rectangle of 100/3-yard chunks (x0, y0, x1, y1) covering its bounds.
Vector4f M2ProjectorReceiverRect(const M2Projector& projector);

/// @brief The `Projected_*` program a batch takes (`sub_1418E0DB0`).
enum class M2ProjectedKind : u8 {
    None, ///< four textures: 12.1's table has no program
    Single,
    Two,
    Three,
    AddSingle, ///< one texture under blend 5
};

struct M2ProjectedProgram {
    M2ProjectedKind kind = M2ProjectedKind::None;
    bool lit = false;
};

M2ProjectedProgram M2ProjectedProgramFor(u32 textureCount, M2Blend blend, u16 materialFlags);

/// @brief A projected batch's colour. The projector hands its receivers the
///        model's `diffuse · track + emissive`, saturated and stored as bytes,
///        in place of COLOR0 whatever the blend (`sub_141901010` →
///        `sub_141AC0A80`), while a lit batch keeps the emissive in its ambients
///        too, as `SetMaterialConstants` left them.
M2BatchColor M2ProjectedColorFor(bool lit, const Vector3f& track, const Vector3f& diffuse,
                                 const Vector3f& emissive);

} // namespace whiteout::flakes::renderer::profiles::wow
