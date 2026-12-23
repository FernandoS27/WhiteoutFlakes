#pragma once

// ============================================================================
// A geometry edit of the element levels (EDIT_MODE_MODELLING_DESIGN.md §7.1),
// and the open gesture a tool's preview is (§5.4).
//
// Snapshots, not inverses: each entry holds the touched meshes as they were
// and as they became, shared with the entries beside it where the journal's
// shape allows (the session decides that). Small, so the test targets that
// compile edit_step.cpp stay light; the command layer is element_edits.cpp.
// It includes element_selection.h for the levels and their selections, never
// edit_session.h (plan C44).
// ============================================================================

#include "edit/element_selection.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/modelling/plan.h>
#include <whiteout/models/wem/geometry/symmetry_form.h>

#include <memory>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class EditSession;

/// What Symmetrize makes a mesh of, and Live Symmetry (edit/live_symmetry.h)
/// keeps it: mirrored in planes, or turned round a line.
using SymmetrySetting = wem::geom::SymmetrySetting;

/// A mesh's setting before and after an entry, null where it had none.
struct SymmetryChange {
    u32 mesh = wem::kInvalidIndex;
    std::shared_ptr<const SymmetrySetting> before;
    std::shared_ptr<const SymmetrySetting> after;
};

/// One or more meshes' geometry, as one entry. A change whose `before` is null
/// ADDS a mesh (§3.16): it is always the model's last, so no other index moves,
/// and its undo removes it again.
struct MeshGeometryEdit {
    struct Change {
        u32 mesh = wem::kInvalidIndex;
        std::shared_ptr<const wem::Mesh> before; ///< As the document had it.
        std::shared_ptr<const wem::Mesh> after;
        /// A first edit's `before` prepared, as the gesture wrote it at its
        /// start: what an unchanged first edit is compared with at the commit,
        /// which then need not prepare the mesh again
        /// (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.6). Never journalled.
        std::shared_ptr<const wem::Mesh> prepared;
    };
    std::vector<Change> changes;           ///< One per mesh the gesture touched, ascending.
    MeshLevel level = MeshLevel::Vertex;   ///< Mesh for the Mesh level's commands.
    ElementSelections selectionBefore;     ///< The levels' (§4.3); empty at the Mesh level.
    ElementSelections selectionAfter;
    bool renumbers = true;                 ///< False for moves and row-only tools (§7.2).
    /// The model's soft bodies before and after, where the entry moved a place
    /// of theirs to another face (`FollowSoftPlaces`); empty where it moved none.
    std::vector<wem::SoftBody> softBefore;
    std::vector<wem::SoftBody> softAfter;
    bool movesSoft = false;
    /// The `Section` channels an added mesh took from the mesh it came from,
    /// with the sub-tracks that key them (X17): appended with it, and erased by
    /// its undo.
    struct AddedChannel {
        wem::AnimChannel channel;
        struct Track {
            u32 clip = 0;
            u32 container = 0;
            wem::SubTrack track;
        };
        std::vector<Track> tracks;
    };
    std::vector<AddedChannel> addedChannels;
    /// Live Symmetry turned on, turned off or moved with the entry. One that
    /// changes nothing else still journals.
    std::vector<SymmetryChange> symmetry;
    /// Whether a mesh with Live Symmetry on is made symmetric again as the
    /// entry is committed. False for another workspace's edit.
    bool mirrors = true;

    bool empty() const {
        return changes.empty() && symmetry.empty();
    }
};

void Undo(wem::Document& document, const MeshGeometryEdit& edit, u32 model);
void Redo(wem::Document& document, const MeshGeometryEdit& edit, u32 model);

/// A soft body's place is a face's number, and @p edit handed the numbers of
/// the meshes it renumbered out again: each place on one of them is put on the
/// face nearest where it stood, in the document and in the entry, whose undo
/// puts it back. The session calls it on every geometry entry it commits.
void FollowSoftPlaces(wem::Document& document, u32 model, MeshGeometryEdit& edit);

/// @p before as it would be with nothing done to it: a first edit's `before`
/// is the file's unwelded mesh, which a welded one never equals, so it is
/// prepared for modelling here, and a modelled mesh is itself. What a commit
/// compares with to drop an edit that changed nothing.
wem::Mesh UntouchedMesh(const wem::Mesh& before);

