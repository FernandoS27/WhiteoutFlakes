#pragma once

// What a creature is, told from the words of its file name. The databases know the
// type of less than half of them, and call a titan Humanoid because one of them has
// a name.

#include "io/smart/wow/creatures_words.h"

#include <array>
#include <optional>
#include <string_view>
#include <unordered_map>

namespace whiteout::flakes::io::wow::smart {

/// The game's own, and one for what is not alive.
enum class CreatureType : u8 {
    Beast,
    Dragonkin,
    Demon,
    Elemental,
    Giant,
    Undead,
    Humanoid,
    Mechanical,
    Aberration,
    Thing,
    Count,
};
/// @brief `Beasts`, for Names::Own.
std::string_view FolderOf(CreatureType type);
/// @brief `Other beasts`: of a creature of which only the type is known.
std::string_view RestOf(CreatureType type);
/// @brief One of the CreatureType table.
std::optional<CreatureType> CreatureTypeOfGame(u32 id);

struct CreatureKind {
    std::string_view name; ///< `Bears and pandas`, for Names::Own.
    CreatureType type = CreatureType::Thing;
    /// What says it. `~stone` is what something is made of or belongs to, and only
    /// decides where no better word is there; `~~ghost` not even before one of those.
    std::string_view words;
};
inline constexpr std::string_view kHelpers = "Helpers and tests";

/// Somebody with a name of his own.
struct Individual {
    const CreatureKind* kind = nullptr;
    std::string_view name; ///< In small letters, the same for all spellings of it.
    bool story = false;    ///< Known from the story: has a row under Characters.
};

class CreatureKinds {
public:
    explicit CreatureKinds(const CreatureWords& words);

    /// @brief By the name of the file, then by the folder it is in. Null where
    ///        neither says anything.
    const CreatureKind* OfFile(std::string_view folder, std::string_view stem) const;
    /// @brief By a text in English.
    const CreatureKind* OfText(std::string_view text) const;
    /// @brief The last word that names a kind, `crab` of a `spidercrab`; not one of
    ///        those that need to be alone.
    std::string_view KindWord(WordSpan words) const;
    const CreatureKind* OfWord(std::string_view word) const;
    /// @brief The one called `Bears and pandas`.
    static const CreatureKind* Named(std::string_view name);
    /// @brief Who the words are about, or null.
    const Individual* WhoIs(WordSpan words) const;

private:
    struct Meaning {
        const CreatureKind* kind = nullptr;
        u8 weak = 0;
    };
    struct Beginning {
        std::string_view name;
        const CreatureKind* kind = nullptr;
    };
    struct Said {
        std::string_view strong, weak;
    };
    Said SaidBy(WordSpan words) const;
    std::string_view Known(std::string_view word) const;

    const CreatureWords& words_;
    std::unordered_map<std::string_view, Meaning> meaning_;
    std::unordered_map<std::string_view, Individual> individuals_;
    std::vector<Beginning> beginnings_;
};

} // namespace whiteout::flakes::io::wow::smart
