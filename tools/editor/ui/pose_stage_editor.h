#pragma once

// ============================================================================
// The Workshop's Pose Stages tool (pose_stage_edits.h; WEM_ANIMATION_RUNTIME_DESIGN.md
// §7.6): the model's stages in the order they run, and the one picked — its
// kind, the nodes it drives and reads, taken from the selection, and its own
// fields. A stage's weight is keyed in the Curve Editor, under its first driven
// node.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/pose_stage.h>

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

namespace wem = ::whiteout::models::wem;

class PoseStageEditor {
public:
    explicit PoseStageEditor(UiContext& ctx);

    void Build(edit::EditSession& session);

private:
    void BuildList(edit::EditSession& session);
    void BuildStage(edit::EditSession& session, u32 index);
    /// StarCraft II's leg IK and turret (EDIT_MODE_SC2_PROFILE_PLAN.md S7.3).
    void BuildGameStage(edit::EditSession& session, u32 index);
    /// Their test ground and aim point (S7.4-S7.5).
    void BuildPreview(edit::EditSession& session);

    UiContext& ctx_;
    u32 selected_ = 0;
    /// The picked stage while one of its fields is being edited.
    wem::PoseStage draft_;
    u32 draftStage_ = ~0u;
    bool draftEditing_ = false;
    /// *Add IK from rig* fits each new goal to every animation at once
    /// (EDIT_MODE_ANIMATION_NEXT_PLAN.md K3).
    bool fitOnAdd_ = true;
};

} // namespace whiteout::flakes
