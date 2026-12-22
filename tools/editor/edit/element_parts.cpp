// The parts tools (§3.16): Detach, Duplicate, Create Polygon, Bridge,
// Symmetrize and Mirror. The rest of the element verbs: element_edits.cpp.

#include "edit/element_edits.h"
#include "edit/element_edits_shared.h"
#include "edit/construction_preview.h"
#include "edit/edit_step.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "edit/mesh_pose.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/element_set.h>
#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/prepare.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/skin.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/skinning/mirror.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;

using element_detail::ModelOf;
using element_detail::MovedMeshes;
using element_detail::Restore;
using element_detail::CaptureAndWrite;
using element_detail::Press;
using element_detail::SelectionSetOf;
using element_detail::PressOver;
using element_detail::PressOverSelection;
using element_detail::AppendMesh;
using element_detail::BindWhole;
using element_detail::PlacesOf;
using element_detail::kDegrees;

// ---- Parts (§3.16) -------------------------------------------------------------

namespace {

/// The one mesh a parts tool works on: the level's selection must be in one,
/// since a part comes out of one mesh (§3.16).
u32 OneMesh(const ElementScope& scope, MeshLevel level, ToolRefusal& refusal) {
    const std::vector<u32> meshes = SelectedMeshes(scope, level);
    if (meshes.empty()) {
        refusal = {.model = wem::geom::ModelRefusal::EmptySelection};
        return wem::kInvalidIndex;
    }
    if (meshes.size() > 1) {
        refusal = {.model = wem::geom::ModelRefusal::DifferentMeshes};
        return wem::kInvalidIndex;
    }
    return meshes.front();
}

} // namespace

namespace element_detail {

/// The mesh @p made appended to the model, as its own change in @p edit: its
/// `before` is null, so undoing the entry takes it away again (§3.16). Made
/// from mesh @p from, it takes that mesh's `Section` channels and their keys
/// too -- its geoset alpha and visibility -- as a copy of its own (X17).
void AppendMesh(EditSession& session, MeshGeometryEdit& edit, wem::Mesh made, u32 from) {
    wem::Model& model = ModelOf(session);
    std::vector<wem::Mesh>& meshes = model.meshes;
    const u32 at = static_cast<u32>(meshes.size());
    const u32 sections = static_cast<u32>(made.sections.size());
    meshes.push_back(std::move(made));
    edit.changes.push_back({at, nullptr, std::make_shared<const wem::Mesh>(meshes.back())});
    if (from >= at)
        return;
    wem::Document& document = session.Document();
    const u32 modelIndex = session.ModelIndex();
    const usize channels = model.animChannels.channels.size();
    for (usize c = 0; c < channels; ++c) {
        const wem::AnimChannel source = model.animChannels.channels[c];
        if (source.target.kind != wem::TrackTarget::Kind::Section || source.target.mesh != from ||
            source.target.sub >= sections)
            continue;
        MeshGeometryEdit::AddedChannel added;
        added.channel = source;
        added.channel.id = model.animChannels.nextFreeId();
        added.channel.target.mesh = at;
        model.animChannels.channels.push_back(added.channel);
        for (u32 k = 0; k < document.clips.size(); ++k) {
            if (document.clips[k].model != modelIndex)
                continue;
            for (u32 b = 0; b < document.clips[k].containers.size(); ++b) {
                std::vector<wem::SubTrack>& tracks = document.clips[k].containers[b].subTracks;
                const usize held = tracks.size();
                for (usize s = 0; s < held; ++s) {
                    if (tracks[s].channel != source.id)
                        continue;
                    wem::SubTrack copy = tracks[s];
                    copy.channel = added.channel.id;
                    tracks.push_back(copy);
                    added.tracks.push_back({k, b, std::move(copy)});
                }
            }
        }
        edit.addedChannels.push_back(std::move(added));
    }
}

} // namespace element_detail

