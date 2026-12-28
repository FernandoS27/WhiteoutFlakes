#pragma once

/// @file enums.h
/// @brief Canonical definitions for renderer-facing public enums.
///
/// Internal renderer code pulls these into its own namespaces via `using`
/// aliases so existing code keeps compiling without changes, while
/// consumers of the public API see them under `whiteout::flakes::*`.

#include "gfx_types.h"
#include "types.h"

namespace whiteout::flakes {

using ::whiteout::flakes::gfx::GfxApi;

/// @brief Material-rendering path: legacy fixed-function-style (SD) vs
///        Reforged PBR (HD).
///
/// Two values, not three: Warcraft III grew a third *art tier* in 3.0.0
/// (see Wc3ArtTier) but not a third material path — Definitive models tag
/// their layers with the same HD shader the Reforged ones do, so they render
/// down the HD path. The tier says which files to read; this says how to
/// draw them.
/// @bind
enum class RenderMode : u8 {
    SD = 0, ///< Standard-Definition: classic WC3 materials.
    HD = 1, ///< High-Definition: Reforged PBR materials with IBL.
};

/// @brief Which Warcraft III art tier to read assets from.
///
/// Warcraft III's CASC storage is a TVFS mod chain, and 3.0.0 added a third
/// overlay to it. The game selects between them with `-hd 0|1|2` and names
/// them Classic, Reforged and Definitive; each tier reads its own overlay
/// first and falls through to the older ones, so a tier is a starting point
/// in a chain rather than an exclusive choice. Definitive does not replace
/// Reforged: 2,780 paths exist only under `_hd.w3mod`, and a Definitive
/// install still reaches them.
///
/// Meaningless for every other product, whose storages have one namespace.
/// @bind
enum class Wc3ArtTier : u8 {
    Classic = 0,    ///< `war3.w3mod:` only. The original 2002 art.
    Reforged = 1,   ///< `_hd.w3mod:` over Classic. The 2020 HD remake.
    Definitive = 2, ///< `_de.w3mod:` over Reforged over Classic. Added in 3.0.0.
};

/// @brief Transport state of a scene's playback clock.
///
/// `Paused` and `Stopped` both hold time still; they differ in where the
/// clock sits. Pausing keeps the current instant, so resuming continues
/// mid-animation with particles still in flight. Stopping rewinds to the
/// start and discards transient effect state, so resuming plays the scene
/// from the top.
/// @bind
enum class PlaybackState : u8 {
    Playing = 0, ///< Time advances normally (scaled by the scene's time scale).
    Paused = 1,  ///< Time held at the current instant.
    Stopped = 2, ///< Time held at zero, transient effect state discarded.
};

/// @brief Light-rig preset selectable from the host UI.
/// @bind
enum class LightingMode : u8 {
    InGame = 0,  ///< Engine-runtime rig (game look).
    Glue = 1,    ///< Loading-screen / portrait rig (stronger key light).
    Dynamic = 2, ///< Animated DNC-driven rig.
};

/// @brief How a Warcraft III HD frame's ambient occlusion is made.
/// @bind
enum class AoMethod : u8 {
    Gtao = 0,  ///< The viewer's own, which every other game uses too.
    Assao = 1, ///< The game's, with its values.
};

/// @brief Image-Based-Lighting probe set selection.
/// @bind
enum class IblMode : u8 {
    Portrait = 0,
    DayNight = 1,
    Dungeon = 2,
    Sunset = 3,
};

/// @brief Surface debug visualisation.
///
/// Two families share one value space: 1–14 are the PBR views (0–9 are the
/// values the old `HdDebugMode` integer used, unchanged), 15–19 the legacy
/// ones, and 1–7, 13 and the geometry views 20–26 serve both. Contiguous on
/// purpose: the generated C enum numbers its constants by position. A view a
/// surface cannot answer draws a hatch rather than black. See
/// @ref DebugViewInFamily for the menus.
/// @bind
enum class DebugView : u8 {
    Off = 0,
    Albedo = 1,        ///< Base colour (PBR) / diffuse (legacy).
    Normal = 2,        ///< Shading normal, normal map applied.
    TextureMip = 3,    ///< Mip level sampled from the base colour texture.
    LightCount = 4,    ///< Lights reaching the pixel (or the draw).
    LightingWhite = 5, ///< Lit result with a white base colour.
    LightingGrey = 6,  ///< Lit result with a 50% grey base colour.
    SpecularOnly = 7,  ///< Lit result with a black base colour.
    NoOrm = 8,         ///< PBR: lit with neutral roughness, metalness and AO.
    AoOnly = 9,        ///< Screen-space ambient occlusion.
    Roughness = 10,    ///< PBR: roughness as shaded.
    Metalness = 11,    ///< PBR
    MaterialAo = 12,   ///< PBR: baked occlusion map.
    Emissive = 13,
    TeamMask = 14,     ///< Where team colour replaces the base colour.
    VertexNormal = 15, ///< Legacy: interpolated vertex normal.
    Specular = 16,     ///< Legacy: specular colour times intensity.
    Gloss = 17,        ///< Legacy: specular exponent, normalised.
    VertexColor = 18,  ///< Legacy
    Opacity = 19,      ///< Legacy: material alpha.
    Wireframe = 20,          ///< Every edge, nothing else, nothing hidden.
    WireframeVertices = 21,  ///< Unshaded surfaces with their edges and vertices.
    WireframeTeamColor = 22, ///< Flat team-colour faces with their edges.
    WireframeWhite = 23,     ///< Lit white surfaces with their edges.
    SeeThrough = 24,         ///< Translucent grey faces, nothing hidden.
    UvChecker = 25,          ///< An 8 x 8 checker through the first UV stream.
    UvChecker2 = 26,         ///< The same through the second stream.
};

/// @brief Which debug views describe a model's materials.
/// @bind
enum class DebugViewFamily : u8 {
    Legacy = 0, ///< Specular / gloss materials: WC3 SD, SC2, WoW, Diablo III.
    Pbr = 1,    ///< Warcraft III Reforged HD materials drawn in HD.
};

/// @brief Whether @p view belongs in @p family's menu.
inline constexpr bool DebugViewInFamily(DebugView view, DebugViewFamily family) {
    const auto v = static_cast<u8>(view);
    if (v == 0)
        return true;
    // The geometry views read geometry, not materials: the wireframes and the
    // UV checkers (EDIT_MODE_UV_DESIGN.md §10.3).
    if (v >= 20 && v <= 26)
        return true;
    if (family == DebugViewFamily::Pbr)
        return v <= 14;
    return (v >= 1 && v <= 7) || v == 13 || (v >= 15 && v <= 19);
}

/// @brief Role of an actor within the scene.
///
/// Exposed to host code (e.g. the Max plugin) so it can mark an actor as
/// host-driven (`External`) and suppress automatic per-frame evaluation.
/// @bind
enum class ActorRole : u8 {
    Unit = 0,       ///< Top-level model the engine animates.
    External = 1,   ///< Host pushes time + evaluates manually.
    Attachment = 2, ///< Slot-bound child of another actor.
    PE1 = 3,        ///< Legacy PE1 sub-emitter actor.
    SPN = 4,        ///< Engine-spawned (SND / SPL / SPN events).
};

/// @brief Blend mode for material layers and particle emitters.
///
/// Values mirror the engine's encoding so MDX/PE2 → renderer mappings
/// stay equality-stable across format versions.
///
/// NOT bound — same trailing-segment naming problem as `gfx::Format`:
/// `FILTER_MODULATE_2X` becomes the invalid identifier `2X`. Unreachable
/// from the bound surface anyway. See BINDINGS.md.
enum FilterMode {
    FILTER_NONE = 0,
    FILTER_TRANSPARENT = 1,
    FILTER_BLEND = 2,
    FILTER_ADDITIVE = 3,
    FILTER_ADD_ALPHA = 4,
    FILTER_MODULATE = 5,
    FILTER_MODULATE_2X = 6,
};

/// @brief Clamp a raw integer from disk into the @ref FilterMode range
///        (out-of-range values fold to the nearest endpoint).
inline i32 MapFilterMode(i32 raw) {
    if (raw < 0)
        return FILTER_NONE;
    if (raw > 6)
        return FILTER_MODULATE_2X;
    return raw;
}

/// @brief Convert PE2's (Reforged ParticleEmitter2) blend-mode enum to
///        the renderer's @ref FilterMode.
///
/// PE2's enum order differs from the material-layer order; this table
/// re-aligns them. Unknown inputs fall back to @ref FILTER_BLEND.
inline i32 MapPE2BlendMode(i32 blendMode) {
    static constexpr i32 table[] = {FILTER_BLEND, FILTER_ADDITIVE, FILTER_MODULATE,
                                    FILTER_MODULATE_2X, FILTER_TRANSPARENT};
    if (blendMode >= 0 && blendMode < 5)
        return table[blendMode];
    return FILTER_BLEND;
}

/// @brief Bone-flag bits controlling per-bone billboarding.
///
/// Bits are OR-ed at evaluation time. `FULL` overrides per-axis locks;
/// `CAMERA_ANCHORED` makes the billboard track the camera position
/// instead of its forward axis.
enum BoneBillboardFlag : u32 {
    BONE_BILLBOARD_NONE = 0,
    BONE_BILLBOARD_FULL = 1,
    BONE_BILLBOARD_LOCK_X = 2,
    BONE_BILLBOARD_LOCK_Y = 4,
    BONE_BILLBOARD_LOCK_Z = 8,
    BONE_BILLBOARD_CAMERA_ANCHORED = 16,
};

/// @brief Which game's data a scene holds.
///
/// Selects the render profile, the model adapter and the surface table a
/// scene uses. Detected from the storage the content came from — see
/// @ref StorageBrowser::Product — or set outright with
/// `Renderer::SetSceneProduct`.
///
/// Mirrors `renderer::core::ProductId`; `renderer_api.cpp` carries a
/// `static_assert` per value so the two cannot drift silently.
/// @bind
enum class ProductId : u8 {
    /// @brief No product data. What a scene reports before anything is
    ///        loaded into it, and what the debug/unlit path uses.
    Neutral = 0,
    Wc3 = 1, ///< Warcraft III, classic or Reforged.
    Wow = 2, ///< World of Warcraft.
    Sc2 = 3, ///< StarCraft II.
    D3 = 4,  ///< Diablo III.
    D2r = 5, ///< Diablo II Resurrected.
    D4 = 6,  ///< Diablo IV.
    Overwatch = 7, ///< Overwatch, either numbering.
};

/// @brief Per-material flag bits driving render-state setup.
enum MaterialFlags {
    MAT_TWO_SIDED = 1,
    MAT_UNSHADED = 2,
    MAT_UNFOGGED = 4,
    MAT_NO_DEPTH_TEST = 8,
    MAT_NO_DEPTH_SET = 16,
    MAT_CONSTANT_COLOR = 32,
    /// Reforged: sample baked occlusion (ORM.x) through the second UV set.
    MAT_AMBIENT_OCCLUSION = 64,
    /// The layer casts into the shadow map from its back faces: the caster
    /// culls front faces instead of back ones. TwoSided still wins (no cull).
    MAT_BACK_FACES_FOR_SHADOWS = 128,
};

} // namespace whiteout::flakes
