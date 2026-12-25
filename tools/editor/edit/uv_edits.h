#pragma once

// ============================================================================
// The UV workspace's commands (EDIT_MODE_UV_DESIGN.md §5-§8): what its buttons,
// keys, wheel sectors and the Seam tool call, over the element levels' prepared
// views and the session's UV selection.
//
// Every one ends in `CommitUvEdit`, the single chokepoint: the first edit of a
// mesh welds it (`WriteView`, as a modelling edit's does), the `seam` bit is
// re-derived from the marks, the tangents follow when the set is the one a
// normal map reads, and an edit that changed nothing journals nothing -- and
// leaves nothing welded behind it either.
//
// Device-free.
// ============================================================================

#include "edit/derived_value.h"
#include "edit/element_edits.h"
#include "edit/uv_edit.h"
#include "edit/uv_pick.h"
#include "edit/uv_sets.h"

#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>

#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

/// A notice's one button (EDIT_MODE_UV_REDESIGN.md §14.5): the command that
/// answers it, and what it runs on. The elements are the document's, which a UV
/// edit never renumbers.
enum class UvNextKind : u8 {
    None,
    Select,  ///< Selects the edges (Edge level), else the faces' islands.
    Unlock,  ///< Unpins the islands, which re-solves a seam waiting on them.
    Unwrap,  ///< Unwraps the islands, with no Live budget.
    CutRing, ///< Cuts each ring open (RingSeam).
    Pack,    ///< Packs the islands around everything else.
    Prop,    ///< Quick unwrap's Prop, over what Character was asked of.
};
struct UvNext {
    UvNextKind kind = UvNextKind::None;
    struct Part {
        u32 mesh = 0;
        std::vector<u32> edges; ///< Mesh edges.
        std::vector<u32> faces; ///< One or more faces per island named.
    };
    std::vector<Part> parts;

    bool Has() const {
        return kind == UvNextKind::Prop || (kind != UvNextKind::None && !parts.empty());
    }
};

/// Why a UV command did not run, or what it did that wants saying: a catalogue
/// key, the numbers and the name its sentence names ("4 corners", "412 faces
/// against 380", "mesh 'Body'"), and the next step its button offers.
struct UvRefusal {
    const char* key = nullptr;
    u32 count = 0;
    u32 other = 0;
    std::string name;
    UvNext next;

    bool Refused() const {
        return key != nullptr;
    }
};

/// The meshes the workspace works on: offered, with a prepared view.
std::vector<u32> UvMeshes(const ElementScope& scope);

/// The UV selection as the commands and the views read it: empty at the Mesh
/// level, where it waits, so a command there does what it does with nothing
/// selected -- over the picked meshes.
const UvSelections& ActiveUvPicks(const EditSession& session);

/// @p mesh's islands in @p set, as the view has them now. The view's own, so
/// the numbering is the selection's.
wem::geom::uv::UvIslands IslandsOf(const ElementScope& scope, u32 mesh, u32 set);

/// @p mesh's islands and pick target in the active set, as the window and the
/// 3D view read them every frame: cached on the session (`UvCache`, §11.3) by
/// the view's key, the set and the session's generation, so a frame that moved
/// nothing builds nothing. Null for a mesh with no view.
const UvPickTarget* CachedUvTarget(const ElementScope& scope, u32 mesh);
/// Every offered mesh's target, all made before any pointer is taken, since
/// the cache grows as it is asked: what the window and its picks read, never
/// copied (EDIT_MODE_UV_AUDIT.md W2).
std::vector<const UvPickTarget*> CachedUvTargets(const ElementScope& scope);
/// Drops every cached target: a live drag moved corners the key cannot see.
void InvalidateUvTargets(EditSession& session);
/// Drops @p meshes' targets only, and leaves the checks until the release
/// journals the drag: a drag frame rebuilds what it moved and nothing else.
void InvalidateUvTargets(EditSession& session, std::span<const u32> meshes);
/// A drag frame moved @p corners[i] of @p meshes[i]: their targets follow, and
/// one is dropped only where the move cut or joined an island.
void MoveUvTargets(const ElementScope& scope, std::span<const u32> meshes, std::span<const std::vector<u32>> corners);

// ---- The chokepoint -----------------------------------------------------------

/// Captures @p meshes and welds each on its first edit, into @p edit. Nothing
/// written, and the refusal, when a view no longer matches its mesh.
UvRefusal BeginUvEdit(const ElementScope& scope, std::span<const u32> meshes, UvEdit& edit);

