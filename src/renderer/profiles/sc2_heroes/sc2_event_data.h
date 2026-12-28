#pragma once

// The GameData a StarCraft II or Heroes model's events name by id: the sounds
// of `Evt_Sound` and the lights of `Evt_Light`, from every mod and campaign
// but a map's. Sc2ModelCatalog keeps it, from the same reads as its index.

#include "io/sc2/sc2_light_data.h"
#include "io/sc2/sc2_sound_data.h"

#include <string>
#include <vector>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

struct Sc2EventData {
    /// By game: [0] StarCraft II's, [1] Heroes'.
    io::Sc2SoundCatalog sounds[2];
    io::Sc2LightCatalog lights[2];
    /// Sc2LightCatalog::Portraits of each, for a host to list.
    std::vector<std::string> portraitLights[2];
    /// Sc2LightCatalog::Daily of each: they follow RenderSettings::Sc2TimeOfDayMinutes.
    std::vector<std::string> dailyLights[2];
};

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes
