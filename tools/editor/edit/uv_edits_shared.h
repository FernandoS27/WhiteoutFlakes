#pragma once

// What the parts of the UV edits share (uv_edits.h). Private to them.

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "edit/uv_edit.h"
#include "edit/uv_edits.h"
#include "edit/uv_pick.h"
#include "edit/uv_state.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/model.h>

#include <algorithm>
#include <deque>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit::uv_detail {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

/// The map Pack, density and new islands are measured against when nothing
/// else says: D§8.1's default.
inline constexpr u32 kDefaultResolution = 1024;

wem::Model& ModelOf(EditSession& session);

u32 SetOf(const ElementScope& scope);

/// A mark a solve left closed -- flat geometry opens a slit by nothing --
/// would read pending for ever (U4), so one side is parted by an ulp. After
/// the landing, whose arithmetic would round a gap that small shut again, and
/// on a side no pin holds: a pin is held to the bit, and a locked island's
/// mark waits for Unlock.
void PartClosedMarks(wem::Mesh& mesh, const uv::UvIslands& islands, u32 island, u32 set);

UvLevel LevelOf(const ElementScope& scope);

/// The mesh the command reads before it writes: the view (the prepared copy,
/// or the document mesh once it is modelled), in the selection's numbering.
const wem::Mesh* ViewMesh(const ElementScope& scope, u32 mesh);

std::vector<u32> Sorted(std::vector<u32> items);

/// The faces a mesh's selection reaches at the active level: a corner's face,
/// a UV edge's face, a face.
std::vector<u32> SelectedFaces(const ElementScope& scope, u32 mesh, const wem::Mesh& view);

/// The islands those faces are in.
std::vector<u32> IslandsOfFaces(const uv::UvIslands& islands, std::span<const u32> faces);

/// The wedges the selection names, whatever the level: a wedge's corners, a UV
/// edge's two ends, a face's corners.
std::vector<u32> SelectedWedges(const ElementScope& scope, u32 mesh, const wem::Mesh& view,
                                const uv::UvIslands& islands);

/// Every corner of @p wedges.
std::vector<u32> CornersOf(const uv::UvIslands& islands, std::span<const u32> wedges);

/// The mesh edges the selection names: a UV edge's, at the Vertex level those
/// with both ends held, or at the Face and Island levels the boundary of the
/// selected faces.
std::vector<u32> SelectedMeshEdges(const ElementScope& scope, u32 mesh, const wem::Mesh& view);

/// Per vertex of @p view, its mirror's vertex: the point mirror, with its
/// topology fallback, read through the first member of each point. Empty when
/// the mesh has no mirror.
std::vector<u32> VertexMirror(const wem::Mesh& view);

/// The islands of @p set whose faces touch @p edges.
std::vector<u32> IslandsTouching(const wem::Mesh& mesh, const uv::UvIslands& islands,
                                 std::span<const u32> edges);

/// What a notice calls the part face @p f is on: its section's name, else the
/// mesh's.
std::string PartName(const wem::Mesh& mesh, u32 f);

/// The density a new island is born at (§6.1): the locked islands' median,
/// else every island's; and when nothing in the set has a map yet, the one
/// that lays @p list out over half the tile together, so a first unwrap or
/// projection is never left at the model's own scale -- hundreds of tiles wide.
f32 NewIslandDensity(const wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> list, u32 set);

/// The median density of @p others -- the other meshes on the image -- or zero:
/// what a mesh with nothing mapped of its own is born at, as new geometry is.
f32 ImageDensity(std::span<wem::Mesh> others, u32 set);

/// Lays @p list in the tile's free space (R§4.3), each at the size it has, with
/// every other island an obstacle -- @p obstacles' too, the other meshes that
/// draw the same image (R§10); what finds no room goes to the staging strip at
/// @p density. @p grouped lands them as one block.
void PlaceNew(wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> list, u32 set, f32 density,
              bool grouped, std::span<wem::Mesh> obstacles);

/// The sides of @p e that disagree get side 0's UVs, a whole wedge at a time so
/// no face round either end tears: what makes a cleared mark stop cutting.
void WeldAcross(wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> edges, u32 set);

/// The interior edges of @p island that still cut it though nothing marks them:
/// what a clear left open, which a re-solve closes first so the island is the
/// one its marks describe. Section borders cut on their own and stay.
std::vector<u32> StaleCuts(const wem::Mesh& mesh, const uv::UvIslands& islands, u32 island, u32 set);

