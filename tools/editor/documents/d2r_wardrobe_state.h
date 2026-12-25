#pragma once

// ============================================================================
// What a tab's Diablo II Resurrected character wears (features/d2r_wardrobe.h
// drives it; the mode as the user left it is documents/wardrobe_state.h's).
//
// `DocumentState::d2rWardrobe` points at one; a file includes this to read it.
// ============================================================================

#include "renderer/model/d2r_restyle.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::io {
class D2rModelAdapter;
}

namespace whiteout::flakes {

struct D2rWorn {
    struct Slot {
        std::string item; ///< D2rWardrobeCatalog::Item::key, empty for nothing
        i32 colour = -1;  ///< One of the twenty-one, -1 for the item's own
        bool operator==(const Slot&) const = default;
    };
    std::array<Slot, 4> slots; ///< By D2rPlace
    std::string stance;        ///< A weapon class's code; empty for the one the weapons ask for
    bool travels = false;      ///< Its clips move it

    bool operator==(const D2rWorn&) const = default;
};

struct D2rWardrobeState {
    /// Kept past the model, so a reload of the tab is dressed again.
    D2rWorn worn;
    /// The model that has it on, or is about to.
    std::weak_ptr<const io::D2rModelAdapter> on;
    /// The same model in @ref worn, read and waiting for its textures; the one
    /// on screen stays until it replaces it.
    std::unique_ptr<renderer::model::D2rRestyle> next;
    std::chrono::steady_clock::time_point nextSince;

    /// One a step went away from, and who wore it.
    struct Step {
        i32 playerClass = -1;
        D2rWorn worn;
    };
    /// The latest last.
    std::vector<Step> undo, redo;
};

} // namespace whiteout::flakes
