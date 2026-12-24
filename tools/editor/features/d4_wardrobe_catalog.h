#pragma once

// ============================================================================
// Everything the Diablo IV wardrobe lists of one install, in one language
// (D4_WARDROBE_MODE_DESIGN.md §5): the looks of every class by body slot, each
// with its name, icon and origin; the sets they form; what a body may be; the
// pigments; the classes; and where each icon is in the interface's atlases.
//
// A look is a style: the items of one class and slot that share it draw the
// same, and one of them stands for it. Read once, on many threads, past the
// Game's cache (it would keep all 20k files); immutable after that, so any
// thread may ask. Device-free, and draws nothing.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/sno/d4/player.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::sno::d4 {
class Game;
struct Actor;
} // namespace whiteout::sno::d4

namespace whiteout::flakes::io {
class ProgressMonitor;
}

namespace whiteout::flakes {

/// The game's body slots (`eBodySlot`) that the wardrobe dresses.
namespace d4slot {
inline constexpr i32 kHelm = 7, kChest = 8, kOffHand = 9, kMainHand = 10;
inline constexpr i32 kBludgeoning = 11, kSlashing = 12, kRanged = 13;
inline constexpr i32 kDualMain = 14, kDualOff = 15;
inline constexpr i32 kGloves = 16, kLegs = 17, kBoots = 18, kBack = 22;
inline constexpr i32 kBarding = 30, kTrophy = 31;
/// Head to foot.
inline constexpr std::array<i32, 5> kArmour = {kHelm, kChest, kGloves, kLegs, kBoots};
} // namespace d4slot

class D4WardrobeCatalog {
public:
    using ReadFn = std::function<std::optional<std::vector<u8>>(const std::string& path)>;
    struct Source {
        std::shared_ptr<const sno::d4::Game> game;
        /// The storage alone, from any thread.
        ReadFn read;
        /// The same in the wanted language; may be empty, and a miss takes
        /// @ref read, which gives the install's own.
        ReadFn readText;
    };
    /// Null when @p monitor was cancelled or the install lists no class.
    static std::shared_ptr<const D4WardrobeCatalog> Read(const Source& source, io::ProgressMonitor* monitor = nullptr);

    /// Where a look comes from: `ePointOfOrigin` of the product that sells it,
    /// Found for one no product names.
    enum class Origin : u8 { Found, Shop, Season, Reliquary, Expansion, Achievement };
    static constexpr usize kOrigins = 6;

    struct Item {
        i32 snoId = -1;
        std::string name; ///< The game's, empty when it has none
        std::string file; ///< The SNO's
        i32 type = -1;    ///< Its ItemType
        u64 slots = 0;    ///< Bit per body slot
        u8 classes = 0;   ///< Bit per player class
        u32 style = 0;
        i32 model = -1;   ///< What it draws off the body: its actor's appearance, else the actor
        i32 quality = 0;  ///< `eMagicType`: 1 legendary, 2 unique, 3 set, 4 mythic
        Origin origin = Origin::Found;
        bool transmog = false;
        std::array<sno::d4::GenderIcon, 8> classIcons{};
        u32 icon = 0; ///< Its own, else its actor's

        /// The frame handle it shows for a class (-1: any) and gender, 0 for none.
        u32 IconFor(i32 playerClass, bool female) const;
    };
    const std::vector<Item>& Items() const {
        return items_;
    }
    const Item* Find(i32 snoId) const;

    struct Look {
        u32 item = 0; ///< In @ref Items
        i32 set = -1; ///< In @ref Sets of the class
    };
    /// @p playerClass's looks for @p bodySlot, in style order. Those with no
    /// piece for the class are left out, and so are the game's own stand-ins.
    const std::vector<Look>& Looks(i32 playerClass, i32 bodySlot) const;
    /// The barding @p mount has pieces for, and the trophies.
    std::vector<Look> MountLooks(const sno::d4::Actor& mount, i32 bodySlot) const;
    /// The look worn as @p item in @p looks: itself, or the one that stands
    /// for its style; -1 when it is none of them.
    i32 LookOf(const std::vector<Look>& looks, i32 bodySlot, i32 item) const;

    /// One style over the five armour slots.
    struct Set {
        std::string name;
        u32 style = 0;
        std::array<i32, 5> items{-1, -1, -1, -1, -1}; ///< Item SNOs, by d4slot::kArmour
    };
    const std::vector<Set>& Sets(i32 playerClass) const;

    enum class Body : u8 { Face, HairStyle, HairColor, EyeColor, FacialHair, Marking, MarkingColor, Makeup, Jewelry };
    static constexpr usize kBodies = 9;
    struct Choice {
        i32 snoId = -1;
        std::string file;
        std::string name;       ///< Empty when the game has none
        std::string nameFemale; ///< Where a woman's differs (brows for a beard)
        u8 classes = 0xFF;
        bool creation = false; ///< On the character creation's list
        Origin origin = Origin::Found;
        std::array<sno::d4::GenderIcon, 8> icons{}; ///< By class
        u8 swatches = 0;                            ///< How many of @ref swatch are its colours
        std::array<std::array<u8, 4>, 3> swatch{};  ///< sRGB
        i32 defaultColor = -1;                      ///< A marking's MarkingColor
    };
    /// The creation's in the game's order, then the others by name. Entries
    /// that are placeholders are left out.
    const std::vector<Choice>& Choices(Body body) const {
        return bodies_[static_cast<usize>(body)];
    }
    const Choice* FindChoice(Body body, i32 snoId) const;

    struct Pigment {
        i32 snoId = -1;
        std::string name;
        std::array<std::array<u8, 4>, 4> swatch{}; ///< sRGB
    };
    /// Those the game shows: not hidden, and named.
    const std::vector<Pigment>& Pigments() const {
        return pigments_;
    }

    struct Class {
        i32 snoId = -1;
        std::string file;
        std::string name, nameFemale;
        u32 crest = 0;
        sno::d4::PlayerClass data;
    };
    /// By player class number; one the install lacks has snoId -1.
    const std::array<Class, 8>& Classes() const {
        return classes_;
    }

    /// Where an image is: a Texture and a rectangle of its largest level.
    struct Frame {
        i32 texture = -1;
        f32 u0 = 0.f, v0 = 0.f, u1 = 1.f, v1 = 1.f;
    };
    const Frame* FrameOf(u32 handle) const;
    /// The Texture's SNO name, for its path.
    const std::string& AtlasName(i32 texture) const;
    /// The handle of an image by its name ("ClassIcon_Barb").
    static u32 HandleOf(std::string_view imageName);

    /// Whether @p item shows for the words typed into a search box: its name,
    /// its set's or its file's, case ignored in every alphabet the game writes.
    static bool Matches(const Item& item, std::string_view setName, std::string_view search);

private:
    D4WardrobeCatalog() = default;
    friend struct D4CatalogReader;

    std::vector<Item> items_;
    std::unordered_map<i32, u32> itemAt_;
    std::array<std::unordered_map<i32, std::vector<Look>>, 8> looks_; // by body slot
    std::array<std::vector<Set>, 8> sets_;
    std::array<std::vector<Choice>, kBodies> bodies_;
    std::vector<Pigment> pigments_;
    std::array<Class, 8> classes_{};
    std::unordered_map<u32, Frame> frames_;
    std::unordered_map<i32, std::string> atlases_;
};

/// The CASC locale of an interface language ("pt-br": "ptBR"); empty for one
/// the game has no text in.
std::string_view D4LocaleOf(std::string_view languageCode);

} // namespace whiteout::flakes
