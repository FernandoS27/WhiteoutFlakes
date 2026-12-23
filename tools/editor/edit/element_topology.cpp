// The Mesh workspace's topology commands: collapse, remove, delete, cap, flip, hard
// and soft edges, bridge, connect, and the rest that press once.

#include "edit/element_edits.h"

#include "edit/element_edits_shared.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "edit/mesh_pose.h"
#include "edit/normal_edits.h"
#include "edit/soft_selection.h"
#include "edit/transform_pivot.h"
#include "whiteout/flakes/types.h"
#include "whiteout/vector_types.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/element_set.h>
#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/kernel.h>
#include <whiteout/models/wem/geometry/lattice.h>
#include <whiteout/models/wem/geometry/prepare.h>
#include <whiteout/models/wem/geometry/refine.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/shading.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/deform.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;
using element_detail::ModelOf;
using element_detail::Restore;
using element_detail::CaptureAndWrite;
using element_detail::Press;
using element_detail::PressOver;
using element_detail::PressOverSelection;
using element_detail::OpenAmountTool;
using element_detail::PlacesOf;
using element_detail::kDegrees;
using element_detail::SortedUnique;
using element_detail::JoinFaces;

// ---- Collapse, Remove, Delete, Cap, Flip, Hard and Soft ---------------------------------

namespace {

/// A Topology press over `TopologyMeshes`: the level's faces of each.
template <class Plan>
ToolRefusal PressOverMeshes(const ElementScope& scope, MeshLevel level, bool renumbers, Plan&& plan) {
    scope.session.Settle();
    return PressOver(
        scope, level, TopologyMeshes(scope, level), renumbers,
        [&](const ElementSelections& picks, u32 mesh, wem::Mesh& document) {
            return JoinFaces(picks, mesh, level, document);
        },
        std::forward<Plan>(plan));
}

} // namespace

ToolRefusal RunCollapse(const ElementScope& scope, MeshLevel level) {
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const wem::geom::ElementSet& set) {
        const auto points = skinning::BuildPointTable(mesh);
        auto plan = geom::PlanCollapse(mesh, points, set);
        // A pair across a gap has no selected edge. Weld just the pair, regardless of distance.
        if (level == MeshLevel::Vertex && !plan.refused() && plan.changed == 0 && set.vertices.size() == 2 &&
            points.pointOfVertex(set.vertices[0]) != points.pointOfVertex(set.vertices[1])) {
            // Opposite corners would pinch their shared polygon. Split it along
            // the pair first, and publish both steps only if the collapse succeeds.
            wem::Mesh trial = mesh;
            const auto split = geom::PlanConnectVertices(trial, points, set);
            if (!split.refused() && split.changed) {
                auto merged = geom::PlanCollapse(trial, skinning::BuildPointTable(trial), set);
                if (!merged.refused() && merged.changed)
                    mesh = std::move(trial);
                return merged;
            }
            return geom::PlanWeld(mesh, points, set, std::numeric_limits<f32>::max());
        }
        return plan;
    });
}

ToolRefusal RunDissolveLoop(const ElementScope& scope) {
    return PressOverSelection(scope, MeshLevel::Edge, true, [&](wem::Mesh& mesh, const geom::ElementSet& set) {
        auto loop = set;
        const auto points = skinning::BuildPointTable(mesh);
        if (loop.edges.size() == 1)
            loop.edges = ElementsOfDoubleClick(MeshLevel::Edge, loop.edges.front(), mesh, points);
        return geom::PlanRemove(mesh, points, loop, {.cleanVertices = true});
    });
}

ToolRefusal RunRemove(const ElementScope& scope, MeshLevel level) {
    wem::geom::RemoveParams params;
    params.cleanVertices = scope.session.ElementToolState().cleanVertices;
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const wem::geom::ElementSet& set) {
        return geom::PlanRemove(mesh, skinning::BuildPointTable(mesh), set, params);
    });
}

ToolRefusal RunDelete(const ElementScope& scope, MeshLevel level) {
    // Whole meshes go through the Mesh panel's question instead (§7.5).
    if (level == MeshLevel::Mesh)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const wem::geom::ElementSet& set) {
        return geom::PlanDelete(mesh, set);
    });
}

