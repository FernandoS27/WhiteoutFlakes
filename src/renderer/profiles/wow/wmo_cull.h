#pragma once

// ============================================================================
// 12.1's view cull for WMO placements, once per viewport (`CWorldView_Cull`,
// `CWorldCull_Run`; WMO_RENDER_RE.md part 14): which groups the camera sees,
// through the portals when it stands inside, and which of their doodads, by
// the portals' screen rects and the doodads' distance fade; and which doodads
// cast the sun's shadow. The result is written onto the actors
// (Actor::viewCulled, RenderModel::viewCulledSurfaces for the main passes;
// Actor::shadowCulled, RenderModel::casterMin and the table's group boxes for
// the shadow pass), and each doodad's fade onto its model state.
// ============================================================================

#include "renderer/camera.h"
#include "renderer/model/actor_manager.h"
#include "whiteout/flakes/types.h"
#include "wmo_camera.h"

namespace whiteout::flakes::renderer::profiles::wow {

/// Cull every WMO in @p actors for @p camera drawn at @p aspect (renderer
/// units, @p unitsPerYard to a yard). @p cameraWmo is the frame's
/// LocateWowCamera result; @p clockMs the unpaused clock the doodads fade on.
void CullWmoViews(model::ActorManager::Map& actors, const Camera& camera, f32 aspect, f32 unitsPerYard,
                  const WowCameraWmo& cameraWmo, u32 clockMs);

} // namespace whiteout::flakes::renderer::profiles::wow
