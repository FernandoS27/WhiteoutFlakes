#pragma once

// ============================================================================
// The Workshop's Fracture panel (EDIT_MODE_FRACTURE_DESIGN.md §3.2): top to
// bottom through Meshes, Break, Stays, Start and Simulate, then *Keep the whole
// meshes* and Create. Every setting changes the draft, never the model: a
// field's edit is taken when it is let go, so a slider dragged across makes
// one draft, not one a frame.
// ============================================================================

#include "edit/fracture_settings.h"
#include "whiteout/flakes/types.h"

#include <map>
#include <utility>
#include <vector>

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
    /// The clip the fracture goes off in, when in it, how fast the pieces fly,
    /// and what draws before.
    void BuildWhen(edit::EditSession& session);
    void BuildBreak(edit::EditSession& session);
    /// *Slices*' planes, each with a size of its own, and *Cut the skeleton*
    /// (NEXT §12).
    void BuildPlanes(edit::EditSession& session);
    /// The filling's material and UVs (NEXT §5).
    void BuildFilling(edit::EditSession& session);
    void BuildStays();
    /// How the pieces go: the push and the release (NEXT §4.2).
    void BuildStart(edit::EditSession& session);
    void BuildSimulate();
    /// The model's fractures, to open one (§11.2).
    void BuildOpened(edit::EditSession& session);
    /// Create, or Update and Remove, and the bake (§11). @p keepsWhole: the
    /// whole meshes are kept, by the checkbox or for what draws before the start.
    void BuildCommit(bool keepsWhole);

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
    /// The model's own bodies on the targets' bones, counted once a document
    /// generation and set of targets (`BodiesOnTargets` walks every skin).
    u32 ownBodies_ = 0;
    u32 ownBodiesGeneration_ = ~0u;
    u64 ownBodiesSession_ = 0;
    std::vector<edit::FractureTargetRow> ownBodiesTargets_;
    /// *Add several…*: the axis they are spread along, how many, and how far
    /// each strays and leans.
    int spreadAxis_ = 2;
    int spreadCount_ = 3;
    f32 spreadJitter_ = 0.0f;
    f32 spreadTilt_ = 0.0f;
};

} // namespace whiteout::flakes
