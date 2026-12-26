// Extrude, Border Extrude and Inset, as tools and as a Shift-drag of the gizmo
// (EDIT_MODE_MODELLING_DESIGN.md §5.3).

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
#include <whiteout/models/wem/geometry/lattice.h>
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
#include <cfloat>
#include <cmath>
#include <limits>
#include <memory>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;
using element_detail::ModelOf;
using element_detail::SelectionSetOf;
using element_detail::OpenAmountTool;
using element_detail::Twins;
using element_detail::BeginCloneDrag;
using element_detail::SortedUnique;

// ---- Extrude, Border Extrude and Inset --------------------------------------------------

namespace element_detail {

/// The level's own selection of @p mesh, as the library's set.
geom::ElementSet SelectionSetOf(const ElementSelections& picks, u32 mesh, MeshLevel level) {
    geom::ElementSet out;
    const ElementSelection* selection = picks.Find(mesh);
    if (!selection)
        return out;
    if (level == MeshLevel::Vertex)
        out.vertices = selection->vertices.Items();
    else if (level == MeshLevel::Polygon)
        out.faces = selection->polygons.Items();
    else
        out.edges = selection->At(level).Items();
    return out;
}

} // namespace element_detail

namespace {

/// Whether every edge @p level has selected, in every mesh, is a border edge.
///
/// The view's cast already answers this per edge -- it is what lights a border
/// under the pointer -- so the check costs a lookup and no rebuilt topology. An
/// edge the cast cannot speak for (a view with no connectivity, or an id past
/// its end) counts as not a border: nothing here may assume a free side it has
/// not seen.
bool EveryEdgeIsBorder(const ElementScope& scope, MeshLevel level) {
    for (const u32 m : SelectedMeshes(scope, level)) {
        const std::vector<u8>& border = scope.views.Of(m)->cast.edgeBorder;
        for (const u32 e : SelectionSetOf(scope.session.ElementPicks(), m, level).edges)
            if (e >= border.size() || border[e] == 0)
                return false;
    }
    return true;
}

} // namespace

wem::geom::ExtrudeType ExtrudeTypeOf(const ElementTools& tools) {
    return tools.extrudeType == ExtrudeKind::LocalNormal ? wem::geom::ExtrudeType::LocalNormal
           : tools.extrudeType == ExtrudeKind::ByPolygon ? wem::geom::ExtrudeType::ByPolygon
                                                         : wem::geom::ExtrudeType::Group;
}

wem::geom::InsetType InsetTypeOf(const ElementTools& tools) {
    return tools.insetType == InsetKind::ByPolygon ? wem::geom::InsetType::ByPolygon
                                                   : wem::geom::InsetType::Group;
}

Vector3f ExtrudeWay(ExtrudeAim aim, const Vector3f& custom) {
    if (aim == ExtrudeAim::Custom)
        return custom;
    Vector3f way{0.0f, 0.0f, 0.0f};
    if (aim != ExtrudeAim::Normal) {
        // +X, -X, +Y and so on, in the enum's order.
        const u32 at = static_cast<u32>(aim) - static_cast<u32>(ExtrudeAim::PlusX);
        way.data[at / 2] = at % 2 == 0 ? 1.0f : -1.0f;
    }
    return way;
}

void AimExtrude(ExtrudeAim& aim, Vector3f& custom, const Vector3f& way) {
    if (!(way.length() > 1e-9f))
        return;
    custom = way.normalized();
    aim = ExtrudeAim::Custom;
    for (u32 a = 0; a < 3; ++a)
        if (std::abs(custom.data[a]) > 1.0f - 1e-6f)
            aim = static_cast<ExtrudeAim>(static_cast<u32>(ExtrudeAim::PlusX) + a * 2 +
                                          (custom.data[a] < 0.0f ? 1u : 0u));
}

wem::geom::ExtrudeParams ExtrudeParamsOf(const ElementTools& tools) {
    wem::geom::ExtrudeParams params;
    params.type = ExtrudeTypeOf(tools);
    params.segments = std::clamp(tools.extrudeSegments, 1u, 64u);
    params.taper = tools.extrudeTaper;
    params.twist = tools.extrudeTwist;
    params.bend = tools.extrudeBend;
    params.bendToward = tools.extrudeBendToward;
    params.direction = ExtrudeWay(tools.extrudeAim, tools.extrudePicked);
    params.evenThickness = tools.extrudeEven;
    params.wallUv = static_cast<wem::geom::WallUv>(std::min(tools.extrudeWallUv, 4u));
    params.projectAxis = std::min(tools.extrudeProjectAxis, 2u);
    return params;
}

