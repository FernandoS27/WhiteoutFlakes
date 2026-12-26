#pragma once

// The words a world model's file name is made of: `crate_broken03` is `crate`,
// `broken`, `03`. `WorldWords` tells which are known, what each says of what a
// model is, and how a run of small letters without breaks falls into them.

#include "io/smart/wow/word_cutter.h"

#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io::wow::smart {

/// A word's other say, besides naming a kind of thing.
enum class WordRole : u8 { None, Detail, State, Size, Side, Color, Copy };

/// What a word says. A word can say more than one of these: `beam` is a
/// building's part and nothing of its own.
struct KnownWord {
    u16 kind = 0;          ///< Of KindGroup/KindName; 0 is none.
    u8 kindStrength = 0;   ///< 3 says it even with another kind word near it, 1 only if alone.
    u16 building = 0;      ///< Of BuildingName; 0 is none.
    u8 buildingStrength = 0;
    WordRole role = WordRole::None;
    /// How it is written where it is shown: two words glued by the file name,
    /// `rockwall`, are `rock wall` here.
    std::string_view shown;
};

/// Cuts a run of letters without a break into known words, and tells what each
/// one says. It remembers its cuts, so it is one thread's.
class WorldWords {
public:
    WorldWords();

    /// @return Null when @p word is not known.
    const KnownWord* Find(std::string_view word) const;

    std::string_view KindGroup(u16 kind) const {
        return kindGroup_[kind];
    }
    std::string_view KindName(u16 kind) const {
        return kindName_[kind];
    }
    /// @return 0 when @p name is not one of our kinds.
    u16 KindOf(std::string_view name) const;
    std::string_view BuildingName(u16 building) const {
        return buildingName_[building];
    }

    struct Piece {
        std::string_view text;
        const KnownWord* word = nullptr;
    };
    /// @brief @p run cut into known words, cheapest first; a run that is one
    ///        already, whole. A short run that is not quite whole drops its last
    ///        letter if that makes the rest whole: a letter that only counts
    ///        (`boulderb`), told apart from the whole by the caller.
    const std::vector<Piece>& Cut(std::string_view run) const;

private:
    struct RunInfo {
        std::vector<Piece> pieces;
        bool allKnown = true;
    };
    double Cost(std::string_view piece) const;
    const RunInfo& CutWhole(std::string_view run) const;

    std::deque<std::string> texts_; ///< What `shown` and the names above point into.
    std::unordered_map<std::string_view, KnownWord> words_;
    std::vector<std::string_view> kindGroup_, kindName_, buildingName_;
    std::unordered_map<std::string, u16> kindIndex_;
    usize longest_ = 1;
    std::optional<WordCutter> cutter_;
    mutable std::unordered_map<std::string, RunInfo> cache_;
};

} // namespace whiteout::flakes::io::wow::smart