/// Finishes @p edit: marks re-derived, tangents followed, touched written,
/// `after` taken, the meshes that did not change restored and dropped, and one
/// journal entry when anything is left. The selection after is the session's
/// as it stands. True when an entry was journalled.
///
/// Touched (EDIT_MODE_UV_REDESIGN.md §4.1) is written here and nowhere else:
/// every island of the result with a face whose corner moved or changed its
/// pin since @p edit began. A seam that only separates two pieces moves no
/// corner, so it touches nothing (§4.5).
bool CommitUvEdit(EditSession& session, UvEdit& edit);
inline bool CommitUvEdit(const ElementScope& scope, UvEdit& edit) {
    return CommitUvEdit(scope.session, edit);
}

/// A cancelled gesture: every mesh of @p edit as it was, on screen too, which
/// its live writes reached.
void GiveBackUvEdit(EditSession& session, const UvEdit& edit);

// ---- Seams (§5) ------------------------------------------------------------------

/// Marks (or clears) the selected UV edges -- at the Face and Island levels the
/// selection's border, and for a clear the seams inside it first, the border
/// only when none is -- mirrored when Mirror is on. With Live on, a mark that
/// slits an island re-solves it in place, and one that only separates two
/// pieces moves nothing; a clear sews what it joins and closes what it slit
/// (EDIT_MODE_UV_REDESIGN.md §4.5). `C`, `Shift+C` and the Cut brush's click.
UvRefusal MarkSelection(const ElementScope& scope, bool mark);
/// Around selection (§7): the border of the faces the selection covers, from
/// any level -- the Face level's `C`.
UvRefusal MarkAroundCmd(const ElementScope& scope);
/// Marks (or clears) @p edges of @p mesh: the Cut brush's drag, loop and path.
UvRefusal MarkEdges(const ElementScope& scope, u32 mesh, std::span<const u32> edges, bool mark);
/// The edge loop through @p edge, as the Seam tool's double-click marks it.
std::vector<u32> LoopOf(const ElementScope& scope, u32 mesh, u32 edge);
/// The path from @p from to @p to round the back of what @p visible faces
/// (§5.2): the Shift+click preview and what it marks. Empty when none.
std::vector<u32> PreviewPath(const ElementScope& scope, u32 mesh, u32 from, u32 to,
                             const Vector3f& visible);
/// What a Shift-click at @p to -- a pick's primary at @p level -- adds in
/// @p mesh, the click's own element with it, spelled as the selection spells
/// them (EDIT_MODE_REFINEMENT_PLAN.md §7.1). Edges take `PreviewPath` from the
/// primary, as `J` does; vertices and faces the shortest way from the nearest
/// selected, a vertex as its corners in the two ends' islands. Empty at the
/// Island level and where nothing joins the two.
std::vector<u32> UvPathTo(const ElementScope& scope, UvLevel level, u32 mesh, u32 to, const Vector3f& visible);
/// Sew (§7.3): clears the selected edges' marks and brings the smaller side of
/// each join to the larger.
UvRefusal Sew(const ElementScope& scope);
/// Seams from the skeleton (§5.3) on every offered skinned mesh.
UvRefusal SeamsFromSkeletonCmd(const ElementScope& scope);
/// Seams from the shape (§5.4) over the selected faces, or every face.
UvRefusal SeamsFromShapeCmd(const ElementScope& scope, f32 detail);
/// Every mark copied to its mirror (§5.1).
UvRefusal MirrorMarksCmd(const ElementScope& scope);

// ---- Unwrap (§6) ----------------------------------------------------------------

/// Unwrap (`U`, EDIT_MODE_UV_AUDIT.md §4.3 U1): at the Face and Island levels
/// the selected faces made new pieces -- the file's own splits inside them
/// cleared (the artist's marks stay), their border marked, their old map gone,
/// solved and landed in free space at the model's density. With a vertex or an
/// edge selection, or none, it is `ReSolve`. A closed piece is given a seam
/// down its hidden side first, and the notice names it; so does a clear of the
/// file's seams.
UvRefusal Unwrap(const ElementScope& scope);
/// Re-solve (`Ctrl+U`, the redesign's Unwrap, R§4.4): at the Face level exactly
/// the selected faces, their border marked in the same step; at the others the
/// islands the selection reaches; with nothing selected every island a mark has
/// not yet cut, and every island with no map -- each solved again where it
/// lies, fitted back over its old map. Lands as §4.3 says.
UvRefusal ReSolve(const ElementScope& scope);
UvRefusal RelaxCmd(const ElementScope& scope, u32 passes);
UvRefusal ProjectCmd(const ElementScope& scope, wem::geom::uv::ProjectShape shape,
                     const wem::geom::uv::ProjectFrame& frame);
