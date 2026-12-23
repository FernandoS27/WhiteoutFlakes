#pragma once

// ============================================================================
// The Workshop's Reduce Bones tool (BONE_REDUCTION_RESEARCH.md §7.3), drawn in
// the Workshop panel: the quality, a bone count to stop at, and what the last
// finding found. A finding starts by itself whenever the last one is not for
// the model and the options as they stand; Apply takes those bones out as one
// undo step.
// ============================================================================

#include "ui/node_rows.h"
#include "ui/workspaces/workshop/tool_run.h"
#include "whiteout/flakes/types.h"

namespace whiteout::models::wem::skinning {
struct BoneReducePlan;
}

namespace whiteout::flakes {

struct ToolFoot;
struct UiContext;

namespace edit {
class EditSession;
}

class BoneReduceEditor {
public:
    explicit BoneReduceEditor(UiContext& ctx);

    void Build(edit::EditSession& session, ToolFoot& foot);

private:
    void StartRun(edit::EditSession& session);

    /// The bones that go, by name: a click selects one.
    void BuildDropped(edit::EditSession& session, const ::whiteout::models::wem::skinning::BoneReducePlan& plan);

    UiContext& ctx_;
    ui::NodeRows nodeRows_;
    /// What it finds lands in the document whose session it was made from, if
    /// that is still the one up.
    ToolRun run_;
};

} // namespace whiteout::flakes
