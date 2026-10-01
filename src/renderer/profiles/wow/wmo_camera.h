#pragma once

// ============================================================================
// The WMO the camera stands in (12.1's view+608, `CWorldView_UpdateViewer`
// 0x141AF1390): the one whose surface is nearest straight below the eye, and
// what that changes for the frame. Its interior batches light by the camera's
// ambient (`CMapObjDef_UpdateCameraAmbient`) and its fog joins the zone's
// (`CMapObj_QueryGroupFog`).
// ============================================================================

#include "renderer/model/actor_manager.h"
#include "whiteout/flakes/types.h"
#include "wow_zone_light.h"

#include <whiteout/models/wow/wmo/runtime.h>

#include <optional>

namespace whiteout::flakes::renderer::profiles::wow {

struct WowCameraWmo {
    u32 actor = 0; ///< The camera's WMO actor, when `location.inside`.
    ::whiteout::models::wow::wmo::CameraLocation location;
    /// dPort: to the nearest exterior portal; 0 with no interior camera group.
    f32 portalDistance = 0.0f;
    /// A camera group is an interior one (no MOGP 0x48).
    bool inInterior = false;
    /// The WMO's own fog, where `CMapObj_QueryGroupFog` gives one.
    std::optional<::whiteout::models::wow::wmo::Fog> fog;
};

/// Find the camera's WMO among @p actors for an eye at @p eye (world, renderer
/// units, @p unitsPerYard to a yard), and set every WMO table's camera ambient:
/// the camera WMO's blend, none for the others.
WowCameraWmo LocateWowCamera(model::ActorManager::Map& actors, const Vector3f& eye,
                             f32 unitsPerYard);

/// @brief 12.1's horizon at its defaults (`World_GetHorizonDistance`
///        0x141A94DB0: farclip 1000, horizonStart 800), yards: where a far
///        proxy's LOD level starts.
inline constexpr f32 kWowHorizonDistance = 800.0f;

/// @brief One frame of every WMO placement's group levels
///        (`WmoLodCtx_UpdatePlacementLods` 0x141B33530,
///        `CMapObjDefGroup_UpdateLodRefs` 0x141B33AD0): every fourth frame,
///        and every frame for the WMO @p camera stands in, each group moves to its
///        target level once that level's file is loaded (a placeholder at
///        once); the first update takes the targets as they are.
void StepWmoLod(model::ActorManager::Map& actors, const Vector3f& eye, const WowCameraWmo& camera);

/// @p camera as the DayNight's WMO fog inputs (MergeWmoFog).
WowWmoFogView WmoFogViewOf(const WowCameraWmo& camera);

} // namespace whiteout::flakes::renderer::profiles::wow