/// Project's frame (§6.2): Fit is a PCA of the selection -- the least-variance
/// axis for a plane, the greatest for a cylinder or a sphere's pole -- and X,
/// Y and Z are those axes. View is the camera's (EDIT_MODE_UV_REDESIGN.md §8):
/// the map reads as the view does, upright in the window. The origin is the
/// selection's centroid either way. Box reads Fit's frame for its six axes.
enum class UvProjectAxis : u8 { Fit, X, Y, Z, View };
/// The camera, in document space, for the View axis.
struct UvProjectView {
    Vector3f look{0.0f, 0.0f, -1.0f};
    Vector3f up{0.0f, 1.0f, 0.0f};
};
wem::geom::uv::ProjectFrame ProjectFrameOf(const ElementScope& scope, wem::geom::uv::ProjectShape shape,
                                           UvProjectAxis axis, const UvProjectView& view = {});
/// The same over @p faces, per mesh of @p meshes, rather than the selection:
/// the projector's, which keeps the faces it was opened on.
wem::geom::uv::ProjectFrame ProjectFrameOfFaces(const ElementScope& scope, std::span<const u32> meshes,
                                                std::span<const std::vector<u32>> faces,
                                                wem::geom::uv::ProjectShape shape, UvProjectAxis axis,
                                                const UvProjectView& view = {});
/// The document's front and up, which projections read upright against and a
/// seam the workspace adds hides from (EDIT_MODE_UV_AUDIT.md U7).
Vector3f UvFrontOf(const wem::Document& document);
Vector3f UvUpOf(const wem::Document& document);

/// The file's own marks strictly inside @p faces (sorted) -- both sides among
/// them -- cleared, so the artist's alone cut them (EDIT_MODE_UV_AUDIT.md §4.3
/// U1): what Unwrap and a projection make one piece of. How many it cleared.
u32 ClearFileSeamsInside(wem::Mesh& mesh, std::span<const u32> faces, u32 set);

/// Where a projection of @p faces of @p mesh (document mesh @p m) lands
/// (R§4.3): the density the set had before it, else the image's, and whether
/// either was there to take -- read before the projection replaces any of it.
struct UvLandingDensity {
    f32 density = 0.0f;
    bool reference = false;
};
UvLandingDensity ProjectionDensity(const ElementScope& scope, u32 m, const wem::Mesh& mesh,
                                   std::span<const u32> faces, u32 set);
/// A projection's islands brought to @p density, or with nothing to take one
/// from fitted to the tile...
void ScaleProjection(wem::Mesh& mesh, std::span<const u32> faces, u32 set, const UvLandingDensity& density);
/// ...and laid in the tile's free space: together, but Box's sides each on
/// their own, the strip only when there is no room.
void PlaceProjection(const ElementScope& scope, u32 m, wem::Mesh& mesh, std::span<const u32> faces, u32 set,
                     wem::geom::uv::ProjectShape shape, const UvLandingDensity& density);

/// A stack the selection holds whole (EDIT_MODE_UV_AUDIT.md S2): a selected
/// face of its lead island and, per other island, that face's twin there --
/// faces, since the islands renumber under a command and faces do not.
struct UvHeldStack {
    u32 mesh = 0;
    u32 lead = 0;
    std::vector<u32> others;
};
/// Every stack of @p meshes each of whose islands the selection reaches, read
/// on the views.
std::vector<UvHeldStack> UvHeldStacks(const ElementScope& scope, std::span<const u32> meshes);
/// Each held stack laid back together on @p model: every other twin on the
/// lead, through the mirror first (`uv::Stack`). A twin a command made another
/// shape is left, split, as `Stack` refuses it.
void UvRestack(wem::Model& model, std::span<const UvHeldStack> held, u32 set);
/// Seams by angle (EDIT_MODE_UV_REDESIGN.md §7): every edge whose faces meet at
/// more than @p degrees, over the selected faces or the whole mesh. Adds, never
/// clears.
UvRefusal SeamsByAngleCmd(const ElementScope& scope, f32 degrees);
/// The edges it would mark, per offered mesh in the views' numbering, with
/// nothing written: what the view shows while the angle is dragged. False, and
/// nothing, on a model too large to look through every frame.
bool PreviewSeamsByAngle(const ElementScope& scope, f32 degrees, std::vector<std::vector<u32>>& edges);
UvRefusal StraightenCmd(const ElementScope& scope);
UvRefusal RectangleCmd(const ElementScope& scope);
/// Pin (`P`): toggles the pin on the selected UV vertices.
UvRefusal Pin(const ElementScope& scope);
UvRefusal UnpinAll(const ElementScope& scope);
/// Clear (§9): the active set wiped on every offered mesh -- no marks, no
/// pins, every corner at the origin, every face free -- as one step, so seams,
/// Unwrap and Pack can start it again.
UvRefusal ClearSetCmd(const ElementScope& scope);