wem::geom::EdgeExtrudeParams EdgeExtrudeParamsOf(const ElementTools& tools) {
    wem::geom::EdgeExtrudeParams params;
    params.type = static_cast<wem::geom::EdgeExtrudeType>(std::min(tools.edgeType, 2u));
    params.segments = std::clamp(tools.edgeSegments, 1u, 64u);
    params.direction = ExtrudeWay(tools.edgeAim, tools.edgePicked);
    params.angle = tools.edgeAim == ExtrudeAim::Normal ? tools.edgeAngle : 0.0f;
    params.curl = tools.edgeCurl;
    params.taper = tools.edgeTaper;
    params.twist = tools.edgeTwist;
    params.bend = tools.edgeBend;
    params.bendToward = tools.edgeBendToward;
    params.evenWidth = tools.edgeEven;
    params.levelEnd = tools.edgeLevel;
    params.end = static_cast<wem::geom::EdgeExtrudeEnd>(std::min(tools.edgeEnd, 2u));
    params.wallUv = static_cast<wem::geom::WallUv>(std::min(tools.edgeWallUv, 4u));
    params.projectAxis = std::min(tools.edgeProjectAxis, 2u);
    return params;
}

wem::geom::InsetParams InsetParamsOf(const ElementTools& tools) {
    wem::geom::InsetParams params;
    params.type = InsetTypeOf(tools);
    params.even = tools.insetEven;
    params.relative = tools.insetRelative;
    params.outset = tools.insetOutset && tools.insetType == InsetKind::Group;
    params.borders = !tools.insetKeepBorders;
    params.clamp = tools.insetClamp;
    params.depth = tools.insetDepth;
    params.cornerSegments = std::min(tools.insetCorners, 16u);
    return params;
}

wem::geom::EdgeInsetParams EdgeInsetParamsOf(const ElementTools& tools) {
    wem::geom::EdgeInsetParams params;
    params.side = static_cast<wem::geom::InsetSide>(std::min(tools.insetSide, 2u));
    params.even = tools.insetEven;
    params.relative = tools.insetRelative;
    params.clamp = tools.insetClamp;
    params.depth = tools.insetEdgeDepth;
    params.segments = std::clamp(tools.insetRows, 1u, 64u);
    return params;
}

ToolRefusal BeginExtrude(const ElementScope& scope, MeshLevel level, wem::geom::ExtrudeType type) {
    wem::geom::ExtrudeParams params;
    params.type = type;
    return BeginExtrude(scope, level, params);
}

ToolRefusal BeginExtrude(const ElementScope& scope, MeshLevel level, const wem::geom::ExtrudeParams& params) {
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return OpenAmountTool(scope, level, LiveTool::Extrude,
                          [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
                              return geom::PlanExtrudeFaces(mesh, skinning::BuildPointTable(mesh), set, params);
                          });
}

/// What the open strip or edge inset leaves selected, picked in the preview's
/// own numbering, as Apply leaves it: its edges or, of a strip that ends in a
/// point, those that meet there. A cap leaves the Border level none.
static void PickStrip(EditSession& session, MeshLevel level, LiveTool tool) {
    const LiveGesture* open = session.Live();
    if (!open || open->tool != tool)
        return;
    ElementSelections& picks = session.ElementPicksToChange();
    for (usize i = 0; i < open->plans.size(); ++i) {
        const u32 mesh = open->captured[i].mesh;
        const geom::Topology& topology = ModelOf(session).meshes[mesh].topology();
        const geom::ElementSet& output = open->plans[i].selection;
        std::vector<u32> edges = output.edges;
        if (edges.empty() && !output.vertices.empty()) {
            const std::set<u32> tips(output.vertices.begin(), output.vertices.end());
            for (u32 e = 0; e < topology.edgeCount(); ++e) {
                const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
                if (!topology.isDeleted(geom::EdgeId(e)) &&
                    (tips.contains(topology.from(h).value()) || tips.contains(topology.to(h).value())))
                    edges.push_back(e);
            }
        }
        if (level == MeshLevel::Border)
            std::erase_if(edges, [&](u32 e) { return !topology.isBoundary(geom::EdgeId(e)); });
        ElementSelection& selection = picks.Of(mesh);
        selection.Clear();
        selection.At(level).SetAll(edges);
    }
}