namespace {

/// @p loop, vertices of @p seen, one per point in the order a border runs
/// through them (CP-1): a hole closes in its border's order, which neither id
/// order nor a marquee's is. As it was when they are not on one border loop.
std::vector<u32> InBorderOrder(const wem::Mesh& seen, const skinning::PointTable& points, std::vector<u32> loop) {
    if (!seen.hasConnectivity())
        return loop;
    const geom::Topology& topology = seen.topology();
    std::vector<u8> chosen(points.pointCount, 0);
    u32 distinct = 0;
    geom::HalfedgeId start;
    for (const u32 v : loop) {
        const u32 p = points.pointOfVertex(v);
        if (p >= chosen.size() || v >= topology.vertexCount())
            return loop;
        distinct += chosen[p] == 0;
        chosen[p] = 1;
        for (const geom::HalfedgeId h : topology.voh(geom::VertexId(v)))
            if (!start.valid() && topology.isBoundary(h))
                start = h;
    }
    if (!start.valid())
        return loop;
    std::vector<u32> ordered;
    std::vector<u8> taken(points.pointCount, 0);
    for (const geom::HalfedgeId h : topology.hl(start)) {
        const u32 v = topology.from(h).value();
        const u32 p = points.pointOfVertex(v);
        if (p < chosen.size() && chosen[p] && !taken[p]) {
            ordered.push_back(v);
            taken[p] = 1;
        }
    }
    return ordered.size() == distinct ? ordered : loop;
}

/// @p name with "_mirror", numbered on while the model has it already.
std::string MirroredName(const wem::Model& model, const std::string& name) {
    const auto taken = [&](const std::string& candidate) {
        for (const wem::Mesh& mesh : model.meshes)
            if (mesh.name == candidate)
                return true;
        return false;
    };
    std::string out = name + "_mirror";
    for (u32 n = 2; taken(out); ++n)
        out = name + "_mirror" + std::to_string(n);
    return out;
}

} // namespace

namespace element_detail {

/// Every vertex of @p made bound to @p bone, or to the model's first BONE
/// when that is invalid: a geoset whose vertices name no bone is one the file
/// has no palette to write and the game has nothing to draw it with.
void BindWhole(const wem::Model& model, wem::Mesh& made, u32 bone) {
    if (bone >= model.nodes.nodes.size()) {
        bone = wem::kInvalidIndex;
        for (u32 n = 0; n < model.nodes.nodes.size() && bone == wem::kInvalidIndex; ++n)
            if (model.nodes.nodes[n].kind == wem::NodeKind::Bone)
                bone = n;
    }
    if (bone == wem::kInvalidIndex)
        return;
    const geom::Influence one{bone, 1.0f};
    made.skin.reset(made.vertexCount());
    for (u32 v = 0; v < made.vertexCount(); ++v)
        made.skin.assignVertex(v, std::span<const geom::Influence>(&one, 1));
}

} // namespace element_detail

