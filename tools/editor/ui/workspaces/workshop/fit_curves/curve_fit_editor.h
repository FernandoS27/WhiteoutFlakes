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

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class CurveFitEditor {
public:
    explicit CurveFitEditor(UiContext& ctx);

    void Build(edit::EditSession& session);

private:
    void BuildOptions(edit::EditSession& session);
    void BuildScope(edit::EditSession& session);
    void BuildResult(edit::EditSession& session);
    void StartRun(edit::EditSession& session);

    UiContext& ctx_;
    /// One run at a time across every document, as Reduce Keys'.
    bool running_ = false;
    u64 markedKey_ = ~0ull;
};

} // namespace whiteout::flakes
