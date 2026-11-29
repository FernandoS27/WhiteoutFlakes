// The UV workspace's edits, arrange (uv_edits.h).

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/geometry_edits.h"
#include "edit/uv_edit.h"
#include "edit/uv_edits.h"
#include "edit/uv_edits_shared.h"
#include "edit/uv_pick.h"
#include "edit/uv_sets.h"
#include "edit/uv_state.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/prepare.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/materials/common.h>
#include <whiteout/models/wem/materials/material.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

using uv_detail::ModelOf;
using uv_detail::SetOf;
using uv_detail::LevelOf;
using uv_detail::ViewMesh;
using uv_detail::Sorted;
using uv_detail::SelectedFaces;
using uv_detail::IslandsOfFaces;
using uv_detail::VertexMirror;
using uv_detail::PartName;
using uv_detail::LiveResolve;
using uv_detail::LiveNotice;
using uv_detail::SelectedMeshes;
using uv_detail::OverSelection;
using uv_detail::CornersOfIslands;
using uv_detail::MovedCorners;
using uv_detail::Bounds2;
using uv_detail::SelectionBounds;
using uv_detail::MapSelection;
using uv_detail::OthersOnImage;
using uv_detail::TwinOf;
using uv_detail::PackImages;
using uv_detail::ImageMaps;
using uv_detail::MapsOf;
using uv_detail::kDefaultResolution;

// ---- Arrange ----------------------------------------------------------------------------

UvRefusal BeginTransform(const ElementScope& scope, UvTransformGesture& gesture) {
    gesture = {};
    // Settled before the pivot is read, as the corners are after it.
    scope.session.Settle();
    const u32 set = SetOf(scope);
    const Bounds2 bounds = SelectionBounds(scope, set);
    if (bounds.empty())
        return {"edit.uv.refused.empty_selection"};
    const std::vector<u32> meshes = SelectedMeshes(scope);
    const UvViewOptions& view = scope.session.UvView();
    const bool each = view.pivot == UvPivot::Islands;
    // The corners are found on the views before the weld: the weld keeps the
    // numbering, so the ids hold on the document mesh after it. So is each
    // one's island, when each island has its own pivot.
    std::vector<std::vector<u32>> corners;
    std::vector<std::vector<u32>> islandOf;
    for (const u32 m : meshes) {
        const wem::Mesh* v = ViewMesh(scope, m);
        const uv::UvIslands islands = v ? uv::BuildUvIslands(*v, set) : uv::UvIslands{};
        corners.push_back(v ? MovedCorners(scope, m, *v, islands) : std::vector<u32>{});
        islandOf.emplace_back();
        if (each && v)
            for (const u32 c : corners.back()) {
                const geom::FaceId f = v->topology().face(geom::HalfedgeId(c));
                islandOf.back().push_back(f.valid() ? islands.islandOf(f.value()) : wem::kInvalidIndex);
            }
    }
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, gesture.edit); refused.Refused())
        return refused;
    wem::Model& model = ModelOf(scope.session);
    gesture.pivot = view.pivot == UvPivot::Cursor ? view.cursor : bounds.centre();
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        const std::span<const Vector2f> uvs =
            model.meshes[meshes[i]].attributes.get<const Vector2f>(geom::names::uv(set), geom::Domain::Halfedge);
        std::vector<Vector2f> start;
        for (const u32 c : corners[i])
            start.push_back(c < uvs.size() ? uvs[c] : Vector2f{0, 0});
        if (each) {
            // Each island's centre: the box of its own corners that move.
            std::map<u32, Bounds2> boxes;
            for (usize k = 0; k < start.size() && k < islandOf[i].size(); ++k)
                boxes[islandOf[i][k]].add(start[k]);
            std::vector<Vector2f> centres(start.size(), gesture.pivot);
            for (usize k = 0; k < start.size() && k < islandOf[i].size(); ++k)
                centres[k] = boxes[islandOf[i][k]].centre();
            gesture.pivots.push_back(std::move(centres));
        }
        gesture.meshes.push_back(meshes[i]);
        gesture.corners.push_back(std::move(corners[i]));
        gesture.start.push_back(std::move(start));
    }
    gesture.open = true;
    // A mesh the file shipped is welded now, which renumbers what the actor
    // draws: rebuilt at once, as a first geometry edit is, so the live write
    // lands from the next frame instead of only on release (S6).
    for (const MeshGeometryEdit::Change& change : gesture.edit.changes)
        if (change.before && !geom::IsModelled(*change.before)) {
            gesture.welded.push_back(change.mesh);
            scope.session.NoteLiveReshape(change.mesh);
        }
    return {};
}

