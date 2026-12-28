#include "edit/mesh_pick.h"

#include "edit/derived_value.h"
#include "edit/drag_region.h"
#include "edit/edit_scope.h"
#include "edit/edit_session.h"
#include "edit/profile_mask.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/bvh.h>
#include <whiteout/models/wem/geometry/triangulation.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

bool Finite(f32 v) {
    return std::isfinite(v);
}

/// The slab test against a document-space box: whether the ray can reach it at
/// all. A box that states nothing (min past max) never rejects.
bool RayReachesBox(const Vector3f& o, const Vector3f& d, const wem::Extent& box) {
    const f32 lo[3] = {box.minimum.x, box.minimum.y, box.minimum.z};
    const f32 hi[3] = {box.maximum.x, box.maximum.y, box.maximum.z};
    const f32 origin[3] = {o.x, o.y, o.z};
    const f32 dir[3] = {d.x, d.y, d.z};
    f32 enter = 0.0f;
    f32 leave = std::numeric_limits<f32>::max();
    for (i32 k = 0; k < 3; ++k) {
        if (!(lo[k] <= hi[k]))
            return true;
        // A little slack: a face lying on the box's own plane must not be lost.
        const f32 pad = 1e-4f * (1.0f + std::abs(hi[k] - lo[k]));
        const f32 a = lo[k] - pad;
        const f32 b = hi[k] + pad;
        if (std::abs(dir[k]) < 1e-30f) {
            if (origin[k] < a || origin[k] > b)
                return false;
            continue;
        }
        f32 t0 = (a - origin[k]) / dir[k];
        f32 t1 = (b - origin[k]) / dir[k];
        if (t0 > t1)
            std::swap(t0, t1);
        enter = std::max(enter, t0);
        leave = std::min(leave, t1);
        if (enter > leave)
            return false;
    }
    return true;
}

/// Möller–Trumbore, either side. False for a miss, a ray parallel to the
/// plane, and anything that came out non-finite (a grazing ray's division).
bool RayTriangle(const Vector3f& o, const Vector3f& d, const Vector3f& v0, const Vector3f& v1,
                 const Vector3f& v2, f32& t, f32& u, f32& v) {
    const Vector3f e1 = v1 - v0;
    const Vector3f e2 = v2 - v0;
    const Vector3f p = ::whiteout::cross(d, e2);
    const f32 det = (e1).dot(p);
    if (!Finite(det) || std::abs(det) < 1e-20f)
        return false;
    const f32 inv = 1.0f / det;
    const Vector3f s = o - v0;
    u = (s).dot(p) * inv;
    if (!Finite(u) || u < 0.0f || u > 1.0f)
        return false;
    const Vector3f q = ::whiteout::cross(s, e1);
    v = (d).dot(q) * inv;
    if (!Finite(v) || v < 0.0f || u + v > 1.0f)
        return false;
    t = (e2).dot(q) * inv;
    return Finite(t) && t > 0.0f;
}

bool Pickable(std::span<const u8> pickable, u32 mesh) {
    return mesh < pickable.size() && pickable[mesh] != 0;
}

std::span<const Vector3f> RestPositions(const wem::Mesh& mesh) {
    return mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
}

/// @p m's positions as the view shows them: @p posed's entry where it has one
/// a vertex long, the document's own otherwise.
std::span<const Vector3f> SeenPositions(const wem::Model& model, u32 m,
                                        std::span<const std::vector<Vector3f>> posed) {
    const std::span<const Vector3f> rest = RestPositions(model.meshes[m]);
    if (m < posed.size() && posed[m].size() == rest.size())
        return posed[m];
    return rest;
}

wem::Extent BoxOf(std::span<const Vector3f> positions) {
    constexpr f32 kBig = std::numeric_limits<f32>::max();
    wem::Extent box;
    box.minimum = Vector3f{kBig, kBig, kBig};
    box.maximum = Vector3f{-kBig, -kBig, -kBig};
    for (const Vector3f& p : positions) {
        box.minimum = Vector3f{std::min(box.minimum.x, p.x), std::min(box.minimum.y, p.y),
                               std::min(box.minimum.z, p.z)};
        box.maximum = Vector3f{std::max(box.maximum.x, p.x), std::max(box.maximum.y, p.y),
                               std::max(box.maximum.z, p.z)};
    }
    return box;
}

