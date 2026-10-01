#pragma once

// ============================================================================
// A WMO liquid's per-draw values (WMO_RENDER_RE.md part 7 §1-3): the texture frame a
// period shows, the flow's scroll, and the DayNight water colours a depth
// texture kind takes. WmoShading draws the surface with them.
// ============================================================================

#include "whiteout/flakes/types.h"
#include "wow_zone_light.h"

#include <array>

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief `Liquid_Settings_GetTexture` 0x14352FF50: the frame of @p frames a
///        @p periodMs cycle shows at @p timeMs, `floor(n·((t % p)/p))`, a
///        period of 0 read as 1. −1 with no frames (12.1's grey 0xFF3F3F3F).
i32 WmoLiquidFrame(u32 frames, u32 periodMs, u32 timeMs);

/// @brief `Liquid_ScrollMatrix` 0x14353A050's translation for a velocity @p v
///        in units a second: `(t % p)/p` with `p = (int)(1000/v)` for
///        `1e-5 < v < 1000`, one less that for `−1000 < v < −1e-5`, else 0.
Vector2f WmoLiquidScroll(const Vector2f& v, u32 timeMs);

/// @brief `Liquid_Water_SetColors` 0x14352D6C0: colours A and B (rgb, and the
///        opacity in w) for a LiquidType's depth texture @p depthTexture. Ocean
///        (0) takes OceanClose/Far and the ocean opacities; river (1)
///        RiverClose/Far; WMO water (2) RiverFar twice, or white indoors.
std::array<Vector4f, 2> WmoLiquidColors(i32 depthTexture, bool interior, const WowZoneLight& zone);

/// @brief `mediumwater`'s reflection colour, PS c31: the colour of the
///        world's fog record 1 (+188 of its fog block, records 164 bytes from
///        +24), which `FogInfo_ToRecord` puts in register 3. Indoors too.
Vector4f WmoLiquidReflection(const WowZoneLight& zone);

} // namespace whiteout::flakes::renderer::profiles::wow
