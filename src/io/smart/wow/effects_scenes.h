#pragma once

// What is no spell's effect and no other part's: skies, the scenes of the interface,
// particles of footsteps and loot, camera paths, tests, and files without a name.

#include "io/smart/wow/effects_words.h"
#include "io/smart/wow/wow_part.h"

#include <functional>
#include <span>
#include <string>

namespace whiteout::flakes::io::wow::smart {

/// What the spells know of a file.
struct SpellHint {
    std::string name;      ///< The spell that shows it.
    bool isEffect = false; ///< It is among the effects of spells, whether one shows it or not.
};

void SortScenes(Part& part, std::span<const Model* const> models, const Vocabulary& vocabulary,
                const std::function<SpellHint(const Model&)>& hintOf);

} // namespace whiteout::flakes::io::wow::smart