/// A mesh at rest: the triangles it is drawn as, and the tree over them.
struct RestCast {
    std::vector<u32> faceOf; ///< Per triangle: the face slot.
    wem::geom::TriangleBvh tree;
};

RestCast CastAtRest(const wem::Mesh& mesh) {
    const std::span<const Vector3f> positions = RestPositions(mesh);
    std::vector<u32> triangles;
    RestCast cast;
    wem::geom::TriangulateMesh(mesh, triangles, &cast.faceOf);
    // What a file can hold and no ray hits: a corner that is no vertex, or one
    // that is nowhere.
    const auto stands = [&](u32 v) {
        return v < positions.size() && Finite(positions[v].x) && Finite(positions[v].y) && Finite(positions[v].z);
    };
    usize kept = 0;
    for (usize t = 0; t < cast.faceOf.size(); ++t) {
        const u32 a = triangles[3 * t], b = triangles[3 * t + 1], c = triangles[3 * t + 2];
        if (!stands(a) || !stands(b) || !stands(c))
            continue;
        triangles[3 * kept] = a;
        triangles[3 * kept + 1] = b;
        triangles[3 * kept + 2] = c;
        cast.faceOf[kept++] = cast.faceOf[t];
    }
    triangles.resize(3 * kept);
    cast.faceOf.resize(kept);
    cast.tree.build(triangles, positions);
    return cast;
}

/// The counters a mesh's shape moves with.
struct ShapeKey {
    u32 meshes = 0;
    u32 topology = 0;
    u32 positions = 0;
    bool operator==(const ShapeKey&) const = default;
};
/// Per mesh of a session.
struct RestCasts {
    std::vector<DerivedValue<ShapeKey, RestCast>> of;
};

/// Below this many faces, trying each is as quick as asking a tree.
constexpr usize kTreeFaces = 1024;

/// Mesh @p m's, null until there is one; @p wanted has it made.
const RestCast* RestCastOf(EditSession& session, u32 m, bool wanted) {
    auto& casts = session.State<RestCasts>().of;
    const std::vector<wem::Mesh>& meshes = session.Document().models[session.ModelIndex()].meshes;
    casts.resize(meshes.size());
    const ShapeKey key{session.MeshNumbering(), session.TopologyNumbering(m), session.PositionNumbering(m)};
    const auto shown =
        wanted ? casts[m].Latest(key, session.Workers(), [&] { return meshes[m]; },
                                 [](const wem::Mesh& mesh) { return CastAtRest(mesh); })
               : casts[m].Last(key);
    return shown.fresh ? shown.value : nullptr;
}