ToolRefusal BeginExtrudeBorder(const ElementScope& scope, MeshLevel level,
                               const wem::geom::EdgeExtrudeParams& params) {
    if (level != MeshLevel::Border && level != MeshLevel::Edge)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const auto extrude = level == MeshLevel::Edge ? geom::PlanExtrudeEdges : geom::PlanExtrudeBorder;
    const ToolRefusal opened = OpenAmountTool(scope, level, LiveTool::ExtrudeBorder,
                                              [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
                                                  return extrude(mesh, skinning::BuildPointTable(mesh), set, params);
                                              });
    PickStrip(scope.session, level, LiveTool::ExtrudeBorder);
    return opened;
}

ToolRefusal BeginInset(const ElementScope& scope, MeshLevel level, wem::geom::InsetType type) {
    wem::geom::InsetParams params;
    params.type = type;
    return BeginInset(scope, level, params);
}

ToolRefusal BeginInset(const ElementScope& scope, MeshLevel level, const wem::geom::InsetParams& params) {
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const ToolRefusal opened = OpenAmountTool(scope, level, LiveTool::Inset,
                                              [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
                                                  return geom::PlanInset(mesh, skinning::BuildPointTable(mesh), set,
                                                                         params);
                                              });
    // Regions that close round -- a whole box -- have no border to inset from,
    // and the kernel counts them left: all of them, and nothing is open (INS-5).
    const LiveGesture* open = scope.session.Live();
    if (opened.Refused() || !open || open->tool != LiveTool::Inset)
        return opened;
    for (const wem::geom::ModelPlan& plan : open->plans)
        if (plan.changed > 0 || !plan.motions.empty())
            return opened;
    scope.session.CancelLive();
    return {.viewer = ViewerRefusal::InsetClosed};
}

/// The edges of @p mesh between the vertices each of @p ends names, ascending.
static std::vector<u32> EdgesBetween(const wem::Mesh& mesh, const std::vector<std::array<u32, 2>>& ends) {
    const geom::Topology& topology = mesh.topology();
    std::vector<u32> edges;
    for (const auto& [a, b] : ends) {
        geom::HalfedgeId h = topology.findHalfedge(geom::VertexId(a), geom::VertexId(b));
        if (!h.valid())
            h = topology.findHalfedge(geom::VertexId(b), geom::VertexId(a));
        if (h.valid())
            edges.push_back(geom::Topology::edge(h).value());
    }
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    return edges;
}

ToolRefusal BeginInsetEdges(const ElementScope& scope, MeshLevel level, const wem::geom::EdgeInsetParams& params) {
    if (level != MeshLevel::Border && level != MeshLevel::Edge)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const ToolRefusal opened =
        OpenAmountTool(scope, level, LiveTool::Inset, [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
            // A rim renumbers the edges and never the vertices they run between.
            std::vector<std::array<u32, 2>> ends;
            if (level == MeshLevel::Border) {
                const geom::Topology& topology = std::as_const(mesh).topology();
                for (const u32 e : set.edges) {
                    const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
                    ends.push_back({topology.from(h).value(), topology.to(h).value()});
                }
            }
            wem::geom::ModelPlan plan = geom::PlanInsetEdges(mesh, skinning::BuildPointTable(mesh), set, params);
            if (level == MeshLevel::Border && !plan.refused())
                plan.selection.edges = EdgesBetween(std::as_const(mesh), ends);
            return plan;
        });
    PickStrip(scope.session, level, LiveTool::Inset);
    return opened;
}

wem::geom::PokeParams PokeParamsOf(const ElementTools& tools) {
    wem::geom::PokeParams params;
    params.segments = std::clamp(tools.pokeSegments, 1u, 64u);
    params.taper = tools.pokeTaper;
    params.twist = tools.pokeTwist;
    params.bend = tools.pokeBend;
    params.bendToward = tools.pokeBendToward;
    params.offset = tools.pokeOffset;
    return params;
}

ToolRefusal BeginPoke(const ElementScope& scope, MeshLevel level, const wem::geom::PokeParams& params) {
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return OpenAmountTool(scope, level, LiveTool::Poke,
                          [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
                              return geom::PlanPoke(mesh, set, params);
                          });
}

wem::geom::ChamferParams ChamferParamsOf(const ElementTools& tools, MeshLevel level) {
    wem::geom::ChamferParams params;
    params.open = level == MeshLevel::Vertex && tools.chamferOpen;
    params.profile = tools.chamferProfile;
    if (level == MeshLevel::Edge)
        params.segments = std::max(1u, tools.chamferSegments);
    return params;
}