/// Sew (D§7.3) over @p edges, whose marks are already cleared: at each edge
/// that parts two islands the smaller side's corners take the larger's, and
/// the joined island is solved with the larger side pinned.
void SewJoins(wem::Mesh& mesh, std::span<const u32> edges, u32 set);

/// Every selected mesh: those with anything selected at the active level.
std::vector<u32> SelectedMeshes(const ElementScope& scope);

/// The corners of @p list's faces.
std::vector<u32> CornersOfIslands(const wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> list);

/// The corners a transform, a flip or an align moves: the selected wedges'
/// at the Vertex and Edge levels, the islands' at the others.
std::vector<u32> MovedCorners(const ElementScope& scope, u32 m, const wem::Mesh& mesh,
                              const uv::UvIslands& islands);

/// @p edges as a mark takes them: with Mirror on, each one's mirror too.
std::vector<u32> MarkedWith(const ElementScope& scope, const wem::Mesh& mesh, std::span<const u32> edges);

/// Every mark and clear, one body: @p edges and their mirrors marked or
/// cleared on @p document, then Live's answer to it (R§4.5).
UvRefusal ApplySeams(const ElementScope& scope, u32 m, wem::Mesh& document, std::span<const u32> edges, bool mark);

/// The seams of @p mesh both of whose faces the selection covers, read on
/// @p view.
std::vector<u32> SeamsInside(const ElementScope& scope, u32 mesh, const wem::Mesh& view);

/// The model's meshes besides @p skip that draw @p image (R§10), offered or
/// not -- the window's mesh list narrows what is worked on, never what shares
/// the texture, and a mesh hidden at rest still has its place on it: copies,
/// as they stand in this edit, else in their views, else joined up here, for
/// what is laid out to keep clear of.
std::vector<wem::Mesh> OthersOnImage(const ElementScope& scope, std::span<const u32> skip, u32 image, u32 set);

/// @p island's twin through @p mirror (per vertex, its mirror vertex): the
/// island most of its faces' mirror faces are in, or `kInvalidIndex` for none
/// or itself. A mirrored face runs the other way round, so each edge is found
/// backwards; a face votes through the first of its edges that has a mirror,
/// so a twin that split one of them (a grip, a strap) is still found.
u32 TwinOf(const wem::Mesh& mesh, const uv::UvIslands& islands, u32 island, std::span<const u32> mirror);

/// Packs each image's map, one thread apiece: the maps share no mesh, and the
/// largest of them is what the wait comes to.
std::vector<uv::PackResult> PackImages(const std::vector<std::vector<uv::PackInput>>& maps,
                                       const uv::PackOptions& options);

/// How the workspace flattens (U6): Conformal, or Minimum stretch.
enum class Method : u8 { Conformal, MinimumStretch };

/// What Live left for later: islands the budget did not reach, and locked ones
/// a slit crossed, which wait for Unlock (R§4.2). One face of each.
struct LiveLeft {
    std::vector<u32> overBudget;
    std::vector<u32> locked;
};

struct Bounds2 {
    Vector2f low{1e30f, 1e30f};
    Vector2f high{-1e30f, -1e30f};
    bool empty() const {
        return low.x > high.x;
    }
    void add(const Vector2f& p) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    Vector2f centre() const {
        return {(low.x + high.x) * 0.5f, (low.y + high.y) * 0.5f};
    }
};

/// The session's UV cache: per mesh, the target and what it was made at, and
/// how many targets it has made, which each one carries as its serial.
struct UvTargetCache {
    struct Entry {
        ViewKey key;
        u32 set = ~0u;
        u32 generation = ~0u;
        bool valid = false;
        UvPickTarget target;
    };
    std::vector<Entry> meshes;
    u64 built = 0;
    /// The checks, and what they were made at.
    UvProblems problems;
    u32 problemsSet = ~0u;
    u32 problemsGeneration = ~0u;
    u64 problemsOptions = ~0ull;
    bool problemsValid = false;
};

/// One pack map per image (R§10) over @p meshes, with every other mesh that
/// draws the image on it too, fixed, so nothing is laid over a mesh the
/// window's list left out.
struct ImageMaps {
    std::vector<std::vector<uv::PackInput>> maps;
    /// The fixed meshes, and what the packer reads of them: held here, where
    /// the inputs' pointers stay put.
    std::deque<wem::Mesh> others;
    std::deque<uv::UvIslands> otherIslands;
    std::deque<std::vector<u8>> fixed;
};

Method MethodOf(const ElementScope& scope);