ToolRefusal RunFlip(const ElementScope& scope, MeshLevel level) {
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const wem::geom::ElementSet& set) {
        return geom::PlanFlip(mesh, set);
    });
}

ToolRefusal RunSharpen(const ElementScope& scope, MeshLevel level, bool hard) {
    // One command for both workspaces (EDIT_MODE_NORMALS_DESIGN.md §7): every
    // level, a border with its partner, and only the fans it changed
    // recomputed. Every edge already as asked changes nothing, and says so (HS-1).
    const NormalsSaid said = RunHardSoft(scope, level == MeshLevel::Border ? MeshLevel::Edge : level, hard, /*mirrors=*/true);
    if (!said.Refused())
        return {};
    if (std::string_view(said.key) == "edit.normals.refused.empty")
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    if (std::string_view(said.key) == "edit.normals.refused.already_hard")
        return {.viewer = ViewerRefusal::AlreadyHard};
    if (std::string_view(said.key) == "edit.normals.refused.already_soft")
        return {.viewer = ViewerRefusal::AlreadySoft};
    return {};
}

namespace element_detail {
geom::ModelPlan CapLoops(wem::Mesh& mesh, std::span<const u32> edges, bool wholeOnly) {
    wem::geom::ModelPlan made;
    const geom::Topology& topology = std::as_const(mesh).topology();
    std::vector<u8> given(topology.edgeCount(), 0);
    for (const u32 e : edges)
        if (e < given.size())
            given[e] = 1;
    // The caps renumber the edges, so every loop is held by one of its vertex
    // pairs and found again after the one before it.
    std::vector<std::pair<u32, u32>> loops;
    std::vector<u8> seen(topology.edgeCount(), 0);
    for (const u32 e : edges) {
        if (e >= topology.edgeCount() || topology.isDeleted(geom::EdgeId(e)) || seen[e] != 0)
            continue;
        const skinning::PointTable points = skinning::BuildPointTable(mesh);
        bool whole = true;
        for (const u32 other : geom::BorderLoop(mesh, points, geom::EdgeId(e)).edges)
            if (other < seen.size()) {
                seen[other] = 1;
                whole = whole && given[other] != 0;
            }
        if (whole || !wholeOnly) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            loops.emplace_back(topology.from(h).value(), topology.to(h).value());
        }
    }
    for (const auto& [a, b] : loops) {
        mesh.ensureConnectivity();
        const geom::HalfedgeId h = std::as_const(mesh).topology().findHalfedge(geom::VertexId(a), geom::VertexId(b));
        if (!h.valid())
            continue;
        const skinning::PointTable points = skinning::BuildPointTable(mesh);
        wem::geom::ModelPlan one = geom::PlanCap(mesh, points, geom::Topology::edge(h));
        if (one.refused())
            return one;
        made.changed += one.changed;
        made.changedFaces.insert(made.changedFaces.end(), one.changedFaces.begin(), one.changedFaces.end());
        made.selection.faces.insert(made.selection.faces.end(), one.selection.faces.begin(),
                                    one.selection.faces.end());
    }
    made.selection.normalise();
    return made;
}
} // namespace element_detail

ToolRefusal RunCap(const ElementScope& scope, MeshLevel level) {
    if (level != MeshLevel::Border)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // A Border selection is whole loops, and each is capped in turn: the caps
    // renumber the edges, so every loop is held by one of its vertex pairs and
    // found again after the one before it.
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const wem::geom::ElementSet& set) {
        return element_detail::CapLoops(mesh, set.edges, false);
    });
}

ToolRefusal RunInsertVertex(const ElementScope& scope, u32 mesh, u32 edge, f32 t) {
    EditSession& session = scope.session;
    session.Settle();
    LiveGesture gesture;
    gesture.level = MeshLevel::Edge;
    gesture.selectionBefore = session.ElementPicks();
    const ToolRefusal written = CaptureAndWrite(scope, {mesh}, gesture.captured);
    if (written.Refused())
        return written;
    wem::geom::ModelPlan plan = geom::PlanInsertVertex(ModelOf(session).meshes[mesh], geom::EdgeId(edge), t);
    if (plan.refused()) {
        Restore(session, gesture.captured);
        return {.model = plan.refusal};
    }
    gesture.plans.push_back(std::move(plan));
    return Press(session, std::move(gesture));
}