ToolRefusal RunDetach(const ElementScope& scope, MeshLevel level, DetachTo to) {
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    if (to == DetachTo::Element) {
        return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& set) {
            return geom::PlanDetachToElement(mesh, set);
        });
    }
    EditSession& session = scope.session;
    session.Settle();
    ToolRefusal refusal;
    const u32 mesh = OneMesh(scope, level, refusal);
    if (refusal.Refused())
        return refusal;
    MeshGeometryEdit edit;
    edit.level = level;
    edit.selectionBefore = session.ElementPicks();
    std::vector<MeshGeometryEdit::Change> written;
    const ToolRefusal captured = CaptureAndWrite(scope, {mesh}, written);
    if (captured.Refused())
        return captured;
    wem::Mesh& document = ModelOf(session).meshes[mesh];
    // The mesh's other picks, kept through the renumbering where they stood
    // (DET-2); the detached faces themselves go with the faces.
    const SelectionPlaces places = PlacesOf(*session.ElementPicks().Find(mesh), document);
    wem::Mesh made;
    geom::ElementSet set = SelectionSetOf(session.ElementPicks(), mesh, level);
    // The new object is the piece as it shows, both halves of it.
    if (const std::optional<geom::SymmetryLayout> layout = SymmetryIn(session, mesh, document))
        set = geom::WithCopies(document, *layout, set);
    wem::geom::ModelPlan plan = geom::PlanDetach(document, set, made, to == DetachTo::Clone);
    if (plan.refused()) {
        Restore(session, written);
        return {.model = plan.refusal};
    }
    geom::FinishTool(document, plan, session.ElementToolState().creaseAngle * kDegrees);
    edit.changes.push_back({mesh, written.front().before, std::make_shared<const wem::Mesh>(document)});
    // Before the append: it can move `document` with the list.
    edit.selectionAfter = session.ElementPicks();
    edit.selectionAfter.ClearAt(level);
    SelectAt(edit.selectionAfter.Of(mesh), places, document);
    edit.selectionAfter.Of(mesh).At(level).Clear();
    if (edit.selectionAfter.primaryMesh == mesh)
        edit.selectionAfter.primaryElement = wem::kInvalidIndex;
    AppendMesh(session, edit, std::move(made), mesh);
    session.Commit(std::move(edit));
    return {};
}

ToolRefusal RunDuplicate(const ElementScope& scope, MeshLevel level) {
    // At the Mesh level the thing duplicated is the MESH: each selected one
    // copied whole, appended, and selected in its place -- the same command
    // one level up, acting on what that level is about (§7.5).
    if (level == MeshLevel::Mesh) {
        EditSession& session = scope.session;
        session.Settle();
        const std::vector<u32> picked = session.MeshPicks().Items();
        if (picked.empty())
            return {.model = wem::geom::ModelRefusal::EmptySelection};
        wem::Model& model = ModelOf(session);
        for (const u32 m : picked)
            if (m >= model.meshes.size())
                return {.model = wem::geom::ModelRefusal::EmptySelection};
        MeshGeometryEdit edit;
        edit.level = level;
        edit.selectionBefore = session.ElementPicks();
        std::vector<u32> made;
        for (const u32 m : picked) {
            // A copy is a copy: its material, its skin and its name go with it,
            // because what was duplicated is what should come back.
            wem::Mesh copy = model.meshes[m];
            made.push_back(static_cast<u32>(model.meshes.size()));
            AppendMesh(session, edit, std::move(copy), m);
        }
        edit.selectionAfter = edit.selectionBefore;
        if (!session.Commit(std::move(edit)))
            return {.model = wem::geom::ModelRefusal::EmptySelection};
        // The copies, not the originals: the next thing done is done to what
        // was just made, as it is everywhere else this workspace duplicates.
        session.MeshPicks().SetAll(made);
        return {};
    }
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& set) {
        return geom::PlanDuplicate(mesh, set);
    });
}

ToolRefusal RunCreatePolygon(const ElementScope& scope, MeshLevel level) {
    if (level != MeshLevel::Vertex && level != MeshLevel::Border)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    EditSession& session = scope.session;
    session.Settle();
    ToolRefusal refusal;
    const u32 mesh = OneMesh(scope, level, refusal);
    if (refusal.Refused())
        return refusal;
    // The selected border vertices, in the order the border runs: the loop the
    // new face closes (§3.16).
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view)
        return {.viewer = ViewerRefusal::MeshChanged};
    const wem::Mesh& seen = view->View(ModelOf(session), mesh);
    const geom::ElementSet set = SelectionSetOf(session.ElementPicks(), mesh, level);
    std::vector<u32> loop;
    if (level == MeshLevel::Vertex) {
        loop = set.vertices;
    } else {
        // A border selection is edges: their ends, in the border's own order.
        const geom::Topology& topology = seen.topology();
        for (const u32 e : set.edges) {
            if (e >= topology.edgeCount() || topology.isDeleted(geom::EdgeId(e)))
                continue;
            geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            if (topology.face(h).valid())
                h = geom::Topology::opposite(h);
            loop.push_back(topology.from(h).value());
        }
    }
    loop = InBorderOrder(seen, view->points, std::move(loop));
    if (loop.size() < 3)
        return {.model = wem::geom::ModelRefusal::CapTooShort};
    std::vector<MeshGeometryEdit::Change> written;
    const ToolRefusal captured = CaptureAndWrite(scope, {mesh}, written);
    if (captured.Refused())
        return captured;
    wem::Mesh& document = ModelOf(session).meshes[mesh];
    wem::geom::ModelPlan plan = geom::PlanCreatePolygon(document, loop);
    if (plan.refused()) {
        Restore(session, written);
        return {.model = plan.refusal};
    }
    LiveGesture gesture;
    gesture.level = level;
    gesture.selectionBefore = session.ElementPicks();
    gesture.captured = std::move(written);
    gesture.plans.push_back(std::move(plan));
    return Press(session, std::move(gesture));
}

