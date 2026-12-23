#pragma once

// ============================================================================
// The Workshop's Reduce Keys tool (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.1),
// drawn in the Workshop panel: the tolerance and how to search, what to
// reduce, and the last run's numbers per animation and per bone. A run starts
// by itself whenever the last one is not for the model and the options as they
// stand; the viewport shows its result, with each bone tinted by the share of
// the tolerance it used and the vertices past half of it marked, until Apply
// writes it as one undo step.
// ============================================================================

#include "ui/node_rows.h"
#include "ui/pick_lists.h"
#include "ui/workspaces/workshop/tool_run.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <vector>

namespace whiteout::flakes {

struct ToolFoot;
struct UiContext;

namespace edit {
class EditSession;
}

class KeyReduceEditor {
public:
    explicit KeyReduceEditor(UiContext& ctx);

    void Build(edit::EditSession& session, ToolFoot& foot);

private:
    void BuildOptions(edit::EditSession& session);
    void BuildResult(edit::EditSession& session, ToolFoot& foot);
    /// In the foot: how many keys go, and which of the two the view shows.
    void BuildShown(bool current);
    void StartRun(edit::EditSession& session);
    void MarkVertices(edit::EditSession& session);

    UiContext& ctx_;
    /// Its result lands in the document whose session it was made from, if
    /// that is still the one up.
    ToolRun run_;
    ui::NodeRows nodeRows_;
    ui::AnimationChecklist clipList_;
    /// A setting is held: the run waits for it to be let go.
    bool held_ = false;
    /// What the vertex marks were last written for: the actor and the run.
    u64 markedKey_ = ~0ull;
};

/// The focus actor's vertices that @p errors (per mesh, per vertex) put past
/// @p half marked, once for each actor and @p run; @p marked holds what was
/// last written, ~0 when a write did not land. Reduce Keys' and Fit Curves'.
void MarkVertexErrors(UiContext& ctx, const edit::EditSession& session,
                      const std::vector<std::vector<f32>>& errors, f32 half, u64 run, u64& marked);

} // namespace whiteout::flakes
