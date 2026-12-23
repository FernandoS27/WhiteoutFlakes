#pragma once

// ============================================================================
// The Scope section Reduce Keys and Fit Curves share: which animations, and
// which nodes (edit/tool_scope.h).
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
struct ToolScope;
}
namespace ui {
class AnimationChecklist;
}

/// Its rows, @p clips the animations' list, kept by the tool. @p every says the model's animations cannot be taken apart, with
/// @p everyTip for why; @p nodesTip is the node row's. A change moves the
/// scope's `serial`.
void BuildToolScope(UiContext& ctx, const edit::EditSession& session, edit::ToolScope& scope,
                    ui::AnimationChecklist& clips, bool every, const char* everyTip, const char* nodesTip);

/// Why @p scope holds nothing to work on, as a catalog key, or null when it
/// does; @p clips is how many animations it covers.
const char* EmptyScopeKey(const edit::ToolScope& scope, usize clips);

} // namespace whiteout::flakes
