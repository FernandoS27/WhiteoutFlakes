#pragma once

// ============================================================================
// The Workshop's Extents tool (edit/extents_tool.h), drawn in the Workshop
// panel: which boxes and spheres the viewport draws, how the tab measures
// (what counts, what is left out, how wide it errs), the model's box, and each
// animation's with how far it sits from a fresh measure. A row plays its
// animation, so the view shows the model in it with its box around it. The
// measure starts by itself whenever the last one is not of the model and the
// options as they stand; Recompute writes it as one undo step.
// ============================================================================

#include "ui/pick_lists.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct ToolFoot;
struct UiContext;

namespace edit {
class EditSession;
struct ExtentOptions;
struct ModelExtents;
} // namespace edit

class ExtentsEditor {
public:
    explicit ExtentsEditor(UiContext& ctx);

    void Build(edit::EditSession& session, ToolFoot& foot);

private:
    /// Whether an option changed, which makes the last measure another one's.
    bool BuildOptions(const edit::EditSession& session, edit::ExtentOptions& options);
    void BuildModel(const edit::EditSession& session, const edit::ModelExtents* measured);
    bool BuildAnimations(const edit::EditSession& session, edit::ExtentOptions& options,
                         const edit::ModelExtents* measured);
    void StartMeasure(const edit::EditSession& session, const edit::ExtentOptions& options);

    UiContext& ctx_;
    ui::TickList ignoredTicks_;
    ui::TickList countedTicks_;
    /// One measure at a time across every document: its result lands in the
    /// one whose session it was made from, if that is still the one up.
    bool running_ = false;
    /// The animation last seen playing, which the list has brought into view.
    u32 followed_ = ~0u;
};

} // namespace whiteout::flakes
