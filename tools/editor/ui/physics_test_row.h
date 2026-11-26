#pragma once

// ============================================================================
// The Test row under the view in Rig, Cloth and Test
// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §7.1, §7.3): what plays, what is let
// go, Loop, Play and Reset, so `/` and `Home` say what they run from any mode
// but Simulate, whose strip has the slot.
// ============================================================================

namespace whiteout::flakes {

struct UiContext;
class PhysicsRibbon;

class PhysicsTestRow {
public:
    PhysicsTestRow(UiContext& ctx, PhysicsRibbon& ribbon);

    void Build();

private:
    UiContext& ctx_;
    PhysicsRibbon& ribbon_;
};

} // namespace whiteout::flakes
