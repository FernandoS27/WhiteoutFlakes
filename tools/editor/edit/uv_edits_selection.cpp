// The UV workspace's edits, the selection (uv_edits.h).

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/index_selection.h"
#include "edit/uv_edit.h"
#include "edit/uv_edits.h"
#include "edit/uv_edits_shared.h"
#include "edit/uv_pick.h"
#include "edit/uv_state.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/element_set.h>
#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <set>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

using uv_detail::SetOf;
using uv_detail::LevelOf;
using uv_detail::ViewMesh;
using uv_detail::Sorted;
using uv_detail::SelectedFaces;
using uv_detail::IslandsOfFaces;
using uv_detail::CornersOf;

// ---- Selection ---------------------------------------------------------------------------

UvRefusal UvSelect(const ElementScope& scope, ElementCommand command) {
    // The Mesh level's selection is the meshes, which the overlay picks.
    if (scope.session.UvView().meshLevel)
        return {};
    const u32 set = SetOf(scope);
    const UvLevel level = LevelOf(scope);
    UvSelections& picks = scope.session.UvPicksToChange();
    // What Loop and Ring say when they select nothing more: whether they had
    // an edge to start from, and whether any walk left it.
    bool walkFrom = false;
    bool walkedOn = false;
    for (const u32 m : UvMeshes(scope)) {
        const PreparedMesh* prepared = scope.views.Of(m);
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!prepared || !view || !view->hasConnectivity())
            continue;
        const geom::Topology& topology = view->topology();
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        UvSelection& selection = picks.Of(m);
        IndexSelection& at = selection.At(level);

        // Every element of the level, for All and Invert.
        const auto everything = [&]() {
            std::vector<u32> all;
            if (level == UvLevel::Face || level == UvLevel::Island) {
                for (u32 f = 0; f < topology.faceCount(); ++f)
                    if (!topology.isDeleted(geom::FaceId(f)))
                        all.push_back(f);
            } else if (level == UvLevel::Vertex) {
                for (u32 h = 0; h < islands.wedgeOfCorner.size(); ++h)
                    if (islands.wedgeOfCorner[h] != wem::kInvalidIndex)
                        all.push_back(h);
            } else {
                // One side per UV edge, as the pick names them.
                for (u32 h = 0; h < topology.halfedgeCount(); ++h)
                    if (!topology.isDeleted(geom::HalfedgeId(h)) && topology.face(geom::HalfedgeId(h)).valid() &&
                        UvEdgeSide(*view, islands, h) == h)
                        all.push_back(h);
            }
            return all;
        };
        // The faces, and back to the level: through wedges for corners, through
        // their sides for UV edges.
        const auto toLevel = [&](const std::vector<u32>& faces) {
            std::vector<u32> out;
            if (level == UvLevel::Face || level == UvLevel::Island)
                return faces;
            for (const u32 f : faces)
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                    out.push_back(level == UvLevel::Edge ? UvEdgeSide(*view, islands, h.value()) : h.value());
            return Sorted(std::move(out));
        };

        switch (command) {
        case ElementCommand::All:
            at.SetAll(everything());
            break;
        case ElementCommand::None:
            at.Clear();
            break;
        case ElementCommand::Invert: {
            std::vector<u32> inverted;
            for (const u32 e : everything())
                if (!at.Contains(e))
                    inverted.push_back(e);
            at.SetAll(inverted);
            break;
        }
        case ElementCommand::Linked: {
            // Linked in UV space is the island (§10.2).
            std::vector<u32> faces;
            for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, *view)))
                for (const u32 f : islands.facesOf(island))
                    faces.push_back(f);
            at.SetAll(toLevel(Sorted(std::move(faces))));
            break;
        }
        case ElementCommand::Grow:
        case ElementCommand::Shrink: {
            geom::ElementSet faces;
            faces.faces = SelectedFaces(scope, m, *view);
            const geom::ElementSet moved = command == ElementCommand::Grow
                                               ? geom::Grow(*view, prepared->points, faces)
                                               : geom::Shrink(*view, prepared->points, faces);
            // Within the islands already selected: growing across a cut would
            // select UV space the selection does not touch.
            const std::vector<u32> within = IslandsOfFaces(islands, faces.faces);
            std::vector<u32> kept;
            for (const u32 f : moved.faces)
                if (std::binary_search(within.begin(), within.end(), islands.islandOf(f)))
                    kept.push_back(f);
            at.SetAll(toLevel(kept));
            break;
        }
        case ElementCommand::Loop:
        case ElementCommand::Ring: {
            if (level != UvLevel::Edge)
                break;
            // Over the quads a triangulated mesh was cut from, as the Mesh
            // levels walk it.
            const std::vector<u8> diagonals = geom::JoinDiagonals(*view);
            const auto pointsOf = [&](u32 e) {
                const geom::HalfedgeId side = geom::Topology::halfedge(geom::EdgeId(e), 0);
                const u32 a = prepared->points.pointOfVertex(topology.from(side).value());
                const u32 b = prepared->points.pointOfVertex(topology.to(side).value());
                return std::pair{std::min(a, b), std::max(a, b)};
            };
            std::vector<u32> out;
            for (const u32 h : selection.edges.Items()) {
                if (h >= topology.halfedgeCount())
                    continue;
                const geom::EdgeId edge = geom::Topology::edge(geom::HalfedgeId(h));
                const geom::ElementSet walked = command == ElementCommand::Loop
                                                    ? geom::EdgeLoop(*view, prepared->points, edge, diagonals)
                                                    : geom::EdgeRing(*view, prepared->points, edge, diagonals);
                walkFrom = true;
                for (const u32 e : walked.edges)
                    walkedOn = walkedOn || pointsOf(e) != pointsOf(edge.value());
                for (const u32 e : walked.edges)
                    for (u32 side = 0; side < 2; ++side) {
                        const geom::HalfedgeId side_h = geom::Topology::halfedge(geom::EdgeId(e), side);
                        if (topology.face(side_h).valid())
                            out.push_back(UvEdgeSide(*view, islands, side_h.value()));
                    }
            }
            at.AddAll(Sorted(std::move(out)));
            break;
        }
        case ElementCommand::Sharp:
            break;
        }
    }
    if (command == ElementCommand::Loop || command == ElementCommand::Ring) {
        if (!walkFrom)
            return {"edit.uv.refused.walk_level"};
        if (!walkedOn)
            return {"edit.uv.refused.walk_none"};
    }
    return {};
}

