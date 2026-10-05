#pragma once

// ============================================================================
// The Workshop's Fracture panel (EDIT_MODE_FRACTURE_DESIGN.md §3.2): top to
// bottom through Meshes, Break, Stays, Blast and Simulate, then *Keep the whole
// meshes* and Create. Every setting changes the draft, never the model: a
// field's edit is taken when it is let go, so a slider dragged across makes
// one draft, not one a frame.
// ============================================================================

#include "edit/fracture_settings.h"
#include "whiteout/flakes/types.h"

#include <map>
#include <utility>

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class FractureEditor {
public:
    explicit FractureEditor(UiContext& ctx);

    void Build(edit::EditSession& session);

private:
    void BuildMeshes(edit::EditSession& session);
    void BuildBreak(edit::EditSession& session);
    void BuildStays();
    void BuildBlast(edit::EditSession& session);
    void BuildSimulate();
    /// The model's fractures, to open one (§11.2).
    void BuildOpened(edit::EditSession& session);
    /// Create, or Update and Remove, and the bake (§11).
    void BuildCommit();

    UiContext& ctx_;
    /// The settings as the fields have them; given to the draft once no field
    /// is held.
    edit::FractureSettings editing_;
    bool dirty_ = false;
    /// Each target mesh's triangles and open share, counted once a document
    /// generation (`CountMeshes` walks the welded surface).
    std::map<u32, std::pair<u32, f32>> counts_;
    u32 countedGeneration_ = ~0u;
    u64 countedSession_ = 0;
};

} // namespace whiteout::flakes