ToolRefusal RunCreatePolygonAt(const ElementScope& scope, MeshLevel level, u32 mesh,
                               std::span<const wem::geom::PolygonCorner> corners, const Vector3f& facing) {
    EditSession& session = scope.session;
    session.Settle();
    if (corners.size() < 3)
        return {.model = wem::geom::ModelRefusal::CapTooShort};
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view)
        return {.viewer = ViewerRefusal::MeshChanged};
    // A point clicked is any of its members; a seam's other side may be the
    // one on the border the face joins.
    const geom::Topology& topology = view->View(ModelOf(session), mesh).topology();
    std::vector<wem::geom::PolygonCorner> chosen(corners.begin(), corners.end());
    for (wem::geom::PolygonCorner& corner : chosen) {
        if (corner.vertex >= topology.vertexCount() || topology.isBoundary(geom::VertexId(corner.vertex)))
            continue;
        for (const u32 member : view->points.membersOf(view->points.pointOfVertex(corner.vertex)))
            if (member < topology.vertexCount() && topology.isBoundary(geom::VertexId(member))) {
                corner.vertex = member;
                break;
            }
    }
    std::vector<MeshGeometryEdit::Change> written;
    const ToolRefusal captured = CaptureAndWrite(scope, {mesh}, written);
    if (captured.Refused())
        return captured;
    wem::Mesh& document = ModelOf(session).meshes[mesh];
    wem::geom::ModelPlan plan = geom::PlanCreatePolygon(document, chosen, facing);
    if (plan.refused()) {
        Restore(session, written);
        return {.model = plan.refusal};
    }
    LiveGesture gesture;
    gesture.level = level;
    gesture.selectionBefore = session.ElementPicks();
    gesture.captured = std::move(written);
    gesture.plans.push_back(std::move(plan));
    return Press(session, std::move(gesture));
}

ToolRefusal FindBridgeEnds(const ElementScope& scope, MeshLevel level, u32 mesh, BridgeEnds& ends) {
    auto& session = scope.session;
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view)
        return {.viewer = ViewerRefusal::MeshChanged};
    const wem::Mesh& seen = view->View(ModelOf(session), mesh);
    const geom::ElementSet set = SelectionSetOf(session.ElementPicks(), mesh, level);
    // What the two ends are: at the Polygon level the two selected faces
    // themselves (§3.16), at the Border level one edge of each of the two loops,
    // which is all `PlanBridge` wants of them.
    if (level == MeshLevel::Polygon) {
        if (set.faces.size() != 2)
            return {.viewer = ViewerRefusal::NeedsTwoPolygons};
        ends.first = set.faces[0];
        ends.second = set.faces[1];
    } else if (level == MeshLevel::Edge) {
        ends.edges = set.edges;
    } else {
        std::vector<u32> loops;
        std::vector<u8> taken(seen.topology().edgeCount(), 0);
        for (const u32 e : set.edges) {
            if (e >= taken.size() || taken[e] != 0)
                continue;
            for (const u32 other : geom::BorderLoop(seen, view->points, geom::EdgeId(e)).edges)
                if (other < taken.size())
                    taken[other] = 1;
            loops.push_back(e);
        }
        // One loop or three: Bridge joins two, and says so (BRG-1, BRG-2).
        if (loops.size() != 2)
            return {.viewer = ViewerRefusal::NeedsTwoLoops};
        ends.first = loops[0];
        ends.second = loops[1];
    }
    return {};
}

