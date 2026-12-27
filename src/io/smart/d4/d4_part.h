#pragma once

// What the parts of Diablo IV's Smart view share: the rows each makes of its
// files, and the few things their rules have in common. A row only says what it
// is, as a list of levels (`World objects`, `Containers`, `Barrels`), and
// smart_d4.cpp makes the folders of all of them. Every name in a row is English;
// they are put into the viewer's language at the end.

#include "io/smart/d4/d4_records.h"

#include <array>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes::io::d4::smart {

/// One thing in one place.
struct Row {
    /// One of the files it stands for.
    struct Look {
        i32 id = -1;
        std::string label;
    };
    /// Someone who wears what the row is.
    struct Dressed {
        i32 piece = -1; ///< The file it stands for: a piece of that sex.
        i32 actor = -1;
        std::string label;
        std::string outfit; ///< In the words of D4PlayerDesc::Parse.
    };
    Area area = Area::None; ///< Whose rules made it.
    /// It is none of that area's things: this one has to sort it.
    Area give = Area::None;
    i32 id = -1; ///< The file it opens: a model, an actor or a particle system.
    /// The top folder first. MergeRows makes the whole of its place of it: up to
    /// six names, broad to narrow, an empty one where a level has nothing to say.
    std::vector<std::string> levels;
    std::string heading;
    std::string title;
    std::string note;
    std::vector<Look> looks;        ///< Its files; may name @p id too.
    std::vector<Dressed> dressed;   ///< It opens as the first, before any of its files.
    std::vector<std::string> words; ///< What else finds it.
};

/// Counts by key, remembering which came first: that one leads among equals.
template <typename Key>
class Tally {
public:
    void Add(const Key& key, u32 n = 1) {
        for (auto& [known, count] : counts_)
            if (known == key) {
                count += n;
                return;
            }
        counts_.emplace_back(key, n);
    }
    bool Empty() const {
        return counts_.empty();
    }
    /// @brief The most common key; not of an empty one.
    const Key& Most() const {
        return Best().first;
    }
    u32 MostCount() const {
        return counts_.empty() ? 0 : Best().second;
    }
    u32 Of(const Key& key) const {
        for (const auto& [known, count] : counts_)
            if (known == key)
                return count;
        return 0;
    }
    u32 Total() const {
        u32 sum = 0;
        for (const auto& each : counts_)
            sum += each.second;
        return sum;
    }
    const std::vector<std::pair<Key, u32>>& All() const {
        return counts_;
    }

private:
    const std::pair<Key, u32>& Best() const {
        usize best = 0;
        for (usize i = 1; i < counts_.size(); ++i)
            if (counts_[i].second > counts_[best].second)
                best = i;
        return counts_[best];
    }
    std::vector<std::pair<Key, u32>> counts_;
};

// --- Words.

/// @brief The parts of @p s between any of @p marks, without the empty ones.
std::vector<std::string_view> SplitAt(std::string_view s, std::string_view marks);
std::string Join(std::span<const std::string> words, std::string_view between = " ");
std::string Join(std::span<const std::string_view> words, std::string_view between = " ");
/// @brief @p s with a capital first letter; the others stay as they are.
std::string Capital(std::string_view s);
/// @brief The letters and digits of @p s alone, in lower case.
std::string Fold(std::string_view s);
/// @brief @p s with every run of blanks as one, and none at its ends.
std::string Tidy(std::string_view s);
inline bool IsDigits(std::string_view s) {
    return !s.empty() && s.find_first_not_of("0123456789") == std::string_view::npos;
}

/// @brief `Barbarian` for `bar`; empty for no class.
std::string_view ClassOfCode(std::string_view code);

/// @brief Call @p each with every index below @p count, several at a time.
void InParallel(usize count, const std::function<void(usize)>& each);

// --- The parts.

/// @brief Monsters, bosses, animals, characters, allies, mounts and pets.
void SortCreatures(const Records& records, std::vector<Row>& out);
/// @brief Armor, weapons, mount gear and small items, and the choices of the
///        player's body.
void SortItems(const Records& records, std::vector<Row>& out);
/// @brief What of the world is an effect: rows given to that area.
std::vector<Row> EffectsOfWorld(const Records& records);
/// @brief Props, buildings, nature and ground. @p given are the rows other areas
///        handed on: those for the world are sorted with its own.
void SortWorld(const Records& records, std::span<const Row> given, std::vector<Row>& out);
/// @brief Particle systems and the models they draw. @p given as above.
void SortEffects(const Records& records, std::span<const Row> given, std::vector<Row>& out);

// --- What their rules make of a name alone, for the textures.

/// @brief The family of monsters and its kind of people (`Fallen`, `Demons`) that
///        the first words of @p name say; both empty for none.
std::array<std::string_view, 2> FamilyOfName(std::string_view name);

/// A piece of the world by its name.
struct WorldName {
    bool hidden = false;             ///< A helper that shows nothing.
    std::vector<std::string> kind;   ///< `World objects`, `Containers`, `Barrels`
    std::vector<std::string> place;  ///< `Regions`, `Scosglen`, `Highlands`; may have empty names.
};
WorldName WorldOfName(std::string_view name);
/// @brief The place of a square of ground, as WorldName::place; empty for none.
std::vector<std::string> GroundOfName(std::string_view name);

/// The rules for the names of effects.
class EffectNames {
public:
    explicit EffectNames(const Records& records);
    ~EffectNames();

    struct Place {
        std::vector<std::string> levels;
        std::string heading;
        bool guessed = false; ///< No rule knew the name.
    };
    Place Of(std::string_view name) const;

private:
    struct Rules;
    std::unique_ptr<const Rules> rules_;
};

// --- All of them together.

/// @brief The rows of the four areas under one set of names. What one handed on and
///        no other took is put where it belongs.
std::vector<Row> MergeRows(const Records& records, std::vector<Row> rows);
/// @brief Put what an area calls a thing as the others do: a boss of the effects is
///        named as its row under Bosses.
void NameLevelsAsAll(std::vector<std::string>& levels);
/// @brief Whether a level is good for a heading alone: `Elsewhere`.
bool IsHeadingAlone(std::string_view name, usize level);
/// @brief A row for each material, of all its maps. One with the name of a model or
///        an effect goes where that is, by @p merged.
void SortTextures(const Records& records, const EffectNames& effects, std::span<const Row> merged,
                  std::vector<Row>& out);

} // namespace whiteout::flakes::io::d4::smart
