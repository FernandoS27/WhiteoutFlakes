#pragma once

// ============================================================================
// What a tab's World of Warcraft character looks like and wears
// (features/wow_wardrobe.h drives it; the mode as the user left it is
// documents/wardrobe_state.h's).
//
// `DocumentState::wowWardrobe` points at one; a file includes this to read it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {
class M2ModelAdapter;
}
namespace whiteout::flakes::renderer::model {
struct WowRestyle;
}

namespace whiteout::flakes {

struct WowWorn {
    /// ItemModifiedAppearance ids by place: io::wow::WornSlot, then the left
    /// shoulder, which is 0 while it is as the right one. 0 is nothing.
    std::array<u32, 14> items{};
    /// SpellItemEnchantment ids, the main hand's and the off hand's.
    std::array<u32, 2> enchants{};
    bool sheathed = false;
    u8 sheathe = 0; ///< An io::wow::SheathChoice
    u32 classId = 0;
    /// ChrCustomizationChoice ids, sorted: those made, of every body it has
    /// had. An option without one shows what goes with the others.
    std::vector<u32> choices;

    bool operator==(const WowWorn&) const = default;
};

struct WowWardrobeState {
    /// Kept past the model, so a reload of the tab is dressed again.
    WowWorn worn;
    /// The model that has it on, and which outfit it has.
    std::weak_ptr<const io::M2ModelAdapter> on;
    WowWorn shown;

    /// The next outfit, read but for its textures, and since when.
    std::shared_ptr<renderer::model::WowRestyle> next;
    WowWorn nextWorn;
    std::chrono::steady_clock::time_point since;

    /// The clip the weapons asked for last, by name; while it is the one that
    /// plays, it follows them.
    std::string readyClip;
    /// The places of what is worn and the install has not got.
    std::vector<u8> missing;

    /// One a step went away from, and which body it was on.
    struct Step {
        u32 body = 0;
        u32 form = 0;
        WowWorn worn;
    };
    /// The latest last.
    std::vector<Step> undo, redo;

    // ---- As the user left the lists ----

    static constexpr i32 kOwnArmour = -2; ///< The class's own kind of armour.
    i32 armour = kOwnArmour;              ///< Or -1 for every kind, or a subclass.
    std::array<i32, 2> weapon{-1, -1};    ///< The hands' kind of weapon.
    bool everyClass = false;
    i32 expansion = -1;
    bool smallSets = false;
    bool apart = false; ///< The left shoulder has a slot of its own.
    /// The body last chosen: a Dracthyr has but one, and its Visage has two.
    bool body2 = false;
    /// Of a cell, by its place and its first version: the version worn last.
    std::vector<std::pair<u32, u32>> lastVersion;

    /// The character's body, a ChrModel id, while the tab's model is the one at
    /// @ref at: two races may share a file, and an animal's is of none.
    u32 body = 0;
    /// The animal a druid is, a SpellShapeshiftForm id: the tab has that one's
    /// model, and the outfit waits. 0 for a body of its own, a Worgen's human
    /// one too.
    u32 form = 0;
    std::filesystem::path at;
};

} // namespace whiteout::flakes
