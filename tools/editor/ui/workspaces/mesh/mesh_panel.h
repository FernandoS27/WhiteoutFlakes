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

#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

class CurveEditor;
class ElementOverlay;
class MeshOverlay;
struct UiContext;

namespace edit {
class EditSession;
struct ElementTools;
}

namespace shots {
struct MeshShots;
}

class MeshPanel {
public:
    MeshPanel(UiContext& ctx, MeshOverlay& overlay, ElementOverlay& elements, CurveEditor& curveEditor);

    void Build();

    /// The ribbon's Merge: the popup when the merge would lose something the
    /// absorbed meshes carry (§7.3), the merge at once when it would not.
    void RequestMerge();
    /// Why Merge is refused for the selection now; asked by the ribbon's
    /// button. Worked out once per selection change or commit, not per frame.
    const edit::MergeCheck& CheckMerge();
    /// Del and the ribbon's Delete: the question first, always (§7.5). Nothing
    /// else in this workspace takes geometry away, so nothing else has asked.
    void RequestDelete();

private:
    /// Its shot scenarios (harness/shots/shots_mesh.cpp), which open its
    /// questions, its Create tab and its LODs section with no pointer.
    friend struct shots::MeshShots;

    /// The two tabs, the Nodes inspector's shape (§5.5): what is there, and
    /// what to make. Overview is the list and the form the panel always was;
    /// Create builds a primitive.
    void BuildOverviewTab(edit::EditSession& session);
    void BuildCreateTab(edit::EditSession& session);
    void BuildList(edit::EditSession& session);
    void BuildForm(edit::EditSession& session);
    void BuildMeshSection(edit::EditSession& session);
    void BuildMaterialSection(edit::EditSession& session);
    void BuildColourSection(edit::EditSession& session);
    void BuildFlagsSection(edit::EditSession& session);
    void BuildAnimationSection(edit::EditSession& session);
    /// Statistics of @p meshes (§5.5), under C54's profile rule.
    void BuildStatistics(edit::EditSession& session, const std::vector<u32>& meshes);
    /// The Topology section (§5.5, MV3): To Quads and To Polygons with their
    /// counts lines, Retriangulate and, at the Polygon level, Triangulate.
    void BuildTopologySection(edit::EditSession& session);
    /// Which side is edited while Live Symmetry is on, and its two buttons.
    void BuildSymmetryLine(edit::EditSession& session);
    /// Retopologize's fields, Run and the last run's line; @p joining greys
    /// the button while a To Quads preview is open.
    void BuildRetopology(edit::ElementTools& tools, bool joining);
    void BuildLodSection(edit::EditSession& session);
    /// At an element level the form gives way to the level's sections
    /// (EDIT_MODE_MODELLING_DESIGN.md §5.5): Tool, Topology at the Polygon
    /// level, Shading and Statistics, each filled by its phase.
    void BuildLevelForm(edit::EditSession& session);
    /// The Soft Selection section (§5.8, mesh_soft_section.cpp).
    void BuildSoftSection(edit::EditSession& session);
    /// Snapping and Pivot (§5.10, mesh_transform_section.cpp).
    void BuildSnapSection(edit::EditSession& session);
    void BuildPivotSection(edit::EditSession& session);
    /// The Tool section while nothing runs (mesh_tools.cpp): the level's tools
    /// by what they are for (`edit::ToolSections`), then the inspector, closed
    /// until it is asked for.
    void BuildToolSections(edit::EditSession& session);
    void BuildInspector(edit::EditSession& session);
    void BuildMergePopup(edit::EditSession& session);
    void BuildDeletePopup(edit::EditSession& session);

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
    ElementOverlay& elements_;
    CurveEditor& curveEditor_;

    bool gestureOpen_ = false;
    bool gestureTint_ = false;
    const edit::EditSession* gestureSession_ = nullptr;
    std::vector<edit::MeshPropsEdit::Change> gestureBefore_;

    /// A Profiles box's click, committed once the whole form is drawn: left out
    /// of the drawn profile a mesh leaves the selection, and the sections under
    /// the box still read it this frame.
    struct MaskRequest {
        u32 bits = 0;
        bool on = false;
    };
    std::optional<MaskRequest> maskRequest_;

    /// Soft selection was on when the section was last drawn: it opens itself
    /// when it is turned on, and stays as the user leaves it after. Snapping
    /// the same, and Pivot once it is off its default.
    bool softOpened_ = false;
    bool snapOpened_ = false;
    bool pivotOpened_ = false;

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
    bool deleteRequested_ = false;
    std::vector<edit::MergeDifference> differences_;

    // What the Material section's row for each profile reads
    // (`edit::SlotsShownIn`), kept while the selection and the buffer hold.
    std::vector<std::pair<::whiteout::models::wem::ProfileId, std::vector<u32>>> shown_;
    std::vector<u32> shownFor_;
    u32 shownGeneration_ = ~0u;
    const edit::EditSession* shownSession_ = nullptr;

    // Statistics' written vertex count, which runs the export's own path.
    std::vector<u32> statsFor_;
    u32 statsRevision_ = ~0u;
    u32 writtenVertices_ = 0;

    // The LODs section (EDIT_MODE_MODELLING_DESIGN.md §5.5): a ratio drag's
    // setting as it started, journalled once when it ends; and the triangles
    // each selected mesh is written with at each level, counted on demand by
    // the simplifier and kept while the session's generation, the selection
    // and the setting hold.
    std::optional<::whiteout::models::wem::LodExport> lodBefore_;
    struct LodCount {
        u32 mesh = 0;
        std::array<u32, 4> triangles{};
    };
    std::vector<LodCount> lodCounts_;
    std::vector<u32> lodCountsFor_;
    u32 lodCountsGeneration_ = ~0u;
    const edit::EditSession* lodCountsSession_ = nullptr;
    /// -1 none, 0 Overview, 1 Create: the shot harness picking a tab.
    i8 shotTab_ = -1;
    bool lodsShot_ = false;
    bool lodsScroll_ = false; ///< The shot's: the panel kept scrolled to the section.
    ::whiteout::models::wem::LodExport lodCountsSetting_;
};

} // namespace whiteout::flakes