void TrackTransform(const ElementScope& scope, UvTransformGesture& gesture, const Vector2f& delta, f32 radians,
                    const Vector2f& scale) {
    if (!gesture.open)
        return;
    const u32 set = gesture.edit.set;
    const f32 c = std::cos(radians);
    const f32 s = std::sin(radians);
    wem::Model& model = ModelOf(scope.session);
    for (std::size_t i = 0; i < gesture.meshes.size(); ++i) {
        const std::span<Vector2f> uvs = model.meshes[gesture.meshes[i]].attributes.getOrCreate<Vector2f>(
            geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
        for (std::size_t k = 0; k < gesture.corners[i].size(); ++k) {
            const u32 corner = gesture.corners[i][k];
            if (corner >= uvs.size())
                continue;
            const Vector2f& pivot = i < gesture.pivots.size() && k < gesture.pivots[i].size() ? gesture.pivots[i][k]
                                                                                              : gesture.pivot;
            const Vector2f d = gesture.start[i][k] - pivot;
            const Vector2f scaled{d.x * scale.x, d.y * scale.y};
            uvs[corner] = pivot + Vector2f{scaled.x * c - scaled.y * s, scaled.x * s + scaled.y * c} + delta;
        }
    }
}

bool EndTransform(EditSession& session, UvTransformGesture& gesture) {
    if (!gesture.open)
        return false;
    gesture.open = false;
    // Moving an island touches it (R§4.1); the commit says so.
    const bool journalled = CommitUvEdit(session, gesture.edit);
    FollowPutBack(session, gesture.welded);
    return journalled;
}

void CancelTransform(EditSession& session, UvTransformGesture& gesture) {
    if (!gesture.open)
        return;
    gesture.open = false;
    wem::Model& model = ModelOf(session);
    for (const MeshGeometryEdit::Change& change : gesture.edit.changes)
        if (change.before && change.mesh < model.meshes.size())
            model.meshes[change.mesh] = *change.before;
    for (const u32 m : gesture.welded)
        session.NoteLiveReshape(m);
    // The drag reached the actor by live writes, which only a rebuild takes back.
    session.RequestRebuild();
    InvalidateUvTargets(session, gesture.meshes);
}

UvRefusal TransformCmd(const ElementScope& scope, const Vector2f& delta, f32 radians, const Vector2f& scale) {
    UvTransformGesture gesture;
    if (const UvRefusal refused = BeginTransform(scope, gesture); refused.Refused())
        return refused;
    TrackTransform(scope, gesture, delta, radians, scale);
    EndTransform(scope.session, gesture);
    return {};
}

UvRefusal Flip(const ElementScope& scope, UvAxis axis) {
    return MapSelection(scope, [axis](const Vector2f& p, const Bounds2& b) {
        const Vector2f c = b.centre();
        return axis == UvAxis::U ? Vector2f{2.0f * c.x - p.x, p.y} : Vector2f{p.x, 2.0f * c.y - p.y};
    });
}

UvRefusal Rotate90(const ElementScope& scope, bool clockwise) {
    return MapSelection(scope, [clockwise](const Vector2f& p, const Bounds2& b) {
        const Vector2f c = b.centre();
        const Vector2f d = p - c;
        return clockwise ? c + Vector2f{d.y, -d.x} : c + Vector2f{-d.y, d.x};
    });
}

UvRefusal Align(const ElementScope& scope, UvAlign to) {
    // The edge (or centre line) of the selection's bounds that everything
    // aligns to.
    const auto target = [to](const Bounds2& b) {
        const Vector2f c = b.centre();
        switch (to) {
        case UvAlign::Left:
            return b.low.x;
        case UvAlign::Right:
            return b.high.x;
        case UvAlign::Top:
            return b.low.y;
        case UvAlign::Bottom:
            return b.high.y;
        case UvAlign::CentreU:
            return c.x;
        case UvAlign::CentreV:
            return c.y;
        }
        return 0.0f;
    };
    const bool alongU = to == UvAlign::Left || to == UvAlign::Right || to == UvAlign::CentreU;
    const UvLevel level = LevelOf(scope);
    if (level == UvLevel::Vertex || level == UvLevel::Edge) {
        // UV vertices line up on it.
        return MapSelection(scope, [&](const Vector2f& p, const Bounds2& b) {
            const f32 line = target(b);
            return alongU ? Vector2f{line, p.y} : Vector2f{p.x, line};
        });
    }
    // Islands move whole, each until its own edge meets the selection's.
    const u32 set = SetOf(scope);
    const Bounds2 bounds = SelectionBounds(scope, set);
    if (bounds.empty())
        return {"edit.uv.refused.empty_selection"};
    const f32 line = target(bounds);
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const std::span<Vector2f> uvs =
            mesh.attributes.getOrCreate<Vector2f>(geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, mesh))) {
            const u32 list[] = {island};
            Bounds2 own;
            for (const u32 c : CornersOfIslands(mesh, islands, list))
                if (c < uvs.size())
                    own.add(uvs[c]);
            if (own.empty())
                continue;
            const f32 at = target(own);
            const Vector2f delta = alongU ? Vector2f{line - at, 0.0f} : Vector2f{0.0f, line - at};
            for (const u32 c : CornersOfIslands(mesh, islands, list))
                if (c < uvs.size())
                    uvs[c] = uvs[c] + delta;
        }
        return {};
    });
}

