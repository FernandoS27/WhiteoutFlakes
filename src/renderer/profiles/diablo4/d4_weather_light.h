#pragma once

// D4WeatherLight — what a Diablo IV `Weather` lights a scene with at one time
// of day (io/d4/d4_weather.h reads one), in the game's world axes: the sun, the
// two directional lights that follow the heroes and the two that follow the
// monsters, the point light the player carries, the sky's light, the exposure
// and the grading.
//
// An azimuth is the way a light travels about +Z, an altitude how far down
// from the horizon it does.

#include "renderer/profiles/diablo4/d4_sky_cube.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo4 {

/// A grading table and the display table it gives.
struct D4Grading {
    std::vector<u16> table; ///< `snoTexCorrection*`: 64³ RGBA halves, x fastest.
    std::vector<u16> clut;  ///< core::D4BuildClut of it.
};

/// @brief Whether the game counts @p timeOfDay (0 midnight, 0.5 noon) as day:
///        a step, 6:00 to 18:00, which picks the grading and the emissives.
constexpr bool D4Daytime(f32 timeOfDay) {
    return timeOfDay > 0.25f && timeOfDay < 0.75f;
}

struct D4WeatherLight {
    struct Direct {
        f32 altitude = 45.0f, azimuth = 50.0f;
        Vector3f color{0.0f, 0.0f, 0.0f}; ///< Linear, times its intensity.
    };
    f32 timeOfDay = 0.5f; ///< What the rest was evaluated at: 0 midnight, 0.5 noon.
    f32 sunAltitude = 45.0f, sunAzimuth = 50.0f;
    /// The split CBStatic 67 and 62 carry: `pathSunColor`, linear, and
    /// `pathSunIntensity`, 0 with the sun off.
    Vector3f sunTint{1.0f, 1.0f, 1.0f};
    f32 sunIntensity = 0.0f;
    std::array<Direct, 2> hero, monster;
    Vector3f pointColor{0.0f, 0.0f, 0.0f}; ///< Linear, times its intensity over 4π.
    f32 pointRadius = 0.0f;                ///< Metres.
    f32 pointFalloffBias = 0.0f;
    std::shared_ptr<const D4SkyCube> sky; ///< Never null in an evaluated weather.
    Vector3f skyScale{0.0f, 0.0f, 0.0f};
    f32 exposure = 1.0f; ///< 2^EV / 8.
    f32 whiteLevel = 1.0f;
    std::shared_ptr<const D4Grading> grading; ///< Null for the identity.
};

/// @brief `weather_default` at noon, the light where no install is open.
const D4WeatherLight& D4DefaultWeatherLight();

} // namespace whiteout::flakes::renderer::profiles::diablo4
