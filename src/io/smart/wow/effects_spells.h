#pragma once

// Which spells show an effect, and what the client's tables know of those spells.
// A spell has visuals; a visual starts kits at its events and has missiles; kits
// and missiles name the models.

#include "io/smart/wow/effects_name.h"
#include "io/smart/wow/effects_words.h"
#include "io/smart/wow/wow_part.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io::wow::smart {

/// A value for each id, 0 for those without.
template <typename T>
class ById {
public:
    T Of(u32 id) const {
        return id < values_.size() ? values_[id] : T{};
    }
    T& At(u32 id) {
        if (id >= values_.size())
            values_.resize(id + 1);
        return values_[id];
    }
    /// @brief One more than the last id.
    u32 Ids() const {
        return static_cast<u32>(values_.size());
    }

private:
    std::vector<T> values_;
};

/// Several values for each id, in one array.
class ManyById {
public:
    void Add(u32 id, u32 value) {
        pairs_.push_back(static_cast<u64>(id) << 32 | value);
    }
    /// @brief To be called when all are added. The same value twice is there once.
    void Close();
    std::span<const u32> Of(u32 id) const {
        return id + 1 < first_.size() ? std::span(values_).subspan(first_[id], first_[id + 1] - first_[id])
                                      : std::span<const u32>();
    }
    /// @brief One more than the last id.
    u32 Ids() const {
        return first_.empty() ? 0 : static_cast<u32>(first_.size() - 1);
    }

private:
    std::vector<u64> pairs_;
    std::vector<u32> first_, values_;
};

struct SpellUse {
    u32 spell = 0;
    u32 roles = 0; ///< A bit for each EffectRole it starts the effect as.
};

/// One way to write a spell's name.
struct Spelling {
    std::string_view text;
    u32 count = 0; ///< Spells called so.
    u32 key = 0;   ///< Into SpellBook::keys.
    u32 next = 0;  ///< The next spelling of its key; 0 after the last.
    bool isShown = false; ///< By an effect at least.
    bool isRough = false; ///< IsRoughSpellName of one that is shown.
};
/// A name of the spells that show an effect.
struct NameCount {
    u32 spelling = 0, spells = 0;
};
/// The spellings that are the same without blanks and marks.
struct SpellKey {
    std::string_view text;
    u32 first = 0;     ///< Into SpellBook::spellings.
    u32 spellings = 0; ///< How many.
    u32 classes = 0;   ///< Whose skills such a spell is: a bit for each id in ChrClasses, less one.
};

class SpellBook {
public:
    /// @param effects Their ids; the spells are kept by the index in it.
    SpellBook(const ClientTables& tables, const std::unordered_map<u32, u32>& effects, ProgressMonitor& progress);

    std::span<const SpellUse> UsersOf(u32 effect) const {
        return std::span(uses_).subspan(firstUse_[effect], firstUse_[effect + 1] - firstUse_[effect]);
    }
    /// @brief The names of those, each once.
    std::span<const NameCount> NamesOf(u32 effect) const {
        return effect + 1 < firstName_.size()
                   ? std::span(nameCounts_).subspan(firstName_[effect], firstName_[effect + 1] - firstName_[effect])
                   : std::span<const NameCount>();
    }
    /// @brief Whether the client has it among the effects of spells at all.
    bool IsListed(u32 effect) const {
        return listed_[effect] != 0;
    }
    /// @brief The spelling of a spell's name; 0 for one without.
    u32 SpellingOf(u32 spell) const {
        return spelling_.Of(spell);
    }
    const Spelling& At(u32 spelling) const {
        return spellings_[spelling];
    }
    const std::vector<Spelling>& Spellings() const {
        return spellings_;
    }
    const SpellKey& KeyOf(u32 spelling) const {
        return keys_[spellings_[spelling].key];
    }
    /// @brief The key without blanks, `felfirebolt`, or null.
    const SpellKey* FindKey(std::string_view squeezed) const;
    /// @brief The usual spelling of a key.
    u32 BestSpelling(const SpellKey& key) const;

    u32 SchoolsOf(u32 spell) const {
        return schools_.Of(spell);
    }
    /// @brief The journal's encounters that have the spell.
    std::span<const u32> EncountersOf(u32 spell) const {
        return encounters_.Of(spell);
    }
    /// @brief The items that cast it.
    std::span<const u32> ItemsOf(u32 spell) const {
        return items_.Of(spell);
    }

private:
    void ReadUses(const ClientTables& tables, const std::unordered_map<u32, u32>& effects, ProgressMonitor& progress);
    void ReadClasses(const ClientTables& tables);
    void ReadSchools(const ClientTables& tables);
    void ReadEncounters(const ClientTables& tables);
    void ReadItems(const ClientTables& tables);
    void ReadNames(const ClientTables& tables);
    void CountNames();

    std::vector<SpellUse> uses_;
    std::vector<u32> firstUse_;
    std::vector<u8> listed_;
    ById<u8> used_; ///< Whether an effect has the spell.
    ById<u32> spelling_;
    ById<u8> schools_;
    ById<u16> classes_;
    ManyById encounters_, items_;
    /// Kept open: the spellings are its text.
    std::optional<::whiteout::database::Table> names_;
    std::string squeezed_;
    std::vector<Spelling> spellings_{Spelling()};
    std::vector<SpellKey> keys_{SpellKey()};
    TextIndex keyAt_;
    std::vector<NameCount> nameCounts_;
    std::vector<u32> firstName_;
};

/// @brief A name nobody plays with, `[DNT] Test Visual`. The game writes these in
///        English in every language.
bool IsRoughSpellName(std::string_view name);
/// @brief @p name without the marks its makers left in it.
std::string CleanSpellName(std::string_view name);

} // namespace whiteout::flakes::io::wow::smart
