#pragma once

// The Physics workspace's ribbon groups (EDIT_MODE_PHYSICS_REDESIGN.md §10):
// Selection and Create before the ribbon's compact Transform, Tune, Test and
// Cloth ▾ after it. Each button runs what its key runs, its tooltip names the
// key or says why it cannot run, and each ▾ is the wheel's ring of that name.

#include "edit/physics_create.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_wheel_commands.h"
#include "imgui_ribbon.h"
#include "whiteout/flakes/types.h"

#include <span>

namespace whiteout::flakes {

struct UiContext;
class PhysicsListWindow;
class PhysicsOverlay;
class PhysicsWheel;

class PhysicsRibbon {
public:
    PhysicsRibbon(UiContext& ctx, PhysicsOverlay& overlay, PhysicsListWindow& list);
    /// The wheel whose rings the ▾ menus draw. Set once both exist.
    void SetMenus(PhysicsWheel& wheel) {
        wheel_ = &wheel;
    }

    /// Selection and Create, before the shared Transform.
    void BuildLeading();
    /// Tune, Test and Cloth ▾, after it.
    void BuildTrailing();

    // The verbs, for the buttons and the keys alike.
    void AddBodies();
    /// Shift+B (R§8.5).
    void Ragdoll();
    /// R§8.5's commands, over "the ragdoll" the Ragdoll tab chose.
    void RunRagdoll(edit::RagdollCommand command);
    void AddColliders();
    /// *Join the N selected*, in the last joint kind (R§7.4).
    void Connect();
    /// Create ▸ Cloth's *Choose faces* on, or off (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §4.2).
    void ChooseFaces();
    /// The chosen faces made a cloth, or given to the cloth *Faces…* is for.
    void MakeCloth();
    /// Why `MakeCloth` cannot run now, as a catalog key; null when it can.
    const char* CanMakeCloth();
    /// The picked cloth made again with its recipe (§6.2), and deleted.
    void RemakeCloth();
    void DeleteCloth();
    /// *Faces…*: the picked cloth's faces chosen, to be changed and applied.
    void ClothFaces();
    /// @p kind over the picked bones, as the Create tab's form says (R§7.6).
    void Setup(edit::SetupKind kind);
    void RigFromStage();
    void Fit();
    // R§13's tuning tools, over the picked bodies; Balance and Clear overlaps
    // over the chosen ragdoll's when none are picked.
    /// Grow, or Shrink, by a tenth.
    void Scale(bool grow);
    void FitToMeshSelection();
    void FitToBoneLength();
    void Balance();
    void ClearOverlaps();
    /// *Range ▸ From animation*: @p clips, every clip when empty.
    void LimitsFromAnimation(std::span<const u32> clips, f32 margin);
    void Mirror();
    void Delete();
    /// The left button as the pin brush, the free brush, or back to picking.
    void ToggleBrush(bool pin);
    void TogglePreview();
    void ResetPreview();
    /// Test ▸ World ▾ held open for a shot, wherever the Test group draws it.
    void HoldWorldOpenForShot() {
        holdWorld_ = true;
    }

private:
    /// Set up | Simulate (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §3.1).
    void BuildMode();
    /// Simulate's Switch and World, at the playhead (§5.3, §4.7).
    void BuildSwitch();
    void BuildWorld();
    /// Bake, Bake all set up and Unbake (§8.1).
    void BuildBake();
    void BuildSelection();
    void BuildCreate();
    void BuildTune();
    void BuildTest();
    /// Test ▸ World ▾ (R§25.4): the ring's switches, then the wind's and the
    /// blast's settings.
    void WorldMenu(const ui::PopupAnchor& anchor);
    void BuildCloth();
    /// The popup @p popup under @p anchor: @p submenu's rows, or only the list
    /// under its sectors.
    void Menu(const char* popup, const ui::PopupAnchor& anchor, edit::PhysicsSubmenu submenu, bool rowsOnly = false);

    UiContext& ctx_;
    PhysicsOverlay& overlay_;
    PhysicsListWindow& list_;
    PhysicsWheel* wheel_ = nullptr;
    bool holdWorld_ = false;
};

} // namespace whiteout::flakes