ToolRefusal RunDivide(const ElementScope& scope, MeshLevel level, u32 segments) {
    if (level != MeshLevel::Edge)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& set) {
        return geom::PlanDivide(mesh, set, segments);
    });
}

namespace {

// Connect emits a contiguous run per rail, sorted by new vertex id. Each
// motion points one interval forward, including on rails created backwards.
geom::ModelPlan Distribute(wem::Mesh& mesh, geom::ModelPlan plan, u32 count, const ElementTools& tools) {
    if (plan.refused() || !count || plan.motions.size() % count ||
        (tools.loopPinch == 0 && tools.loopBias == 0 && tools.loopCurve == 0))
        return plan;
    const auto& topology = std::as_const(mesh).topology();
    const auto pos = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    // Use the continuation closest to the rail at each end. Missing or
    // perpendicular neighbours leave a straight tangent at that end.
    auto bend = [&](u32 v, Vector3f outward) {
        Vector3f result{0, 0, 0};
        if (tools.loopCurve == 0 || outward.length() < 1e-8f)
            return result;
        f32 best = 0.05f;
        for (auto h : topology.voh(geom::VertexId(v))) {
            const u32 end = topology.to(h).value();
            if (std::binary_search(plan.selection.vertices.begin(), plan.selection.vertices.end(), end))
                continue;
            if ((pos[end] - pos[v]).dot(outward) <= 0)
                continue;
            for (auto next : topology.voh(geom::VertexId(end))) {
                const u32 neighbour = topology.to(next).value();
                if (std::binary_search(plan.selection.vertices.begin(), plan.selection.vertices.end(), neighbour))
                    continue;
                const auto delta = pos[neighbour] - pos[end];
                const f32 length = delta.length();
                if (length < 1e-8f)
                    continue;
                const auto continuation = delta * (outward.length() / length);
                const f32 alignment = continuation.dot(outward) / outward.dot(outward);
                if (alignment > best) {
                    best = alignment;
                    result = (outward * alignment - continuation) * 0.5f;
                }
            }
        }
        return result;
    };
    // A crack's twin rails (Q5) run over the same places: the later one takes
    // the earlier one's rows, so a curve read from neighbours on one side of the
    // crack cannot open it.
    using Ends = std::array<f32, 6>;
    const auto endsOf = [&](const geom::VertexMotion* run) {
        const Vector3f& a = run->base;
        const Vector3f& b = run[count - 1].base;
        return std::min(Ends{a.x, a.y, a.z, b.x, b.y, b.z}, Ends{b.x, b.y, b.z, a.x, a.y, a.z});
    };
    std::map<Ends, usize> runAt;
    const f32 steps = static_cast<f32>(count + 1);
    for (usize first = 0; first < plan.motions.size(); first += count) {
        auto* run = plan.motions.data() + first;
        if (const auto [seen, added] = runAt.try_emplace(endsOf(run), first); !added) {
            const auto* twin = plan.motions.data() + seen->second;
            const bool same =
                (twin[count - 1].base - twin->base).dot(run[count - 1].base - run->base) >= 0;
            for (u32 i = 0; i < count; ++i) {
                const auto& from = twin[same ? i : count - 1 - i];
                run[i].base = from.base;
                run[i].direction = from.direction;
            }
            continue;
        }
        const auto rail = run->direction * steps;
        const bool reversed = (run[count - 1].base - run->base).dot(rail) < 0;
        auto at = [&](u32 i) -> auto& { return run[reversed ? count - 1 - i : i]; };
        const auto origin = at(0).base - at(0).direction;
        const auto left = bend(at(0).vertex, rail * -1.f);
        const auto right = bend(at(count - 1).vertex, rail);
        for (u32 i = 0; i < count; ++i) {
            f32 t = (i + 1) / steps;
            // A monotone remap keeps the rows ordered even at maximum bias.
            t += tools.loopPinch * t * (1.f - t) * (1.f - 2.f * t) * 1.8f;
            if (count > 1)
                t += tools.loopBias * t * (1.f - t);
            auto& motion = at(i);
            const auto curve = (left * (1.f - t) + right * t) * (tools.loopCurve * t * (1.f - t));
            motion.base = origin + rail * t + curve;
            if (i == 0)
                plan.amountMin = std::max(plan.amountMin, -0.99f * t * steps);
            if (i == count - 1)
                plan.amountMax = std::min(plan.amountMax, 0.99f * (1.f - t) * steps);
        }
    }
    geom::ApplyAmount(mesh, plan, 0);
    return plan;
}

// Shared sides give the direction around the band. At an open end continue
// across the opposite side of the last quad, without extending the ring.
geom::ModelPlan SegmentStrip(wem::Mesh& mesh, const geom::ElementSet& strip, const geom::ConnectParams& params) {
    const geom::ModelPlan invalid{.refusal = geom::ModelRefusal::NotAdjacent};
    if (strip.faces.size() < 2)
        return invalid;
    if (!mesh.hasConnectivity() && !mesh.ensureConnectivity().ok())
        return {.refusal = geom::ModelRefusal::NoConnectivity};
    const auto& topology = std::as_const(mesh).topology();
    std::vector<u8> selected(topology.faceCount());
    for (const u32 f : strip.faces) {
        if (f >= selected.size() || topology.isDeleted(geom::FaceId(f)))
            return invalid;
        selected[f] = 1;
    }
    geom::ElementSet rails;
    for (const u32 f : strip.faces) {
        u32 sides[4];
        u32 count = 0, shared = 0;
        for (const auto h : topology.fh(geom::FaceId(f))) {
            if (count == 4)
                return invalid;
            const auto across = topology.face(geom::Topology::opposite(h));
            if (across.valid() && selected[across.value()])
                shared |= 1u << count;
            sides[count++] = geom::Topology::edge(h).value();
        }
        const bool even = (shared & 0b0101) != 0;
        const bool odd = (shared & 0b1010) != 0;
        if (count != 4 || even == odd)
            return invalid; // isolated, turning or branching
        rails.edges.push_back(sides[odd ? 1 : 0]);
        rails.edges.push_back(sides[odd ? 3 : 2]);
    }
    rails.edges = SortedUnique(std::move(rails.edges));
    auto plan = geom::PlanConnectEdges(mesh, skinning::BuildPointTable(mesh), rails, params);
    if (plan.refused())
        return plan;
    if (plan.changed != strip.faces.size() * std::max(1u, params.segments))
        return invalid; // two open ends would cut an unselected face

    const auto& result = std::as_const(mesh).topology();
    for (const u32 e : plan.selection.edges)
        for (u32 side = 0; side < 2; ++side) {
            const auto face = result.face(geom::Topology::halfedge(geom::EdgeId(e), side));
            if (face.valid())
                plan.selection.faces.push_back(face.value());
        }
    plan.selection.faces = SortedUnique(std::move(plan.selection.faces));
    plan.selection.edges.clear();
    return plan;
}

/// @p ring of @p document, which is @p mesh, with the copies' under Live Symmetry.
geom::ElementSet RingWithTwins(EditSession& session, u32 mesh, const wem::Mesh& document, geom::ElementSet ring) {
    const std::optional<geom::SymmetryLayout> layout = SymmetryIn(session, mesh, document);
    return layout ? geom::WithCopies(document, *layout, ring) : ring;
}

} // namespace

