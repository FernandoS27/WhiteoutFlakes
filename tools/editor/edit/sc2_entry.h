#pragma once

// What entering Edit Mode does to a shipped StarCraft II or Heroes `.m3`, as
// the button's window chose (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R5, R6): Max's
// dead helpers dropped, the keys reduced, and the limbs Max held by IK rebuilt
// with goals. On the buffer, before the session journals anything, as the
// Warcraft III conversion's optimize runs.

#include "edit/ik_rebuild.h"

#include <whiteout/common_types.h>

#include <vector>

namespace whiteout::models::wem {
struct Document;
} // namespace whiteout::models::wem

namespace whiteout::flakes {
struct Sc2EntryChoices; // settings_ini.h
} // namespace whiteout::flakes

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The bones and helpers of @p model that draw nothing and carry nothing: no
/// child of any kind, no billboard or shadow box, skinning nothing, and named
/// by nothing in the model but their own animation and links -- no section,
/// stage, physics row, event or emitter -- nor by the engine
/// (`wem::IsStarCraftEngineBoneName`). 3ds Max's leftover dummies and nubs,
/// keyed every frame of every clip. Found again as their parents become such
/// leaves, so a dead chain goes whole.
std::vector<u32> DeadHelperNodes(const wem::Document& document, u32 model);

struct Sc2EntryReport {
    u32 helpersDropped = 0;
    u64 keysBefore = 0;
    u64 keysAfter = 0;
    IkRebuildReport limbs;
};

/// @p choices run on @p model of @p document: dead helpers, exact keys,
/// keys within 0.1 % of the height, then the limbs.
Sc2EntryReport PrepareSc2Entry(wem::Document& document, u32 model, const Sc2EntryChoices& choices);

} // namespace whiteout::flakes::edit