/// `PickMesh`, through @p session's trees where @p model is its own.
MeshHit Cast(const wem::Model& model, EditSession* session, const Matrix44f& documentToRender, const Vector3f& origin,
             const Vector3f& direction, std::span<const u8> pickable, std::span<const std::vector<Vector3f>> posed,
             std::span<const std::vector<u8>> sections) {
    MeshHit best;
    best.distance = std::numeric_limits<f32>::max();
    // Affine, so t along the document-space ray is t along the render-space one.
    const Matrix44f toDocument = Matrix44f::inverse(documentToRender);
    const Vector3f o = ::whiteout::transform_point(origin, toDocument);
    const Vector3f d = ::whiteout::transform_normal(direction, toDocument);
    if (!Finite(o.x) || !Finite(o.y) || !Finite(o.z) || !Finite(d.x) || !Finite(d.y) || !Finite(d.z))
        return MeshHit{};

    for (u32 m = 0; m < model.meshes.size(); ++m) {
        if (!Pickable(pickable, m))
            continue;
        const wem::Mesh& mesh = model.meshes[m];
        const std::span<const Vector3f> positions = SeenPositions(model, m, posed);
        const wem::geom::FaceSet& faces = mesh.faceSet();
        const std::span<const u8> hitIn = m < sections.size() ? std::span<const u8>(sections[m]) : std::span<const u8>();
        const bool treed = session && faces.faceCount() >= kTreeFaces &&
                           positions.data() == RestPositions(mesh).data() &&
                           std::find(hitIn.begin(), hitIn.end(), u8{0}) == hitIn.end();
        const RestCast* cast = treed ? RestCastOf(*session, m, false) : nullptr;
        if (!cast) {
            if (!RayReachesBox(o, d, BoxOf(positions)))
                continue;
            if (treed)
                cast = RestCastOf(*session, m, true);
        }
        if (cast) {
            const wem::geom::RayHit hit =
                cast->tree.raycast(o, d, std::numeric_limits<f32>::min(), best.distance);
            if (hit.hit() && hit.distance < best.distance) {
                best.mesh = m;
                best.face = cast->faceOf[hit.triangle];
                best.bary = Vector3f{1.0f - hit.u - hit.v, hit.u, hit.v};
                best.distance = hit.distance;
            }
            continue;
        }
        const std::vector<u32> slots = wem::geom::FaceSetSlots(mesh);
        const std::span<const u32> sectionOf = mesh.faceSections();
        std::vector<u32> cut;
        usize corner = 0;
        for (usize f = 0; f < faces.faceCount(); ++f) {
            const u32 valence = faces.faceValence[f];
            const std::span<const u32> loop(faces.cornerVertex.data() + corner, valence);
            corner += valence;
            // With no section layer, every face is section 0's.
            const u32 section = slots[f] < sectionOf.size() ? sectionOf[slots[f]] : 0;
            if (section < hitIn.size() && hitIn[section] == 0)
                continue;
            // The triangles the face is drawn as, so the pick lands where the
            // picture is: a fan hits a concave polygon's notch.
            cut.clear();
            wem::geom::TriangulateFace(loop, positions, mesh.triangulation.row(slots[f]), cut);
            for (usize k = 0; k + 2 < cut.size(); k += 3) {
                const u32 a = loop[cut[k]];
                const u32 b = loop[cut[k + 1]];
                const u32 e = loop[cut[k + 2]];
                if (a >= positions.size() || b >= positions.size() || e >= positions.size())
                    continue;
                f32 t = 0.0f, u = 0.0f, v = 0.0f;
                if (!RayTriangle(o, d, positions[a], positions[b], positions[e], t, u, v))
                    continue;
                if (t < best.distance) {
                    best.mesh = m;
                    best.face = slots[f];
                    best.bary = Vector3f{1.0f - u - v, u, v};
                    best.distance = t;
                }
            }
        }
    }
    if (!best.Hit())
        return MeshHit{};
    return best;
}

} // namespace

wem::Extent MeshRestBox(const wem::Model& model, u32 mesh) {
    if (mesh >= model.meshes.size())
        return BoxOf({});
    return BoxOf(RestPositions(model.meshes[mesh]));
}

MeshHit PickMesh(const wem::Model& model, const Matrix44f& documentToRender, const Vector3f& origin,
                 const Vector3f& direction, std::span<const u8> pickable,
                 std::span<const std::vector<Vector3f>> posed, std::span<const std::vector<u8>> sections) {
    return Cast(model, nullptr, documentToRender, origin, direction, pickable, posed, sections);
}

MeshHit PickMesh(EditSession& session, const Matrix44f& documentToRender, const Vector3f& origin,
                 const Vector3f& direction, std::span<const u8> pickable,
                 std::span<const std::vector<Vector3f>> posed, std::span<const std::vector<u8>> sections) {
    return Cast(session.Document().models[session.ModelIndex()], &session, documentToRender, origin, direction,
                pickable, posed, sections);
}

std::vector<u32> PickMeshesInRect(const wem::Model& model, const Matrix44f& documentToRender,
                                  const Matrix44f& viewProjection, Vector2f ndcMin, Vector2f ndcMax,
                                  std::span<const u8> pickable) {
    const Vector2f corners[4] = {ndcMin, {ndcMax.x, ndcMin.y}, ndcMax, {ndcMin.x, ndcMax.y}};
    return PickMeshesInPolygon(model, documentToRender, viewProjection, corners, pickable);
}

