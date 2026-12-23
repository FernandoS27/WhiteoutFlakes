#pragma once

// A StarCraft II particle system's or ribbon's Forcefield rollout, as the Art
// Tools' *Forcefield Selection* lays it out: its Local and World channels as
// toggles, then each force field of the model with whether it pushes the
// system, how hard, and what keeps it from pushing (SC2 effects design §11).
// The Nodes form draws it, and so Effects, which hosts that form.

#include "whiteout/flakes/types.h"

#include <functional>

namespace whiteout::flakes::edit {
class EditSession;
struct NodePropsEdit;
} // namespace whiteout::flakes::edit

namespace whiteout::flakes::ui {

/// Takes a change to the system's channels, with the bits of its mask (Local
/// low, World above) the change is about.
using Sc2ForcesCommit = std::function<void(edit::NodePropsEdit edit, u32 bits)>;

/// @p node's channels and the model's fields, each change one entry. The field
/// the user asked to see in Physics, or `~0u`. With others edited along: the
/// channels @p mixed they do not share, and @p commit in place of the journal.
u32 BuildSc2Forces(edit::EditSession& session, u32 node, u32 mixed = 0, const Sc2ForcesCommit& commit = {});

} // namespace whiteout::flakes::ui
