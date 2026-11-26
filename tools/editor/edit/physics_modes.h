#pragma once

// ============================================================================
// What a change of the Physics workspace's mode puts down and picks up
// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4, §7.3), device-free: EditService
// reads it for the Test's run, the panel for the tools.
// ============================================================================

#include "edit/physics_mode.h"
#include "edit/physics_select.h"

#include <optional>

namespace whiteout::flakes::edit {

struct ModeChange {
    /// Into or out of Simulate: the Test's run ends, as *Set up | Simulate* did.
    /// Among Rig, Cloth and Test the run is kept, playing or paused.
    bool endRun = false;
    /// Into Simulate: the timeline's clip is resolved and its time taken.
    bool intoSimulate = false;
    /// Leaving Rig: the Create tool is put down.
    bool toolDown = false;
    /// Leaving Cloth: *Choose faces* and the brush are put down.
    bool clothDown = false;
    /// Entering Cloth: the model's one cloth is picked (`ClothPickOnEntry`).
    bool pickCloth = false;
};
ModeChange ModeChangeOf(PhysicsMode from, PhysicsMode to);

/// The model's one cloth, when @p picks hold no cloth and no collider (§4).
std::optional<PhysicsPick> ClothPickOnEntry(const wem::Model& model, const PhysicsSelection& picks);

/// The step Cloth opens on (§6.3): Faces, armed, on a model with no cloth;
/// Feel for @p cloth when it came with the file; else @p last, Feel the
/// first time.
ClothStep StepOnEntry(const wem::Model& model, const wem::Cloth* cloth, std::optional<ClothStep> last);
/// The cloth Faces opens on (W8): the picked one when it was made here, its
/// faces chosen to change; 0, a new cloth's, otherwise.
u32 ClothFacesOnOpen(const wem::Model& model, const PhysicsSelection& picks);

/// Whether a pick of @p kind passes @p filter in @p mode: in Cloth a cloth
/// and a collider pass whatever the filter, the mode being theirs (§6.2);
/// elsewhere `Passes`.
bool PassesIn(PhysicsMode mode, u8 filter, PhysicsPick::Kind kind);

struct PhysicsViewOptions;
/// What Cloth's left button does in Hang, Collide and Feel (§6.4): one thing
/// at a time, so arming one puts the others down -- the pin or free brush,
/// *Fit on click*, *From bodies*; `None` puts every one down.
enum class ClothClick : u8 { None, PinBrush, FreeBrush, FitOnClick, FromBodies };
void ArmClothClick(PhysicsViewOptions& view, ClothClick what);

} // namespace whiteout::flakes::edit
