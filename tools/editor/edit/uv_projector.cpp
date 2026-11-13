#include "edit/uv_projector.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/uv/islands.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

constexpr f32 kHalfPi = 1.57079632679f;

const wem::Mesh* ViewOf(const ElementScope& scope, u32 mesh) {
    const PreparedMesh* view = scope.views.Of(mesh);
    const wem::Model& model = scope.session.Document().models[scope.session.ModelIndex()];
    return view && mesh < model.meshes.size() ? &view->View(model, mesh) : nullptr;
}

/// @p p turned by @p quarters quarter turns: the landing's turn, about the
/// origin as `UvLanding` records it.
Vector2f Turn(const Vector2f& p, u8 quarters) {
    switch (quarters & 3u) {
    case 1:
        return {-p.y, p.x};
    case 2:
        return {-p.x, -p.y};
    case 3:
        return {p.y, -p.x};
    default:
        return p;
    }
}

/// The faces' half extents along the frame's axes: the shape the host draws.
Vector3f HalfExtents(const ElementScope& scope, const UvProjector& projector) {
    Vector3f half{0.0f, 0.0f, 0.0f};
    const uv::ProjectFrame& f = projector.frame;
    for (usize i = 0; i < projector.meshes.size(); ++i) {
        const wem::Mesh* view = ViewOf(scope, projector.meshes[i]);
        if (!view || !view->hasConnectivity())
            continue;
        const std::span<const Vector3f> positions =
            view->attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const geom::Topology& topology = view->topology();
        for (const u32 face : projector.faces[i])
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(face))) {
                const u32 v = topology.from(h).value();
                if (v >= positions.size())
                    continue;
                const Vector3f d = positions[v] - f.origin;
                half = Vector3f{std::max(half.x, std::abs(d.dot(f.axisU))), std::max(half.y, std::abs(d.dot(f.axisV))),
                                std::max(half.z, std::abs(d.dot(f.axisN)))};
            }
    }
    // Never flat: a plane still has a depth to draw and a grip to take.
    const f32 most = std::max({half.x, half.y, half.z, 1e-3f});
    return Vector3f{std::max(half.x, most * 0.05f), std::max(half.y, most * 0.05f), std::max(half.z, most * 0.05f)};
}

/// @p faces of @p mesh projected through @p projector as it stands: the frame,
/// World's tile, the gizmo's aspect and the flips.
void ProjectInto(wem::Mesh& mesh, std::span<const u32> faces, const UvProjector& projector) {
    std::vector<geom::FaceId> ids;
    for (const u32 f : faces)
        ids.push_back(geom::FaceId(f));
    uv::ProjectFrame frame = projector.frame;
    const bool box = projector.shape == uv::ProjectShape::Box;
    if (projector.size == UvProjectSize::World)
        frame.extent = std::max(projector.world, 1e-6f) *
                       (box ? std::cbrt(std::max(projector.scale.x * projector.scale.y * projector.scale.z, 1e-12f))
                            : 1.0f);
    uv::ProjectOptions options;
    options.cap = projector.cap;
    uv::Project(mesh, ids, projector.set, projector.shape, frame, options);
    // U against V sets the map's aspect; Box's sides each read their own two
    // axes, so its size is one number, its tile's, and read above.
    const f32 su = (box ? 1.0f : std::max(projector.scale.x, 1e-6f)) * (projector.flipU ? -1.0f : 1.0f);
    const f32 sv = (box ? 1.0f : std::max(projector.scale.y, 1e-6f)) * (projector.flipV ? -1.0f : 1.0f);
    if (su == 1.0f && sv == 1.0f)
        return;
    const std::span<Vector2f> uvs = mesh.attributes.getOrCreate<Vector2f>(geom::names::uv(projector.set),
                                                                           geom::Domain::Halfedge, geom::AttrType::F32x2);
    const geom::Topology& topology = std::as_const(mesh).topology();
    for (const geom::FaceId f : ids)
        for (const geom::HalfedgeId h : topology.fh(f))
            uvs[h.index()] = Vector2f{uvs[h.index()].x / su, uvs[h.index()].y / sv};
}