void ConvertUvSelection(UvSelection& selection, UvLevel from, UvLevel to, const wem::Mesh& view,
                        const uv::UvIslands& islands) {
    if (from == to || !view.hasConnectivity())
        return;
    const geom::Topology& topology = view.topology();
    // What is held, as wedges, UV edges and faces.
    std::vector<u8> wedge(islands.wedgeCount, 0);
    std::set<u32> side;
    std::set<u32> face;
    if (from == UvLevel::Vertex) {
        for (const u32 c : selection.corners.Items())
            if (const u32 w = c < topology.halfedgeCount() ? islands.wedgeOf(geom::HalfedgeId(c)) : wem::kInvalidIndex;
                w != wem::kInvalidIndex)
                wedge[w] = 1;
    } else if (from == UvLevel::Edge) {
        side.insert(selection.edges.Items().begin(), selection.edges.Items().end());
    } else {
        face.insert(selection.faces.Items().begin(), selection.faces.Items().end());
    }
    const auto liveFace = [&](u32 f) { return f < topology.faceCount() && !topology.isDeleted(geom::FaceId(f)); };
    // Every face, with how much of it is held: none, some, all.
    const auto heldOf = [&](u32 f, u32& some, u32& all) {
        u32 count = 0;
        u32 held = 0;
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
            ++count;
            if (from == UvLevel::Vertex) {
                const u32 w = islands.wedgeOf(h);
                held += w != wem::kInvalidIndex && wedge[w] ? 1u : 0u;
            } else if (from == UvLevel::Edge) {
                held += side.count(UvEdgeSide(view, islands, h.value())) ? 1u : 0u;
            } else {
                held += face.count(f) ? 1u : 0u;
            }
        }
        some = held;
        all = count;
    };
    std::vector<u32> out;
    if (to == UvLevel::Face || to == UvLevel::Island) {
        if (from == UvLevel::Island || from == UvLevel::Face) {
            out.assign(face.begin(), face.end());
        } else {
            std::vector<u32> enclosed;
            std::vector<u32> touched;
            for (u32 f = 0; f < topology.faceCount(); ++f) {
                if (!liveFace(f))
                    continue;
                u32 some = 0;
                u32 all = 0;
                heldOf(f, some, all);
                if (some != 0)
                    touched.push_back(f);
                if (some != 0 && some == all)
                    enclosed.push_back(f);
            }
            out = to == UvLevel::Island || enclosed.empty() ? touched : enclosed;
        }
        if (to == UvLevel::Island) {
            std::vector<u32> whole;
            for (const u32 island : IslandsOfFaces(islands, out))
                for (const u32 f : islands.facesOf(island))
                    whole.push_back(f);
            out = Sorted(std::move(whole));
        }
        selection.Clear();
        selection.faces.SetAll(out);
        return;
    }
    // The UV edges and wedges each held face, UV edge or wedge reaches.
    std::vector<u8> reached(islands.wedgeCount, 0);
    std::set<u32> sides;
    if (from == UvLevel::Face || from == UvLevel::Island) {
        for (const u32 f : face)
            if (liveFace(f))
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                    sides.insert(UvEdgeSide(view, islands, h.value()));
                    if (const u32 w = islands.wedgeOf(h); w != wem::kInvalidIndex)
                        reached[w] = 1;
                }
    }
    if (to == UvLevel::Edge) {
        if (from == UvLevel::Vertex) {
            // Up: a UV edge both of whose wedges are held, else one either is.
            std::set<u32> enclosed;
            std::set<u32> touched;
            for (u32 h = 0; h < topology.halfedgeCount(); ++h) {
                const geom::HalfedgeId at(h);
                if (topology.isDeleted(at) || !topology.face(at).valid())
                    continue;
                const u32 a = islands.wedgeOf(at);
                const u32 b = islands.wedgeOf(topology.next(at));
                const bool ha = a != wem::kInvalidIndex && wedge[a];
                const bool hb = b != wem::kInvalidIndex && wedge[b];
                if (ha || hb)
                    touched.insert(UvEdgeSide(view, islands, h));
                if (ha && hb)
                    enclosed.insert(UvEdgeSide(view, islands, h));
            }
            sides = enclosed.empty() ? touched : enclosed;
        }
        selection.Clear();
        selection.edges.SetAll(std::vector<u32>(sides.begin(), sides.end()));
        return;
    }
    // Down to the Vertex level.
    if (from == UvLevel::Edge) {
        for (const u32 h : side)
            if (h < topology.halfedgeCount())
                for (const geom::HalfedgeId end : {geom::HalfedgeId(h), topology.next(geom::HalfedgeId(h))})
                    if (const u32 w = islands.wedgeOf(end); w != wem::kInvalidIndex)
                        reached[w] = 1;
    }
    std::vector<u32> wedges;
    for (u32 w = 0; w < reached.size(); ++w)
        if (reached[w])
            wedges.push_back(w);
    selection.Clear();
    selection.corners.SetAll(CornersOf(islands, wedges));
}

