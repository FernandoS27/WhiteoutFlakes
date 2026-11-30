#pragma once

// The Physics workspace's ribbon groups (EDIT_MODE_PHYSICS_REDESIGN.md §10),
// each mode's own (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §12): Mode, then Rig's
// Tool, Cloth's Cloth and Choose, or Test's Run and World, before the shared
// Transform; after it Rig's Selection and Tune, Cloth's Colliders, Test's
// Selection, or Simulate's Switch, World and Bake. Each button runs what its
// key runs, its tooltip names the key or says why it cannot run, and each ▾ is
// the wheel's ring of that name.

#include "imgui_ribbon.h"
#include "whiteout/flakes/types.h"

#include <span>

namespace whiteout::flakes {

struct UiContext;
class PhysicsClothPanel;
class PhysicsListWindow;
class PhysicsOverlay;
class PhysicsRigPanel;
class PhysicsWheel;

namespace edit {
class EditSession;
enum class PhysicsSubmenu : u8; // physics_wheel_commands.h
enum class RagdollCommand : u8; // physics_ragdoll.h
enum class SetupKind : u8;      // physics_create.h
} // namespace edit
namespace shots {
struct PhysicsShots;
}

class PhysicsRibbon {
public:
    PhysicsRibbon(UiContext& ctx, PhysicsOverlay& overlay, PhysicsListWindow& list);
    /// The wheel whose rings the ▾ menus draw. Set once both exist.
    void SetMenus(PhysicsWheel& wheel) {
        wheel_ = &wheel;
    }
    /// Rig's panel, whose tools the Tool group lights. Set once both exist.
    void SetRig(PhysicsRigPanel& rig) {
        rig_ = &rig;
    }
    /// Cloth's panel, whose steps Cloth's groups open.
    void SetCloth(PhysicsClothPanel& cloth) {
        cloth_ = &cloth;
    }

    /// Mode, and Rig's Tool or another mode's Selection, before the shared
    /// Transform.
    void BuildLeading();
    /// The mode's groups after it.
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
    /// *Fit ▸ To the bone's vertices* (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.3).
    void FitToBones();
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
    /// The wind's and the blast's settings, World ▾'s and the Test panel's.
    void BuildWorldFields(edit::EditSession& session);
    /// Tune ▸ Setups ▾ opened next frame: the wheel's *Setups…*.
    void OpenSetupsMenu() {
        openSetups_ = true;
    }

private:
    /// Its shot scenarios (harness/shots/shots_physics.cpp).
    friend struct shots::PhysicsShots;

    /// Rig, Cloth, Test, Simulate, each with its count of Problems.
    void BuildMode();
    /// Simulate's Switch and World, at the playhead (§5.3, §4.7).
    void BuildSwitch();
    void BuildWorld();
    /// Bake, Bake all set up and Unbake (§8.1).
    void BuildBake();
    void BuildSelection();
    /// Rig's four tools, each a toggle with its ring as ▾
    /// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.1).
    void BuildTool();
    void BuildTune();
    /// Test's Run: Play, Reset, the speeds and the floor; and its World: the
    /// wind and a blast (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §7.1).
    void BuildRun();
    void BuildTestWorld();
    /// Test ▸ World ▾ (R§25.4): the ring's switches, then the wind's and the
    /// blast's settings.
    void WorldMenu(const ui::PopupAnchor& anchor);
    /// Cloth's Cloth, Hang's brushes among its glyphs, and Choose
    /// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6.1), before the gizmo; Colliders
    /// after it.
    void BuildCloth();
    void BuildColliders();
    /// The popup @p popup under @p anchor: @p submenu's rows, or only the list
    /// under its sectors.
    void Menu(const char* popup, const ui::PopupAnchor& anchor, edit::PhysicsSubmenu submenu, bool rowsOnly = false);

    UiContext& ctx_;
    PhysicsOverlay& overlay_;
    PhysicsListWindow& list_;
    PhysicsWheel* wheel_ = nullptr;
    PhysicsRigPanel* rig_ = nullptr;
    PhysicsClothPanel* cloth_ = nullptr;
    /// Test ▸ World ▾ held open by a shot, wherever the Test group draws it.
    bool holdWorld_ = false;
    bool openSetups_ = false;
};

} // namespace whiteout::flakes
