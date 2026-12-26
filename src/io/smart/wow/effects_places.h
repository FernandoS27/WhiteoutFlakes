#pragma once

// Which raid, dungeon, boss or zone an effect was made for. File names say it with
// words of their makers, `discboss`, `bloodgod`. The best known are in a table; the
// journal tells of the rest, by its names and by the spells of its bosses.

#include "io/smart/wow/effects_name.h"
#include "io/smart/wow/effects_spells.h"
#include "io/smart/wow/effects_words.h"
#include "io/smart/wow/wow_part.h"

#include <map>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io::wow::smart {

/// A zone, or an activity that is no instance of the journal.
struct EffectZone {
    std::string_view name; ///< As Names::Own knows it.
    u32 expansion = 0;     ///< Its folder's.
    bool activity = false; ///< Among the dungeons, `Warfronts`.
    std::string_view words;
};

struct EffectPlace {
    u32 instance = 0;                 ///< Of the journal; 0 for none.
    u32 encounter = 0;                ///< Likewise.
    const EffectZone* zone = nullptr;
    /// @brief The first words of the name that said so, and are not its title.
    usize words = 0;

    explicit operator bool() const {
        return instance != 0 || zone != nullptr;
    }
};

/// The first three expansions are not told apart by a file's id.
inline bool SameExpansion(u32 a, u32 b) {
    return a == b || (a <= 2 && b <= 2);
}

class EffectPlaces {
public:
    EffectPlaces(const Journal& journal, const SpellBook& spells, const Vocabulary& vocabulary);

    /// @brief One effect without a class: its spells speak for all that begin like it.
    void Hear(const EffectName& name, u32 expansion, std::span<const SpellUse> users);
    /// @brief To be called when all are heard.
    void Close();

    EffectPlace Of(const EffectName& name, u32 expansion) const;
    /// @brief The one boss whose spells called @p spelling show an effect.
    EffectPlace OfSpell(u32 spelling, u32 expansion, std::span<const SpellUse> users) const;

private:
    struct Votes {
        u32 files = 0, marked = 0, heard = 0;
        std::map<u32, u32> instances, encounters;
    };
    struct Verdict {
        u32 instance = 0, encounter = 0;
    };
    struct Named {
        std::string text;               ///< `thenecroticwake`.
        std::vector<std::string> words; ///< Of a boss.
        std::vector<std::string> runs;  ///< Several of those in one.
        u32 instance = 0, encounter = 0;
        u32 expansion = 0; ///< The instance's.
    };

    u32 InstanceOfWord(std::string_view word, u32 expansion) const;
    u32 EncounterOfWord(std::string_view word, u32 expansion, u32 instance) const;
    Verdict VerdictOf(std::string_view first, std::string_view second, u32 expansion) const;

    const Journal& journal_;
    const SpellBook& spells_;
    const Vocabulary& vocabulary_;
    std::vector<Named> instances_, encounters_;
    /// What was asked with a word and an expansion: files come in families.
    mutable std::unordered_map<std::string, u32> instanceOf_, encounterOf_;
    std::map<std::string, Votes> votes_;
    std::map<std::string, Verdict> verdicts_;
};

} // namespace whiteout::flakes::io::wow::smart
