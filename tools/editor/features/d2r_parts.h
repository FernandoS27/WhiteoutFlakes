#pragma once

// ============================================================================
// What a Diablo II Resurrected unit on screen shows: one variant per part
// slot, and for a player one item per attach location; and what it plays: a
// weapon class, the clip of a state bound to several, and root motion held in
// place or let travel (D2R_MODELS_PLAN.md §6 Q3).
//
// A unit's adapter carries every variant of every slot at once
// (D2R_MODELS_PLAN.md §2.3), so a slot's choice restyles the unit where it
// stands; a player's item is geometry the unit is put together with, so
// choosing one reloads the tab. Addressed through the focus actor, as Diablo
// III's wardrobe is.
//
// Abstract so a build without Diablo II Resurrected has no implementation to
// link: MakeD2rParts returns null there.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

class DocumentLoader;
class DocumentManager;
class PlaybackController;

class D2rParts {
public:
    virtual ~D2rParts() = default;

    struct SlotRow {
        std::string name; ///< As the unit file names it: `torso`, `rhand`, `special1`.
        u32 slot = 0;
        std::vector<std::string> variants; ///< `lit`, `med`, `hvy`, `ssd`, ...
        /// Per variant: whether anything of it is shipped to draw.
        std::vector<bool> drawn;
        i32 selected = 0;        ///< Into @ref variants, or -1 for nothing.
        bool canBeEmpty = false; ///< It may carry nothing (D2rUnitLayout::Slot::canBeEmpty).
    };
    /// Empty unless the focus actor is a Diablo II Resurrected unit.
    virtual std::vector<SlotRow> Slots() const = 0;
    /// @p variant -1 empties an attachment slot.
    virtual void SetVariant(u32 slot, i32 variant) = 0;

    struct ItemRow {
        i32 location = 0;     ///< 0 head, 5 right hand, 6 left hand, 7 shield.
        std::string equipped; ///< Its item unit file; empty when nothing.
    };
    /// A player's four attach locations; empty for any other unit.
    virtual std::vector<ItemRow> ItemRows() const = 0;

    struct ItemEntry {
        std::string label; ///< The file's name and folder: `great_helm (helmet)`.
        std::string path;
    };
    /// Up to @p max item unit files under `data/hd/items/` whose path
    /// contains @p filter: what @p location usually carries, or every item
    /// with @p allItems. Sorted by label.
    virtual std::vector<ItemEntry> ItemEntries(i32 location, std::string_view filter, usize max,
                                               bool allItems) const = 0;
    /// Put @p itemPath at @p location, empty takes it off; the unit reloads.
    virtual void SetItem(i32 location, std::string_view itemPath) = 0;

    // ---- what it plays (its state machine's states) ----

    struct AnimationRow {
        std::vector<std::string> weaponClasses; ///< Game codes: `hth`, `1hs`, ...
        i32 weaponClass = 0;                    ///< Into @ref weaponClasses.
        /// The clips the playing state may play: a choice only with two or more.
        std::vector<std::string> clips;
        i32 clip = 0;
        bool travels = false; ///< Moved by its root motion rather than held in place.
    };
    /// Nothing unless the focus actor is a unit with something to play.
    virtual std::optional<AnimationRow> Animation() const = 0;
    /// The states play their clips for @p weaponClass; the playing one keeps playing.
    virtual void SetWeaponClass(std::string_view weaponClass) = 0;
    /// The playing state plays its clip @p clip.
    virtual void SetClip(i32 clip) = 0;
    virtual void SetTravels(bool travels) = 0;
    /// What the clip list calls its other-clip and layer groups, in the
    /// interface's language: passed once a frame; a change renames the clip
    /// list of the unit on screen.
    virtual void SyncGroupLabels(std::string_view otherClips, std::string_view layers) = 0;
};

/// Null without Diablo II Resurrected support.
std::unique_ptr<D2rParts> MakeD2rParts(renderer::RenderService& service, DocumentManager& documents,
                                       DocumentLoader& loader, PlaybackController& playback);

} // namespace whiteout::flakes