uv::FlattenResult Solve(wem::Mesh& mesh, const uv::UvIslands& islands, u32 island, u32 set, Method method);

/// Flattens @p list (R§4.3): an island that had a map is fitted back over it; one
/// that had none -- a degenerate map, a new island -- is brought to the model's
/// median density and laid in the tile's free space. The closed ones are
/// counted and left; a face of each island whose solve reached its cap
/// unsettled goes in @p unsettled (U6.2).
u32 Flatten(wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> list, u32 set, Method method,
            std::span<wem::Mesh> obstacles = std::span<wem::Mesh>(), std::vector<u32>* unsettled = nullptr);

/// Re-solves the islands @p edges slit, in place (§4.5's Live). A fully pinned
/// one keeps its map and its mark waits, dashed; past the budget the rest wait
/// for `U`.
LiveLeft LiveResolve(const ElementScope& scope, wem::Mesh& mesh, std::span<const u32> edges, u32 set);

/// The notice for what Live left, for mesh @p m: the locked islands first
/// (their Unlock is the only way on), then the budget's (`U`).
UvRefusal LiveNotice(u32 m, const wem::Mesh& mesh, const LiveLeft& left);

/// A cleared mark is a cut undone (R§4.5): where @p edges still part two
/// islands the smaller comes to the larger, which is Sew; where they part one
/// island from itself the slit closes and the island re-solves -- unless that
/// would leave it closed, which keeps its coordinates and names one of its
/// faces in the return. The marks are already cleared.
u32 CloseCuts(wem::Mesh& mesh, std::span<const u32> edges, u32 set, Method method);

/// The selection's bounds across the selected meshes, as the views have it.
Bounds2 SelectionBounds(const ElementScope& scope, u32 set);

/// Unwraps the islands @p faces are in (R§4.4): a closed one is opened first,
/// down its side away from @p front, what a clear left
/// cutting is closed, and each is flattened and landed as §4.3 says. The
/// notice for an added seam goes in @p said, once. @p obstacles are the other
/// meshes on its image, which a new island lands clear of.
void UnwrapFaces(u32 m, wem::Mesh& mesh, std::span<const u32> faces, u32 set, Method method, const Vector3f& front,
                 UvRefusal& said,
                 std::span<wem::Mesh> obstacles = std::span<wem::Mesh>());

void MapsOf(const ElementScope& scope, std::span<const u32> meshes, std::vector<uv::UvIslands>& islands,
            const std::vector<std::vector<u8>>& movable, u32 set, ImageMaps& out);

/// A command over the selected meshes: begun, @p body run on each document
/// mesh (welded, with connectivity), committed. @p body returns a refusal to
/// stop everything, restored. With @p restack -- the commands that reshape
/// islands -- a stack the selection holds whole stays a stack (S2).
template <class Body>
UvRefusal OverSelection(const ElementScope& scope, Body body, bool needSelection = true, bool restack = false) {
    scope.session.Settle();
    const std::vector<u32> meshes = needSelection ? SelectedMeshes(scope) : UvMeshes(scope);
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    // Read on the views before the weld, which keeps the numbering.
    const std::vector<UvHeldStack> held = restack ? UvHeldStacks(scope, meshes) : std::vector<UvHeldStack>{};
    UvEdit edit;
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, edit); refused.Refused())
        return refused;
    wem::Model& model = ModelOf(scope.session);
    for (const u32 m : meshes) {
        const UvRefusal refused = body(m, model.meshes[m]);
        if (refused.Refused()) {
            for (const MeshGeometryEdit::Change& change : edit.changes)
                if (change.before)
                    model.meshes[change.mesh] = *change.before;
            return refused;
        }
    }
    UvRestack(model, held, SetOf(scope));
    CommitUvEdit(scope, edit);
    return {};
}

/// Every selected corner moved through @p map, about the selection's bounds.
template <class Map>
UvRefusal MapSelection(const ElementScope& scope, Map map) {
    // Settled first: an open projector restacks as it applies, which moves
    // the bounds.
    scope.session.Settle();
    const u32 set = SetOf(scope);
    const Bounds2 bounds = SelectionBounds(scope, set);
    if (bounds.empty())
        return {"edit.uv.refused.empty_selection"};
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const std::span<Vector2f> uvs =
            mesh.attributes.getOrCreate<Vector2f>(geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
        for (const u32 c : MovedCorners(scope, m, mesh, islands))
            if (c < uvs.size())
                uvs[c] = map(uvs[c], bounds);
        return {};
    });
}

} // namespace whiteout::flakes::edit::uv_detail
