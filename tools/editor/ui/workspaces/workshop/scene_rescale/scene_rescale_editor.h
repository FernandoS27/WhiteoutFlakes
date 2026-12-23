#pragma once

// ============================================================================
// The Workshop's Scene Rescaler (edit/scene_edits.h), drawn in the Workshop
// panel: the model's size, the factor as a number or as the height it makes,
// and the press that restates every length of the model by it — its meshes,
// nodes, keys and its particle, ribbon and PopcornFX emitters — as one undo
// step. Preview shows the result on a copy first.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct ToolFoot;
struct UiContext;

namespace edit {
class EditSession;
}

class SceneRescaleEditor {
public:
    explicit SceneRescaleEditor(UiContext& ctx);

    void Build(edit::EditSession& session, ToolFoot& foot);

private:
    UiContext& ctx_;
    /// A factor or a height being typed: the factor takes it when the field is
    /// left, so the preview is rebuilt once per value rather than per key.
    f32 typedFactor_ = 1.0f;
    f32 typedHeight_ = 0.0f;
    bool typingFactor_ = false;
    bool typingHeight_ = false;
};

} // namespace whiteout::flakes
