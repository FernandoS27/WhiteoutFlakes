#pragma once

// ============================================================================
// The Workshop workspace's right-edge panel: the tool, and under it that
// tool's own panel. Anim Transfer: the donor model, what comes over and how,
// and below them the equivalence tree — our node hierarchy with the donor node
// that drives each one, which the user changes row by row; the viewport
// previews the highlighted animation. Track Sets: `TrackSetEditor`. Anim
// Layers: `AnimLayersEditor`. Reduce Keys: `KeyReduceEditor`. Fit Curves:
// `CurveFitEditor`. Scene Rescaler:
// `SceneRescaleEditor`. Scene Merger: `SceneMergeEditor`. Fracture:
// `FractureEditor`. Extents: `ExtentsEditor`. Portrait Maker: `PortraitEditor`.
// ============================================================================

#include "documents/document.h"
#include "documents/workshop_state.h"
#include "edit/node_filter.h"
#include "imgui_ribbon.h"
#include "ui/pick_lists.h"
#include "ui/workspaces/workshop/anim_layers/anim_layers_editor.h"
#include "ui/workspaces/workshop/extents/extents_editor.h"
#include "ui/workspaces/workshop/fit_curves/curve_fit_editor.h"
#include "ui/workspaces/workshop/fracture/fracture_editor.h"
#include "ui/workspaces/workshop/portrait/portrait_editor.h"
#include "ui/workspaces/workshop/pose_stages/pose_stage_editor.h"
#include "ui/workspaces/workshop/reduce_bones/bone_reduce_editor.h"
#include "ui/workspaces/workshop/reduce_keys/key_reduce_editor.h"
#include "ui/workspaces/workshop/scene_merge/scene_merge_editor.h"
#include "ui/workspaces/workshop/scene_rescale/scene_rescale_editor.h"
#include "ui/workspaces/workshop/soft_body/soft_editor.h"
#include "ui/workspaces/workshop/tool_foot.h"
#include "ui/workspaces/workshop/track_sets/track_set_editor.h"
#include "whiteout/flakes/types.h"

#include <span>

namespace whiteout::flakes {

struct UiContext;
class ViewerApp;

namespace edit {
class EditSession;
}

/// One Workshop tool, under the category it is listed in. The panel's picker
/// and the ribbon's Tool menu read the one table, in its order.
struct WorkshopToolInfo {
    WorkshopState::Tool tool;
    const char* category; ///< Its category's name key.
    const char* key;      ///< Its own.
    ui::Icon icon;
    const char* intro;    ///< What it does, for the "?" beside its name.
};
std::span<const WorkshopToolInfo> WorkshopTools();
const WorkshopToolInfo& WorkshopToolOf(WorkshopState::Tool tool);

class WorkshopPanel {
public:
    /// @p soft is the Soft Body view, whose choice of points its panel reads.
    WorkshopPanel(UiContext& ctx, SoftOverlay& soft);

    void Build();

    /// The file dialog, then the donor read: the panel's button and the
    /// ribbon's run the same thing.
    static void PickDonor(ViewerApp& app);
    /// The Storage Explorer, armed so the next model double-clicked in it is
    /// the donor rather than a new tab.
    static void PickDonorFromStorage(ViewerApp& app);

    /// Delete in the Workshop: Anim Layers' selected weight keys, or the rows
    /// picked in the tool's own list while that was the last thing clicked.
    /// False when there was nothing to delete.
    bool EraseSelected();
    /// F2: the name of what the tool's list has picked, typed where it stands.
    void BeginRename();
    /// Esc, for what the tool's panel holds in hand.
    void StepBack();

    /// Enter: the tool's main button.
    void PressMain() {
        foot_.PressMain();
    }

    /// Switch the Workshop to @p tool: the panel's picker and the ribbon's menu.
    static void PickTool(ViewerApp& app, WorkshopState::Tool tool);
    /// The tools under their categories' headings, as a menu's items.
    static void BuildToolList(ViewerApp& app);

private:
    /// The tools as icons, a run of them a category, and the picked one's name.
    void BuildPicker(ViewerApp& app, const edit::EditSession& session);
    void BuildTool(edit::EditSession& session, ToolFoot& foot);
    void BuildTransfer(edit::EditSession& session, ToolFoot& foot);
    void BuildDonor(edit::EditSession& session);
    void BuildClips(edit::EditSession& session);
    void BuildOptions(edit::EditSession& session);
    void BuildEquivalence(edit::EditSession& session);
    void BuildRow(edit::EditSession& session, u32 node);
    void BuildDonorCell(edit::EditSession& session, u32 node);
    void BuildDonorPicker(edit::EditSession& session);

    UiContext& ctx_;
    ToolFootBar foot_;
    /// Our rows narrowed by name, ours or the donor's, and by kind: the node
    /// trees' filter (edit/node_filter.h), as Select from List narrows.
    edit::NodeFilter filter_;
    /// This frame's rows under it, and whether the filter just moved, which
    /// opens every branch a match hangs under once.
    std::vector<edit::FilterRow> filtered_;
    bool openMatches_ = false;
    char pickFilter_[64] = {};
    /// Every node, not only the bones and helpers a transfer drives.
    bool allNodes_ = false;
    /// Only the nodes a transfer drives that no donor node is matched to.
    bool unmatched_ = false;
    /// This frame's nodes with a row, before the filter.
    std::vector<u8> listed_;
    ui::AnimationChecklist clipList_;
    /// The row whose donor the picker is choosing.
    u32 pickFor_ = ~0u;
    TrackSetEditor trackSets_;
    PoseStageEditor stages_;
    AnimLayersEditor layers_;
    KeyReduceEditor reduce_;
    CurveFitEditor fit_;
    BoneReduceEditor bones_;
    SceneRescaleEditor rescale_;
    SceneMergeEditor merge_;
    PortraitEditor portrait_;
    FractureEditor fracture_;
    ExtentsEditor extents_;
    SoftEditor soft_;
};

} // namespace whiteout::flakes
