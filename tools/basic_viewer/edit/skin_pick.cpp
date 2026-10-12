#include "edit/skin_pick.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/skinning/deform.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;

const SkinMeshCast kNoCast;

bool Finite(const Vector3f& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool Pickable(std::span<const u8> pickable, u32 mesh) {
    return mesh < pickable.size() && pickable[mesh] != 0;
}

std::span<const Vector3f> PositionsOf(const wem::Mesh& mesh) {
    return mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
}

/// The triangles every face is drawn as (`geom::TriangulateMesh`): what the
/// Mesh pick walks and what the renderer draws.
void DrawnFaces(const wem::Mesh& mesh, u32 vertexCount, std::vector<u32>& triangleFace,
                std::vector<u32>& triangleVertex) {
    std::vector<u32> triangles;
    std::vector<u32> faceOf;
    geom::TriangulateMesh(mesh, triangles, &faceOf);
    for (usize t = 0; t < faceOf.size(); ++t) {
        const u32 a = triangles[3 * t];
        const u32 b = triangles[3 * t + 1];
        const u32 e = triangles[3 * t + 2];
        if (a >= vertexCount || b >= vertexCount || e >= vertexCount)
            continue;
        triangleFace.push_back(faceOf[t]);
        triangleVertex.push_back(a);
        triangleVertex.push_back(b);
        triangleVertex.push_back(e);
    }
}

/// Where the pose puts every vertex of @p mesh: `DeformMesh` with the written
/// influences when the pose carries them, and the mesh's own otherwise.
std::vector<Vector3f> PosedPositions(const wem::Mesh& mesh, const SkinPose& pose, u32 index) {
    const std::span<const std::vector<geom::Influence>> written =
        index < pose.written.size()
            ? std::span<const std::vector<geom::Influence>>(pose.written[index])
            : std::span<const std::vector<geom::Influence>>{};
    return skinning::DeformMesh(mesh, pose.skin, written);
}

/// The polygon's crossing test, in NDC. A marquee is four corners, so this
/// serves both it and the lasso (§3.3).
bool InPolygon(std::span<const Vector2f> polygon, f32 x, f32 y) {
    if (polygon.size() < 3)
        return false;
    bool inside = false;
    for (usize i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
        const Vector2f& a = polygon[i];
        const Vector2f& b = polygon[j];
        if ((a.y > y) == (b.y > y))
            continue;
        const f32 at = (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x;
        if (x < at)
            inside = !inside;
    }
    return inside;
}

/// Every point of @p face, through the point table.
void PointsOfFace(const wem::Mesh& mesh, const skinning::PointTable& points, u32 face,
                  std::vector<u32>& out) {
    const geom::FaceSet& faces = mesh.faceSet();
    if (face >= faces.faceCount())
        return;
    usize corner = 0;
    for (usize f = 0; f < face; ++f)
        corner += faces.faceValence[f];
    const u32 valence = faces.faceValence[face];
    for (u32 c = 0; c < valence; ++c) {
        const u32 point = points.pointOfVertex(faces.cornerVertex[corner + c]);
        if (point != wem::kInvalidIndex)
            out.push_back(point);
    }
}

void SortUnique(std::vector<u32>& values) {
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
}

} // namespace

// ---- SkinCast ---------------------------------------------------------------

void SkinCast::Clear() {
    meshes_.clear();
    built_.clear();
    topology_ = ~0u;
    poseKey_ = ~0u;
}

bool SkinCast::Ready(u32 mesh) const {
    return mesh < built_.size() && built_[mesh] != 0 && !meshes_[mesh].Empty();
}

const SkinMeshCast& SkinCast::Of(u32 mesh) const {
    return Ready(mesh) ? meshes_[mesh] : kNoCast;
}

bool SkinCast::Update(const wem::Model& model, std::span<const u8> pickable, const SkinPose& pose, u32 numbering,
                      std::span<const u32> topology, std::span<const u32> positions) {
    const u32 count = static_cast<u32>(model.meshes.size());
    const auto at = [](std::span<const u32> counters, u32 m) { return m < counters.size() ? counters[m] : 0u; };
    // A mesh entering or leaving the pickable set changes the triangle set, so
    // it is part of what a rebuild is keyed on (§3.6).
    u32 wanted = 0;
    for (u32 m = 0; m < count; ++m)
        wanted = wanted * 2654435761u + (Pickable(pickable, m) ? 1u : 0u);
    const bool rebuild = topology_ != numbering || meshes_.size() != count || builtKey_ != wanted;
    bool moved = false;
    for (u32 m = 0; m < count && !moved && !rebuild; ++m)
        moved = at(topology, m) != meshTopology_[m] || at(positions, m) != meshPositions_[m];
    const bool refit = rebuild || moved || poseKey_ != pose.key;
    if (!refit)
        return false;

    if (rebuild) {
        meshes_.assign(count, SkinMeshCast{});
        built_.assign(count, 0);
        meshTopology_.assign(count, ~0u);
        meshPositions_.assign(count, ~0u);
        topology_ = numbering;
        builtKey_ = wanted;
    }
    for (u32 m = 0; m < count; ++m) {
        if (!Pickable(pickable, m)) {
            built_[m] = 0;
            continue;
        }
        const wem::Mesh& mesh = model.meshes[m];
        SkinMeshCast& out = meshes_[m];
        const usize before = out.posed.size();
        out.posed = PosedPositions(mesh, pose, m);
        // A geometry edit of this mesh is another set of triangles; so is a
        // vertex count that moved, whatever the keys say: a refit would keep
        // the old triangles over the new positions.
        const bool reshaped = meshTopology_[m] != at(topology, m);
        meshTopology_[m] = at(topology, m);
        meshPositions_[m] = at(positions, m);
        if (rebuild || reshaped || out.posed.size() != before || out.triangleVertex.empty()) {
            out.triangleFace.clear();
            out.triangleVertex.clear();
            DrawnFaces(mesh, static_cast<u32>(out.posed.size()), out.triangleFace,
                       out.triangleVertex);
            out.bvh.build(out.triangleVertex, out.posed);
        } else {
            // The topology has not changed, only where it is.
            out.bvh.refit(out.posed);
        }
        built_[m] = 1;
    }
    poseKey_ = pose.key;
    return true;
}

// ---- The cast ---------------------------------------------------------------

SkinHit PickSkin(const wem::Model& model, const SkinCast& cast,
                 std::span<const skinning::PointTable> points, const Matrix44f& documentToRender,
                 const Vector3f& origin, const Vector3f& direction,
                 std::span<const u8> pickable) {
    SkinHit best;
    best.distance = std::numeric_limits<f32>::max();
    // Affine, so t along the document-space ray is t along the render-space one.
    const Matrix44f toDocument = Matrix44f::inverse(documentToRender);
    const Vector3f o = ::whiteout::transform_point(origin, toDocument);
    const Vector3f d = ::whiteout::transform_normal(direction, toDocument);
    if (!Finite(o) || !Finite(d))
        return SkinHit{};

    for (u32 m = 0; m < model.meshes.size(); ++m) {
        if (!Pickable(pickable, m) || !cast.Ready(m))
            continue;
        const SkinMeshCast& mesh = cast.Of(m);
        const geom::RayHit hit = mesh.bvh.raycast(o, d, 0.0f, best.distance);
        if (!hit.hit() || hit.distance >= best.distance)
            continue;
        const u32 triangle = hit.triangle;
        if (triangle * 3 + 2 >= mesh.triangleVertex.size())
            continue;
        const u32 a = mesh.triangleVertex[triangle * 3 + 0];
        const u32 b = mesh.triangleVertex[triangle * 3 + 1];
        const u32 c = mesh.triangleVertex[triangle * 3 + 2];
        if (a >= mesh.posed.size() || b >= mesh.posed.size() || c >= mesh.posed.size())
            continue;
        const f32 w[3] = {1.0f - hit.u - hit.v, hit.u, hit.v};
        const u32 corners[3] = {a, b, c};
        // The nearest corner of the triangle IS the nearest point of the face:
        // the barycentric weight is the distance, measured on the surface.
        u32 nearest = corners[0];
        f32 heaviest = w[0];
        for (i32 k = 1; k < 3; ++k) {
            if (w[k] > heaviest) {
                heaviest = w[k];
                nearest = corners[k];
            }
        }
        best.mesh = m;
        best.face = mesh.triangleFace[triangle];
        best.vertex = nearest;
        best.point = m < points.size() ? points[m].pointOfVertex(nearest) : wem::kInvalidIndex;
        best.distance = hit.distance;
        const Vector3f& pa = mesh.posed[a];
        const Vector3f& pb = mesh.posed[b];
        const Vector3f& pc = mesh.posed[c];
        best.position = Vector3f{pa.x * w[0] + pb.x * w[1] + pc.x * w[2],
                                 pa.y * w[0] + pb.y * w[1] + pc.y * w[2],
                                 pa.z * w[0] + pb.z * w[1] + pc.z * w[2]};
    }
    return best.Hit() ? best : SkinHit{};
}

std::vector<u32> PointsOfHit(const wem::Model& model, const skinning::PointTable& points,
                             const SkinHit& hit, SkinPickMode mode) {
    std::vector<u32> out;
    if (!hit.Hit() || hit.mesh >= model.meshes.size())
        return out;
    const wem::Mesh& mesh = model.meshes[hit.mesh];
    switch (mode) {
    case SkinPickMode::Point:
        if (hit.point != wem::kInvalidIndex)
            out.push_back(hit.point);
        break;
    case SkinPickMode::Face:
        PointsOfFace(mesh, points, hit.face, out);
        break;
    case SkinPickMode::Island: {
        const u32 island = hit.face < points.faceIsland.size() ? points.faceIsland[hit.face]
                                                               : wem::kInvalidIndex;
        if (island == wem::kInvalidIndex)
            break;
        for (u32 p = 0; p < points.islandOf.size(); ++p)
            if (points.islandOf[p] == island)
                out.push_back(p);
        break;
    }
    case SkinPickMode::Mesh:
        out.resize(points.pointCount);
        for (u32 p = 0; p < points.pointCount; ++p)
            out[p] = p;
        break;
    }
    SortUnique(out);
    return out;
}

bool PointVisible(const SkinCast& cast, const skinning::PointTable& points, u32 mesh, u32 point,
                  const Vector3f& seenFrom, f32 from, const Vector3f& along) {
    if (!cast.Ready(mesh))
        return true;
    const SkinMeshCast& posed = cast.Of(mesh);
    const std::span<const u32> members = points.membersOf(point);
    if (members.empty())
        return true;
    // Every member sits at the same place; the first one speaks for the point.
    const u32 vertex = members.front();
    if (vertex >= posed.posed.size())
        return true;
    const Vector3f& at = posed.posed[vertex];
    // Orthographic, the sight line starts straight behind the point.
    const Vector3f eye = along.length_squared() > 0.0f ? at - along * (at - seenFrom).dot(along) : seenFrom;
    const Vector3f ray = at - eye;
    const f32 length = ray.length();
    if (!(length > 1e-6f))
        return true;
    // Stop a hair short of the point itself, so the faces AROUND it — which all
    // contain it — do not occlude it.
    const f32 tMax = 1.0f - 1e-3f;
    const f32 tMin = std::max(from, 1e-4f);
    if (tMin >= tMax)
        return false; // the point itself is in front of the near plane: clipped
    // Any OTHER mesh in front hides it too (§3.3: "any face that does not
    // contain it"): a Warcraft III import is a mesh per geoset, and a marquee
    // over the shield must not catch the torso behind it. A mesh that is not
    // pickable -- hidden -- is not drawn, and hides nothing.
    for (u32 other = 0; other < cast.MeshCount(); ++other) {
        if (other == mesh || !cast.Ready(other))
            continue;
        if (cast.Of(other).bvh.raycast(eye, ray, tMin, tMax).hit())
            return false;
    }
    const geom::RayHit hit = posed.bvh.raycast(eye, ray, tMin, tMax);
    if (!hit.hit())
        return true;
    // A face that contains a member of the point is the point's own surface.
    for (i32 k = 0; k < 3; ++k) {
        const u32 corner = posed.triangleVertex[hit.triangle * 3 + static_cast<u32>(k)];
        if (points.pointOfVertex(corner) == point)
            return true;
    }
    return false;
}

std::vector<SkinRegionPick> PickSkinInPolygon(const wem::Model& model, const SkinCast& cast,
                                              std::span<const skinning::PointTable> points,
                                              const Matrix44f& documentToRender,
                                              const Matrix44f& viewProjection,
                                              std::span<const Vector2f> polygon,
                                              std::span<const u8> pickable, SkinPickMode mode,
                                              bool visibleOnly, const Vector3f& eye, const Vector3f& along) {
    std::vector<SkinRegionPick> caught;
    if (polygon.size() < 3)
        return caught;
    const Matrix44f toClip = documentToRender * viewProjection;
    const auto& c = toClip.data;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        if (!Pickable(pickable, m) || !cast.Ready(m) || m >= points.size())
            continue;
        const SkinMeshCast& posed = cast.Of(m);
        const skinning::PointTable& table = points[m];
        std::vector<u32> inside;
        for (u32 p = 0; p < table.pointCount; ++p) {
            bool in = false;
            for (const u32 vertex : table.membersOf(p)) {
                if (vertex >= posed.posed.size())
                    continue;
                const Vector3f& v = posed.posed[vertex];
                const f32 x = v.x * c[0][0] + v.y * c[1][0] + v.z * c[2][0] + c[3][0];
                const f32 y = v.x * c[0][1] + v.y * c[1][1] + v.z * c[2][1] + c[3][1];
                const f32 w = v.x * c[0][3] + v.y * c[1][3] + v.z * c[2][3] + c[3][3];
                if (!(w > 1e-6f))
                    continue; // behind the eye, or on it
                if (InPolygon(polygon, x / w, y / w)) {
                    in = true;
                    break;
                }
            }
            if (!in)
                continue;
            if (visibleOnly) {
                // Where eye-to-point crosses the near plane (clip z = 0, the
                // plane `ScreenToRay` starts a pick on): clip coordinates are
                // linear along the segment, so the crossing is one division.
                f32 from = 1e-4f;
                const std::span<const u32> members = table.membersOf(p);
                if (!members.empty() && members.front() < posed.posed.size()) {
                    const Vector3f& at = posed.posed[members.front()];
                    const f32 zAt = at.x * c[0][2] + at.y * c[1][2] + at.z * c[2][2] + c[3][2];
                    const f32 zEye = eye.x * c[0][2] + eye.y * c[1][2] + eye.z * c[2][2] + c[3][2];
                    if (zAt - zEye > 1e-12f)
                        from = -zEye / (zAt - zEye);
                }
                if (!PointVisible(cast, table, m, p, eye, from, along))
                    continue;
            }
            inside.push_back(p);
        }
        if (inside.empty())
            continue;
        // What a caught point drags in with it (§3.3): a face whose centre is
        // inside, the island it belongs to, or the whole mesh.
        std::vector<u32> widened;
        switch (mode) {
        case SkinPickMode::Point:
            widened = std::move(inside);
            break;
        case SkinPickMode::Face: {
            // A face counts when every one of its points is inside: that is the
            // centre being inside, for a convex face, without a second cast.
            std::vector<u8> isIn(table.pointCount, 0);
            for (const u32 p : inside)
                isIn[p] = 1;
            const geom::FaceSet& faces = model.meshes[m].faceSet();
            usize corner = 0;
            for (usize f = 0; f < faces.faceCount(); ++f) {
                const u32 valence = faces.faceValence[f];
                bool all = valence != 0;
                for (u32 k = 0; k < valence && all; ++k) {
                    const u32 point = table.pointOfVertex(faces.cornerVertex[corner + k]);
                    all = point != wem::kInvalidIndex && isIn[point] != 0;
                }
                if (all)
                    for (u32 k = 0; k < valence; ++k)
                        widened.push_back(table.pointOfVertex(faces.cornerVertex[corner + k]));
                corner += valence;
            }
            break;
        }
        case SkinPickMode::Island: {
            std::vector<u8> islands(table.islandCount, 0);
            for (const u32 p : inside)
                if (p < table.islandOf.size() && table.islandOf[p] < islands.size())
                    islands[table.islandOf[p]] = 1;
            for (u32 p = 0; p < table.pointCount; ++p)
                if (p < table.islandOf.size() && table.islandOf[p] < islands.size() &&
                    islands[table.islandOf[p]] != 0)
                    widened.push_back(p);
            break;
        }
        case SkinPickMode::Mesh:
            widened.resize(table.pointCount);
            for (u32 p = 0; p < table.pointCount; ++p)
                widened[p] = p;
            break;
        }
        SortUnique(widened);
        if (!widened.empty())
            caught.push_back({m, std::move(widened)});
    }
    return caught;
}