ToolRefusal RunConnect(const ElementScope& scope, MeshLevel level,
                       const wem::geom::ConnectParams& params) {
    if (level == MeshLevel::Vertex) {
        return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& set) {
            return geom::PlanConnectVertices(mesh, skinning::BuildPointTable(mesh), set);
        });
    }
    if (level == MeshLevel::Polygon) {
        const auto result = OpenAmountTool(scope, level, LiveTool::Connect,
            [&](wem::Mesh& mesh, u32 m, const geom::ElementSet& set) {
                geom::ModelPlan plan = SegmentStrip(mesh, set, params);
                MirrorPlan(scope.session, m, mesh, plan);
                return Distribute(mesh, std::move(plan), params.segments, scope.session.ElementToolState());
            });
        if (result.model == geom::ModelRefusal::NotAdjacent || result.model == geom::ModelRefusal::EmptySelection)
            return {.viewer = ViewerRefusal::NeedsQuadStrip};
        return result;
    }
    if (level != MeshLevel::Edge)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // At the Edge level the slide is an amount, so it is a preview.
    return OpenAmountTool(scope, level, LiveTool::Connect,
                          [&](wem::Mesh& mesh, u32 m, const geom::ElementSet& set) {
                              auto plan = geom::PlanConnectEdges(mesh, skinning::BuildPointTable(mesh), set, params);
                              MirrorPlan(scope.session, m, mesh, plan);
                              return Distribute(mesh, std::move(plan), params.segments, scope.session.ElementToolState());
                          });
}