std::vector<u32> PickMeshesInPolygon(const wem::Model& model, const Matrix44f& documentToRender,
                                     const Matrix44f& viewProjection, std::span<const Vector2f> polygon,
                                     std::span<const u8> pickable, std::span<const std::vector<Vector3f>> posed) {
    std::vector<u32> caught;
    const Matrix44f toClip = documentToRender * viewProjection;
    const DragRegion area(polygon);
    if (area.Empty())
        return caught;
    std::vector<ClipPoint> clip;
    std::vector<Vector2f> ring;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        if (!Pickable(pickable, m))
            continue;
        const wem::Mesh& mesh = model.meshes[m];
        const std::span<const Vector3f> positions = SeenPositions(model, m, posed);
        // A section no profile draws is nothing on screen to catch (MSH-2):
        // with one, only the drawn faces' points count.
        const std::span<const u32> sectionOf = mesh.faceSections();
        const auto drawn = [&](usize f) {
            const u32 s = f < sectionOf.size() ? sectionOf[f] : 0u;
            return s >= mesh.sections.size() || mesh.sections[s].profiles != wem::kNoProfiles;
        };
        const bool everyDrawn = std::all_of(mesh.sections.begin(), mesh.sections.end(), [](const wem::MeshSection& s) {
            return s.profiles != wem::kNoProfiles;
        });
        bool in = false;
        for (const Vector3f& p : everyDrawn ? positions : std::span<const Vector3f>()) {
            Vector2f ndc;
            if (FrontPoint(ToClipPoint(toClip, p), ndc) && area.Contains(ndc)) {
                in = true;
                break;
            }
        }
        // Or a face the rectangle meets with no vertex of it inside: a drag
        // across one large face.
        const wem::geom::FaceSet& faces = mesh.faceSet();
        usize corner = 0;
        for (usize f = 0; f < faces.faceCount() && !in; ++f) {
            const std::span<const u32> loop(faces.cornerVertex.data() + corner, faces.faceValence[f]);
            corner += loop.size();
            if (!drawn(f))
                continue;
            if (!everyDrawn)
                for (const u32 v : loop) {
                    Vector2f ndc;
                    if (v < positions.size() && FrontPoint(ToClipPoint(toClip, positions[v]), ndc) && area.Contains(ndc))
                        in = true;
                }
            if (in)
                break;
            clip.clear();
            for (const u32 v : loop)
                if (v < positions.size())
                    clip.push_back(ToClipPoint(toClip, positions[v]));
            if (clip.size() != loop.size())
                continue;
            FrontNdc(clip, ring);
            in = area.MeetsPolygon(ring);
        }
        if (in)
            caught.push_back(m);
    }
    return caught;
}

MeshAbsence WhyMeshAbsent(const wem::Model& model, u32 mesh, wem::ProfileId profile,
                          bool viewHidden, bool ghosts) {
    if (mesh >= model.meshes.size())
        return MeshAbsence::ModelHidden;
    if (!MeshDrawnIn(model.meshes[mesh], DrawnProfile(profile)))
        return MeshAbsence::OutOfProfile;
    if (viewHidden)
        return MeshAbsence::ViewHidden;
    if (!ghosts && !MeshDrawnAtRest(model, mesh, profile))
        return MeshAbsence::ModelHidden;
    return MeshAbsence::None;
}

bool MeshDrawnAtRest(const wem::Model& model, u32 mesh, wem::ProfileId profile) {
    if (mesh >= model.meshes.size())
        return false;
    const wem::Mesh& m = model.meshes[mesh];
    if (m.sections.empty())
        return true;
    const wem::MeshSection& section = m.sections.front();
    static const wem::MdxConverter converter;
    const wem::GeosetTint tint = converter.geosetTint(section);
    if (tint.hidden || tint.alpha <= kMeshAlphaDrawn)
        return false;
    for (const wem::ProfileMaterialSet& set : model.profileSets) {
        if (set.profile != profile)
            continue;
        const u32 slot = section.materialSlot;
        if (slot >= set.slotBindings.size() || set.slotBindings[slot].byLook.empty())
            return true;
        const u32 material = set.slotBindings[slot].byLook[0];
        if (material >= set.materials.size())
            return true;
        if (const auto* m3 = std::get_if<wem::native::M3Material>(&set.materials[material].Native())) {
            // GeometryVisible clear, a bit MAT_ has from v17: the game draws the
            // mesh into its shadow alone, and the view shows it while selected.
            const auto* standard = std::get_if<wem::native::M3Standard>(&m3->body);
            return standard == nullptr || m3->recordVersions.empty() || m3->recordVersions[0] < 17 ||
                   (static_cast<u32>(standard->flags) &
                    static_cast<u32>(wem::native::M3MaterialFlag::GeometryVisible)) != 0;
        }
        const auto* block = std::get_if<wem::native::MdxMaterial>(&set.materials[material].Native());
        if (block == nullptr || block->layers.empty())
            return true;
        for (const auto& layer : block->layers)
            if (layer.alpha > kMeshAlphaDrawn)
                return true;
        return false;
    }
    return true;
}

} // namespace whiteout::flakes::edit