UvRefusal LockCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    // Unlocked when every selected island already was locked, and locked
    // otherwise, across every selected mesh: one answer.
    bool any = false;
    bool allLocked = true;
    for (const u32 m : SelectedMeshes(scope)) {
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!view)
            continue;
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, *view))) {
            any = true;
            allLocked = allLocked && uv::IslandIsPinned(*view, islands, island, set);
        }
    }
    const bool unlock = any && allLocked;
    UvRefusal said;
    const UvRefusal refused = OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        uv::EnsureUvSet(mesh, set);
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const geom::Topology& topology = mesh.topology();
        const std::span<u8> pins =
            mesh.attributes.getOrCreate<u8>(geom::names::uvPin(set), geom::Domain::Halfedge, geom::AttrType::Bool);
        // Unlocking frees what a seam was waiting on (R§4.2): its pending marks.
        std::vector<u32> waiting;
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, mesh)))
            for (const u32 f : islands.facesOf(island))
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                    if (h.index() < pins.size())
                        pins[h.index()] = unlock ? 0 : 1;
                    const u32 e = geom::Topology::edge(h).value();
                    if (unlock && UvMarkPending(mesh, islands, set, e))
                        waiting.push_back(e);
                }
        if (unlock && !waiting.empty()) {
            UvRefusal left = LiveNotice(m, mesh, LiveResolve(scope, mesh, Sorted(std::move(waiting)), set));
            if (!said.Refused())
                said = std::move(left);
        }
        return {};
    });
    return refused.Refused() ? refused : said;
}

UvRefusal StackCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    const UvSelections& picks = ActiveUvPicks(scope.session);
    if (picks.primaryMesh == wem::kInvalidIndex)
        return {"edit.uv.refused.empty_selection"};
    const std::vector<u32> meshes = SelectedMeshes(scope);
    if (meshes.size() > 1)
        return {"edit.mesh.refused.different_meshes"};
    UvRefusal shape;
    const UvRefusal refused = OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const std::vector<u32> list = IslandsOfFaces(islands, SelectedFaces(scope, m, mesh));
        if (list.size() < 2)
            return {"edit.uv.refused.empty_selection"};
        // The primary is the island of the last element clicked.
        u32 primary = list.front();
        if (picks.primaryMesh == m && picks.primaryElement != wem::kInvalidIndex) {
            const UvLevel level = LevelOf(scope);
            const geom::Topology& topology = mesh.topology();
            u32 face = picks.primaryElement;
            if (level == UvLevel::Vertex || level == UvLevel::Edge) {
                const geom::FaceId f = picks.primaryElement < topology.halfedgeCount()
                                           ? topology.face(geom::HalfedgeId(picks.primaryElement))
                                           : geom::FaceId();
                face = f.valid() ? f.value() : wem::kInvalidIndex;
            }
            const u32 island = islands.islandOf(face);
            if (island != wem::kInvalidIndex)
                primary = island;
        }
        const std::vector<u32> mirror = VertexMirror(mesh);
        for (const u32 other : list) {
            if (other == primary)
                continue;
            const uv::StackResult result = uv::Stack(mesh, islands, primary, other, set, mirror);
            if (!result.ok() && !shape.Refused())
                shape = {"edit.uv.refused.not_same_shape", static_cast<u32>(islands.facesOf(other).size()),
                         static_cast<u32>(islands.facesOf(primary).size())};
        }
        return {};
    });
    return refused.Refused() ? refused : shape;
}

