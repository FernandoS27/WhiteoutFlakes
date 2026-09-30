#include "m2_lighting.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::profiles::wow {

namespace {

// `CM2Lighting_SetupSunlight`'s guard: a squared magnitude at or below this
// leaves the direction at (0, 0, -1) instead of normalising.
constexpr f32 kDegenerateDirSq = 1.0e-5f;
// `SetLocalLighting` writes no falloff for a span at or below this.
constexpr f32 kNoFalloff = 1.1920929e-7f;

Vector3f Add(const Vector3f& a, const Vector3f& b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

} // namespace

void M2Lighting::AddLight(const M2LightInfo& light) {
    sky_ = Add(sky_, light.sky);
    horizon_ = Add(horizon_, light.horizon);
    ground_ = Add(ground_, light.ground);
    // `AddDiffuse` assigns.
    diffuse_ = light.diffuse;
    direction_ = light.direction;
    position_ = light.position;
    attenuationStart_ = light.attenuationStart;
    attenuationEnd_ = light.attenuationEnd;
}

M2LocalLighting M2Lighting::Resolve(const Vector3f& ambientAdd) const {
    M2LocalLighting r;
    r.sky = Add(sky_, ambientAdd);
    r.horizon = Add(horizon_, ambientAdd);
    r.ground = Add(ground_, ambientAdd);
    // Only the diffuse colour is clamped; the ambients are raw sums.
    r.diffuse = {std::min(1.0f, diffuse_.x), std::min(1.0f, diffuse_.y),
                 std::min(1.0f, diffuse_.z)};
    const f32 lenSq = direction_.x * direction_.x + direction_.y * direction_.y +
                      direction_.z * direction_.z;
    if (lenSq <= kDegenerateDirSq) {
        r.direction = {0.0f, 0.0f, -1.0f};
    } else {
        const f32 inv = 1.0f / std::sqrt(lenSq);
        r.direction = {direction_.x * inv, direction_.y * inv, direction_.z * inv};
    }
    r.position = position_;
    const f32 span = attenuationEnd_ - attenuationStart_;
    if (span > kNoFalloff)
        r.attenuation = {attenuationStart_, 1.0f / span, 1.0f, 0.0f};
    return r;
}

M2LightInfo M2ZoneSunLight(const WowZoneLight& zone, f32 unitsPerYard) {
    M2LightInfo sun;
    sun.sky = zone.ambient;
    sun.horizon = zone.horizon;
    sun.ground = zone.ground;
    sun.diffuse = zone.direct;
    sun.direction = zone.sunDirection;
    // Without the LightParams override the sun's falloff is (0, 0): none.
    if (zone.sunPositional) {
        sun.position = {zone.sunPosition.x * unitsPerYard, zone.sunPosition.y * unitsPerYard,
                        zone.sunPosition.z * unitsPerYard};
        sun.attenuationStart = zone.sunAttenuationStart * unitsPerYard;
        sun.attenuationEnd = zone.sunAttenuationEnd * unitsPerYard;
    }
    return sun;
}

M2LocalLighting M2WorldLighting(const WowZoneLight& zone, f32 unitsPerYard) {
    M2Lighting lighting;
    lighting.AddLight(M2ZoneSunLight(zone, unitsPerYard));
    return lighting.Resolve({0.0f, 0.0f, 0.0f});
}

M2LocalLighting M2UnitLighting(const M2LocalLighting& lighting, f32 multiplier) {
    M2LocalLighting r = lighting;
    r.sky = WowCharacterAmbient(lighting.sky, multiplier);
    r.horizon = WowCharacterAmbient(lighting.horizon, multiplier);
    r.ground = WowCharacterAmbient(lighting.ground, multiplier);
    return r;
}

} // namespace whiteout::flakes::renderer::profiles::wow