// ---- Arrange (§7, §8) -------------------------------------------------------------

/// Move / Rotate / Scale by hand: begun on the button, tracked every frame,
/// journalled once on release. The window holds it as the session's host
/// gesture (§4.1), so Undo cancels it and a command settles it.
struct UvTransformGesture {
    UvEdit edit;
    /// Per captured mesh, the corners that move and where each started.
    std::vector<u32> meshes;
    std::vector<std::vector<u32>> corners;
    std::vector<std::vector<Vector2f>> start;
    /// What the amounts are measured about: the workspace's pivot (W3).
    Vector2f pivot{0.0f, 0.0f};
    /// With `UvPivot::Islands`, the centre each corner turns and grows about,
    /// its island's; empty otherwise, and every corner uses @ref pivot.
    std::vector<std::vector<Vector2f>> pivots;
    bool open = false;
};
/// Opens @p gesture over the selection's corners, pivoting as
/// `UvViewOptions::pivot` says.
UvRefusal BeginTransform(const ElementScope& scope, UvTransformGesture& gesture);
/// Writes every moved corner as `start` scaled by @p scale and turned by
/// @p radians about its pivot, then moved by @p delta.
void TrackTransform(const ElementScope& scope, UvTransformGesture& gesture, const Vector2f& delta,
                    f32 radians, const Vector2f& scale);
/// Journals the gesture; nothing when it moved nothing. The session alone, so
/// the host gesture's apply builds no scope.
bool EndTransform(EditSession& session, UvTransformGesture& gesture);
inline bool EndTransform(const ElementScope& scope, UvTransformGesture& gesture) {
    return EndTransform(scope.session, gesture);
}
/// Puts every captured mesh back, unjournalled.
void CancelTransform(EditSession& session, UvTransformGesture& gesture);
inline void CancelTransform(const ElementScope& scope, UvTransformGesture& gesture) {
    CancelTransform(scope.session, gesture);
}
/// A transform typed rather than dragged (W3): begun, set and journalled in
/// one step, about the workspace's pivot.
UvRefusal TransformCmd(const ElementScope& scope, const Vector2f& delta, f32 radians, const Vector2f& scale);

enum class UvAxis : u8 { U, V };
UvRefusal Flip(const ElementScope& scope, UvAxis axis);
UvRefusal Rotate90(const ElementScope& scope, bool clockwise);
enum class UvAlign : u8 { Left, Right, Top, Bottom, CentreU, CentreV };
UvRefusal Align(const ElementScope& scope, UvAlign to);
/// Lock (`Ctrl+L`, EDIT_MODE_UV_REDESIGN.md §4.2): every corner of the selected
/// islands pinned; when every one already was, all unpinned, and with Live on a
/// seam that was waiting on them re-solves them.
UvRefusal LockCmd(const ElementScope& scope);
/// Stack onto the primary: every selected island takes the primary's UVs.
UvRefusal StackCmd(const ElementScope& scope);
/// Stack mirrored (`Shift+S`, EDIT_MODE_UV_REDESIGN.md §9): each selected
/// island's twin through the point mirror is laid on it; with no twin among two
/// or more selected, `StackCmd`. A twin that is not the same shape is left and
/// named, with Select.
UvRefusal StackMirroredCmd(const ElementScope& scope);
/// Orient (§9): each selected island turned so its smallest box is square to
/// the axes.
UvRefusal OrientCmd(const ElementScope& scope);
UvRefusal MatchDensityCmd(const ElementScope& scope, u32 resolution);
/// Set density (§10, Maya's Set): the selected islands scaled to
/// @p texelsPerUnit at @p resolution.
UvRefusal SetDensityCmd(const ElementScope& scope, f32 texelsPerUnit, u32 resolution);
/// The selected islands' density, the median of them (Maya's Get): what Set
/// density's field starts at. Zero with none.
f32 SelectionDensity(const ElementScope& scope, u32 resolution);
/// Pack (`Shift+P`, §10): what `UvViewOptions::packScope` says moves, or
/// @p what when given, around everything else, one map for every mesh that
/// draws the same image.
UvRefusal PackCmd(const ElementScope& scope, const wem::geom::uv::PackOptions& options,
                  std::optional<UvPackScope> what = std::nullopt);
