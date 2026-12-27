#pragma once

// The words of the file names of effects: whose an effect is, what it is made of
// and where it is seen. The names are ours. A list of patterns has a `|` between
// them; a pattern is one word or some that follow each other, and `demon mega=Hell
// Lord` gives it a name of its own. The first list that has a pattern decides.

#include "whiteout/flakes/types.h"

#include <compare>
#include <span>
#include <string_view>

namespace whiteout::flakes::io::d4::smart {

/// The folders of an effect, the top one first. The last ones may be empty.
struct EffectLevels {
    std::string_view top, middle, last;

    auto operator<=>(const EffectLevels&) const = default;

    std::string_view Narrowest() const {
        return !last.empty() ? last : !middle.empty() ? middle : top;
    }
};

/// A name of ours, and the words that say it.
struct EffectWordRow {
    std::string_view name;
    std::string_view words;
};
struct EffectWeapon {
    std::string_view name; ///< `Maces`
    std::string_view one;  ///< `Mace`
    std::string_view words;
};
struct EffectOther {
    EffectLevels levels;
    std::string_view heading; ///< Empty where the rest of the name says it.
    std::string_view patterns;
};

inline constexpr usize kEffectClassCount = 8;
extern const std::span<const EffectWordRow> kEffectClasses; ///< kEffectClassCount of them.
/// By class: skills whose effects go by another word than the power, `flay=maim`.
extern const std::span<const EffectWordRow> kEffectSkillAliases;
extern const std::span<const EffectWordRow> kEffectOtherSkills; ///< What of a class is no skill.
extern const std::span<const EffectWeapon> kEffectWeapons;

// Patterns.
extern const std::span<const EffectWordRow> kEffectBosses, kEffectFamilies, kEffectAllies;
extern const std::span<const EffectWordRow> kEffectSeasonPowers; ///< These go before all others.
extern const std::span<const EffectOther> kEffectOthers;
extern const std::string_view kEffectWorldFirst; ///< The words behind them say what of the world it is.
extern const std::string_view kEffectKits;       ///< General effects, made of an element and a shape.
extern const std::string_view kEffectJunk;       ///< How the names of tests begin.

// Words.
extern const std::span<const EffectWordRow> kEffectKindsOfWorld, kEffectRegions, kEffectElements, kEffectShapes;

} // namespace whiteout::flakes::io::d4::smart
