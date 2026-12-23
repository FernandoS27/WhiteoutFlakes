#pragma once

// ============================================================================
// The Workshop's Pose Stages tool (pose_stage_edits.h; WEM_ANIMATION_RUNTIME_DESIGN.md
// §7.6): the model's stages in the order they run, and the one picked — its
// kind, the nodes it drives and reads, taken from the selection, and its own
// fields. A stage's weight is keyed in the Curve Editor, under its first driven
// node.
// ============================================================================

#include "edit/index_follower.h"
#include "edit/tool_message.h"
#include "ui/row_names.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/rigging/ik_joints.h>

#include <string>
#include <vector>

namespace whiteout::flakes {

struct ToolFoot;
struct UiContext;

namespace edit {
class EditSession;
}

namespace wem = ::whiteout::models::wem;

class PoseStageEditor {
public:
    explicit PoseStageEditor(UiContext& ctx);

    void Build(edit::EditSession& session, ToolFoot& foot);
    /// Delete, while the list of stages was the last thing clicked: the picked
    /// stage. False when it is not the list's.
    bool Erase(edit::EditSession& session);
    void BeginRename(edit::EditSession& session);

private:
    void Remove(edit::EditSession& session, u32 index);
    /// The node a constraint or an IK stage is set up on, or none.
    static u32 HomeOf(const wem::PoseStage& stage);
    void BuildList(edit::EditSession& session);
    void BuildStage(edit::EditSession& session, u32 index);
    /// StarCraft II's leg IK and turret (EDIT_MODE_SC2_PROFILE_PLAN.md S7.3).
    void BuildGameStage(edit::EditSession& session, u32 index);
    /// Their test ground and aim point (S7.4-S7.5).
    void BuildPreview(edit::EditSession& session);
    /// The limbs 3ds Max held by IK on a StarCraft II or Heroes model,
    /// found, listed and rebuilt (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R6).
    void BuildMaxLimbs(edit::EditSession& session);

    UiContext& ctx_;
    /// The picked stage in the run list; each document keeps its own by id.
    u32 selected_ = 0;
    ui::RowNames names_;
    /// The picked stage while one of its fields is being edited.
    wem::PoseStage draft_;
    u32 draftStage_ = ~0u;
    bool draftEditing_ = false;
    /// *Add IK from rig* fits each new goal to every animation at once
    /// (EDIT_MODE_ANIMATION_NEXT_PLAN.md K3).
    bool fitOnAdd_ = true;
    bool fitCurvesOnRebuild_ = false;
    /// What *Add IK from rig* did.
    edit::ToolMessage said_;
    /// What *Find* found, each ticked or not, for the document it was found in,
    /// its nodes and animations followed as they renumber.
    std::vector<wem::IkJoint> maxLimbs_;
    std::vector<u8> maxTicked_;
    edit::IndexFollower maxFollow_;
    u64 maxFoundAt_ = 0;
    bool maxFound_ = false;
    /// The last rebuild, a line a limb.
    std::vector<std::string> maxReport_;
};

} // namespace whiteout::flakes