/// Pack's amounts as the workspace has them: every caller packs the same way.
wem::geom::uv::PackOptions PackOptionsOf(const UvViewOptions& view);
/// The image @p mesh's first section draws through @p set, as
/// `Document::textures`' index: the first layer that reads the set, else the
/// first colour layer. `kInvalidIndex` when none.
u32 UvImageOf(const wem::Document& document, u32 model, wem::ProfileId profile, u32 mesh, u32 set);

// ---- Check (EDIT_MODE_UV_REDESIGN.md §11) -------------------------------------------

/// One island a check row names: its mesh, its island in the view's numbering,
/// one of its faces (what a selection is made from, since a face outlives an
/// edit and an island number does not), and whether an edit has touched it.
struct UvProblemRef {
    u32 mesh = 0;
    u32 island = 0;
    u32 face = 0;
    bool touched = false;
};

/// Past NoMap, information: Rings asks for a cut, Density and FlatColour for
/// nothing (EDIT_MODE_UV_AUDIT.md U3).
enum class UvCheckRow : u8 { Overlapping, Flipped, Stretched, Outside, NoMap, Rings, Density, FlatColour, Count };

/// Every row over every offered mesh; meshes that draw one image are checked
/// on one map.
struct UvProblems {
    std::vector<UvProblemRef> rows[static_cast<u32>(UvCheckRow::Count)];
    std::vector<std::pair<UvProblemRef, UvProblemRef>> overlapPairs;
    u32 stacks = 0;
    /// Per mesh, the island of every face as the rows number them: what tells
    /// an overlap an edit made from one that was already there.
    std::vector<std::vector<u32>> islandOfFace;
    /// Per image's map, the texels two islands cover: Show overlaps' tint.
    struct OverlapMap {
        u32 resolution = 0;
        std::vector<u32> texels;
    };
    std::vector<OverlapMap> overlapMaps;

    const std::vector<UvProblemRef>& Row(UvCheckRow row) const {
        return rows[static_cast<u32>(row)];
    }
    /// The first five rows: the Check badge.
    u32 Problems() const {
        u32 n = 0;
        for (u32 r = 0; r <= static_cast<u32>(UvCheckRow::NoMap); ++r)
            n += static_cast<u32>(rows[r].size());
        return n;
    }
};

/// What the checks are of.
struct UvProblemsKey {
    u32 generation = 0;
    u32 set = 0;
    u32 resolution = 0;
    f32 stretchThreshold = 0.0f;
    std::vector<u32> meshes; ///< A large mesh's view joins some frames later.
    bool operator==(const UvProblemsKey&) const = default;
};
/// The checks of the document as it stands, for a command: one result for all
/// who ask.
const UvProblems& CachedProblems(const ElementScope& scope);
/// The same result for what is drawn every frame: the last one, while the next
/// is worked out beside the frame.
Shown<UvProblemsKey, UvProblems> LatestProblems(const ElementScope& scope);
/// What the panel's rows say of the layout, island by island: a selection adds
/// up the ones it reaches, so picking another measures nothing.
struct UvMeasures {
    struct Island {
        f64 stretch = 0.0; ///< Summed over the faces that have one...
        u32 faces = 0;     ///< ...and how many do.
        f32 worst = 0.0f;
        f32 density = 0.0f; ///< Texels a unit; 0 where it has none.
    };
    struct Mesh {
        std::vector<u32> islandOfFace; ///< As `islands` numbers them.
        std::vector<Island> islands;
    };
    std::vector<Mesh> meshes; ///< By mesh; empty for one not offered.
};
struct UvMeasuresKey {
    u32 generation = 0;
    u32 set = 0;
    u32 resolution = 0;
    std::vector<u32> meshes;
    bool operator==(const UvMeasuresKey&) const = default;
};
/// The last measures, while the next are worked out beside the frame.
Shown<UvMeasuresKey, UvMeasures> LatestMeasures(const ElementScope& scope);
/// @p measures added up: the stretch over the islands the selected faces are in,
/// or every one, and the median density of the selected islands.
struct UvSummary {
    f32 stretchMean = 0.0f;
    f32 stretchWorst = 0.0f;
    f32 density = 0.0f;
};
UvSummary Summarise(const ElementScope& scope, const UvMeasures& measures);
/// Whether Unwrap with nothing selected has anything to do: a mark no solve
/// has opened yet, or an island with no map (R§4.4).
bool UnwrapHasWork(const ElementScope& scope);