void SetUvLevel(const ElementScope& scope, UvLevel to) {
    UvViewOptions& options = scope.session.UvView();
    const UvLevel from = options.level;
    if (from != to) {
        UvSelections& picks = scope.session.UvPicksToChange();
        for (const u32 m : UvMeshes(scope)) {
            const wem::Mesh* view = ViewMesh(scope, m);
            const UvPickTarget* target = CachedUvTarget(scope, m);
            if (view && target && m < picks.meshes.size())
                ConvertUvSelection(picks.meshes[m], from, to, *view, target->islands);
        }
        picks.primaryElement = wem::kInvalidIndex;
    }
    options.level = to;
}

bool SeedUvSelection(const ElementScope& scope) {
    EditSession& session = scope.session;
    for (const UvSelection& s : session.UvPicks().meshes)
        if (!s.corners.Empty() || !s.edges.Empty() || !s.faces.Empty())
            return false;
    bool any = false;
    for (const u32 m : UvMeshes(scope)) {
        const ElementSelection* polygons = session.ElementPicks().Find(m);
        if (!polygons || polygons->At(MeshLevel::Polygon).Empty())
            continue;
        session.UvPicksToChange().Of(m).faces.SetAll(polygons->At(MeshLevel::Polygon).Items());
        any = true;
    }
    if (any) {
        session.UvView().level = UvLevel::Face;
        session.UvView().meshLevel = false;
    }
    return any;
}

void SwitchUvSet(const ElementScope& scope, u32 set) {
    UvViewOptions& options = scope.session.UvView();
    const u32 from = options.set;
    if (from == set)
        return;
    // An open projector is the set it opened on: it lands there first.
    scope.session.Settle();
    UvSelections& picks = scope.session.UvPicksToChange();
    const UvLevel level = options.level;
    const bool wedges = level == UvLevel::Vertex || level == UvLevel::Edge;
    for (const u32 m : UvMeshes(scope)) {
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!wedges || !view || m >= picks.meshes.size())
            continue;
        ConvertUvSelection(picks.meshes[m], level, UvLevel::Face, *view, uv::BuildUvIslands(*view, from));
        ConvertUvSelection(picks.meshes[m], UvLevel::Face, level, *view, uv::BuildUvIslands(*view, set));
    }
    picks.primaryElement = wem::kInvalidIndex;
    options.set = set;
}

void SelectNext(const ElementScope& scope, const UvNext& next) {
    // Prop runs on what Character was asked of: the selection as it is.
    if (next.kind == UvNextKind::Prop)
        return;
    bool edges = false;
    for (const UvNext::Part& part : next.parts)
        edges = edges || !part.edges.empty();
    const UvLevel level = edges                            ? UvLevel::Edge
                          : next.kind == UvNextKind::Select ? UvLevel::Face
                                                           : UvLevel::Island;
    scope.session.UvView().level = level;
    scope.session.UvView().meshLevel = false;
    UvSelections& picks = scope.session.UvPicksToChange();
    picks.ClearAt(level);
    const u32 set = SetOf(scope);
    for (const UvNext::Part& part : next.parts) {
        const wem::Mesh* view = ViewMesh(scope, part.mesh);
        if (!view || !view->hasConnectivity())
            continue;
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        std::vector<u32> items;
        if (edges) {
            items = UvSidesOfEdges(*view, islands, part.edges);
        } else {
            for (const u32 island : IslandsOfFaces(islands, part.faces))
                for (const u32 f : islands.facesOf(island))
                    items.push_back(f);
            items = Sorted(std::move(items));
        }
        if (items.empty())
            continue;
        picks.Of(part.mesh).At(level).AddAll(items);
        picks.primaryMesh = part.mesh;
        picks.primaryElement = items.front();
    }
}

} // namespace whiteout::flakes::edit