ToolRefusal BeginLoopCut(const ElementScope& scope, u32 mesh, u32 edge,
                         const wem::geom::ConnectParams& params) {
    EditSession& session = scope.session;
    // The same ring again while one is open: re-plan it, as `OpenAmountTool`
    // does for the tools that go through it. The captured mesh goes back first,
    // so @p edge -- which was read off the view this gesture renumbered -- is
    // the id that is valid again.
    if (LiveGesture* open = session.LiveToChange(); open && open->tool == LiveTool::LoopCut &&
                                                    open->captured.size() == 1 &&
                                                    open->captured.front().mesh == mesh) {
        // A refusal puts back what the preview showed and leaves it open (AMT-1).
        const f32 amount = open->amount;
        wem::Mesh& document = ModelOf(session).meshes[mesh];
        wem::Mesh shown = document;
        document = *open->captured.front().before;
        if (!geom::IsModelled(document))
            geom::PrepareForModelling(document);
        document.ensureConnectivity();
        const skinning::PointTable points = skinning::BuildPointTable(document);
        const geom::ElementSet ring =
            RingWithTwins(session, mesh, document, geom::EdgeRing(document, points, geom::EdgeId(edge)));
        wem::geom::ModelPlan made = ring.edges.empty() ? wem::geom::ModelPlan{}
                                                       : geom::PlanConnectEdges(document, points, ring, params);
        MirrorPlan(session, mesh, document, made);
        if (ring.edges.empty())
            made.refusal = wem::geom::ModelRefusal::EmptySelection;
        if (made.refused()) {
            document = std::move(shown);
            return {.model = made.refusal};
        }
        open->plans[0] = Distribute(document, std::move(made), params.segments, session.ElementToolState());
        session.NoteLiveReshape(mesh);
        SetLiveAmount(session, amount);
        return {};
    }
    session.Settle();
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view)
        return {.viewer = ViewerRefusal::MeshChanged};
    // The ring the cut crosses, taken on the view before anything is written.
    const geom::ElementSet ring =
        geom::EdgeRing(view->View(ModelOf(session), mesh), view->points, geom::EdgeId(edge));
    if (ring.edges.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    LiveGesture gesture;
    // Its own tool, not Connect: a Connect re-plans from the edge selection, and
    // this one is planned over the ring of the edge that was clicked.
    gesture.tool = LiveTool::LoopCut;
    gesture.level = MeshLevel::Edge;
    gesture.selectionBefore = session.ElementPicks();
    const ToolRefusal written = CaptureAndWrite(scope, {mesh}, gesture.captured);
    if (written.Refused())
        return written;
    wem::Mesh& document = ModelOf(session).meshes[mesh];
    wem::geom::ModelPlan plan = geom::PlanConnectEdges(document, skinning::BuildPointTable(document),
                                                       RingWithTwins(session, mesh, document, ring), params);
    MirrorPlan(session, mesh, document, plan);
    plan = Distribute(document, std::move(plan), params.segments, session.ElementToolState());
    if (plan.refused()) {
        Restore(session, gesture.captured);
        return {.model = plan.refusal};
    }
    gesture.plans.push_back(std::move(plan));
    session.BeginLive(std::move(gesture), /*reshaped=*/true);
    return {};
}