/// The meshes @p edit reshapes, ascending.
std::vector<u32> MeshesOf(const MeshGeometryEdit& edit);

/// Where a mesh's selection stands, by its vertices' places: what a selection
/// is carried by through a renumbering whose plan does not choose it (cause 11).
struct SelectionPlaces {
    std::vector<Vector3f> vertices;
    std::vector<std::pair<Vector3f, Vector3f>> edges;
    std::vector<std::pair<Vector3f, Vector3f>> borders;
    std::vector<std::vector<Vector3f>> polygons;
};
/// @p selection's places in @p mesh; nothing without connectivity.
SelectionPlaces PlacesOf(const ElementSelection& selection, const wem::Mesh& mesh);
/// @p selection found again in @p mesh by @p places: a vertex as every vertex
/// at its place, an edge as the edge between its ends' places (a border still
/// one), a polygon as the face over all its corners' places. What has no such
/// element there -- a split face, an edge a weld took -- is dropped.
void SelectAt(ElementSelection& selection, const SelectionPlaces& places, wem::Mesh& mesh);

/// Which command opened a gesture: what a second press of it re-plans.
enum class LiveTool : u8 {
    Move,
    ToQuads,
    Extrude,
    ExtrudeBorder,
    Inset,
    Hinge,
    Chamfer,
    Connect,
    Cut,
    LoopCut,
    Lattice,
    Poke,
    /// Live Symmetry's plane being placed, and Symmetrize's.
    Symmetry,
    Symmetrize,
    /// Mirror's plane being placed: a picture (`LiveGesture::picture`).
    Mirror,
    /// The shaping tools (shape_tools.h).
    Relax,
    SetFlow,
    Conform,
    Straighten,
    SpaceEvenly,
    Circularize,
    Solidify,
};

/// A tool's preview, open across frames with the mouse up (§5.4), held by the
/// session so that every path that could act under it meets it in one place.
/// A move is one too, with no plan: its frames are live writes.
struct LiveGesture {
    bool mapWalls = false;
    LiveTool tool = LiveTool::Move;
    /// `before` of each touched mesh, ascending: the Cancel target and the
    /// journal's, unwelded when this is the mesh's first edit.
    std::vector<MeshGeometryEdit::Change> captured;
    /// Parallel to `captured`: each mesh's plan, whose `FinishTool` Apply runs.
    /// A move's is empty but for the faces around what moved, whose rows its
    /// finish materialises.
    std::vector<wem::geom::ModelPlan> plans;
    /// The plans were finished at the start: a tool with no amount (To Quads)
    /// shows its final mesh, since a plan's lazily deleted faces would part
    /// the face set's slots from the topology's ids every map reads through.
    /// Apply then journals what is there.
    bool finished = false;
    MeshLevel level = MeshLevel::Vertex;
    ElementSelections selectionBefore;
    f32 amount = 0.0f;
    /// What `FinishTool` hardens at (§3.12), from the Shading section.
    f32 creaseAngle = 1.047197551f;
    /// §7.2: whether Apply renumbers the touched meshes' elements.
    bool renumbers = true;
    /// Whether a renumbering plan's output selection is the level's afterwards
    /// (§4.3). A plan that renumbers nothing (a move's) keeps the selection.
    bool planSelects = true;
    /// Parallel to `captured` when the tool asks for it: where each mesh's
    /// selection stood before its plan renumbered it. Apply finds it there
    /// again (`SelectAt`) instead of selecting the plan's output.
    std::vector<SelectionPlaces> places;
    /// What Apply sets Live Symmetry to: the entry's `symmetry`.
    std::vector<SymmetryChange> symmetry;
    /// Only shows what an edit would make, in meshes it does not make itself:
    /// ended any way, it is taken back, and the tool's Apply runs the edit.
    bool picture = false;
};

/// The angle @p gesture finishes at: its `creaseAngle`, or 0 for an edge chamfer
/// asked to be hard. What its preview shows the hard edges by, too.
f32 FinishAngle(const EditSession& session, const LiveGesture& gesture);

/// What the last `ApplyLive` came to, in `EditSession::State`: what its finish
/// refused -- a Chamfer at 0 changes nothing (Q3) -- and whether it journalled.
struct LiveApplied {
    wem::geom::ModelRefusal refused = wem::geom::ModelRefusal::None;
    bool journalled = false;
};

} // namespace whiteout::flakes::edit
