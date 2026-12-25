#pragma once

// ============================================================================
// What a tab's Diablo III character wears (features/d3_wardrobe.h drives it; the
// mode as the user left it is documents/wardrobe_state.h's).
//
// `DocumentState::d3Wardrobe` points at one; a file includes this to read it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::io {
class D3ModelAdapter;
}

namespace whiteout::flakes {

struct D3Worn {
    struct Slot {
        u32 item = 0; ///< Its record's gbid, 0 for nothing
        i32 dye = 0;  ///< 0 for its own colours, 1 hides it, 2..22 a dye
        bool operator==(const Slot&) const = default;
    };
    std::array<Slot, 10> slots; ///< By kD3VisualSlots' ordinal
    bool sheathed = false;
    /// A stance of io/d3/d3_weapon_class.h's; -1 for the one the weapons ask for.
    i32 stance = -1;
    std::string hair;                ///< A hair mesh's token; empty for the one the helm asks for
    std::vector<std::string> extras; ///< Meshes no slot has, by name
    /// An armour slot's mesh and material by their names, for a storage that
    /// lists no items.
    struct Shape {
        std::string piece, look;
        bool operator==(const Shape&) const = default;
    };
    std::array<Shape, 8> shapes;

    bool operator==(const D3Worn&) const = default;
};

struct D3WardrobeState {
    /// Kept past the model, so a reload of the tab is dressed again.
    D3Worn worn;
    /// The model that has it on.
    std::weak_ptr<const io::D3ModelAdapter> on;

    /// One a step went away from, and who wore it.
    struct Step {
        i32 playerClass = -1;
        bool female = false;
        D3Worn worn;
    };
    /// The latest last.
    std::vector<Step> undo, redo;
};

} // namespace whiteout::flakes
