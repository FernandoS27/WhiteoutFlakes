#pragma once

// ============================================================================
// The Workshop's Reduce Bones tool (BONE_REDUCTION_RESEARCH.md §7.3), drawn in
// the Workshop panel: the quality, a bone count to stop at, and what the last
// finding found. A finding starts by itself whenever the last one is not for
// the model and the options as they stand; Apply takes those bones out as one
// undo step.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class BoneReduceEditor {
public:
    explicit BoneReduceEditor(UiContext& ctx);

    void Build(edit::EditSession& session);

private:
    void StartRun(edit::EditSession& session);

    UiContext& ctx_;
    /// One finding at a time across every document: it lands in the one whose
    /// session it was made from, if that is still the one up.
    bool running_ = false;
};

} // namespace whiteout::flakes