ToolRefusal RunSlice(const ElementScope& scope, MeshLevel level, const wem::geom::SliceParams& params, bool fill) {
    return PressOverMeshes(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& faces) {
        wem::geom::ModelPlan plan = geom::PlanSlice(mesh, faces, params);
        if (!fill || params.mode != geom::SliceMode::Remove || plan.refused() || plan.touchedEdges.empty())
            return plan;
        wem::geom::ModelPlan caps = element_detail::CapLoops(mesh, plan.touchedEdges, true);
        if (caps.refused())
            return caps;
        plan.changed += caps.changed;
        plan.changedFaces.insert(plan.changedFaces.end(), caps.changedFaces.begin(), caps.changedFaces.end());
        plan.selection = std::move(caps.selection);
        return plan;
    });
}

ToolRefusal BeginCut(const ElementScope& scope, u32 mesh) {
    EditSession& session = scope.session;
    session.Settle();
    LiveGesture gesture;
    gesture.tool = LiveTool::Cut;
    gesture.level = session.Level();
    gesture.selectionBefore = session.ElementPicks();
    // Each segment finishes itself as it is cut, so Apply only journals what
    // the chain left: one entry for the whole cut (§3.14).
    gesture.finished = true;
    gesture.planSelects = false;
    const ToolRefusal written = CaptureAndWrite(scope, {mesh}, gesture.captured);
    if (written.Refused())
        return written;
    // The segments renumber the mesh; Apply finds the selection again where it
    // stood before the first (CUT-6).
    if (const ElementSelection* picks = gesture.selectionBefore.Find(mesh))
        gesture.places.push_back(PlacesOf(*picks, ModelOf(session).meshes[mesh]));
    else
        gesture.places.emplace_back();
    session.BeginLive(std::move(gesture), /*reshaped=*/true);
    return {};
}

ToolRefusal ReplayCut(EditSession& session, u32 mesh, std::span<const CutStep> steps) {
    const auto* live = session.Live();
    if (!live || live->tool != LiveTool::Cut || live->captured.empty() ||
        live->captured.front().mesh != mesh)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // Rebuild on a copy and publish only once. Each finish renumbers the next step's input.
    const auto& capture = live->captured.front();
    const auto& base = capture.prepared ? capture.prepared : capture.before;
    if (!base)
        return {.viewer = ViewerRefusal::MeshChanged};
    auto trial = *base;
    trial.ensureConnectivity();
    for (const auto& step : steps) {
        auto plan = geom::PlanCut(trial, step.from, step.to, step.plane);
        if (plan.refused())
            return {.model = plan.refusal};
        geom::FinishTool(trial, plan, session.ElementToolState().creaseAngle * kDegrees);
        // Each segment is mirrored as it is cut: the next one's ids are of that.
        Resymmetrize(session, mesh, trial);
    }
    ModelOf(session).meshes[mesh] = std::move(trial);
    session.NoteLiveReshape(mesh);
    return {};
}

ToolRefusal RunCutSegment(const ElementScope& scope, u32 mesh, const wem::geom::CutPoint& from,
                          const wem::geom::CutPoint& to, const Vector3f& plane, u32* end) {
    EditSession& session = scope.session;
    if (!session.HasLive())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    wem::Mesh& document = ModelOf(session).meshes[mesh];
    // On a copy: a cut can split the clicked edges before it finds it has
    // nothing to cut, and a refusal must leave the chain's mesh as it was.
    wem::Mesh cut = document;
    wem::geom::ModelPlan plan = geom::PlanCut(cut, from, to, plane);
    if (plan.refused())
        return {.model = plan.refusal};
    document = std::move(cut);
    // Finishing renumbers, and the plan's selection is renumbered with it.
    geom::FinishTool(document, plan, session.ElementToolState().creaseAngle * kDegrees);
    u32 reached = plan.selection.vertices.empty() ? wem::kInvalidIndex : plan.selection.vertices.front();
    // Live Symmetry mirrors the segment at once, and the chain goes on from
    // where it ended.
    ElementSelection at;
    if (reached != wem::kInvalidIndex)
        at.vertices.SetAll({reached});
    const SelectionPlaces place = PlacesOf(at, document);
    if (Resymmetrize(session, mesh, document)) {
        SelectAt(at, place, document);
        reached = at.vertices.Empty() ? wem::kInvalidIndex : at.vertices.Items().front();
    }
    session.NoteLiveReshape(mesh);
    if (end)
        *end = reached;
    return {};
}

// ---- The rest of the Topology group ---------------------------------------------------

