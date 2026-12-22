#include "edit/transform_pivot.h"

#include "edit/element_edits_shared.h"
#include "edit/element_view.h"

#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/topology.h>

#include <algorithm>
#include <cfloat>
#include <optional>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;

using element_detail::ModelOf;

namespace {

/// The middle of the box round the selection's points.
std::optional<Vector3f> MiddleOfBounds(const ElementScope& scope, MeshLevel level) {
    Vector3f low{FLT_MAX, FLT_MAX, FLT_MAX}, high{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (const u32 m : element_detail::MovedMeshes(scope, level)) {
        const std::vector<Vector3f>& at = scope.views.Of(m)->cast.positions;
        for (const u32 v : element_detail::VerticesOf(scope, m, level)) {
            if (v >= at.size())
                continue;
            low = {std::min(low.x, at[v].x), std::min(low.y, at[v].y), std::min(low.z, at[v].z)};
            high = {std::max(high.x, at[v].x), std::max(high.y, at[v].y), std::max(high.z, at[v].z)};
        }
    }
    if (low.x > high.x)
        return std::nullopt;
    return (low + high) * 0.5f;
}

/// The middle of the element clicked last, while it is still selected: a
/// border's is its whole loop's.
std::optional<Vector3f> MiddleOfLast(const ElementScope& scope, MeshLevel level) {
    const ElementSelections& picks = scope.session.ElementPicks();
    const u32 element = picks.primaryElement;
    const ElementSelection* selected = picks.Find(picks.primaryMesh);
    const PreparedMesh* view = scope.views.Of(picks.primaryMesh);
    if (level == MeshLevel::Mesh || !selected || !view || !selected->At(level).Contains(element))
        return std::nullopt;
    const std::vector<Vector3f>& at = view->cast.positions;
    if (level == MeshLevel::Vertex)
        return element < at.size() ? std::optional(at[element]) : std::nullopt;
    const wem::Mesh& mesh = view->View(ModelOf(scope.session), picks.primaryMesh);
    if (!mesh.hasConnectivity())
        return std::nullopt;
    const geom::Topology& topology = mesh.topology();
    std::vector<u32> round;
    if (level == MeshLevel::Polygon) {
        if (element < topology.faceCount())
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(element)))
                round.push_back(topology.from(h).value());
    } else if (element < topology.edgeCount()) {
        std::vector<u32> edges{element};
        if (level == MeshLevel::Border)
            edges = geom::BorderLoop(mesh, view->points, geom::EdgeId(element)).edges;
        for (const u32 e : edges)
            for (const u32 side : {0u, 1u})
                round.push_back(topology.from(geom::Topology::halfedge(geom::EdgeId(e), side)).value());
    }
    if (round.empty())
        return std::nullopt;
    Vector3f sum{0, 0, 0};
    for (const u32 v : round) {
        if (v >= at.size())
            return std::nullopt;
        sum = sum + at[v];
    }
    return sum * (1.0f / static_cast<f32>(round.size()));
}

constexpr const char* kPivotKeys[] = {"edit.mesh.pivot.selection", "edit.mesh.pivot.bounds",
                                      "edit.mesh.pivot.each_part", "edit.mesh.pivot.last",
                                      "edit.mesh.pivot.origin",    "edit.mesh.pivot.placed"};
constexpr const char* kPivotTips[] = {"edit.mesh.pivot.selection.tip", "edit.mesh.pivot.bounds.tip",
                                      "edit.mesh.pivot.each_part.tip", "edit.mesh.pivot.last.tip",
                                      "edit.mesh.pivot.origin.tip",    "edit.mesh.pivot.placed.tip"};
static_assert(std::size(kPivotKeys) == static_cast<usize>(PivotMode::Count));
static_assert(std::size(kPivotTips) == static_cast<usize>(PivotMode::Count));

constexpr const char* kSnapKeys[] = {"edit.mesh.snap.vertex", "edit.mesh.snap.edge", "edit.mesh.snap.midpoint",
                                     "edit.mesh.snap.center", "edit.mesh.snap.surface"};
constexpr const char* kSnapTips[] = {"edit.mesh.snap.vertex.tip", "edit.mesh.snap.edge.tip",
                                     "edit.mesh.snap.midpoint.tip", "edit.mesh.snap.center.tip",
                                     "edit.mesh.snap.surface.tip"};
static_assert(std::size(kSnapKeys) == kSnapFeatures && std::size(kSnapTips) == kSnapFeatures);

} // namespace

Vector3f PivotPoint(const ElementScope& scope, MeshLevel level, const SelectionFrame& frame,
                    const TransformPivot& pivot) {
    switch (pivot.mode) {
    case PivotMode::Bounds:
        return MiddleOfBounds(scope, level).value_or(frame.origin);
    case PivotMode::LastSelected:
        return MiddleOfLast(scope, level).value_or(frame.origin);
    case PivotMode::Origin:
        return {0, 0, 0};
    case PivotMode::Placed:
        return pivot.placed;
    default:
        return frame.origin;
    }
}

PivotMode NextPivot(PivotMode mode) {
    return static_cast<PivotMode>((static_cast<u32>(mode) + 1) % static_cast<u32>(PivotMode::Count));
}

SnapFeature NextSnap(SnapFeature feature) {
    return static_cast<SnapFeature>((static_cast<u32>(feature) + 1) % kSnapFeatures);
}

const char* PivotKey(PivotMode mode) {
    return mode < PivotMode::Count ? kPivotKeys[static_cast<usize>(mode)] : "";
}

const char* PivotTipKey(PivotMode mode) {
    return mode < PivotMode::Count ? kPivotTips[static_cast<usize>(mode)] : "";
}

const char* SnapKey(SnapFeature feature) {
    return static_cast<u32>(feature) < kSnapFeatures ? kSnapKeys[static_cast<usize>(feature)] : "";
}

const char* SnapTipKey(SnapFeature feature) {
    return static_cast<u32>(feature) < kSnapFeatures ? kSnapTips[static_cast<usize>(feature)] : "";
}

} // namespace whiteout::flakes::edit
