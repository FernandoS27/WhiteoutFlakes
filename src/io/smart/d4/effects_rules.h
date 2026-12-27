#pragma once

// Where an effect belongs, told by its file name alone: `lilith_p2_swipe_glow` is
// the boss Lilith's, the effect `swipe`, and in it the piece `glow`. What belongs to
// a skill, an item or the shop has the game's own name for it.

#include "io/smart/d4/d4_part.h"
#include "io/smart/d4/effects_tables.h"
#include "io/smart/d4/effects_words.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io::d4::smart {

/// What the end of a name says.
struct EffectPieces {
    std::vector<std::string> stem;  ///< What the effect does, `poison nova`: a row has one stem.
    std::vector<std::string> label; ///< The rest: which piece of it this is.
};

struct EffectPlace {
    EffectLevels levels;
    std::optional<std::string> heading;
    std::string thing; ///< How a title begins, `Rupture`; empty when the stem says it all.
    EffectPieces pieces;
    std::string key; ///< Tells apart what has the same thing.

    /// @brief No rule knew the name.
    bool Guessed() const {
        return key == "rest";
    }
};

/// @brief The place in kEffectClasses that @p low means, `sorc`; -1 for none.
int EffectClassOf(std::string_view low);
/// @brief Whether @p low is a cinematic and its shot, `hoc0120`.
bool IsEffectShot(std::string_view low);
/// @brief Whether @p low is the number of something in the shop, `stor204`.
bool IsEffectStoreCode(std::string_view low);
/// @brief Whether @p low is a class and a number, `bar034`.
bool IsEffectClassCode(std::string_view low);
/// @brief The season @p low is of, `s07`; -1 for none.
int EffectSeasonOf(std::string_view low);

class EffectRules {
public:
    explicit EffectRules(const Records& records);

    EffectPlace Of(std::string_view name) const;
    const EffectVocabulary& Words() const {
        return words_;
    }

private:
    struct Owner;
    /// Whose scene a cinematic is.
    struct Scene {
        std::string_view region;
        std::string quest;
    };
    struct Kit {
        std::string_view element; ///< `Other` for none.
        std::vector<std::string> shape;
    };
    struct WorldSpot {
        std::string_view kind, region; ///< Either may be empty.
    };

    static const Owner* OwnerOf(std::string_view joined);

    void LearnScenes(const Records& records);
    void LearnGroups(const Records& records);
    void LearnSkills(const Records& records);
    void LearnTypos(const Records& records);

    /// @brief The `Name` of a list of texts; empty also for the makers' stand-ins.
    std::string_view NameIn(std::string_view list) const;

    EffectPieces PiecesFrom(const std::vector<std::string>& raw, usize at) const;
    std::vector<std::string> FirstWords(const EffectTokens& name, usize at) const;
    Kit KitFrom(const EffectTokens& name, usize at) const;
    WorldSpot SpotFrom(const EffectTokens& name, usize at) const;
    std::string_view Mended(int ofClass, std::string_view skill) const;

    // Null when the name is no such thing.
    std::optional<EffectPlace> ItemPower(const EffectTokens& name) const;
    std::optional<EffectPlace> Cosmetic(EffectTokens name) const;
    std::optional<EffectPlace> OfWeapon(const EffectTokens& name) const;
    std::optional<EffectPlace> OfArmor(const EffectTokens& name) const;
    std::optional<EffectPlace> OfStoreCode(const EffectTokens& name) const;
    std::optional<EffectPlace> OfMount(const EffectTokens& name) const;
    std::optional<EffectPlace> OfPet(const EffectTokens& name) const;

    EffectPlace OfClass(EffectTokens name, usize at, int ofClass) const;
    EffectPlace OfScene(const EffectTokens& name) const;
    EffectPlace OfOwner(const Owner& owner, const EffectTokens& name, usize at, usize end) const;
    EffectPlace OfFamily(const Owner& owner, const EffectTokens& name, usize end) const;
    EffectPlace OfAlly(const Owner& owner, const EffectTokens& name, usize at, usize end) const;
    EffectPlace OfKit(const EffectTokens& name, usize end) const;
    EffectPlace OfOther(const Owner& owner, const EffectTokens& name, usize end) const;
    EffectPlace OfRest(const EffectTokens& name, usize at) const;

    const Records& records_;
    EffectVocabulary words_;
    EffectSet groups_; ///< The beginnings of effect groups that end in a word of two meanings.
    EffectMap<Scene> scenes_;
    std::array<EffectMap<std::string_view>, kEffectClassCount> skills_; ///< Titles.
    std::array<EffectMap<std::string>, kEffectClassCount> typos_;
};

} // namespace whiteout::flakes::io::d4::smart
