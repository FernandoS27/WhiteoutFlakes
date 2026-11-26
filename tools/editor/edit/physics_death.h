#pragma once

// ============================================================================
// StarCraft II's own way to let a model's bodies go in Death: one
// `Evt_Simulate` key (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.6), read for the
// line over Rig's row and added by its button and `physics_death_event_add`.
// Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <vector>

namespace whiteout::flakes::edit {

class EditSession;
namespace wem = ::whiteout::models::wem;

/// What lets a StarCraft II model's own bodies go in Death.
struct DeathSimulate {
    std::vector<u32> keyed;   ///< The Death clips with an `Evt_Simulate` key.
    std::vector<u32> missing; ///< The Death clips without one.
    f32 at = -1.0f;           ///< The first key's time, seconds; negative for none.
    bool deathModel = false;  ///< Every clip a death: it simulates throughout (`IsDeathModel`).
};
DeathSimulate DeathSimulateOf(const wem::Document& document, u32 model);

/// Where Blizzard's artists key it: a Death's second frame, at 15 frames a
/// second (R§2.2).
inline constexpr u32 kDeathSimulateMs = 67;

/// *Add Evt_Simulate to Death* (EDIT_MODE_PHYSICS_MODES_PLAN.md P10): the
/// model's `Evt_Simulate` event node, made at the root when it has none, and
/// its key at `kDeathSimulateMs` in each Death clip that has none, as one
/// undo entry. How many keys it added.
u32 AddDeathSimulate(EditSession& session);

/// The clips of @p model whose keys switch body @p body itself (§5.6): what
/// goes over where it starts, with an `Evt_Simulate` key and a death model.
std::vector<u32> ClipsKeyingBody(const wem::Document& document, u32 model, u32 body);

} // namespace whiteout::flakes::edit
