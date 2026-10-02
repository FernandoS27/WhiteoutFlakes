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

struct UiContext;

namespace edit {
class EditSession;
}

class SceneRescaleEditor {
public:
    explicit SceneRescaleEditor(UiContext& ctx);

    void Build(edit::EditSession& session);

private:
    UiContext& ctx_;
};

} // namespace whiteout::flakes
