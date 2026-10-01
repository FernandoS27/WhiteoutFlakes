#pragma once

// ============================================================================
// A WMO's local lights (WMO_RENDER_RE.md part 3): gathered per group through the
// active doodad sets, kept from frame to frame as 12.1's `WorldLight`s, which
// fade out over a second once no gather keeps them, and summed into the light
// buffer ahead of the models' lights. Cookies and the ray-traced shadow mode
// (off at 12.1's defaults) are not drawn, and every group gathers, as the
// viewer culls none.
// ============================================================================

#include "renderer/model/actor_manager.h"
#include "whiteout/flakes/types.h"
#include "wow_light_buffer.h"

#include <whiteout/models/wow/wmo/runtime.h>

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief `CMapObjGroup_GatherGroup`'s distance cull, in yards: a light is kept
///        within the far clip past its reach and within 30 + 3·end/0.19.
bool WmoLightInReach(f32 distance, f32 attenuationEnd);

/// @brief @p light at @p fade as the buffer takes it (`WorldLight_ComputeColor`,
///        `LightBuffer_BuildOmniFromWorldLight` / `…Spot…`): placed by @p world
///        (WMO space to the world's units), its reach in yards times
///        @p unitsPerYard, as 12.1 scales no light by the placement, and its
///        flicker at @p timeMs.
WowPointLight WmoPointLight(const ::whiteout::models::wow::wmo::GatheredLight& light,
                            const Matrix44f& world, f32 unitsPerYard, f32 fade, u32 timeMs);

/// @brief One frame of every WMO placement's lights for an eye at @p eye (world,
///        @p unitsPerYard to a yard): gathered, faded by @p dt seconds, and
///        set as the placement's frame lights at @p timeMs.
void StepWmoLights(model::ActorManager::Map& actors, const Vector3f& eye, f32 unitsPerYard, f32 dt,
                   u32 timeMs);

} // namespace whiteout::flakes::renderer::profiles::wow
