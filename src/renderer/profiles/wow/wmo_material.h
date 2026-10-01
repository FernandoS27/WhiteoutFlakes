#pragma once

// ============================================================================
// A WMO batch's material, device-free: what 12.1 derives from a MOMT record
// and the batch's place in its group, and the constants its `uber` program
// reads (WMO_RE.md B §3–§5).
//
// The state word is 12.1's own 32-bit key, built as
// `CMapObjGroup_CreateBatchMaterials` (0x141B18810) builds it and decoded by
// the accessors below, so a test can pin it bit for bit.
// ============================================================================

#include "gfx/gfx_pipeline_types.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief 12.1's lighting modes (state bits 13–15 and 22–24).
enum class WmoLightMode : u8 {
    Unlit = 0,
    UnlitVertexColor = 1, ///< unlit, the texture times 2·MOCV
    Exterior = 2,         ///< the zone's sun and ambients
    Interior = 3,         ///< the root's ambient triple, no direct light
    Window = 4,           ///< DayNight's window colours
};

/// @brief One batch's two registered states: slot 1, what a placement draws
///        by default, and slot 0, its variant under the interior fog.
struct WmoBatchStates {
    u32 slot1 = 0;
    u32 slot0 = 0;
};

/// @brief `CMapObjGroup_CreateBatchMaterials`: @p materialFlags and
///        @p blendMode are MOMT's, @p shader the one it draws with after the
///        missing-texture fallback. @p transBatch: the batch index is below
///        MOGP's transBatchCount. @p hasVertexColors: the group's colour set 0
///        exists. @p unlitList: the root is on 12.1's hard-coded list whose
///        exterior batches take the interior ambient (unlit without MOCV)
///        and the interior fog.
WmoBatchStates WmoBatchStateFor(u32 materialFlags, u32 blendMode, u32 shader, bool transBatch,
                                u32 groupFlags, bool hasVertexColors, bool unlitList);

// ---- The state word's fields -------------------------------------------------
inline u32 WmoStateClass(u32 s) {
    return s & 7u;
} ///< 0 prepass, 1 opaque, 2 transparent
inline u32 WmoStateShader(u32 s) {
    return (s >> 3) & 0x1Fu;
}
inline u32 WmoStateBlend(u32 s) {
    return (s >> 8) & 0xFu;
} ///< EGxBlend
inline bool WmoStateCull(u32 s) {
    return ((s >> 12) & 1u) != 0;
}
inline WmoLightMode WmoStateLight(u32 s) {
    return static_cast<WmoLightMode>((s >> 13) & 7u);
}
inline bool WmoStateInteriorFlag(u32 s) {
    return ((s >> 16) & 1u) != 0;
}
inline u32 WmoStateFog(u32 s) {
    return (s >> 17) & 7u;
} ///< bit 0 interior id, bit 1 exterior id
inline WmoLightMode WmoStateLight2(u32 s) {
    return static_cast<WmoLightMode>((s >> 22) & 7u);
}
inline u32 WmoStateFog2(u32 s) {
    return (s >> 25) & 7u;
}
inline bool WmoStateDual(u32 s) {
    return ((s >> 28) & 1u) != 0;
}

/// @brief The hard-coded roots whose exterior groups light as interiors
///        (`CMapObj_CreateFromRootData` 0x141A7E5B0's first table).
bool WmoUnlitListed(u32 rootFileId);

/// @brief The UV generator each of the three generated coordinates uses,
///        VS cb2[1].xyz (`MapObjRender_ApplyMaterial` 0x141B4930A): 0 UV0 through
///        texture matrix 0, 1 UV1 through matrix 1, 2 sphere map, 3 reflection,
///        4 zero, 5 planar, 6 raw UV2, 7 raw UV0, 8 UV2 through matrix 0.
struct WmoUvGenerators {
    i32 uv[3] = {0, 0, 0};
};
WmoUvGenerators WmoUvGeneratorsFor(u32 shader);

/// @brief PS cb0[5].y: 2 for shaders 11, 12 and 17, whose second layer is the
///        sphere map; 0 otherwise.
f32 WmoEnvUvMode(u32 shader);

/// @brief PS cb0[24].x for an EGxBlend: 1 opaque, 2 the 128/255 alpha key,
///        4 premultiplied (BlendAdd), 0 the rest.
u8 WmoAlphaMode(u32 blendMode);

/// @brief PS cb0[24].y: 2 for a lit mode, 0 otherwise.
inline f32 WmoPixelLightMode(WmoLightMode mode) {
    return static_cast<u8>(mode) >= 2 ? 2.0f : 0.0f;
}

/// @brief The night weight SIDN materials scale their emissive colour by
///        (`DayNight_InterpTable(0x1445687E0, …)`): 1 from 19:00 to 06:00, 0
///        from 07:00 to 18:00, linear between. @p dayFraction is in [0, 1).
f32 WmoSidnWeight(f32 dayFraction);

/// @brief An EGxBlend's GPU blend (`GxPipelineDesc_ToPmDesc` 0x1430877B0's
///        tables): WMO hands MOMT.blendMode to the pipeline as the engine's
///        blend enum unchanged, always with an ADD op and RGBA writes.
gfx::BlendDesc WmoBlendDesc(u32 blendMode);

/// @brief Whether 12.1 draws the batch in a list at all: MOBA batches go to
///        list 1 (blend ≤ 1) or 2 (above); the prepass list is MOPB's.
inline bool WmoTransparentBlend(u32 blendMode) {
    return (blendMode & 0xFu) > 1u;
}

} // namespace whiteout::flakes::renderer::profiles::wow
