#pragma once

// ============================================================================
// The Workshop's Extents tool (edit/extents_tool.h), drawn in the Workshop
// panel: which boxes the viewport draws, the model's box, and each animation's
// with how far it sits from a fresh measure. A row plays its animation, so the
// view shows the model in it with its box around it. The measure starts by
// itself whenever the last one is not of the model as it stands; Recompute
// writes it as one undo step.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
struct ModelExtents;
} // namespace edit

class ExtentsEditor {
public:
    explicit ExtentsEditor(UiContext& ctx);

    void Build(edit::EditSession& session);

private:
    void BuildShow();
    void BuildModel(const edit::EditSession& session, const edit::ModelExtents* measured);
    void BuildAnimations(const edit::EditSession& session, const edit::ModelExtents* measured);
    void StartMeasure(const edit::EditSession& session);

    UiContext& ctx_;
    /// One measure at a time across every document: its result lands in the
    /// one whose session it was made from, if that is still the one up.
    bool running_ = false;
};

} // namespace whiteout::flakes
