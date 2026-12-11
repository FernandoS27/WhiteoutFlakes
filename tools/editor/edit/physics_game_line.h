#pragma once

// ============================================================================
// *In the game* (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §2, §4): what the game a
// document is for does with what Rig, Cloth and Test make, and how far along
// it is. Under Warcraft III the game plays keys: the line counts the
// animations the switch rule simulates something in, and their bakes. Under
// StarCraft II and Heroes it runs live: the line counts the bodies by when
// they go, and what the export's fit restates or leaves out. Device-free; the
// edit service finds it on a worker (EDIT_MODE_PHYSICS_MODES_PLAN.md P12).
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct GameLine {
    wem::ProfileId profile = wem::ProfileId::Generic;
    /// Warcraft III: the model's animations the switch rule simulates a body
    /// or a cloth in, of them the baked, and of those the ones in date.
    u32 simulated = 0;
    u32 baked = 0;
    u32 inDate = 0;
    /// StarCraft II and Heroes, by the Clip scope: the bodies on from the
    /// start, those let go in a Death, those let go only in another
    /// animation, and those never on.
    u32 onFromStart = 0;
    u32 letGoInDeath = 0;
    u32 letGoInOther = 0;
    u32 neverOn = 0;
    /// What the export's fit restates or leaves out (`FitPhysicsToProfile` on
    /// a copy): each one's code and the record it names.
    struct Change {
        wem::DiagCode code = wem::DiagCode::Unspecified;
        u32 record = 0;
        bool warning = false;
    };
    std::vector<Change> exportChanges;
};

/// The line for @p model of @p document under @p profile.
GameLine GameLineOf(const wem::Document& document, u32 model, wem::ProfileId profile);

} // namespace whiteout::flakes::edit