/// Each island of @p faces moved by the landing its faces took at open, the
/// first face with one speaking for the island.
void ReplayLanding(wem::Mesh& mesh, std::span<const u32> faces, const std::vector<u32>& landingOf,
                   const UvProjector& projector) {
    if (projector.landings.empty())
        return;
    const uv::UvIslands islands = uv::BuildUvIslands(mesh, projector.set);
    std::vector<u32> of(islands.count, wem::kInvalidIndex);
    for (const u32 f : faces) {
        const u32 island = islands.islandOf(f);
        if (island < of.size() && of[island] == wem::kInvalidIndex && f < landingOf.size() &&
            landingOf[f] != wem::kInvalidIndex)
            of[island] = landingOf[f];
    }
    const std::span<Vector2f> uvs = mesh.attributes.getOrCreate<Vector2f>(geom::names::uv(projector.set),
                                                                           geom::Domain::Halfedge, geom::AttrType::F32x2);
    const geom::Topology& topology = std::as_const(mesh).topology();
    std::vector<u8> done(islands.count, 0);
    for (const u32 f : faces) {
        const u32 island = islands.islandOf(f);
        if (island >= done.size() || done[island])
            continue;
        done[island] = 1;
        // An island the open did not have (a turned Box side) goes with the first.
        const UvLanding& landing = projector.landings[of[island] != wem::kInvalidIndex ? of[island] : 0];
        for (const u32 g : islands.facesOf(island))
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(g)))
                uvs[h.index()] = Turn(uvs[h.index()], landing.quarterTurns) + landing.shift;
    }
}

/// The turn and shift that took each island of @p faces from @p before to
/// where the landing left it, read off two corners of one of its faces.
void RecordLanding(const wem::Mesh& mesh, std::span<const u32> faces, const std::vector<Vector2f>& before,
                   UvProjector& projector, std::vector<u32>& landingOf) {
    const uv::UvIslands islands = uv::BuildUvIslands(mesh, projector.set);
    const std::span<const Vector2f> uvs =
        mesh.attributes.get<const Vector2f>(geom::names::uv(projector.set), geom::Domain::Halfedge);
    const geom::Topology& topology = mesh.topology();
    std::vector<u32> of(islands.count, wem::kInvalidIndex);
    landingOf.assign(topology.faceCount(), wem::kInvalidIndex);
    for (const u32 f : faces) {
        const u32 island = islands.islandOf(f);
        if (island >= of.size())
            continue;
        if (of[island] == wem::kInvalidIndex) {
            // Two corners the landing moved apart: the turn is between them.
            geom::HalfedgeId a;
            geom::HalfedgeId b;
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                if (!a.valid()) {
                    a = h;
                } else if ((before[h.index()] - before[a.index()]).length() > 1e-9f) {
                    b = h;
                    break;
                }
            }
            UvLanding landing;
            if (a.valid() && b.valid()) {
                const Vector2f d0 = before[b.index()] - before[a.index()];
                const Vector2f d1 = uvs[b.index()] - uvs[a.index()];
                const f32 turn = std::atan2(d1.y, d1.x) - std::atan2(d0.y, d0.x);
                landing.quarterTurns = static_cast<u8>(static_cast<i32>(std::lround(turn / kHalfPi)) & 3);
                landing.shift = uvs[a.index()] - Turn(before[a.index()], landing.quarterTurns);
            }
            of[island] = static_cast<u32>(projector.landings.size());
            projector.landings.push_back(landing);
        }
        landingOf[f] = of[island];
    }
}

} // namespace

UvProjectorRecipe RecipeOf(const UvProjector& projector) {
    return {projector.shape, projector.frame, projector.scale, projector.flipU,
            projector.flipV, projector.size,  projector.world, projector.cap};
}

