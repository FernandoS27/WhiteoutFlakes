#pragma once

// Which of StarCraft II's files belong to one unit, told by their names.
//
// The game keeps every model in a folder of its own, so a race's folder is a list
// of a thousand: `adept`, `adept_death`, `adept_golden`, `adept_golden_deathragdoll`,
// `hologram_skin_adept`. A name says three things: the family (the unit or building),
// the look (the unit as itself, in a skin, or in a later campaign's `ex2`), and the
// part (the look's own model, or how it dies, warps in, is placed). No list of units
// is kept here, but of the few whose files are called something else: a family is a
// name that others go on from.

#include "whiteout/flakes/types.h"

#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io {

/// A file's name without its extension, in small letters, taken apart.
struct Sc2Name {
    std::string_view look; ///< `adept_golden`
    std::string_view part; ///< `deathragdoll`; empty for the look's own model.
};

/// @brief `adept_golden_deathragdoll` as look and part.
Sc2Name SplitSc2Name(std::string_view stem);

/// @brief Where the number of one of several begins, `_07` in `plants_07`; the
///        name's length when it has none.
usize Sc2NumberAt(std::string_view stem);

/// The words names are made of. A name goes on from another where a word starts:
/// `overlordtransport` is an overlord, `larvalqueen` is no larva.
class Sc2Words {
public:
    /// @brief Learn the words of a name. One that two names have is a word.
    void Learn(std::string_view stem);
    bool Known(std::string_view word) const;
    /// @brief Whether what @p name has after @p base starts a word of its own.
    /// @param loose Take a long @p base's word for it.
    bool Follows(std::string_view name, std::string_view base, bool loose) const;

private:
    std::unordered_map<std::string, u32> seen_;
};

/// The families of one race.
class Sc2Families {
public:
    explicit Sc2Families(const Sc2Words& words) : words_(&words) {}

    /// @brief A look there is, and which of the folders (units, buildings) it is in.
    void Add(std::string_view look, u32 place);
    /// @brief Sort the looks into families. No more can be added.
    void Make();

    struct Look {
        std::string name;
        u32 place = 0;
        u32 family = 0; ///< The look the family is called after.
        bool file = true;   ///< False for a family that only its skins speak of.
        bool heads = false; ///< What goes on from its name is of its family.
    };
    const std::vector<Look>& Looks() const {
        return looks_;
    }
    /// @brief The look called @p name, or kNoLook.
    u32 Find(std::string_view name) const;
    /// @brief The look @p name goes on from: the longest, or kNoLook.
    u32 LookOf(std::string_view name) const;
    /// @brief The family a file elsewhere (an effect, a portrait) is about, or kNoLook.
    u32 FamilyOf(std::string_view name) const;

    static constexpr u32 kNoLook = 0xFFFFFFFFu;

private:
    void Join(u32 family, u32 into);

    const Sc2Words* words_;
    std::vector<Look> looks_; ///< Short names first, once made.
    std::unordered_map<std::string, u32> at_;
};

/// @brief @p name without the skin some have in front (`hologram_skin_adept`,
///        `darkcolossus`), or empty when it has none.
/// @param skin What was taken off.
std::string_view WithoutSc2Skin(std::string_view name, std::string_view* skin = nullptr);

} // namespace whiteout::flakes::io
