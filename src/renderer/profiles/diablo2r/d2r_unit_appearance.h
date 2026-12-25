#pragma once

// ============================================================================
// D2rUnitAppearance — what a Diablo II Resurrected unit shows.
//
// The Diablo III sibling's shape (D3CharacterAppearance): choices in,
// visibility out, the choices kept per unit file so a host can step one and
// re-apply without re-spawning. A player dressed by the host has an outfit of
// its own (io::D2rOutfit, on its adapter), and shows that instead. A unit's adapter already holds every variant
// of every slot and every attachment (d2r_unit_assembly); this picks one
// variant per slot, then runs D2R's layer rule on each mesh:
//
//     a mesh draws when its meshRenderLayer (0 reads as 1) shares a bit with
//     its model's visibleLayers, after every attached item's
//     ChangeMeshLayersOnAttachComponent rewrote the character's masks as
//     (mask & ~hide) | show (sub_1405567B0)
//
// so a helm hides the Barbarian's hair (layer 32) unless the helm says
// otherwise for his class. A player's items are not variants: they are part
// of what the unit is assembled from, so changing one needs a new assembly.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {
class D2rModelAdapter;
}

namespace whiteout::flakes::renderer::profiles::diablo2r {

class D2rUnitAppearance {
public:
    /// A slot's choice of nothing (an attachment slot's "none").
    static constexpr i32 kNone = -1;

    struct Choices {
        /// Per slot of the unit's layout: a variant index, or kNone.
        std::vector<i32> variants;
    };

    /// @brief Whether @p adapter is a unit (not a lone `.model`).
    bool IsUnit(const io::D2rModelAdapter& adapter) const;

    /// @brief What @p adapter's unit wears: its outfit's parts, or its stored
    ///        choices, else each slot's default (§6 Q2), with any choices made by name applied.
    Choices ChoicesFor(const io::D2rModelAdapter& adapter) const;

    /// @brief One byte per geoset, set where @p choices hide it. Pure.
    std::vector<u8> Visibility(const io::D2rModelAdapter& adapter, const Choices& choices) const;
    /// @brief One byte per effect, set where it belongs to a variant
    ///        @p choices do not wear. Pure.
    std::vector<u8> EffectVisibility(const io::D2rModelAdapter& adapter, const Choices& choices) const;

    /// @brief Hide what the unit's choices hide, and set what it plays (its
    ///        weapon class, root motion, group labels). False, and nothing
    ///        touched, for a model that is not a unit.
    bool Apply(io::D2rModelAdapter& adapter) const;

    /// @brief Choose a variant (or kNone) for one slot. Takes effect on the
    ///        next Apply.
    void SetVariant(const io::D2rModelAdapter& adapter, u32 slot, i32 variant);

    /// @brief Choose by name for a unit not loaded yet, by its unit file:
    ///        @p slot `*` dresses every slot offering @p variant, and the
    ///        variant `none` empties an attachment slot. Resolved when the
    ///        unit is first applied.
    void SetVariantByName(std::string_view unitPath, std::string slot, std::string variant);

    /// @brief A player's items by attach location, by unit file. What the
    ///        assembly reads: a change takes effect on the next spawn.
    std::map<i32, std::string> ItemsFor(std::string_view unitPath) const;
    /// @brief Put @p itemPath at @p location; empty takes it off.
    void SetItem(std::string_view unitPath, i32 location, std::string_view itemPath);

    /// @brief Whether @p adapter was assembled with the items its outfit or
    ///        its unit's choices name; false means it needs a new assembly.
    bool ItemsCurrent(const io::D2rModelAdapter& adapter) const;

    /// @brief The weapon class a unit's states play for (`hth`, `1hs`, ...);
    ///        empty leaves it to the unit (`hth`). Kept across an item's
    ///        reload, and settable by name before the unit loads.
    std::string WeaponClassFor(std::string_view unitPath) const;
    void SetWeaponClass(std::string_view unitPath, std::string_view weaponClass);
    /// @brief Whether a unit travels with its clips' root motion rather than
    ///        being held in place (§6 Q3).
    bool TravelsFor(std::string_view unitPath) const;
    void SetTravels(std::string_view unitPath, bool travels);
    /// @brief What the layer and other-clip groups of every unit's clip list
    ///        are called: a host's strings, English until it says.
    void SetGroupLabels(std::string otherClips, std::string layers);

    void Clear() {
        byUnit_.clear();
    }

private:
    struct Entry {
        std::vector<i32> variants; ///< Empty until first resolved against a layout.
        std::vector<std::pair<std::string, std::string>> byName;
        std::map<i32, std::string> items;
        std::string weaponClass;
        bool travels = false;
    };
    std::string otherLabel_ = "Other clips";
    std::string layerLabel_ = "Layers";

    /// Keyed by the unit file's game path key: several tabs and several
    /// actors draw one unit, and what it wears is the unit's.
    mutable std::unordered_map<std::string, Entry> byUnit_;
};

} // namespace whiteout::flakes::renderer::profiles::diablo2r
