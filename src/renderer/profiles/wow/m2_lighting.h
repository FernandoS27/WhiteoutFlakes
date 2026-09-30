#pragma once

// ============================================================================
// CM2Lighting — WoW 12.1's per-model light accumulator, device-free.
//
// One per model per frame (`CM2Model_SetupLighting` 0x1418ACFA0): zeroed, fed
// by the model's lighting callback, then written per draw into the pixel
// shader's light block (`CShaderEffect_SetLocalLighting` 0x1419C9E40). The
// three hemisphere ambients sum over lights; the diffuse colour, direction and
// falloff are the last light's. In the world the only light is the zone's sun:
// a model's own point lights go to the light buffer instead, and its
// directional ones do nothing. See M2_FLAGS_RE.md §5.1e.
// ============================================================================

#include "renderer/profiles/wow/wow_zone_light.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::profiles::wow {

/// A directional `CM2Light`, reduced to what `CM2Lighting_AddLight` reads.
struct M2LightInfo {
    Vector3f sky = {0.0f, 0.0f, 0.0f};     ///< ambient 0, the colour straight up
    Vector3f horizon = {0.0f, 0.0f, 0.0f}; ///< ambient 1, at `N·up = 0`
    Vector3f ground = {0.0f, 0.0f, 0.0f};  ///< ambient 2, straight down
    Vector3f diffuse = {0.0f, 0.0f, 0.0f};
    Vector3f direction = {0.0f, 0.0f, -1.0f}; ///< Where the light travels; any length.
    Vector3f position = {0.0f, 0.0f, 0.0f};
    f32 attenuationStart = 0.0f;
    f32 attenuationEnd = 0.0f;
};

/// The light block one draw uploads (PS b8).
struct M2LocalLighting {
    Vector3f sky = {0.0f, 0.0f, 0.0f};
    Vector3f horizon = {0.0f, 0.0f, 0.0f};
    Vector3f ground = {0.0f, 0.0f, 0.0f};
    Vector3f direction = {0.0f, 0.0f, -1.0f}; ///< Normalised.
    Vector3f position = {0.0f, 0.0f, 0.0f};
    /// `(start, 1/(end − start), 1, 0)`, or zero when the light has no falloff.
    Vector4f attenuation = {0.0f, 0.0f, 0.0f, 0.0f};
    Vector3f diffuse = {0.0f, 0.0f, 0.0f}; ///< Clamped per channel to 1.
};

class M2Lighting {
public:
    void AddLight(const M2LightInfo& light);

    /// `SetLocalLighting`: @p ambientAdd (the model's, 0 unless it has an
    /// emissive) joins all three ambients.
    M2LocalLighting Resolve(const Vector3f& ambientAdd) const;

private:
    Vector3f sky_ = {0.0f, 0.0f, 0.0f};
    Vector3f horizon_ = {0.0f, 0.0f, 0.0f};
    Vector3f ground_ = {0.0f, 0.0f, 0.0f};
    Vector3f diffuse_ = {0.0f, 0.0f, 0.0f};
    Vector3f direction_ = {0.0f, 0.0f, 0.0f};
    Vector3f position_ = {0.0f, 0.0f, 0.0f};
    f32 attenuationStart_ = 0.0f;
    f32 attenuationEnd_ = 0.0f;
};

/// The world's sun light (`CWorldScene_UpdateDayNight` 0x141A8FF70) for @p zone,
/// its position and falloff in renderer units at @p unitsPerYard.
M2LightInfo M2ZoneSunLight(const WowZoneLight& zone, f32 unitsPerYard);

/// A world model's lighting, which its callback fills with that sun alone
/// (`CWorld_UpdateLighting` skips SelectLights in the world), resolved with no
/// ambient add.
M2LocalLighting M2WorldLighting(const WowZoneLight& zone, f32 unitsPerYard);

/// A unit's lighting (`MapEntity_SelectLights`, entity flag 8): @p lighting with
/// its three ambients through WowCharacterAmbient at @p multiplier.
M2LocalLighting M2UnitLighting(const M2LocalLighting& lighting, f32 multiplier);

} // namespace whiteout::flakes::renderer::profiles::wow
