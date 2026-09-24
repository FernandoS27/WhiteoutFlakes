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

#include "edit/element_edits.h"
#include "edit/uv_edit.h"
#include "edit/uv_pick.h"
#include "edit/uv_sets.h"

#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

/// Why a UV command did not run: a catalogue key, and the numbers and the name
/// its sentence names ("4 corners", "412 faces against 380", "mesh 'Body'").
struct UvRefusal {
    const char* key = nullptr;
    u32 count = 0;
    u32 other = 0;
    std::string name;

    bool Refused() const {
        return key != nullptr;
    }
};

/// The meshes the workspace works on: offered, with a prepared view.
std::vector<u32> UvMeshes(const ElementScope& scope);

/// @p mesh's islands in @p set, as the view has them now. The view's own, so
/// the numbering is the selection's.
wem::geom::uv::UvIslands IslandsOf(const ElementScope& scope, u32 mesh, u32 set);

/// The sets a normal map of the model reads: a commit on one of them moves
/// the tangents (§6.1).
std::vector<u32> NormalMapSets(const wem::Document& document, u32 model);

/// @p mesh's islands and pick target in the active set, as the window and the
/// 3D view read them every frame: cached on the session (`UvCache`, §11.3) by
/// the view's key, the set and the session's generation, so a frame that moved
/// nothing builds nothing. Null for a mesh with no view.
const UvPickTarget* CachedUvTarget(const ElementScope& scope, u32 mesh);
/// Drops every cached target: a live drag moved corners the key cannot see.
void InvalidateUvTargets(EditSession& session);

// ---- The chokepoint -----------------------------------------------------------

/// Captures @p meshes and welds each on its first edit, into @p edit. Nothing
/// written, and the refusal, when a view no longer matches its mesh.
UvRefusal BeginUvEdit(const ElementScope& scope, std::span<const u32> meshes, UvEdit& edit);

/// Finishes @p edit: marks re-derived, tangents followed, `after` taken, the
/// meshes that did not change restored and dropped, and one journal entry
/// when anything is left. The selection after is the session's as it stands.
/// True when an entry was journalled.
bool CommitUvEdit(const ElementScope& scope, UvEdit& edit);

// ---- Seams (§5) ------------------------------------------------------------------

/// Marks (or clears) the selected UV edges -- at the Island level the islands'
/// boundaries -- mirrored when Mirror is on, then re-solves the free islands
/// the marks touched when Live is on. Cut and the Seam tool's click.
UvRefusal MarkSelection(const ElementScope& scope, bool mark);
/// Marks (or clears) @p edges of @p mesh: the Seam tool's drag, loop and path.
UvRefusal MarkEdges(const ElementScope& scope, u32 mesh, std::span<const u32> edges, bool mark);
/// The edge loop through @p edge, as the Seam tool's double-click marks it.
std::vector<u32> LoopOf(const ElementScope& scope, u32 mesh, u32 edge);
/// The path from @p from to @p to round the back of what @p visible faces
/// (§5.2): the Shift+click preview and what it marks. Empty when none.
std::vector<u32> PreviewPath(const ElementScope& scope, u32 mesh, u32 from, u32 to,
                             const Vector3f& visible);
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

/// Unwrap (`U`): the selected islands, or every island a mark has not yet cut.
/// Frees what it remakes.
UvRefusal Unwrap(const ElementScope& scope);
UvRefusal RelaxCmd(const ElementScope& scope, u32 passes);
UvRefusal ProjectCmd(const ElementScope& scope, wem::geom::uv::ProjectShape shape,
                     const wem::geom::uv::ProjectFrame& frame);
/// Project's frame (§6.2): Fit is a PCA of the selection -- the least-variance
/// axis for a plane, the greatest for a cylinder or a sphere's pole -- and X,
/// Y and Z are those axes. The origin is the selection's centroid either way.
enum class UvProjectAxis : u8 { Fit, X, Y, Z };
wem::geom::uv::ProjectFrame ProjectFrameOf(const ElementScope& scope, wem::geom::uv::ProjectShape shape,
                                           UvProjectAxis axis);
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
/// journalled once on release. The caller holds it between frames.
struct UvTransformGesture {
    UvEdit edit;
    /// Per captured mesh, the corners that move and where each started.
    std::vector<u32> meshes;
    std::vector<std::vector<u32>> corners;
    std::vector<std::vector<Vector2f>> start;
    Vector2f pivot{0.0f, 0.0f};
    bool open = false;
};
/// Opens @p gesture over the selection's corners, pivoting on its bounds'
/// centre.
UvRefusal BeginTransform(const ElementScope& scope, UvTransformGesture& gesture);
/// Writes every moved corner as `start` scaled by @p scale and turned by
/// @p radians about the pivot, then moved by @p delta.
void TrackTransform(const ElementScope& scope, UvTransformGesture& gesture, const Vector2f& delta,
                    f32 radians, const Vector2f& scale);
/// Journals the gesture; nothing when it moved nothing.
bool EndTransform(const ElementScope& scope, UvTransformGesture& gesture);
/// Puts every captured mesh back, unjournalled.
void CancelTransform(const ElementScope& scope, UvTransformGesture& gesture);

enum class UvAxis : u8 { U, V };
UvRefusal Flip(const ElementScope& scope, UvAxis axis);
UvRefusal Rotate90(const ElementScope& scope, bool clockwise);
enum class UvAlign : u8 { Left, Right, Top, Bottom, CentreU, CentreV };
UvRefusal Align(const ElementScope& scope, UvAlign to);
/// Free / Lock (`L`): the selected islands all free when any was locked, and
/// all locked otherwise.
UvRefusal FreeLock(const ElementScope& scope);
/// Stack (`Shift+S`): every selected island takes the primary's UVs.
UvRefusal StackCmd(const ElementScope& scope);
UvRefusal MatchDensityCmd(const ElementScope& scope, u32 resolution);
/// Pack (`Shift+P`): the free islands of every offered mesh, around the rest.
UvRefusal PackCmd(const ElementScope& scope, const wem::geom::uv::PackOptions& options);

// ---- Sets (§9) ------------------------------------------------------------------------

/// Unwrap for occlusion (§9.2): set 1 added on any mesh that lacks it, then
/// every offered mesh charted by shape, flattened and packed into it, as one
/// set step. @p coverage is the least of the meshes' results.
UvRefusal UnwrapForOcclusionCmd(const ElementScope& scope, u32 padding, f32 detail, f32* coverage = nullptr);

// ---- Selection (§10.2) ------------------------------------------------------------

/// The level's own commands, as the element levels have them, in wedges.
UvRefusal UvSelect(const ElementScope& scope, ElementCommand command);

} // namespace whiteout::flakes::edit