wem::geom::LimitedDissolveParams DissolveParamsOf(const ElementTools& tools) {
    wem::geom::LimitedDissolveParams params;
    params.angle = tools.dissolveAngle * kDegrees;
    params.delimitFlagged = tools.dissolveFlagged;
    return params;
}

JoinCount CountToPolygons(CountInput input, const wem::geom::LimitedDissolveParams& params) {
    JoinCount count;
    for (CountInput::Mesh& mesh : input.meshes) {
        const std::vector<u32>& faces = mesh.faces.faces;
        // "of": the interior edges between two of the faces.
        const geom::Topology& topology = std::as_const(mesh.copy).topology();
        for (u32 e = 0; e < topology.edgeCount(); ++e) {
            if (topology.isDeleted(geom::EdgeId(e)) || topology.isBoundary(geom::EdgeId(e)))
                continue;
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            const u32 a = topology.face(h).value(), b = topology.face(geom::Topology::opposite(h)).value();
            if (std::binary_search(faces.begin(), faces.end(), a) && std::binary_search(faces.begin(), faces.end(), b))
                ++count.of;
        }
        wem::geom::ModelPlan plan = geom::PlanLimitedDissolve(mesh.copy, mesh.faces, params);
        if (!plan.refused()) {
            count.joined += plan.changed;
            if (!plan.dissolvedEdges.empty())
                count.going.push_back({mesh.mesh, std::move(plan.dissolvedEdges)});
        }
    }
    return count;
}

JoinCount CountToPolygons(const ElementScope& scope, MeshLevel level, const wem::geom::LimitedDissolveParams& params) {
    return CountToPolygons(TakeCountInput(scope, level), params);
}

ToolRefusal RunToPolygons(const ElementScope& scope, MeshLevel level, const wem::geom::LimitedDissolveParams& params) {
    return PressOverMeshes(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& faces) {
        return geom::PlanLimitedDissolve(mesh, faces, params);
    });
}

ToolRefusal RunRetriangulate(const ElementScope& scope, MeshLevel level) {
    return PressOverMeshes(scope, level, false, [&](wem::Mesh& mesh, const geom::ElementSet& faces) {
        return geom::PlanRetriangulate(mesh, faces);
    });
}

ToolRefusal RunSubdivide(const ElementScope& scope, MeshLevel level, const wem::geom::SubdivideParams& params) {
    if (level != MeshLevel::Mesh && level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverMeshes(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& faces) {
        return geom::PlanSubdivide(mesh, faces, params);
    });
}

ToolRefusal RunSmooth(const ElementScope& scope, MeshLevel level, const wem::geom::SmoothParams& params) {
    const auto plan = [&](wem::Mesh& mesh, const geom::ElementSet& set) { return geom::PlanSmooth(mesh, set, params); };
    if (level == MeshLevel::Vertex)
        return PressOverSelection(scope, level, false, plan);
    if (level != MeshLevel::Mesh && level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverMeshes(scope, level, false, plan);
}

ToolRefusal RunNormals(const ElementScope& scope, MeshLevel level, bool outside, f32 angle) {
    if (level != MeshLevel::Mesh && level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverMeshes(scope, level, outside, [&](wem::Mesh& mesh, const geom::ElementSet& faces) {
        wem::geom::ModelPlan plan;
        plan.renumbers = false;
        if (outside) {
            plan = geom::PlanOrientOutward(mesh, faces);
            if (plan.refused())
                return plan;
        }
        // Every face asked for is re-shaded, whether or not it turned.
        const geom::Topology& topology = std::as_const(mesh).topology();
        std::vector<u8> asked(topology.faceCount(), faces.faces.empty() ? 1 : 0);
        for (const u32 f : faces.faces)
            if (f < asked.size())
                asked[f] = 1;
        std::vector<geom::FaceId> shaded;
        for (u32 f = 0; f < topology.faceCount(); ++f)
            if (asked[f] && !topology.isDeleted(geom::FaceId(f)))
                shaded.push_back(geom::FaceId(f));
        // The angle is stated as flags on the edges between two asked faces,
        // or the next re-shade would forget it; then the flags shade.
        std::vector<geom::EdgeId> between;
        for (u32 e = 0; e < topology.edgeCount(); ++e) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            const geom::FaceId a = topology.face(h);
            const geom::FaceId b = topology.face(geom::Topology::opposite(h));
            if (a.valid() && b.valid() && asked[a.index()] && asked[b.index()])
                between.push_back(geom::EdgeId(e));
        }
        geom::MarkSharpByAngle(mesh, between, angle);
        geom::RecomputeNormals(mesh, shaded, geom::ShadingAngle(mesh));
        if (mesh.attributes.has(geom::names::kTangent, geom::Domain::Halfedge))
            geom::RecomputeTangents(mesh, shaded, 0);
        for (const geom::FaceId f : shaded)
            plan.changedFaces.push_back(f.value());
        std::sort(plan.changedFaces.begin(), plan.changedFaces.end());
        plan.changedFaces.erase(std::unique(plan.changedFaces.begin(), plan.changedFaces.end()), plan.changedFaces.end());
        return plan;
    });
}

ToolRefusal RunTriangulate(const ElementScope& scope, MeshLevel level) {
    return PressOverMeshes(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& faces) {
        return geom::PlanTriangulate(mesh, faces);
    });
}