u32 BridgeSidesHeld(const ElementScope& scope) {
    // A run that turns this far, in degrees, is the two sides of a corner; one
    // flatter is one side, waiting for the other.
    constexpr f32 kCorner = 45.0f;
    EditSession& session = scope.session;
    u32 sides = 0;
    for (const u32 m : SelectedMeshes(scope, MeshLevel::Edge)) {
        const PreparedMesh* view = scope.views.Of(m);
        if (!view)
            continue;
        const geom::ElementSet set = SelectionSetOf(session.ElementPicks(), m, MeshLevel::Edge);
        const geom::BridgeRuns runs =
            geom::FindBridgeRuns(view->View(ModelOf(session), m), view->points, set.edges);
        sides += runs.parted && runs.turn >= kCorner ? 2u : runs.count;
    }
    return sides;
}

wem::geom::ModelPlan BridgePlan(wem::Mesh& document, MeshLevel level, const BridgeEnds& ends,
                                const ConstructionSettings& settings) {
    const skinning::PointTable points = skinning::BuildPointTable(document);
    const geom::BridgeParams params{1, settings.twist};
    geom::BandRungs rungs;
    wem::geom::ModelPlan plan =
        level == MeshLevel::Polygon
            ? geom::PlanBridgeFaces(document, points, geom::FaceId(ends.first), geom::FaceId(ends.second), params)
        : level == MeshLevel::Edge
            ? geom::PlanBridgeEdges(document, points, ends.edges, params, &rungs)
            : geom::PlanBridge(document, points, geom::EdgeId(ends.first), geom::EdgeId(ends.second), params);
    if (!plan.refused() && settings.segments > 1)
        SegmentBridge(document, plan, settings, rungs);
    return plan;
}