// A border has only one side. Keep its outline and cut strips into the
// adjacent quads, using Connect's corner and skin interpolation.
static geom::ModelPlan ChamferBorder(wem::Mesh& mesh, const skinning::PointTable& points,
                                    const geom::ElementSet& set, u32 segments) {
    using Top = geom::Topology;
    const auto& top = std::as_const(mesh).topology();
    const geom::ModelPlan invalid{.refusal = geom::ModelRefusal::BorderEdgeChamfer};
    geom::ElementSet rails;
    std::set<u32> rim;
    for (u32 e : set.edges) {
        auto h = Top::halfedge(geom::EdgeId(e), 0);
        if (!top.face(h).valid())
            h = Top::opposite(h);
        if (!top.face(h).valid() || top.next(top.next(h)) == h ||
            top.next(top.next(top.next(top.next(h)))) != h)
            return invalid;
        rim.insert(top.from(h).value());
        rim.insert(top.to(h).value());
        rails.edges.push_back(Top::edge(top.prev(h)).value());
        rails.edges.push_back(Top::edge(top.next(h)).value());
    }
    rails.edges = SortedUnique(std::move(rails.edges));
    for (u32 e : rails.edges) {
        auto h = Top::halfedge(geom::EdgeId(e), 0);
        if (rim.contains(top.from(h).value()) == rim.contains(top.to(h).value()))
            return invalid;
    }
    // Connect cuts a rail's crack twins too (Q5), each in a run of its own that
    // starts at the rim's point on its side of the crack.
    std::set<u32> rimPoints;
    for (u32 v : rim)
        rimPoints.insert(points.pointOfVertex(v));
    const auto onRim = [&](u32 v) { return rimPoints.contains(points.pointOfVertex(v)); };
    const auto before = std::make_shared<wem::Mesh>(mesh);
    const u32 count = std::clamp(segments, 1u, 64u);
    auto plan = geom::PlanConnectEdges(mesh, points, rails, {.segments = count});
    if (plan.refused() || plan.changed != count * set.edges.size() ||
        plan.motions.size() < count * rails.edges.size() || plan.motions.size() % count != 0) {
        mesh = *before;
        return invalid;
    }
    plan.unchangedAtZero = before;
    plan.amountMin = 0;
    plan.amountMax = FLT_MAX;
    const auto& built = std::as_const(mesh).topology();
    const auto pos = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    for (usize i = 0; i < plan.motions.size(); i += count) {
        auto* run = plan.motions.data() + i;
        u32 start = ~0u;
        for (u32 k : {0u, count - 1})
            for (auto h : built.voh(geom::VertexId(run[k].vertex)))
                if (onRim(built.to(h).value()))
                    start = built.to(h).value();
        const f32 length = run->direction.length() * (count + 1);
        if (start == ~0u || length < 1e-7f) {
            mesh = *before;
            return invalid;
        }
        plan.amountMax = std::min(plan.amountMax, length * 0.99f);
        for (u32 j = 0; j < count; ++j) {
            run[j].direction = (run[j].base - pos[start]) * ((count + 1.f) / (count * length));
            run[j].base = pos[start];
        }
    }
    geom::ApplyAmount(mesh, plan, 0);
    return plan;
}

ToolRefusal BeginChamfer(const ElementScope& scope, MeshLevel level, const wem::geom::ChamferParams& params) {
    if (level != MeshLevel::Edge && level != MeshLevel::Vertex)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return OpenAmountTool(scope, level, LiveTool::Chamfer,
                          [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
                              const skinning::PointTable points = skinning::BuildPointTable(mesh);
                              if (level == MeshLevel::Vertex)
                                  return geom::PlanChamferVertices(mesh, points, set, params);
                              if (!set.edges.empty() && std::ranges::all_of(set.edges, [&](u32 e) {
                                      return std::as_const(mesh).topology().isBoundary(geom::EdgeId(e));
                                  }))
                                  return ChamferBorder(mesh, points, set, params.segments);
                              // A unit offset on both sides spans the difference
                              // between the inward unit vectors in the two face planes.
                              f32 width = 1.f;
                              if (scope.session.ElementToolState().chamferWidth) {
                                  const auto& topology = std::as_const(mesh).topology();
                                  const auto pos = mesh.attributes.get<const Vector3f>(
                                      geom::names::kPosition, geom::Domain::Vertex);
                                  for (u32 e : set.edges) {
                                      if (topology.isBoundary(geom::EdgeId(e)))
                                          continue;
                                      Vector3f across{0, 0, 0};
                                      for (u32 side = 0; side < 2; ++side) {
                                          auto h = geom::Topology::halfedge(geom::EdgeId(e), side);
                                          const auto a = pos[topology.from(h).value()];
                                          auto d = pos[topology.to(h).value()] - a;
                                          d = d * (1.f / std::max(1e-10f, d.length()));
                                          auto v = pos[topology.from(topology.prev(h)).value()] - a;
                                          v = v - d * v.dot(d);
                                          across = across + v * ((side ? -1.f : 1.f) / std::max(1e-10f, v.length()));
                                      }
                                      width = std::max(1e-4f, across.length());
                                      break;
                                  }
                              }
                              auto plan = geom::PlanChamferEdges(mesh, points, set, params);
                              if (!plan.refused() && width != 1.f) {
                                  for (auto& motion : plan.motions)
                                      motion.direction = motion.direction * (1.f / width);
                                  plan.amountMax *= width;
                              }
                              return plan;
                          });
}