UvRefusal OpenProjector(const ElementScope& scope, uv::ProjectShape shape, UvProjectAxis axis,
                        const UvProjectView& view, UvProjector& out, const UvProjectorRecipe* recipe) {
    EditSession& session = scope.session;
    session.Settle();
    UvViewOptions& options = session.UvView();
    // A projection maps faces: a vertex or edge selection is the faces it
    // converts to (S4) -- and, refused, the selection it was.
    const UvLevel level = options.level;
    const UvSelections picks = session.UvPicks();
    const auto refuse = [&](UvRefusal refusal) {
        if (options.level != level) {
            options.level = level;
            session.UvPicksToChange() = picks;
        }
        return refusal;
    };
    if (level == UvLevel::Vertex || level == UvLevel::Edge)
        SetUvLevel(scope, UvLevel::Face);
    UvProjector projector;
    projector.shape = shape;
    projector.set = options.set;
    projector.size = options.projectSize == 1 ? UvProjectSize::World : UvProjectSize::ModelDensity;
    projector.world = options.projectWorld > 0.0f ? options.projectWorld : 256.0f;
    projector.cap = options.projectCap;
    for (const u32 m : UvMeshes(scope)) {
        const UvSelection* picks = ActiveUvPicks(session).Find(m);
        if (!picks || picks->faces.Empty())
            continue;
        projector.meshes.push_back(m);
        // Ascending: the faces are looked up by binary search from here on.
        std::vector<u32> faces = picks->faces.Items();
        std::sort(faces.begin(), faces.end());
        faces.erase(std::unique(faces.begin(), faces.end()), faces.end());
        projector.faces.push_back(std::move(faces));
    }
    if (projector.meshes.empty())
        return refuse({"edit.uv.refused.empty_selection"});
    if (recipe) {
        projector.shape = recipe->shape;
        projector.frame = recipe->frame;
        projector.scale = recipe->scale;
        projector.flipU = recipe->flipU;
        projector.flipV = recipe->flipV;
        projector.size = recipe->size;
        projector.world = recipe->world;
        projector.cap = recipe->cap;
    } else {
        projector.frame = ProjectFrameOfFaces(scope, projector.meshes, projector.faces, shape, axis, view);
    }
    projector.half = HalfExtents(scope, projector);
    projector.stacks = UvHeldStacks(scope, projector.meshes);
    if (const UvRefusal refused = BeginUvEdit(scope, projector.meshes, projector.edit); refused.Refused())
        return refuse(refused);
    wem::Model& model = session.Document().models[session.ModelIndex()];
    for (const MeshGeometryEdit::Change& change : projector.edit.changes)
        if (change.before && !geom::IsModelled(*change.before))
            projector.welded.push_back(change.mesh);
    projector.landingOf.resize(projector.meshes.size());
    for (usize i = 0; i < projector.meshes.size(); ++i) {
        const u32 m = projector.meshes[i];
        wem::Mesh& mesh = model.meshes[m];
        uv::EnsureUvSet(mesh, projector.set);
        // One new map, as Project makes: the file's splits inside it go.
        ClearFileSeamsInside(mesh, projector.faces[i], projector.set);
        const std::span<const Vector2f> uvs =
            mesh.attributes.get<const Vector2f>(geom::names::uv(projector.set), geom::Domain::Halfedge);
        const std::span<const u8> marks =
            mesh.attributes.get<const u8>(geom::names::uvSeam(projector.set), geom::Domain::Edge);
        projector.baseUvs.emplace_back(uvs.begin(), uvs.end());
        projector.baseMarks.emplace_back(marks.begin(), marks.end());
        const UvLandingDensity density = ProjectionDensity(scope, m, mesh, projector.faces[i], projector.set);
        projector.density.push_back(density.density);
        projector.reference.push_back(density.reference ? 1 : 0);
        ProjectInto(mesh, projector.faces[i], projector);
        if (projector.size == UvProjectSize::ModelDensity) {
            // Landed once, as Project lands (R§4.3), and never again per frame:
            // the preview replays this landing at every change.
            ScaleProjection(mesh, projector.faces[i], projector.set, density);
            const std::span<const Vector2f> scaled =
                mesh.attributes.get<const Vector2f>(geom::names::uv(projector.set), geom::Domain::Halfedge);
            const std::vector<Vector2f> before(scaled.begin(), scaled.end());
            PlaceProjection(scope, m, mesh, projector.faces[i], projector.set, shape, density);
            RecordLanding(mesh, projector.faces[i], before, projector, projector.landingOf[i]);
        }
    }
    // The weld renumbered what the actor draws: rebuilt at once, so the live
    // preview lands from the next frame (S6).
    for (const u32 m : projector.welded)
        session.NoteLiveReshape(m);
    InvalidateUvTargets(session, projector.meshes);
    projector.open = true;
    out = std::move(projector);
    return {};
}

void TrackProjector(const ElementScope& scope, UvProjector& projector) {
    if (!projector.open)
        return;
    wem::Model& model = scope.session.Document().models[scope.session.ModelIndex()];
    for (usize i = 0; i < projector.meshes.size(); ++i) {
        const u32 m = projector.meshes[i];
        if (m >= model.meshes.size())
            continue;
        wem::Mesh& mesh = model.meshes[m];
        // The set and its marks as the open found them: a projection cuts
        // (Box's sides, a wrap), and the last frame's cuts are not this one's.
        const std::span<Vector2f> uvs = mesh.attributes.getOrCreate<Vector2f>(
            geom::names::uv(projector.set), geom::Domain::Halfedge, geom::AttrType::F32x2);
        const std::span<u8> marks =
            mesh.attributes.getOrCreate<u8>(geom::names::uvSeam(projector.set), geom::Domain::Edge, geom::AttrType::Bool);
        std::copy_n(projector.baseUvs[i].begin(), std::min(uvs.size(), projector.baseUvs[i].size()), uvs.begin());
        std::copy_n(projector.baseMarks[i].begin(), std::min(marks.size(), projector.baseMarks[i].size()), marks.begin());
        ProjectInto(mesh, projector.faces[i], projector);
        if (projector.size == UvProjectSize::ModelDensity) {
            const UvLandingDensity density{projector.density[i], projector.reference[i] != 0};
            ScaleProjection(mesh, projector.faces[i], projector.set, density);
            if (projector.landingOf[i].empty()) {
                // Opened at World size: landed the first time it is at the
                // model's density, as an open at density lands.
                const std::span<const Vector2f> scaled =
                    mesh.attributes.get<const Vector2f>(geom::names::uv(projector.set), geom::Domain::Halfedge);
                const std::vector<Vector2f> before(scaled.begin(), scaled.end());
                PlaceProjection(scope, m, mesh, projector.faces[i], projector.set, projector.shape, density);
                RecordLanding(mesh, projector.faces[i], before, projector, projector.landingOf[i]);
            } else {
                ReplayLanding(mesh, projector.faces[i], projector.landingOf[i], projector);
            }
        }
    }
    InvalidateUvTargets(scope.session, projector.meshes);
}

