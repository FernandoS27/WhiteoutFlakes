#pragma once

// D4Weathers — Diablo IV's `Weather` files as light. The game lights every
// place by one: its sun, the lights that follow the heroes and the monsters,
// the player's own, the sky, the exposure and the grading, all of them paths
// over the time of day.
//
// Single-threaded, beside the D4AssetCache whose Game it reads.

#include "renderer/profiles/diablo4/d4_weather_light.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::sno::d4 {
class Game;
struct Weather;
} // namespace whiteout::sno::d4

namespace whiteout::flakes::io {

class D4AssetCache;

/// @brief The lights, exposure and white level of @p weather, its parents'
///        fields already under it, at @p minutes past midnight. The sky and
///        the grading are other files', which D4Weathers reads.
renderer::profiles::diablo4::D4WeatherLight D4EvaluateWeather(const sno::d4::Weather& weather, u32 minutes);

class D4Weathers {
public:
    /// The weather the game gives a place that names none.
    static constexpr std::string_view kDefault = "weather_default";

    D4Weathers();
    ~D4Weathers();

    /// @brief @p name's light at @p minutes past midnight (empty is
    ///        kDefault), kept until either changes. The built-in
    ///        weather_default while @p cache has no install open, which this
    ///        never opens itself, and for a name the install has not.
    const renderer::profiles::diablo4::D4WeatherLight& Light(D4AssetCache& cache, std::string_view name, u32 minutes);

    /// @brief Every weather of the install, sorted; empty while @p cache has
    ///        none open.
    const std::vector<std::string>& Names(D4AssetCache& cache);

private:
    struct State;

    /// Drop what another install's files gave. False with no Game.
    bool Follow(D4AssetCache& cache);

    std::unique_ptr<State> state_;
};

} // namespace whiteout::flakes::io