ToolRefusal RunBridge(const ElementScope& scope, MeshLevel level, const ConstructionSettings& settings) {
    if (level != MeshLevel::Edge && level != MeshLevel::Border && level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    EditSession& session = scope.session;
    session.Settle();
    ToolRefusal refusal;
    const u32 mesh = OneMesh(scope, level, refusal);
    if (refusal.Refused())
        return refusal;
    BridgeEnds ends;
    if (const ToolRefusal why = FindBridgeEnds(scope, level, mesh, ends); why.Refused())
        return why;
    std::vector<MeshGeometryEdit::Change> written;
    const ToolRefusal captured = CaptureAndWrite(scope, {mesh}, written);
    if (captured.Refused())
        return captured;
    wem::Mesh& document = ModelOf(session).meshes[mesh];
    auto plan = BridgePlan(document, level, ends, settings);
    if (plan.refused()) {
        Restore(session, written);
        return {.model = plan.refusal};
    }
    LiveGesture gesture;
    gesture.level = level;
    gesture.selectionBefore = session.ElementPicks();
    gesture.captured = std::move(written);
    gesture.plans.push_back(std::move(plan));
    return Press(session, std::move(gesture));
}

ToolRefusal RunSymmetrize(const ElementScope& scope, MeshLevel level, const SymmetrySetting& setting) {
    EditSession& session = scope.session;
    const std::vector<std::vector<u32>> bones = BoneMirrorsOf(ModelOf(session), setting);
    // Whole meshes, as Mirror's: the selected ones at the Mesh level (SYM-9),
    // and below it the ones the level has a selection in (SYM-6).
    session.Settle();
    const auto none = [](const ElementSelections&, u32, wem::Mesh&) { return geom::ElementSet{}; };
    return PressOver(scope, level, MovedMeshes(scope, level), true, none,
                     [&](wem::Mesh& mesh, const geom::ElementSet&) {
                         return geom::PlanSymmetrize(mesh, setting.form, setting.weld, bones);
                     });
}

/// Whether @p mesh meets every plane of @p form, or stands all round its line:
/// a point off each side of the source.
static bool Reaches(const wem::Mesh& mesh, const geom::SymmetryForm& form) {
    const auto places = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const f32 slack = geom::CoincidenceTolerance(mesh);
    const std::vector<geom::SymmetryPlane> sides = geom::SymmetrySides(form);
    return std::all_of(sides.begin(), sides.end(), [&](const geom::SymmetryPlane& side) {
        return std::any_of(places.begin(), places.end(),
                           [&](const Vector3f& p) { return (p - side.origin).dot(side.normal) <= slack; });
    });
}

std::vector<u32> SymmetryMeshes(const ElementScope& scope, MeshLevel level, bool live) {
    std::vector<u32> meshes;
    if (level == MeshLevel::Mesh || !live)
        meshes = MovedMeshes(scope, level);
    if (meshes.empty() && level != MeshLevel::Mesh)
        for (u32 m = 0; m < scope.offered.size(); ++m)
            if (scope.offered[m] != 0 && scope.views.Of(m))
                meshes.push_back(m);
    return meshes;
}

/// @p opening made the gesture a placed plane's result is shown by, over
/// @p meshes as they stand.
static ToolRefusal OpenPlaced(const ElementScope& scope, MeshLevel level, LiveTool tool, const std::vector<u32>& meshes,
                              LiveGesture& opening) {
    if (meshes.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    opening.tool = tool;
    opening.level = level;
    opening.finished = true;
    opening.planSelects = false;
    opening.selectionBefore = scope.session.ElementPicks();
    return CaptureAndWrite(scope, meshes, opening.captured);
}

/// The mesh of @p change as its gesture began, prepared for a plan.
static wem::Mesh BeganAs(const MeshGeometryEdit::Change& change) {
    wem::Mesh began = change.prepared ? *change.prepared : *change.before;
    if (!geom::IsModelled(began))
        geom::PrepareForModelling(began);
    began.ensureConnectivity();
    return began;
}

/// What a placed plane's plans wrote, drawn: @p opening opened, or the gesture
/// that was @p open already written again.
static void ShowPlaced(EditSession& session, bool open, LiveGesture& opening) {
    if (!open)
        session.BeginLive(std::move(opening), /*reshaped=*/true);
    else
        for (const MeshGeometryEdit::Change& change : session.Live()->captured)
            session.NoteLiveReshape(change.mesh);
}

ToolRefusal BeginSymmetry(const ElementScope& scope, MeshLevel level, const SymmetrySetting& setting, bool live) {
    EditSession& session = scope.session;
    wem::Model& model = ModelOf(session);
    const LiveTool tool = live ? LiveTool::Symmetry : LiveTool::Symmetrize;
    LiveGesture opening;
    LiveGesture* gesture = session.LiveToChange();
    const bool open = gesture && gesture->tool == tool;
    if (!open) {
        session.Settle();
        gesture = &opening;
        if (const ToolRefusal opened = OpenPlaced(scope, level, tool, SymmetryMeshes(scope, level, live), opening);
            opened.Refused())
            return opened;
    }
    const std::vector<std::vector<u32>> bones = BoneMirrorsOf(model, setting);
    const auto kept = std::make_shared<const SymmetrySetting>(setting);
    const f32 crease = session.ElementToolState().creaseAngle * kDegrees;
    ElementSelections picks = gesture->selectionBefore;
    // Where every offered mesh is asked, one that stands clear of the plane, a
    // weapon or a loose pad, would only be doubled -- unless it was picked.
    const bool every = level != MeshLevel::Mesh && (live || picks.EmptyAt(level));
    element_detail::Tally tally;
    usize made = 0;
    gesture->symmetry.clear();
    for (const MeshGeometryEdit::Change& change : gesture->captured) {
        wem::Mesh began = BeganAs(change);
        wem::Mesh whole = began;
        geom::ModelPlan plan;
        const ElementSelection* picked = gesture->selectionBefore.Find(change.mesh);
        const bool asked = !every || (picked && !picked->At(level).Empty());
        if (!asked && !Reaches(began, setting.form))
            plan.refusal = wem::geom::ModelRefusal::NoSourceSide;
        else
            plan = geom::PlanSymmetrize(whole, setting.form, setting.weld, bones);
        if (plan.refused()) {
            // One the form does not reach, left out of a run over them all, is
            // nothing to report.
            if (asked || plan.refusal != wem::geom::ModelRefusal::NoSourceSide)
                tally.Count(1, plan.refusal);
            if (tally.first == wem::geom::ModelRefusal::None)
                tally.first = plan.refusal;
            model.meshes[change.mesh] = std::move(began);
            continue;
        }
        geom::FinishTool(whole, plan, crease);
        // The selection where it stood, on the source's side of it.
        if (const ElementSelection* had = gesture->selectionBefore.Find(change.mesh)) {
            ElementSelection& now = picks.Of(change.mesh);
            SelectAt(now, PlacesOf(*had, began), whole);
            if (const auto layout = geom::FindSymmetry(whole, setting.form))
                KeepSource(now, whole, *layout);
        }
        if (level != MeshLevel::Mesh && picks.primaryMesh == change.mesh &&
            !picks.Of(change.mesh).At(level).Contains(picks.primaryElement)) {
            const std::vector<u32>& left = picks.Of(change.mesh).At(level).Items();
            picks.primaryElement = left.empty() ? wem::kInvalidIndex : left.front();
        }
        if (live)
            gesture->symmetry.push_back({change.mesh, SymmetryOf(session, change.mesh), kept});
        model.meshes[change.mesh] = std::move(whole);
        ++made;
    }
    if (made == 0 && !open) {
        Restore(session, opening.captured);
        return {.model = tally.first};
    }
    session.ElementPicksToChange() = std::move(picks);
    ShowPlaced(session, open, opening);
    return made == 0 ? ToolRefusal{.model = tally.first} : tally.said;
}

ToolRefusal EndSymmetry(const ElementScope& scope, MeshLevel level) {
    EditSession& session = scope.session;
    session.Settle();
    MeshGeometryEdit edit;
    edit.level = level;
    edit.renumbers = false;
    for (const u32 m : SymmetryMeshes(scope, level, true))
        if (std::shared_ptr<const SymmetrySetting> setting = SymmetryOf(session, m))
            edit.symmetry.push_back({m, std::move(setting), nullptr});
    if (edit.symmetry.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    edit.selectionBefore = session.ElementPicks();
    edit.selectionAfter = edit.selectionBefore;
    session.Commit(EditStep(std::move(edit)));
    return {};
}

/// Mirror's bone map; empty when the skin stays.
static std::vector<u32> MirrorBonesOf(EditSession& session, u32 axis, bool bones) {
    SymmetrySetting setting = SymmetryAbout(axis, true);
    setting.bones = bones;
    std::vector<std::vector<u32>> maps = BoneMirrorsOf(ModelOf(session), setting);
    return maps.empty() ? std::vector<u32>{} : std::move(maps.front());
}

ToolRefusal BeginMirror(const ElementScope& scope, const Vector3f& origin, const Vector3f& normal, u32 axis, bool copy,
                        bool bones) {
    EditSession& session = scope.session;
    LiveGesture opening;
    opening.picture = true;
    const bool open = session.Live() && session.Live()->tool == LiveTool::Mirror;
    if (!open) {
        session.Settle();
        if (const ToolRefusal opened = OpenPlaced(scope, MeshLevel::Mesh, LiveTool::Mirror,
                                                  MovedMeshes(scope, MeshLevel::Mesh), opening);
            opened.Refused())
            return opened;
    }
    const wem::geom::MirrorParams params{.origin = origin, .normal = normal, .copy = copy};
    const std::vector<u32> boneMirror = MirrorBonesOf(session, axis, bones);
    ToolRefusal refused;
    for (const MeshGeometryEdit::Change& change : open ? session.Live()->captured : opening.captured) {
        wem::Mesh shown = BeganAs(change);
        wem::geom::ModelPlan plan = geom::PlanMirror(shown, params, boneMirror);
        if (plan.refused()) {
            refused.model = plan.refusal;
            shown = BeganAs(change);
        } else {
            geom::FinishTool(shown, plan, session.ElementToolState().creaseAngle * kDegrees);
        }
        ModelOf(session).meshes[change.mesh] = std::move(shown);
    }
    ShowPlaced(session, open, opening);
    return refused;
}

ToolRefusal RunMirror(const ElementScope& scope, const Vector3f& origin, const Vector3f& normal, u32 axis, bool copy,
                      bool bones) {
    EditSession& session = scope.session;
    session.Settle();
    const std::vector<u32> meshes = MovedMeshes(scope, MeshLevel::Mesh);
    if (meshes.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const std::vector<u32> boneMirror = MirrorBonesOf(session, axis, bones);
    wem::geom::MirrorParams params;
    params.origin = origin;
    params.normal = normal;
    // Influences on a bone with no mirror stay on it: counted in the line (MIR-1).
    u32 unpaired = 0;
    const auto said = [&](ToolRefusal ran) {
        if (!ran.Refused() && unpaired > 0) {
            ran.kept += unpaired;
            if (!ran.keptKey)
                ran.keptKey = "edit.mesh.kept.no_mirror_bone";
        }
        return ran;
    };
    if (!copy) {
        const auto none = [](const ElementSelections&, u32, wem::Mesh&) { return geom::ElementSet{}; };
        return said(PressOver(scope, MeshLevel::Mesh, meshes, true, none, [&](wem::Mesh& mesh, const geom::ElementSet&) {
            wem::geom::ModelPlan plan = geom::PlanMirror(mesh, params, boneMirror);
            unpaired += plan.refused() ? 0u : plan.kept;
            return plan;
        }));
    }
    // Copies: each selected mesh copied whole, prepared as a first edit would
    // prepare it, reflected, and appended -- one entry, whose undo takes them
    // away again, and the copies selected, as Duplicate leaves its own.
    wem::Model& model = ModelOf(session);
    std::vector<wem::Mesh> reflected;
    for (const u32 m : meshes) {
        wem::Mesh made = model.meshes[m];
        if (!geom::IsModelled(made))
            geom::PrepareForModelling(made);
        made.ensureConnectivity();
        wem::geom::ModelPlan plan = geom::PlanMirror(made, params, boneMirror);
        if (plan.refused())
            return {.model = plan.refusal};
        unpaired += plan.kept;
        geom::FinishTool(made, plan, session.ElementToolState().creaseAngle * kDegrees);
        reflected.push_back(std::move(made));
    }
    MeshGeometryEdit edit;
    edit.level = MeshLevel::Mesh;
    edit.selectionBefore = session.ElementPicks();
    std::vector<u32> made;
    for (usize i = 0; i < reflected.size(); ++i) {
        // A name of its own, as Max's and Blender's mirrored copies take: two
        // meshes of one name are one row twice in the list (MIR-4).
        wem::Mesh& mesh = reflected[i];
        const std::string name = MirroredName(model, mesh.name);
        for (wem::MeshSection& section : mesh.sections)
            if (section.name == mesh.name)
                section.name = name;
        mesh.name = name;
        made.push_back(static_cast<u32>(model.meshes.size()));
        AppendMesh(session, edit, std::move(mesh), meshes[i]);
    }
    edit.selectionAfter = edit.selectionBefore;
    if (!session.Commit(std::move(edit)))
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    session.MeshPicks().SetAll(made);
    return said({});
}

} // namespace whiteout::flakes::edit
