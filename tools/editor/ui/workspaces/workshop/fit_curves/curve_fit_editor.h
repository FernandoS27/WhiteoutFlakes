#pragma once

// ============================================================================
// The Workshop's Fit Curves tool (SC2_CURVE_LIFT_DESIGN.md §8.1), drawn in the
// Workshop panel: the tolerance and the curves, what to fit, and the last
// run's numbers per animation and per node. A run starts by itself whenever
// the last one is not for the model and the options as they stand; the
// viewport shows its result, bones tinted and vertices marked as Reduce Keys
// marks them, until Apply writes it as one undo step. Bake to linear keys is
// the way back.
// ============================================================================

#include "ui/node_rows.h"
#include "ui/pick_lists.h"
#include "ui/workspaces/workshop/tool_run.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct ToolFoot;
struct UiContext;

namespace edit {
class EditSession;
}

class CurveFitEditor {
public:
    explicit CurveFitEditor(UiContext& ctx);

    void Build(edit::EditSession& session, ToolFoot& foot);

private:
    void BuildOptions(edit::EditSession& session);
    void BuildResult(edit::EditSession& session, ToolFoot& foot);
    /// In the foot: how many keys go, and which of the two the view shows.
    void BuildShown(bool current);
    void StartRun(edit::EditSession& session);

    UiContext& ctx_;
    ToolRun run_;
    ui::NodeRows nodeRows_;
    ui::AnimationChecklist clipList_;
    /// A setting is held: the run waits for it to be let go.
    bool held_ = false;
    u64 markedKey_ = ~0ull;
};

} // namespace whiteout::flakes