ToolRefusal RunTurn(const ElementScope& scope, u32 mesh, u32 diagonal) {
    EditSession& session = scope.session;
    session.Settle();
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view || diagonal >= view->cast.diagonalFace.size())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const u32 face = view->cast.diagonalFace[diagonal];
    const u32 a = view->cast.diagonalVertex[diagonal * 2], b = view->cast.diagonalVertex[diagonal * 2 + 1];
    LiveGesture gesture;
    gesture.level = session.Level();
    gesture.selectionBefore = session.ElementPicks();
    gesture.renumbers = false; // rows only (§7.2)
    const ToolRefusal written = CaptureAndWrite(scope, {mesh}, gesture.captured);
    if (written.Refused())
        return written;
    wem::geom::ModelPlan plan =
        geom::PlanTurn(ModelOf(session).meshes[mesh], geom::FaceId(face), geom::VertexId(a), geom::VertexId(b));
    if (plan.refused()) {
        Restore(session, gesture.captured);
        return {.model = plan.refusal};
    }
    gesture.plans.push_back(std::move(plan));
    return Press(session, std::move(gesture));
}

ToolRefusal RunEditTriangulation(const ElementScope& scope, u32 mesh, u32 a, u32 b) {
    EditSession& session = scope.session;
    session.Settle();
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view || a >= view->points.pointCount || b >= view->points.pointCount)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // The polygon both corners are on: a member of each point, one face.
    const wem::Mesh& seen = view->View(ModelOf(session), mesh);
    const geom::Topology& topology = seen.topology();
    u32 face = wem::kInvalidIndex, va = wem::kInvalidIndex, vb = wem::kInvalidIndex;
    for (const u32 x : view->points.membersOf(a)) {
        for (const geom::FaceId f : topology.vf(geom::VertexId(x))) {
            if (!f.valid() || face != wem::kInvalidIndex)
                continue;
            for (const geom::HalfedgeId h : topology.fh(f)) {
                const u32 corner = topology.to(h).value();
                if (view->points.pointOfVertex(corner) == b) {
                    face = f.value();
                    va = x;
                    vb = corner;
                }
            }
        }
    }
    if (face == wem::kInvalidIndex)
        return {.model = wem::geom::ModelRefusal::NotOneFace};
    LiveGesture gesture;
    gesture.level = session.Level();
    gesture.selectionBefore = session.ElementPicks();
    gesture.renumbers = false; // rows only (§7.2)
    const ToolRefusal written = CaptureAndWrite(scope, {mesh}, gesture.captured);
    if (written.Refused())
        return written;
    wem::geom::ModelPlan plan = geom::PlanEditTriangulation(ModelOf(session).meshes[mesh], geom::FaceId(face),
                                                            geom::VertexId(va), geom::VertexId(vb));
    if (plan.refused()) {
        Restore(session, gesture.captured);
        return {.model = plan.refusal};
    }
    gesture.plans.push_back(std::move(plan));
    return Press(session, std::move(gesture));
}

} // namespace whiteout::flakes::edit