/// Fix (§11): the row's islands selected, whole, and its command run on them
/// -- overlap and outside Pack, flipped and stretched Relax, no map Unwrap,
/// rings Cut ring, density Match density. An overlap Packs the touched side;
/// between two untouched islands it is the file's own, moved only with
/// @p shipped.
UvRefusal FixCmd(const ElementScope& scope, UvCheckRow row, bool shipped);
/// Cut ring (§11): each selected island with two boundary loops or more cut
/// along its hidden side between the two longest.
UvRefusal CutRingCmd(const ElementScope& scope);
/// What an edit made that wants saying (§14.5), against the checks before it:
/// a touched island newly laid over others (Pack), or newly a ring (Cut it).
/// Nothing when neither.
UvRefusal CheckNotice(const ElementScope& scope, const UvProblems& before);

// ---- Quick unwrap (EDIT_MODE_UV_REDESIGN.md §8) ------------------------------------

/// Named by what the model is, not by the method (§19 Q4).
enum class UvPreset : u8 { Character, Prop, HardSurface };

/// A preset, one undo step, over the selected faces' islands or else every
/// offered mesh: seams (from the skeleton, from the shape, by angle), Unwrap,
/// then Stack mirrored (Character) or Orient (Prop, Hard surface -- whose
/// four-cornered islands are laid out as rectangles), Match density and Pack.
/// Character on a rig with no limbs is refused, offering Prop.
UvRefusal PresetCmd(const ElementScope& scope, UvPreset preset);
/// The islands the file placed that a preset with nothing selected would
/// replace: what its question counts first (§8). Zero asks nothing.
u32 PresetReplaces(const ElementScope& scope);

/// Clear seams inside (§14.8): the seams whose two sides are both selected
/// faces cleared, sewing as Clear seam does -- Box's six panels back into one.
UvRefusal ClearSeamsInsideCmd(const ElementScope& scope);

// ---- Sets (§9) ------------------------------------------------------------------------

/// Unwrap for occlusion (§9.2): set 1 added on any mesh that lacks it, then
/// every offered mesh charted by shape, flattened and packed into it, as one
/// set step. @p coverage is the least of the meshes' results.
UvRefusal UnwrapForOcclusionCmd(const ElementScope& scope, u32 padding, f32 detail, f32* coverage = nullptr);

// ---- Selection (§10.2) ------------------------------------------------------------

/// The level's own commands, as the element levels have them, in wedges.
UvRefusal UvSelect(const ElementScope& scope, ElementCommand command);

/// @p selection, in @p from's kind, as the same selection in @p to's -- the
/// rule Blender's select-mode switch has (EDIT_MODE_UV_AUDIT.md S4): down
/// (Face, Edge, Vertex) takes everything it touches; up takes what it
/// encloses, else what it touches, so a switch never empties a selection; the
/// Island level takes whole the islands it touches, and keeps its faces going
/// back to the Face level.
void ConvertUvSelection(UvSelection& selection, UvLevel from, UvLevel to, const wem::Mesh& view,
                        const wem::geom::uv::UvIslands& islands);
/// The workspace's level set to @p to, whoever asks -- a key, the ribbon, the
/// wheel -- and the selection converted to it on every mesh.
void SetUvLevel(const ElementScope& scope, UvLevel to);
/// Entering the workspace with nothing selected in it (EDIT_MODE_UV_AUDIT.md
/// S4): the polygons the Mesh workspace has selected, as faces. The two share
/// one numbering, so this is a copy. True when it took any.
bool SeedUvSelection(const ElementScope& scope);
/// The active set switched to @p set (§9.1). A face is a face in every set and
/// a wedge is one set's, so a vertex or edge selection goes through its faces:
/// converted to them in the old set and back to the level in the new one.
void SwitchUvSet(const ElementScope& scope, u32 set);

/// What a notice's button runs on (EDIT_MODE_UV_REDESIGN.md §14.5), selected in
/// place of the selection: its edges at the Edge level, else its islands whole
/// -- at the Face level for Select, the Island level for a command. The button
/// then runs its command on that, so the step's selection before is this.
void SelectNext(const ElementScope& scope, const UvNext& next);

} // namespace whiteout::flakes::edit