namespace uv_detail {

/// @p island's twin through @p mirror (per vertex, its mirror vertex): the
/// island most of its faces' mirror faces are in, or `kInvalidIndex` for none
/// or itself. A mirrored face runs the other way round, so each edge is found
/// backwards; a face votes through the first of its edges that has a mirror,
/// so a twin that split one of them (a grip, a strap) is still found.
u32 TwinOf(const wem::Mesh& mesh, const uv::UvIslands& islands, u32 island, std::span<const u32> mirror) {
    if (mirror.empty())
        return wem::kInvalidIndex;
    const geom::Topology& topology = mesh.topology();
    std::map<u32, u32> votes;
    for (const u32 f : islands.facesOf(island)) {
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
            const u32 a = topology.from(h).value();
            const u32 b = topology.to(h).value();
            if (a >= mirror.size() || b >= mirror.size() || mirror[a] == wem::kInvalidIndex ||
                mirror[b] == wem::kInvalidIndex)
                continue;
            const geom::HalfedgeId back =
                topology.findHalfedge(geom::VertexId(mirror[b]), geom::VertexId(mirror[a]));
            if (!back.valid() || !topology.face(back).valid())
                continue;
            ++votes[islands.islandOf(topology.face(back).value())];
            break;
        }
    }
    u32 best = wem::kInvalidIndex;
    u32 most = 0;
    for (const auto& [twin, count] : votes)
        if (count > most) {
            most = count;
            best = twin;
        }
    // Half of its faces at least: a pairing that finds a few stray faces is
    // no pairing.
    if (best == island || most * 2 < islands.facesOf(island).size())
        return wem::kInvalidIndex;
    return best;
}

} // namespace uv_detail

UvRefusal StackMirroredCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    const std::vector<u32> meshes = SelectedMeshes(scope);
    if (meshes.size() > 1)
        return {"edit.mesh.refused.different_meshes"};
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    // With no twin anywhere in the selection, two or more islands are today's
    // Stack onto the primary.
    {
        const wem::Mesh* view = ViewMesh(scope, meshes.front());
        if (!view)
            return {"edit.uv.refused.empty_selection"};
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        const std::vector<u32> mirror = VertexMirror(*view);
        bool anyTwin = false;
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, meshes.front(), *view)))
            anyTwin = anyTwin || TwinOf(*view, islands, island, mirror) != wem::kInvalidIndex;
        if (!anyTwin)
            return StackCmd(scope);
    }
    UvRefusal said;
    const UvRefusal refused = OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const std::vector<u32> mirror = VertexMirror(mesh);
        std::vector<u8> done(islands.count, 0);
        u32 tried = 0;
        u32 stacked = 0;
        u32 left = wem::kInvalidIndex;
        uv::StackResult why;
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, mesh))) {
            if (done[island])
                continue;
            const u32 twin = TwinOf(mesh, islands, island, mirror);
            if (twin == wem::kInvalidIndex || done[twin])
                continue;
            done[island] = done[twin] = 1;
            ++tried;
            // The selected one holds; its twin is laid on it.
            const uv::StackResult result = uv::Stack(mesh, islands, island, twin, set, mirror);
            if (result.ok()) {
                ++stacked;
            } else if (left == wem::kInvalidIndex) {
                left = island;
                why = result;
            }
        }
        if (left != wem::kInvalidIndex) {
            said = {"edit.uv.stack.partial", stacked, tried, PartName(mesh, islands.facesOf(left).front())};
            said.next.kind = UvNextKind::Select;
            said.next.parts.push_back({m, {}, {islands.facesOf(left).front()}});
        }
        return {};
    });
    return refused.Refused() ? refused : said;
}

UvRefusal OrientCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, mesh)))
            uv::OrientIsland(mesh, islands, island, set);
        return {};
    }, true, true);
}

UvRefusal SetDensityCmd(const ElementScope& scope, f32 texelsPerUnit, u32 resolution) {
    const u32 set = SetOf(scope);
    const u32 at = resolution != 0 ? resolution : kDefaultResolution;
    if (texelsPerUnit <= 0.0f)
        return {"edit.uv.refused.empty_selection"};
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        uv::MatchDensity(mesh, islands, IslandsOfFaces(islands, SelectedFaces(scope, m, mesh)), set, texelsPerUnit,
                         at);
        return {};
    }, true, true);
}

