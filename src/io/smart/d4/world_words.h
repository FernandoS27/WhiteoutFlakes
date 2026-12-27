#pragma once

// The words the names of world models are made of. `Cave_Ice_Wall_Broken_01`
// begins with the set the piece is of, names a thing, a wall, and tells its
// state. The tables here say which word is which.

#include "whiteout/flakes/types.h"

#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io::d4::smart::world {

/// Up to three levels of folders, the outermost first. Those it lacks are empty.
struct Path {
    std::string_view top, folder, sub;

    bool operator==(const Path&) const = default;
    explicit operator bool() const {
        return !top.empty();
    }
};

inline bool IsCapital(char c) {
    return c >= 'A' && c <= 'Z';
}
inline bool IsSmall(char c) {
    return c >= 'a' && c <= 'z';
}
inline bool IsDigit(char c) {
    return c >= '0' && c <= '9';
}

// Names the rules ask for.
inline constexpr std::string_view kObjects = "World objects", kBuildings = "Buildings", kNature = "Nature";
inline constexpr std::string_view kRegions = "Regions", kDungeons = "Dungeons", kPeoples = "Peoples and monsters",
                                  kSeasons = "Seasons and events";
inline constexpr std::string_view kFractured = "Fractured Peaks", kScosglen = "Scosglen", kSteppes = "Dry Steppes",
                                  kKehjistan = "Kehjistan", kHawezar = "Hawezar", kNahantu = "Nahantu",
                                  kSkovos = "Skovos", kHell = "Burning Hells", kCaves = "Caves";

/// What a word of a name says, or two words together.
struct Word {
    enum Role : u16 {
        kNoise = 1,       ///< Nothing a row would tell.
        kState = 2,       ///< `broken`: another look of a thing, not another thing.
        kSize = 4,
        kAdjective = 8,   ///< It goes behind the thing in a title: `Wall, broken`.
        kSurface = 16,    ///< A state that belongs to the thing before a pile: `snow pile`.
        kPile = 32,
        kCover = 64,      ///< Behind a thing it only covers it: `barrel lava`.
        kPiece = 128,     ///< A run of letters may be cut into it.
        kFirstOfTwo = 256 ///< With some word behind it, it says something else.
    };

    Path kind;           ///< The kind of thing it names; empty for none.
    double strength = 0; ///< The strongest word of a name wins: 3 is a thing, 2 a part of a building.
    bool holds = false;  ///< Of a kind that holds others: a shelf, a bag.
    bool held = false;   ///< Of a kind that is held: food, books.
    Path place;          ///< The town it names, if it is one.
    std::string_view one;                  ///< Of two words: the one they are.
    std::optional<std::string_view> shown; ///< How it is written in a title; empty where it is left out.
    u16 roles = 0;

    bool Is(u16 role) const {
        return (roles & role) != 0;
    }
};

class Words {
public:
    static const Words& Get();

    /// @return Null for a word that says nothing.
    const Word* Find(std::string_view word) const {
        const auto it = words_.find(word);
        return it == words_.end() ? nullptr : &it->second;
    }
    /// @brief What @p first and @p second say together. Null for nothing.
    const Word* FindTwo(std::string_view first, std::string_view second) const;
    bool Is(std::string_view word, u16 role) const {
        const Word* known = Find(word);
        return known && known->Is(role);
    }
    /// @brief The kind @p word names; an empty one for none.
    Path KindOf(std::string_view word) const {
        const Word* known = Find(word);
        return known ? known->kind : Path();
    }
    /// @brief @p word as it is written in a title.
    std::string_view Shown(std::string_view word) const {
        const Word* known = Find(word);
        return known && known->shown ? *known->shown : word;
    }
    /// @brief Put the words @p run is glued of in @p out: `weaponstandbroken` is three.
    ///        It goes there whole unless every part is a word.
    void Cut(std::string_view run, std::vector<std::string_view>& out) const;

    /// The set at the front of a name.
    struct Kit {
        Path path;             ///< Empty for none.
        std::string_view rest; ///< The name without it.
    };
    Kit KitOf(std::string_view name) const;

private:
    Words();

    struct Front {
        Path path;
        bool keeps = false; ///< The name keeps the word: it names a thing too.
    };
    std::unordered_map<std::string_view, Word> words_; ///< Two words have a blank between them.
    std::unordered_map<std::string_view, Front> kits_;
    std::vector<usize> kitLengths_; ///< Of the prefixes, the longest first.
    std::vector<std::string_view> blankFronts_;
    usize longestPiece_ = 0;
};

} // namespace whiteout::flakes::io::d4::smart::world
