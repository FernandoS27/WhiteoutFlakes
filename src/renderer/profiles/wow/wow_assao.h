#pragma once

// ============================================================================
// The settings World of Warcraft 12.1's `SSAO_Render` (0x14355CA90) hands ASSAO
// (renderer/assao/assao_service.h), into the full-size R16 AO the shadow mask
// reads.
// ============================================================================

#include "renderer/assao/assao_service.h"
#include "renderer/profiles/wow/wow_zone_light.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief `ASSAO_Settings` (0x144569450) as `SSAO_Render` fills it for `SSAO`
///        @p ssao (1-4): the `assao*` CVars' defaults, with @p light's
///        `SSAOSettings` row, when it has one, over the radius, multiplier,
///        power and clamp.
assao::AssaoSettings WowAssaoSettingsFor(u32 ssao, const WowZoneLight& light);

} // namespace whiteout::flakes::renderer::profiles::wow
