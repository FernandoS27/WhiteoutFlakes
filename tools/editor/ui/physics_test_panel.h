#pragma once

// ============================================================================
// Test's panel, one column (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §7): what
// plays, what is let go, how the run starts, the world it runs in, the Report
// of a run of its own, then the pick's fields folded. The Plays and Ragdolls
// pickers are the Test row's too (`physics_test_row.h`).
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;
class PhysicsInspector;
class PhysicsRibbon;

namespace edit {
class EditSession;
}

namespace physics_ui {
/// *Plays*: At rest, Death where the model has one, or any animation. True
/// when it changed, the run started again.
bool PlaysCombo(UiContext& ctx, edit::EditSession& session, const char* id, f32 width);
/// *Ragdolls*: Let go, As the animation has them, and under StarCraft II and
/// Heroes The whole model. True when it changed, the run started again.
bool RagdollsCombo(UiContext& ctx, edit::EditSession& session, const char* id, f32 width);
} // namespace physics_ui

class PhysicsTestPanel {
public:
    PhysicsTestPanel(UiContext& ctx, PhysicsRibbon& ribbon, PhysicsInspector& inspector);

    void Build(edit::EditSession& session);

private:
    void BuildPlays(edit::EditSession& session);
    void BuildRagdolls(edit::EditSession& session);
    void BuildStart(edit::EditSession& session);
    void BuildWorld(edit::EditSession& session);
    /// *Measure* and what the last run of its own did (§7.2).
    void BuildReport(edit::EditSession& session);

    UiContext& ctx_;
    PhysicsRibbon& ribbon_;
    PhysicsInspector& inspector_;
    /// How long *Measure* runs.
    f32 reportSeconds_ = 5.0f;
};

} // namespace whiteout::flakes