bool ApplyProjector(EditSession& session, UvProjector& projector) {
    if (!projector.open)
        return false;
    projector.open = false;
    wem::Model& model = session.Document().models[session.ModelIndex()];
    UvRestack(model, projector.stacks, projector.set);
    const bool journalled = CommitUvEdit(session, projector.edit);
    // A projection that changed nothing put back the file's mesh the weld
    // replaced: the actor goes back to it too.
    for (const u32 m : projector.welded)
        if (m < model.meshes.size() && !geom::IsModelled(model.meshes[m]))
            session.NoteLiveReshape(m);
    return journalled;
}

void CancelProjector(EditSession& session, UvProjector& projector) {
    if (!projector.open)
        return;
    projector.open = false;
    wem::Model& model = session.Document().models[session.ModelIndex()];
    for (const MeshGeometryEdit::Change& change : projector.edit.changes)
        if (change.before && change.mesh < model.meshes.size())
            model.meshes[change.mesh] = *change.before;
    for (const u32 m : projector.welded)
        session.NoteLiveReshape(m);
    // The preview reached the actor by live writes and rebuilds, which only
    // another rebuild takes back.
    session.RequestRebuild();
    InvalidateUvTargets(session, projector.meshes);
}

void AlignProjector(const ElementScope& scope, UvProjector& projector, UvProjectAxis axis, const UvProjectView& view) {
    projector.frame =
        ProjectFrameOfFaces(scope, projector.meshes, projector.faces, projector.shape, axis, view);
    projector.half = HalfExtents(scope, projector);
    TrackProjector(scope, projector);
}

void AlignProjectorToFace(const ElementScope& scope, UvProjector& projector, u32 mesh, u32 face) {
    const wem::Mesh* view = ViewOf(scope, mesh);
    if (!view || !view->hasConnectivity() || face >= view->topology().faceCount())
        return;
    const std::span<const Vector3f> positions =
        view->attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const geom::Topology& topology = view->topology();
    Vector3f centre{0.0f, 0.0f, 0.0f};
    Vector3f normal{0.0f, 0.0f, 0.0f};
    u32 corners = 0;
    for (const geom::HalfedgeId h : topology.fh(geom::FaceId(face))) {
        const Vector3f& a = positions[topology.from(h).index()];
        const Vector3f& b = positions[topology.to(h).index()];
        centre = centre + a;
        normal = normal + cross(a, b);
        ++corners;
    }
    if (corners == 0 || normal.length() <= 0.0f)
        return;
    centre = centre * (1.0f / static_cast<f32>(corners));
    const wem::Document& document = scope.session.Document();
    // Max's Normal Align: the plane on the face, looked at from outside it.
    const bool round = projector.shape == uv::ProjectShape::Cylinder || projector.shape == uv::ProjectShape::Sphere;
    projector.frame = round ? uv::PoleFrame(centre, normal, UvUpOf(document), UvFrontOf(document))
                            : uv::UprightFrame(centre, normal * -1.0f, UvUpOf(document), UvFrontOf(document));
    projector.half = HalfExtents(scope, projector);
    TrackProjector(scope, projector);
}

void TurnProjector(UvProjector& projector) {
    // About the way it looks: U takes V's place, V takes -U's.
    const Vector3f u = projector.frame.axisU;
    projector.frame.axisU = projector.frame.axisV;
    projector.frame.axisV = u * -1.0f;
    std::swap(projector.half.x, projector.half.y);
    std::swap(projector.scale.x, projector.scale.y);
}

UvRefusal ProjectRecipeCmd(const ElementScope& scope, const UvProjectorRecipe& recipe) {
    UvProjector projector;
    if (const UvRefusal refused = OpenProjector(scope, recipe.shape, UvProjectAxis::Fit, {}, projector, &recipe);
        refused.Refused())
        return refused;
    ApplyProjector(scope.session, projector);
    return {};
}

} // namespace whiteout::flakes::edit