std::pair<f32, f32> LiveAmountRange(const EditSession& session) {
    const LiveGesture* open = session.Live();
    if (!open || open->plans.empty())
        return {0.0f, 0.0f};
    f32 low = -FLT_MAX;
    f32 high = FLT_MAX;
    for (const wem::geom::ModelPlan& plan : open->plans) {
        low = std::max(low, plan.amountMin);
        high = std::min(high, plan.amountMax);
    }
    return {low, high};
}

ToolRefusal BeginHinge(const ElementScope& scope, MeshLevel level, u32 hingeMesh, u32 hingeEdge) {
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // One mesh, and the hinge's: a swing about an edge of one mesh has nothing
    // to say to polygons selected in another.
    const std::vector<u32> meshes = SelectedMeshes(scope, level);
    if (meshes.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    if (meshes.size() != 1 || meshes.front() != hingeMesh)
        return {.model = wem::geom::ModelRefusal::DifferentMeshes};
    // One axis swings one side: the copies take the hinge when it lands.
    return OpenAmountTool(
        scope, level, LiveTool::Hinge,
        [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
            return geom::PlanHingeFaces(mesh, skinning::BuildPointTable(mesh), set, hingeEdge);
        },
        Twins::None);
}

ToolRefusal BeginExtrudeDrag(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 primaryMesh,
                             u32 primaryVertex) {
    drag = {};
    // The levels with something to clone (§5.3 rule 5); the rest are the
    // caller's move.
    if (level != MeshLevel::Polygon && level != MeshLevel::Border && level != MeshLevel::Edge)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const auto extrude = level == MeshLevel::Edge ? geom::PlanExtrudeEdges : geom::PlanExtrudeBorder;
    // Group, always (rule 2): the selection cloned as one block. The direction
    // the plan aims along goes unused -- the drag is the direction -- so its
    // Local Normal fallback changes nothing here.
    return BeginCloneDrag(scope, level, drag, DragKind::Clone, primaryMesh, primaryVertex,
                          [&](wem::Mesh& mesh, u32, const geom::ElementSet& chosen) {
                              return level == MeshLevel::Polygon
                                         ? geom::PlanExtrudeFaces(
                                               mesh, skinning::BuildPointTable(mesh), chosen,
                                               {.type = wem::geom::ExtrudeType::Group})
                                         : extrude(mesh, skinning::BuildPointTable(mesh), chosen, {});
                          });
}

ToolRefusal BeginHingeDrag(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 hingeMesh, u32 hinge,
                           const Vector3f& axis, u32 primaryMesh, u32 primaryVertex) {
    drag = {};
    if (level != MeshLevel::Polygon && level != MeshLevel::Border && level != MeshLevel::Edge)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    if (level == MeshLevel::Edge && !EveryEdgeIsBorder(scope, level))
        return {.viewer = ViewerRefusal::NeedsBorderEdges};
    // A mesh that is not the hinge's has no hinge at all, and refuses: a swing
    // is about one edge of one mesh (rule 11).
    return BeginCloneDrag(scope, level, drag, DragKind::Hinge, primaryMesh, primaryVertex,
                          [&](wem::Mesh& mesh, u32 m, const geom::ElementSet& chosen) {
                              const u32 at = m == hingeMesh ? hinge : wem::kInvalidIndex;
                              return level == MeshLevel::Polygon
                                         ? geom::PlanHingeFaces(mesh, skinning::BuildPointTable(mesh), chosen, at)
                                         : geom::PlanHingeBorder(mesh, skinning::BuildPointTable(mesh), chosen,
                                                                 at, axis);
                          }, Twins::None);
}

bool HingeByTurn(const ElementScope& scope, const Matrix44f& turn, u32* mesh, u32* edge) {
    const wem::Model& model = ModelOf(scope.session);
    struct Side {
        u32 mesh;
        u32 edge;
        Vector3f middle;
    };
    std::vector<Side> sides;
    // Twice the selection's area along its normal (Newell's sum), so a large
    // face counts for more than a sliver; and twice its area, whatever way
    // each face looks.
    Vector3f normal{0, 0, 0};
    f32 area = 0.0f;
    for (const u32 m : SelectedMeshes(scope, MeshLevel::Polygon)) {
        const PreparedMesh* view = scope.views.Of(m);
        const ElementSelection* picks = scope.session.ElementPicks().Find(m);
        if (!view || !picks)
            continue;
        const wem::Mesh& viewed = view->View(model, m);
        if (!viewed.hasConnectivity())
            continue;
        const geom::Topology& topology = viewed.topology();
        const std::span<const Vector3f> pos = view->cast.positions;
        std::vector<u8> chosen(topology.faceCount(), 0);
        for (const u32 f : picks->polygons.Items())
            if (f < chosen.size())
                chosen[f] = 1;
        for (const u32 f : picks->polygons.Items()) {
            if (f >= chosen.size() || topology.isDeleted(geom::FaceId(f)))
                continue;
            Vector3f face{0, 0, 0};
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                const u32 a = topology.from(h).value();
                const u32 b = topology.to(h).value();
                if (a >= pos.size() || b >= pos.size())
                    continue;
                face = face + ::whiteout::cross(pos[a], pos[b]);
                const geom::FaceId across = topology.face(geom::Topology::opposite(h));
                if (!across.valid() || across.value() >= chosen.size() || chosen[across.value()] == 0)
                    sides.push_back({m, geom::Topology::edge(h).value(), (pos[a] + pos[b]) * 0.5f});
            }
            normal = normal + face;
            area += face.length();
        }
    }
    // A band round a limb looks every way at once: it has no outside to swing
    // out of.
    if (sides.empty() || !(normal.length() > 0.25f * area))
        return false;
    normal = normal.normalized();
    f32 deepest = std::numeric_limits<f32>::max();
    f32 highest = -std::numeric_limits<f32>::max();
    f32 farthest = 0.0f;
    usize at = 0;
    for (usize i = 0; i < sides.size(); ++i) {
        const Vector3f moved = ::whiteout::transform_point(sides[i].middle, turn) - sides[i].middle;
        const f32 lift = moved.dot(normal);
        if (lift < deepest) {
            deepest = lift;
            at = i;
        }
        highest = std::max(highest, lift);
        farthest = std::max(farthest, moved.length());
    }
    // A spin about the normal moves every side along the surface: no side is
    // taken in further than another, and none is the hinge.
    if (highest - deepest <= 0.1f * farthest)
        return false;
    *mesh = sides[at].mesh;
    *edge = sides[at].edge;
    return true;
}

