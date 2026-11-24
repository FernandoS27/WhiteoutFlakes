#pragma once

// A StarCraft II particle system's or ribbon's Forcefield rollout, as the Art
// Tools' *Forcefield Selection* lays it out: its Local and World channels as
// toggles, then each force field of the model with whether it pushes the
// system, how hard, and what keeps it from pushing (SC2 effects design §11).
// The Nodes form draws it, and so Effects, which hosts that form.

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {
class EditSession;
}

namespace whiteout::flakes::ui {

/// @p node's channels and the model's fields, each change one entry. The field
/// the user asked to see in Physics, or `~0u`.
u32 BuildSc2Forces(edit::EditSession& session, u32 node);

} // namespace whiteout::flakes::ui
