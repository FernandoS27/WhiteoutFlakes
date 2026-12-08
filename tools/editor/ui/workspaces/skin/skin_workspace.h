#pragma once

// The Skin workspace to the shell (EDIT_MODE_SKIN_DESIGN.md,
// EDIT_MODE_SKIN_UX_DESIGN.md): its panel and the pose strip under the view,
// its ribbon groups, its view and wheel, and its keys.

#include "ui/workspaces/skin/bone_picker.h"
#include "ui/workspaces/skin/pose_strip.h"
#include "ui/workspaces/skin/skin_overlay.h"
#include "ui/workspaces/skin/skin_panel.h"
#include "ui/workspaces/skin/skin_wheel.h"
#include "ui/workspaces/workspace_ui.h"

#include <cstring>
#include <vector>

namespace whiteout::flakes {

class NodeOverlay;
namespace ui {
struct PopupAnchor;
}
namespace shots {
struct SkinShots;
}

class SkinWorkspace final : public WorkspaceUi {
public:
    /// Its view picks on the posed rig the node overlay draws (a service).
    SkinWorkspace(UiContext& ctx, NodeOverlay& nodeOverlay);

    bool Keys(const ShortcutFrame& keys) override;
    bool SelectionBounds(ui::WorldBox& box) override;
    /// Tool, Selection, Weights and Generate (skin_ribbon.cpp).
    void Ribbon(UiFrame& frame) override;
    /// The panel, then the pose strip.
    void Panels(UiFrame& frame) override;
    /// The view, then its wheel.
    void View(ViewFrame& frame) override;
    bool WantsMouse() const override;
    /// An envelope preview, before an undo, a redo or a save lands over it.
    void SettleLive() override;
    bool ShowAll() override;

private:
    /// Its shot scenarios (harness/shots/shots_skin.cpp).
    friend struct shots::SkinShots;

    /// Select, Paint, Envelopes, Pose: what a left drag in the view does.
    void BuildSkinToolGroup();
    /// What a click picks and a drag draws, then the commands over points.
    void BuildSkinSelectionGroup();
    /// Rigid, and the weight algebra's own commands (§6.3), as glyphs.
    void BuildSkinWeightsGroup();
    /// Auto as a split button, and what copies weights from somewhere else.
    void BuildSkinGenerateGroup();
    /// Replace ▾'s glyph and its popup: the second bone, from the bone picker.
    void BuildSkinReplace();
    /// Sets ▾'s popup, under @p anchor: the saved selections (§3.7).
    void BuildSkinSets(const ui::PopupAnchor& anchor);
    /// Mirror ▾'s popup: the axis, the direction, the walk, Select Mirror.
    void BuildSkinMirrorMenu();
    /// Transfer ▾'s popup: the source meshes, the reach, Transfer.
    void BuildSkinTransferMenu();
    /// The meshes Transfer reads as Transfer ▾ has them set.
    std::vector<u32> TransferSources(const edit::EditSession& session);
    /// `--ui-shot`'s: a group's popup held open, re-requested every frame,
    /// because a window appearing takes focus and closes popups.
    bool ShotHolds(const char* popupId) const {
        return shotPopup_ && std::strcmp(shotPopup_, popupId) == 0;
    }

    UiContext& ctx_;
    /// The view half (EDIT_MODE_SKIN_DESIGN.md §3, §4): the posed pick, and the
    /// element states and weight view it hands the renderer. Before the parts
    /// that read it.
    SkinOverlay overlay_;
    /// Prints what the overlay derived.
    SkinPanel panel_;
    SkinWheel wheel_;
    PoseStrip strip_;
    /// Whether Rigid per Island drops the "a whole island goes to one bone"
    /// rule. Ribbon state, not the document's: it is how the menu is set, not
    /// how the model is.
    bool skinSplitIslands_ = false;
    /// The name Sets ▾ saves or renames under.
    char skinSetName_[64] = {};
    /// Transfer ▾'s source meshes, per mesh, and what they were chosen for: a
    /// merge renumbers the meshes, and another document has other ones.
    std::vector<u8> transferSources_;
    u32 transferFor_ = ~0u;
    u64 transferSession_ = 0;
    /// Replace ▾'s bone picker (UX §6.4).
    BonePicker bonePicker_;
    const char* shotPopup_ = nullptr;
};

} // namespace whiteout::flakes
