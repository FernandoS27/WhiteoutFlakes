#pragma once

// ============================================================================
// The Mesh workspace's right-edge panel (EDIT_MODE_MESH_DESIGN.md §5): every
// mesh in a list that IS the selection, and under it the form for every
// selected mesh at once — material, vertex colour, flags, name and level of
// detail — and the merge's popup.
//
// A field whose value agrees across the selection shows it; one that differs
// shows a mixed state, and editing it writes the new value to every selected
// mesh. A drag writes live and is journalled once, when it ends; a checkbox, a
// combo or a name committed on the way out is journalled at once (§6.5).
// ============================================================================

#include "edit/mesh_edits.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes {

class CurveEditor;
class MeshOverlay;
struct UiContext;

namespace edit {
class EditSession;
}

class MeshPanel {
public:
    MeshPanel(UiContext& ctx, MeshOverlay& overlay, CurveEditor& curveEditor);

    void Build();

    /// The ribbon's Merge: the popup when the merge would lose something the
    /// absorbed meshes carry (§7.3), the merge at once when it would not.
    void RequestMerge();
    /// Why Merge is refused for the selection now; asked by the ribbon's
    /// button. Worked out once per selection change or commit, not per frame.
    const edit::MergeCheck& CheckMerge();

    /// The `--ui-shot` harness has no pointer.
    void SelectForShot(const std::vector<u32>& meshes);
    void OpenMergeForShot() {
        mergeRequested_ = true;
    }

private:
    void BuildList(edit::EditSession& session);
    void BuildForm(edit::EditSession& session);
    void BuildMeshSection(edit::EditSession& session);
    void BuildMaterialSection(edit::EditSession& session);
    void BuildColourSection(edit::EditSession& session);
    void BuildFlagsSection(edit::EditSession& session);
    void BuildAnimationSection(edit::EditSession& session);
    void BuildStatistics(edit::EditSession& session);
    void BuildMergePopup(edit::EditSession& session);

    /// One gesture of a live field: capture the selection's fields on the
    /// first change, write every change, journal it once when nothing is
    /// active any more. @p tint: the view follows the write (`LiveTint`).
    template <class Change>
    void WriteLive(edit::EditSession& session, bool tint, Change change);
    template <class Change>
    void WriteNow(edit::EditSession& session, Change change);
    void EndGesture(edit::EditSession& session);

    UiContext& ctx_;
    MeshOverlay& overlay_;
    CurveEditor& curveEditor_;

    bool gestureOpen_ = false;
    bool gestureTint_ = false;
    const edit::EditSession* gestureSession_ = nullptr;
    std::vector<edit::MeshPropsEdit::Change> gestureBefore_;

    u32 anchor_ = ~0u;
    std::string nameBuffer_;
    u32 nameMesh_ = ~0u;
    bool nameRefused_ = false;
    /// The selection the list last scrolled to, so a pick in the view brings
    /// its row into sight once, not every frame.
    std::vector<u32> scrolledFor_;

    // The merge check, worked out again when the selection or the buffer moved.
    edit::MergeCheck merge_;
    std::vector<u32> mergeFor_;
    u32 mergePrimary_ = ~0u;
    u32 mergeRevision_ = ~0u;
    const edit::EditSession* mergeSession_ = nullptr;
    bool mergeRequested_ = false;
    std::vector<edit::MergeDifference> differences_;

    // Statistics' written vertex count, which runs the export's own path.
    std::vector<u32> statsFor_;
    u32 statsRevision_ = ~0u;
    u32 writtenVertices_ = 0;
};

} // namespace whiteout::flakes
