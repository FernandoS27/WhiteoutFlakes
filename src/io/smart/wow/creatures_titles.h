#pragma once

// What to call a creature: as the game calls it where that fits, else by the words
// of its file name in the game's spelling.

#include "io/smart/wow/creatures_kinds.h"
#include "io/smart/wow/wow_part.h"

#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::io::wow::smart {

/// Names with how often each was given. They have to outlive it.
class NameCounts {
public:
    void Add(std::string_view name, u32 times = 1);
    /// @brief The most frequent first; of equals, the one that came first.
    std::vector<std::string_view> Ranked() const;
    u32 Times() const; ///< Of all of them.
    const std::vector<std::pair<std::string_view, u32>>& All() const {
        return names_;
    }

private:
    std::vector<std::pair<std::string_view, u32>> names_;
};

/// @brief Without case, spaces and marks: two spellings of one name are the same.
///        Letters of other scripts stay.
std::string BareName(std::string_view name);
/// @brief Not meant to be read: a tester's, a trigger's, a cinematic's.
bool IsHelperName(std::string_view name);
/// @brief @p name without the `(Elemental)` behind some.
std::string_view PlainName(std::string_view name);

struct CreatureTitle {
    std::string text; ///< Empty where nothing is known.
    std::string note; ///< `version 2, Greater Bear`.
};

class CreatureTitles {
public:
    CreatureTitles(const CreatureWords& words, const CreatureKinds& kinds, Names& names)
        : words_(words), kinds_(kinds), names_(names) {}

    /// @brief Learn how the game writes its words. @p name has to stay.
    void Learn(std::string_view name);

    /// @param naming The names are of the thing itself, a mount's, not of creatures
    ///               that look like this: they go before the file's.
    CreatureTitle Of(std::string_view stem, const NameCounts& names, bool naming = false) const;
    /// @brief `bearmount2` as Bear, and `mount, version 2`.
    CreatureTitle OfFile(std::string_view stem) const;
    /// @brief `guldan` as Gul'dan.
    std::string Spelled(std::string_view word) const;
    /// @brief How @p stem differs from the @p main one of its row.
    std::string LookOf(std::string_view stem, std::string_view main) const;

private:
    std::string_view Own(std::string_view english) const {
        return names_.View(names_.Own(english));
    }
    /// @brief Whether the words only say the kind: `giantbear`.
    bool IsPlain(WordSpan words) const;

    const CreatureWords& words_;
    const CreatureKinds& kinds_;
    Names& names_;
    std::unordered_map<std::string, NameCounts> spelled_;
    std::unordered_map<std::string, std::string_view> whole_;
};

} // namespace whiteout::flakes::io::wow::smart
