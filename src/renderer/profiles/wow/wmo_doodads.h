#pragma once

// ============================================================================
// A WMO doodad as the `.m2` path takes it, device-free: where its model sits
// in the WMO, and the light an interior one is drawn with in place of the
// zone's (WMO_RE.md C §4).
// ============================================================================

#include "m2_lighting.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wow/wmo/runtime.h>

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief MODD entry @p def's placement in the WMO, for row vectors
///        (`CMapObj_CreateDoodadDef` 0x141AC7A50): scale, then rotate by 12.1's
///        own quaternion matrix, then translate.
Matrix44f WmoDoodadTransform(const ::whiteout::models::wow::wmo::DoodadDef& def);

/// @brief @p lit as `CMapDoodadDef_SelectLights` (0x141AFF200) hands it to the
///        model's lighting: the three ambients and one directional light with no
///        falloff, its direction carried into @p def's model space so a draw
///        can take it on to the world.
M2LightInfo WmoDoodadLight(const ::whiteout::models::wow::wmo::DoodadLighting& lit,
                           const ::whiteout::models::wow::wmo::DoodadDef& def);

} // namespace whiteout::flakes::renderer::profiles::wow
