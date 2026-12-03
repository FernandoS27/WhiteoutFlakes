#pragma once

// ============================================================================
// Cloth's panel, one column (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6): the
// model's cloths and colliders as lists, then four steps -- Faces, Hang,
// Collide, Feel -- one open at a time, the open one the tool, each closed one
// saying where it stands; *Simulation mesh* folded under them; a picked
// collider's fields; the cloth rows of Problems.
// ============================================================================

#include "edit/physics_cloth.h"
#include "edit/physics_mode.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class PhysicsInspector;
class PhysicsOverlay;
class PhysicsRibbon;

namespace edit {
class EditSession;
}

class PhysicsClothPanel {
public:
    PhysicsClothPanel(UiContext& ctx, PhysicsOverlay& overlay, PhysicsRibbon& ribbon, PhysicsInspector& inspector);

    void Build(edit::EditSession& session);
    /// @p step opened (§6.3): what the last one armed goes down, and Faces is
    /// armed. The keys 1-4, the Back bar, `C` and a step's header come here.
    void OpenStep(edit::EditSession& session, edit::ClothStep step);
    /// Cloth left: whatever its steps armed goes down.
    void Leave(edit::EditSession& session);
    /// *+ New cloth*: Faces, armed, on nothing chosen.
    void NewCloth(edit::EditSession& session);

private:
    /// The cloth the steps are for: the picked one, kept while a collider is
    /// picked; the model's one cloth when nothing else says. 0 for none.
    u32 CurrentCloth(edit::EditSession& session);
    /// The cloths, each with its *Active*, and the colliders (§6.2).
    void BuildLists(edit::EditSession& session);
    void BuildSteps(edit::EditSession& session, u32 cloth);
    /// Faces: the ways to choose, the readout, *Make cloth* (§6.3).
    void BuildFaces(edit::EditSession& session);
    /// Hang's Pin and Free and the brush's size.
    void BuildBrushes(edit::EditSession& session);
    /// Collide's ways to make a collider: *Fit on click*, *From bodies*, *Draw*.
    void BuildCollideTools(edit::EditSession& session);
    /// What closed step @p step says of cloth @p cloth; empty for none.
    std::string Summary(edit::EditSession& session, edit::ClothStep step, u32 cloth);
    /// Cloth @p cloth's counts, taken once per document change.
    const edit::ClothCounts& CountsOf(edit::EditSession& session, u32 cloth);

    UiContext& ctx_;
    PhysicsOverlay& overlay_;
    PhysicsRibbon& ribbon_;
    PhysicsInspector& inspector_;
    /// The frame the panel last drew, and whose tab: Cloth opened anew opens
    /// its step (`StepOnEntry`).
    int drawnFrame_ = -1;
    u64 drawnSession_ = 0;
    u32 current_ = 0;
    /// The row whose Rename is open, its name as typed, and whether the field
    /// has had the keyboard yet.
    u32 renaming_ = 0;
    std::string renameText_;
    bool renameFocused_ = false;
    u64 countsSession_ = 0;
    u32 countsGeneration_ = ~0u;
    std::vector<std::pair<u32, edit::ClothCounts>> counts_;
    /// *Particles* as dragged, -1 when not held: the form takes it on release,
    /// so the preview's cage is built once, not at every step.
    int particlesDraft_ = -1;
};

} // namespace whiteout::flakes