f32 SelectionDensity(const ElementScope& scope, u32 resolution) {
    const u32 set = SetOf(scope);
    const u32 at = resolution != 0 ? resolution : kDefaultResolution;
    std::vector<f32> values;
    for (const u32 m : SelectedMeshes(scope)) {
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!view)
            continue;
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, *view)))
            if (const f32 d = uv::TexelDensity(*view, islands, island, set, at); d > 0.0f)
                values.push_back(d);
    }
    if (values.empty())
        return 0.0f;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

UvRefusal MatchDensityCmd(const ElementScope& scope, u32 resolution) {
    const u32 set = SetOf(scope);
    const u32 at = resolution != 0 ? resolution : kDefaultResolution;
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        // The locked islands' median, or everyone's when none is locked.
        f32 density = uv::MedianDensity(mesh, islands, set, at, true);
        if (density <= 0.0f)
            density = uv::MedianDensity(mesh, islands, set, at, false);
        const std::vector<u32> list = IslandsOfFaces(islands, SelectedFaces(scope, m, mesh));
        uv::MatchDensity(mesh, islands, list, set, density, at);
        return {};
    }, true, true);
}

uv::PackOptions PackOptionsOf(const UvViewOptions& view) {
    uv::PackOptions pack;
    pack.resolution = view.packResolution != 0 ? view.packResolution : kDefaultResolution;
    pack.padding = view.padding;
    pack.rotate = view.rotate;
    pack.leavePinned = view.leavePinned;
    return pack;
}

namespace uv_detail {

/// Packs each image's map, one thread apiece: the maps share no mesh, and the
/// largest of them is what the wait comes to.
std::vector<uv::PackResult> PackImages(const std::vector<std::vector<uv::PackInput>>& maps,
                                       const uv::PackOptions& options) {
    std::vector<uv::PackResult> out(maps.size());
    std::vector<std::thread> threads;
    for (usize k = 1; k < maps.size(); ++k)
        threads.emplace_back([&, k] { out[k] = uv::PackMeshes(maps[k], options); });
    if (!maps.empty())
        out[0] = uv::PackMeshes(maps[0], options);
    for (std::thread& thread : threads)
        thread.join();
    return out;
}

void MapsOf(const ElementScope& scope, std::span<const u32> meshes, std::vector<uv::UvIslands>& islands,
            const std::vector<std::vector<u8>>& movable, u32 set, ImageMaps& out) {
    wem::Model& model = ModelOf(scope.session);
    std::map<u32, std::vector<usize>> byImage;
    for (usize i = 0; i < meshes.size(); ++i)
        byImage[UvImageOf(scope.session.Document(), scope.session.ModelIndex(), scope.session.Profile(), meshes[i],
                          set)]
            .push_back(i);
    for (const auto& [image, members] : byImage) {
        std::vector<uv::PackInput>& inputs = out.maps.emplace_back();
        for (const usize i : members)
            inputs.push_back({&model.meshes[meshes[i]], &islands[i], set, movable[i], {}});
        for (wem::Mesh& other : OthersOnImage(scope, meshes, image, set)) {
            out.others.push_back(std::move(other));
            out.otherIslands.push_back(uv::BuildUvIslands(out.others.back(), set));
            out.fixed.emplace_back(out.otherIslands.back().count, u8{0});
            inputs.push_back({&out.others.back(), &out.otherIslands.back(), set, out.fixed.back(), {}});
        }
    }
}

} // namespace uv_detail

