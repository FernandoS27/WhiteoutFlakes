#pragma once

// ============================================================================
// What a tab's Diablo IV player, mount or NPC wears, and the outfit it is about
// to (features/d4_wardrobe.h drives both; the mode as the user left it is
// documents/wardrobe_state.h's).
//
// `DocumentState::d4Wardrobe` points at one; a file includes this to read it.
// ============================================================================

#include "renderer/model/d4_restyle.h"
#include "whiteout/flakes/types.h"

#include <chrono>
#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::io {
struct D4PlayerDesc;
}

namespace whiteout::flakes {

struct D4WardrobeState {
    /// Null: as the model opens, bare. Kept past the model, so a reload of the
    /// tab is dressed again.
    std::shared_ptr<const io::D4PlayerDesc> outfit;
    /// The model in @ref outfit, read and waiting for its textures; the one on
    /// screen stays until it replaces it.
    std::unique_ptr<renderer::model::D4Restyle> next;
    std::chrono::steady_clock::time_point nextSince;
    /// The actor @ref next is of, another class's or gender's too; -1 with no
    /// @ref next.
    i32 nextActor = -1;

    /// One a step went away from.
    struct Worn {
        i32 actor = -1;
        std::shared_ptr<const io::D4PlayerDesc> outfit;
    };
    /// The latest last.
    std::vector<Worn> undo, redo;

    /// The clip the wardrobe stands the actor in: while it is the one that
    /// plays, it follows the weapon.
    std::string stand;
};

} // namespace whiteout::flakes
