#pragma once

// The Physics workspace's ribbon groups (WEM_PHYSICS_DESIGN.md §9): Create,
// Edit, Cloth and Preview, between the ribbon's own Document, Edit and
// Transform and its Tools. Each button runs what its key runs, and its
// tooltip names the key or says why it cannot run.

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;
class PhysicsOverlay;

class PhysicsRibbon {
public:
    PhysicsRibbon(UiContext& ctx, PhysicsOverlay& overlay);

    void Build();

    // The verbs, for the buttons and the keys alike.
    void AddBodies();
    void Ragdoll();
    void AddColliders();
    /// A joint between the last two bodies picked.
    void Connect();
    void MakeCloth();
    void RigFromStage();
    void Fit();
    void Mirror();
    void Delete();
    /// The left button as the pin brush, the free brush, or back to picking.
    void ToggleBrush(bool pin);
    void TogglePreview();
    void ResetPreview();

private:
    void BuildCreate();
    void BuildEdit();
    void BuildCloth();
    void BuildPreview();

    UiContext& ctx_;
    PhysicsOverlay& overlay_;
};

} // namespace whiteout::flakes