std::vector<u32> VerticesOfPoints(const skinning::PointTable& points,
                                  std::span<const u32> selected) {
    std::vector<u32> out;
    for (const u32 point : selected)
        for (const u32 vertex : points.membersOf(point))
            out.push_back(vertex);
    SortUnique(out);
    return out;
}

std::vector<u32> PointsOfVertices(const skinning::PointTable& points,
                                  std::span<const u32> vertices) {
    std::vector<u32> out;
    out.reserve(vertices.size());
    for (const u32 vertex : vertices) {
        const u32 point = points.pointOfVertex(vertex);
        if (point != wem::kInvalidIndex)
            out.push_back(point);
    }
    SortUnique(out);
    return out;
}

std::vector<u32> IslandsOfPoints(const skinning::PointTable& points,
                                 std::span<const u32> selected) {
    std::vector<u8> touched(points.islandCount, 0);
    for (const u32 point : selected) {
        if (point < points.islandOf.size() && points.islandOf[point] < touched.size())
            touched[points.islandOf[point]] = 1;
    }
    std::vector<u32> out;
    for (u32 point = 0; point < points.pointCount && point < points.islandOf.size(); ++point) {
        const u32 island = points.islandOf[point];
        if (island < touched.size() && touched[island] != 0)
            out.push_back(point);
    }
    return out;
}

} // namespace whiteout::flakes::edit
