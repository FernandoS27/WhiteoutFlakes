#pragma once

// The names of effects, word by word: `sorc_fireball_impactFlash` has the words
// `sorc`, `fireball`, `impact` and `flash`. Also how to write such words in a title.

#include "whiteout/flakes/types.h"

#include <whiteout/sno/d4/game.h>

#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io::d4::smart {

struct EffectStringHash {
    using is_transparent = void;
    usize operator()(std::string_view s) const {
        return std::hash<std::string_view>()(s);
    }
};
template <typename T>
using EffectMap = std::unordered_map<std::string, T, EffectStringHash, std::equal_to<>>;
using EffectSet = std::unordered_set<std::string, EffectStringHash, std::equal_to<>>;

/// What a word says wherever it stands.
struct EffectWord {
    static constexpr u32 kPiece = 1 << 0;       ///< A piece of an effect, not the effect: `glow`.
    static constexpr u32 kPieceFirst = 1 << 1;  ///< Likewise when it begins one: `smokeLinger`.
    static constexpr u32 kMixed = 1 << 2;       ///< Can be either: `fire`.
    static constexpr u32 kVariant = 1 << 3;     ///< Only which version: `left`, `v2`.
    static constexpr u32 kRank = 1 << 4;        ///< Which one of its kind a monster is: `shaman`.
    static constexpr u32 kScene = 1 << 5;       ///< The code of a cinematic.
    static constexpr u32 kRegion = 1 << 6;      ///< The short name of a region.
    static constexpr u32 kWeak = 1 << 7;        ///< No title when it is alone: `large`.
    static constexpr u32 kSetting = 1 << 8;     ///< Says that it is of the world: `env`.
    static constexpr u32 kAffixPiece = 1 << 9;  ///< What an affix does, not which it is.
    static constexpr u32 kLate = 1 << 10;       ///< No owner when it comes late in a name.
    static constexpr u32 kNoTitle = 1 << 11;    ///< Not to be read in the title of a prop.
    static constexpr u32 kSceneEffect = 1 << 12; ///< Of a cinematic: an effect, no prop.

    /// @brief The flags of @p word, in small letters.
    static u32 Of(std::string_view word);
    static bool Is(std::string_view word, u32 flags) {
        return (Of(word) & flags) != 0;
    }
};

/// The parts of a name between `_`, blanks, `-` and `+`.
struct EffectTokens {
    std::vector<std::string> raw, low; ///< As they are, and in small letters.

    explicit EffectTokens(std::string_view name);
    explicit EffectTokens(std::vector<std::string> tokens);

    usize Size() const {
        return raw.size();
    }
    /// @brief The small letters of @p count tokens from @p from on, as far as there are.
    std::string Joined(usize from, usize count, std::string_view between = {}) const;
    /// @brief The tokens from @p from on.
    std::vector<std::string> From(usize from) const;
};

/// @brief `Poison`, `Nova` and `2` of `PoisonNova2`; `VFX` and `Glow` of `VFXGlow`.
std::vector<std::string_view> EffectHumps(std::string_view token);

/// @brief All @p parts as one.
template <typename... Parts>
std::string EffectText(const Parts&... parts) {
    std::string out;
    (out.append(std::string_view(parts)), ...);
    return out;
}

class EffectVocabulary {
public:
    /// @brief Know how @p names cut their tokens: many write `fireArrow` as `firearrow`.
    void Learn(std::span<const sno::TocEntry> names);
    /// @brief Write @p code, in small letters, in capitals.
    void AddCode(std::string code) {
        codes_.insert(std::move(code));
    }
    bool IsCode(std::string_view low) const {
        return codes_.contains(low);
    }

    /// @brief The words of a token, parts of it or as another name cuts it.
    std::vector<std::string_view> Cut(std::string_view token) const;
    /// @brief Likewise, in small letters.
    std::vector<std::string> CutLow(std::string_view token) const;

    /// @brief @p words as a title: `attk` is `Attack`. Empty where none is to be read.
    std::string Title(std::span<const std::string_view> words) const;
    std::string Title(std::span<const std::string> words) const;
    std::string Title(std::string_view words) const;

private:
    EffectMap<std::vector<std::string>> cuts_;
    EffectSet codes_;
};

} // namespace whiteout::flakes::io::d4::smart
