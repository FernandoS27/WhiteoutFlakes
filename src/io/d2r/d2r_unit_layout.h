#pragma once

// D2rUnitLayout — what a Diablo II Resurrected unit adapter was assembled from.
//
// The adapter holds every variant of every part slot and every attachment at
// once (D2R_MODELS_PLAN.md §2.3); this says which of its parts is which, so
// the unit appearance can pick one variant per slot and run the layer rule.

#include "whiteout/flakes/types.h"

#include <whiteout/models/d2r/unit.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::io {

struct D2rUnitLayout {
    struct Variant {
        std::string name;       ///< `lit`, `hvy`, `ssd`, ...
        std::string itemPath;   ///< An attachment's item unit file; empty for a model.
        std::vector<u32> parts; ///< The adapter's parts it draws; empty when nothing is shipped.
        /// The adapter's effects it plays (its entities' and its item's); they
        /// play only while it is worn.
        std::vector<u32> effects;
    };
    struct Slot {
        std::string name;
        /// Its variants attach items.
        bool attachment = false;
        /// It may carry nothing: an attachment slot, or a player's slot with no
        /// `lit` (the Paladin's `shield`, whose one variant is Holy Shield's).
        bool canBeEmpty = false;
        std::vector<Variant> variants;
        /// What it wears until a host chooses (§6 Q2); -1 for nothing.
        i32 defaultVariant = 0;
    };

    enum class PartKind : u8 {
        Base,    ///< Always drawn.
        Variant, ///< One variant of a slot.
        Item,    ///< An attached item: a slot's variant, or a player's item.
    };
    struct Part {
        PartKind kind = PartKind::Base;
        i32 slot = -1;
        i32 variant = -1;
        /// A player item's attach location, else -1.
        i32 location = -1;
        u32 visibleLayers = 1;
        /// The item's `ChangeMeshLayersOnAttachComponent`, for this unit's class.
        std::optional<models::d2r::LayerChange> layerChange;
    };

    /// What a unit's assembly could not find, beside what it drew.
    struct Census {
        u32 modelsMissing = 0;
        u32 itemsMissing = 0;
        /// Attachment bones the skeleton has only in another case.
        u32 attachBonesByCase = 0;
        /// Attachment bones it does not have at all: the item rides the origin.
        u32 attachBonesMissing = 0;
    };

    std::string unitKey; ///< D2rGamePathKey of the unit file.
    std::string name;
    /// A player's class (models::d2r::PlayerClass), for the per-class rules.
    std::optional<i32> playerClass;
    std::vector<Slot> slots;
    std::vector<Part> parts; ///< Parallel to the adapter's parts.
    /// The player items it was assembled with, by attach location.
    std::map<i32, std::string> playerItems;
    Census census;
};

} // namespace whiteout::flakes::io
