#pragma once

// ============================================================================
// The scene's `.m3` lights (`LITE`) as StarCraft II's two consumers take them:
// the deferred pass over the opaque surfaces, and the transparent surfaces
// that ask for local lights in their own pass.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

/// One light in world space, before the scene light's HDR multipliers.
struct Sc2LocalLight {
    Vector3f position = {0.0f, 0.0f, 0.0f};
    Vector3f diffuse = {0.0f, 0.0f, 0.0f};
    Vector3f specular = {0.0f, 0.0f, 0.0f};
    Vector3f direction = {0.0f, 0.0f, -1.0f}; ///< Unit length; a spot's.
    f32 start = 0.0f;
    f32 end = 0.0f;
    f32 coneCosHot = 1.0f;
    f32 coneCosFall = -2.0f; ///< Below -1 is an omni.
    bool opaque = true;      ///< `LITE.flags & 0x8`: the deferred pass takes it.
    bool transparent = true; ///< `LITE.flags & 0x10`: the transparents may.
    bool highlight = true;   ///< `LITE.flags & 0x2`. The deferred pass alone asks.
    bool occluded = false;   ///< `LITE.flags & 0x4`: the scene's AO darkens it.
    bool casts = false;      ///< `LITE.flags & 0x1`. A spot's alone is drawn (0x102B48760).

    bool Spot() const {
        return coneCosFall >= -1.0f;
    }
};

/// Every lit light of every visible actor, by actor handle (the order a
/// constant buffer holds them in must not depend on a hash map's), then the
/// host's scripted one. Empty with the setting off.
std::vector<Sc2LocalLight> CollectSc2LocalLights(RenderService& rs);

/// What a transparent surface can take: 3 omnis and 7 spots (0x1028A2EC0).
inline constexpr u32 kSc2ForwardOmnis = 3;
inline constexpr u32 kSc2ForwardSpots = 7;

/// @p lights that light transparents, no more of a kind than the game takes.
std::vector<Sc2LocalLight> Sc2ForwardLights(std::vector<Sc2LocalLight> lights);

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes
