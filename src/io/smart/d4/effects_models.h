#pragma once

// What a model that only effects use is: a mesh of an effect, or a piece of the
// world, a weapon, a person that a cinematic or a power shows. Its name says it.

#include "io/smart/d4/effects_words.h"

#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io::d4::smart {

class Records;

enum class EffectModel : u8 {
    Effect,
    Form,   ///< A druid as a bear or a wolf.
    Helper, ///< Shows nothing.
    Sky,
    Gear,
    Corpse,
    Person,
    Prop,  ///< Of a cinematic.
    Piece, ///< A moving or breaking part of something in the world.
};
EffectModel EffectModelOf(std::string_view name);

/// @brief `Burnt Tablecloth` for `igc_eplburnttablecloth_staticmesh`; never empty.
std::string EffectPropTitle(const EffectVocabulary& words, std::string_view name);

/// @brief The parts of @p name between `_`, in small letters, without those that say
///        how it moves or breaks: `amazon prop crate 02` of
///        `Amazon_Prop_Crate_02_Client_Dyn`.
std::vector<std::string> EffectBareName(std::string_view name);

/// The things of the world that parts of effects can belong to.
class EffectWholes {
public:
    explicit EffectWholes(const Records& records);
    /// @brief The model that @p name is a part of; -1 for none.
    i32 Of(std::string_view name) const;

private:
    EffectMap<i32> known_; ///< By bare name.
};

} // namespace whiteout::flakes::io::d4::smart