ToolRefusal BeginInsetDrag(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 primaryMesh,
                           u32 primaryVertex) {
    drag = {};
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return BeginCloneDrag(scope, level, drag, DragKind::Inset, primaryMesh, primaryVertex,
                          [&](wem::Mesh& mesh, u32, const geom::ElementSet& chosen) {
                              return geom::PlanInset(mesh, skinning::BuildPointTable(mesh), chosen,
                                                     {.type = wem::geom::InsetType::Group});
                          });
}

f32 SetLiveAmount(EditSession& session, f32 amount) {
    LiveGesture* open = session.LiveToChange();
    if (!open || open->plans.empty())
        return 0.0f;
    const auto [low, high] = LiveAmountRange(session);
    const f32 clamped = std::clamp(amount, low, high);
    wem::Model& model = ModelOf(session);
    for (usize i = 0; i < open->captured.size() && i < open->plans.size(); ++i) {
        const u32 mesh = open->captured[i].mesh;
        if (mesh >= model.meshes.size())
            continue;
        // Every amount is placed from the plan's own bases, so setting one is
        // the same whatever came before it.
        geom::ApplyAmount(model.meshes[mesh], open->plans[i], clamped);
        if (!open->finished)
            geom::PreviewCreases(model.meshes[mesh], open->plans[i], FinishAngle(session, *open));
        session.NoteLiveWrite(mesh);
    }
    open->amount = clamped;
    return clamped;
}

} // namespace whiteout::flakes::edit