UvRefusal PackCmd(const ElementScope& scope, const uv::PackOptions& options, std::optional<UvPackScope> asked) {
    const u32 set = SetOf(scope);
    const UvViewOptions& view = scope.session.UvView();
    const UvLevel level = LevelOf(scope);
    // What moves (R§10): Auto takes the selection's islands at the Face and
    // Island levels and the touched ones otherwise.
    const bool facesSelected = (level == UvLevel::Face || level == UvLevel::Island) &&
                               !ActiveUvPicks(scope.session).EmptyAt(level);
    const UvPackScope chosen = asked.value_or(view.packScope);
    const UvPackScope what = chosen == UvPackScope::Auto
                                 ? (facesSelected ? UvPackScope::Selection : UvPackScope::Auto)
                                 : chosen;
    if (what == UvPackScope::Selection && ActiveUvPicks(scope.session).EmptyAt(level))
        return {"edit.uv.refused.empty_selection"};
    scope.session.Settle();
    const std::vector<u32> meshes = UvMeshes(scope);
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    // The selection is read on the views, before the weld renumbers nothing.
    std::vector<std::vector<u32>> selectedFaces(meshes.size());
    if (what == UvPackScope::Selection)
        for (usize i = 0; i < meshes.size(); ++i)
            if (const wem::Mesh* v = ViewMesh(scope, meshes[i]))
                selectedFaces[i] = SelectedFaces(scope, meshes[i], *v);
    UvEdit edit;
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, edit); refused.Refused())
        return refused;
    wem::Model& model = ModelOf(scope.session);
    std::vector<uv::UvIslands> islands(meshes.size());
    std::vector<std::vector<u8>> movable(meshes.size());
    for (usize i = 0; i < meshes.size(); ++i) {
        wem::Mesh& mesh = model.meshes[meshes[i]];
        uv::EnsureUvSet(mesh, set);
        islands[i] = uv::BuildUvIslands(mesh, set);
        if (what == UvPackScope::Auto)
            continue; // the touched ones: `Pack`'s own rule
        movable[i].assign(islands[i].count, what == UvPackScope::Everything ? 1 : 0);
        if (what == UvPackScope::Selection)
            for (const u32 island : IslandsOfFaces(islands[i], selectedFaces[i]))
                movable[i][island] = 1;
    }
    // One map per image: every mesh that draws the same one packs together.
    ImageMaps maps;
    MapsOf(scope, meshes, islands, movable, set, maps);
    bool tiling = false;
    for (const uv::PackResult& result : PackImages(maps.maps, options))
        tiling = result.refusedTiling || tiling;
    CommitUvEdit(scope, edit);
    return tiling ? UvRefusal{"edit.uv.refused.tiling"} : UvRefusal{};
}

u32 UvImageOf(const wem::Document& document, u32 modelIndex, wem::ProfileId profile, u32 mesh, u32 set) {
    if (modelIndex >= document.models.size())
        return wem::kInvalidIndex;
    const wem::Model& model = document.models[modelIndex];
    if (mesh >= model.meshes.size() || model.meshes[mesh].sections.empty())
        return wem::kInvalidIndex;
    const u32 slot = model.meshes[mesh].sections.front().materialSlot;
    const wem::ProfileMaterialSet* materials = model.setFor(profile);
    if (!materials || slot >= materials->slotBindings.size() || materials->slotBindings[slot].byLook.empty())
        return wem::kInvalidIndex;
    const std::vector<u32>& byLook = materials->slotBindings[slot].byLook;
    const u32 index = byLook[std::min<usize>(materials->defaultLook, byLook.size() - 1)];
    if (index >= materials->materials.size())
        return wem::kInvalidIndex;
    const wem::Material& material = materials->materials[index];
    const auto colourOf = [&](u32 layer) -> u32 {
        if (const auto* mdx = std::get_if<wem::native::MdxMaterial>(&material.Native())) {
            if (layer >= mdx->layers.size())
                return wem::kInvalidIndex;
            const wem::native::MdxLayer& l = mdx->layers[layer];
            for (const wem::native::MdxSubTexture& sub : l.subTextures)
                if (sub.slot == wem::native::MdxSlotType::DiffuseMap)
                    return sub.textureId;
            return l.subTextures.empty() ? l.textureId : wem::kInvalidIndex;
        }
        const auto* body = std::get_if<wem::CompositeBody>(&material.Common().body);
        return body && layer < body->layers.size() ? body->layers[layer].input.texture : wem::kInvalidIndex;
    };
    // The first layer that reads the set, else the first colour layer.
    u32 texture = wem::kInvalidIndex;
    const u32 layers = LayerCountOf(material);
    for (u32 l = 0; l < layers && texture == wem::kInvalidIndex; ++l)
        if (LayerUvSet(material, l) == std::optional<u32>(set))
            texture = colourOf(l);
    for (u32 l = 0; l < layers && texture == wem::kInvalidIndex; ++l)
        texture = colourOf(l);
    return texture < document.textures.size() ? texture : wem::kInvalidIndex;
}

} // namespace whiteout::flakes::edit
