#include "edit/normal_edits.h"

#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "edit/normals_state.h"
#include "edit/uv_sets.h"

#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/ops.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace shading = ::whiteout::models::wem::geom::shading;

constexpr f32 kDegrees = 0.01745329252f;

wem::Model& ModelOf(EditSession& session) {
    return session.Document().models[session.ModelIndex()];
}

shading::Level LevelOf(MeshLevel level) {
    switch (level) {
    case MeshLevel::Vertex: return shading::Level::Vertex;
    case MeshLevel::Edge:
    case MeshLevel::Border: return shading::Level::Edge;
    case MeshLevel::Polygon: return shading::Level::Polygon;
    default: return shading::Level::Mesh;
    }
}

NormalsSaid Refuse(const char* key) {
    return {.key = key, .refused = true};
}

NormalsSaid Said(const char* key, u32 a = 0, u32 b = 0, u32 c = 0) {
    return {.key = key, .numbers = {a, b, c}};
}

/// What the selection names in each of @p meshes: the level's own elements,
/// or at the Mesh level a mark on each selected mesh (none marked is all).
std::vector<geom::ElementSet> PickedOf(const EditSession& session, std::span<const u32> meshes, MeshLevel level) {
    std::vector<geom::ElementSet> picked(meshes.size());
    for (usize i = 0; i < meshes.size(); ++i) {
        if (level == MeshLevel::Mesh) {
            if (session.MeshPicks().Contains(meshes[i]))
                picked[i].faces = {0};
            continue;
        }
        const ElementSelection* selection = session.ElementPicks().Find(meshes[i]);
        if (!selection)
            continue;
        const std::vector<u32>& items = selection->At(level).Items();
        if (level == MeshLevel::Vertex)
            picked[i].vertices = items;
        else if (level == MeshLevel::Polygon)
            picked[i].faces = items;
        else
            picked[i].edges = items;
    }
    return picked;
}

bool AnyPicked(std::span<const geom::ElementSet> picked) {
    return std::any_of(picked.begin(), picked.end(), [](const geom::ElementSet& set) { return !set.empty(); });
}

/// What a command's body is handed: the adopted surface over the document's
/// meshes, what the selection names in each, and where each sits in the model.
struct Body {
    shading::Surface& surface;
    std::span<const geom::ElementSet> picked;
    std::span<const u32> meshes;
    shading::Level level;
};

/// The one path every command takes (the header's words).
NormalsSaid Run(const ElementScope& scope, MeshLevel level, const std::function<NormalsSaid(const Body&)>& body,
                bool mirrors = false) {
    EditSession& session = scope.session;
    session.Settle();
    const std::vector<u32> meshes = NormalsMeshes(scope);
    if (meshes.empty())
        return Refuse("edit.normals.refused.no_mesh");
    MeshGeometryEdit edit;
    edit.level = level;
    edit.selectionBefore = session.ElementPicks();
    edit.renumbers = false;
    edit.mirrors = mirrors;
    const ToolRefusal written = CaptureMeshes(scope, meshes, edit.changes);
    if (written.Refused())
        return Refuse(RefusalKey(written));
    wem::Model& model = ModelOf(session);
    std::vector<wem::Mesh*> targets;
    for (const u32 m : meshes)
        targets.push_back(&model.meshes[m]);
    shading::Surface surface(targets);
    shading::Adopt(surface);
    const std::vector<geom::ElementSet> picked = PickedOf(session, meshes, level);
    const NormalsSaid said = body(Body{surface, picked, meshes, LevelOf(level)});
    if (said.refused) {
        // Nothing to do: the first write goes back with it.
        RestoreMeshes(session, edit.changes);
        return said;
    }
    for (MeshGeometryEdit::Change& change : edit.changes)
        change.after = std::make_shared<const wem::Mesh>(model.meshes[change.mesh]);
    edit.selectionAfter = session.ElementPicks();
    if (!session.Commit(std::move(edit)))
        return Refuse("edit.normals.refused.nothing");
    return said;
}

/// Each view as a mesh to read, and which offered mesh it is.
struct Views {
    std::vector<const wem::Mesh*> meshes;
    std::vector<u32> ids;
};

Views ViewsOf(const ElementScope& scope) {
    Views out;
    const wem::Model& model = scope.session.Document().models[scope.session.ModelIndex()];
    for (const u32 m : NormalsMeshes(scope)) {
        const PreparedMesh* view = scope.views.Of(m);
        const wem::Mesh& mesh = view->View(model, m);
        if (mesh.hasConnectivity()) {
            out.meshes.push_back(&mesh);
            out.ids.push_back(m);
        }
    }
    return out;
}

/// Whether @p mesh has the UVs tangents are made from, in @p set, and none.
bool LacksTangents(const wem::Mesh& mesh, u32 set) {
    return mesh.attributes.has(geom::names::uv(set), geom::Domain::Halfedge) &&
           mesh.attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge).empty();
}

/// @p values per mesh of @p ids, laid out per offered mesh.
template <class T>
std::vector<std::vector<T>> PerOffered(usize offered, std::span<const u32> ids, std::vector<std::vector<T>> values) {
    std::vector<std::vector<T>> out(offered);
    for (usize i = 0; i < ids.size() && i < values.size(); ++i)
        if (ids[i] < out.size())
            out[ids[i]] = std::move(values[i]);
    return out;
}

Vector3f Unit(const Vector3f& v) {
    const f32 length = v.length();
    return length > 1e-20f ? v * (1.0f / length) : Vector3f{0.0f, 0.0f, 1.0f};
}

/// The corners the selection names, where they are and what they hold: what
/// Aim, Rotate and their previews work from.
struct Named {
    std::vector<shading::Corner> corners;
    std::vector<Vector3f> at;
    std::vector<Vector3f> normals;
    Vector3f centre{0.0f, 0.0f, 0.0f};
};

Named NamedCorners(const shading::Surface& surface, std::span<const geom::ElementSet> picked, shading::Level level) {
    Named out;
    // With nothing picked a Mesh level names every mesh; an element level, nothing.
    if (level != shading::Level::Mesh && !AnyPicked(picked))
        return out;
    out.corners = shading::CornersOf(surface, picked, level);
    for (const shading::Corner& corner : out.corners) {
        const wem::Mesh& mesh = surface.mesh(corner.mesh);
        const auto positions = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto normals = mesh.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
        const u32 vertex = mesh.topology().from(geom::HalfedgeId(corner.halfedge)).value();
        out.at.push_back(vertex < positions.size() ? positions[vertex] : Vector3f{0, 0, 0});
        out.normals.push_back(corner.halfedge < normals.size() ? normals[corner.halfedge] : Vector3f{0, 0, 1});
        out.centre = out.centre + out.at.back();
    }
    if (!out.corners.empty())
        out.centre = out.centre * (1.0f / static_cast<f32>(out.corners.size()));
    return out;
}

std::vector<Vector3f> Aimed(const Named& named, const AimParams& params) {
    std::vector<Vector3f> out(named.corners.size());
    const f32 blend = std::clamp(params.blend, 0.0f, 1.0f);
    const Vector3f together = Unit(named.centre - params.point);
    for (usize i = 0; i < out.size(); ++i) {
        Vector3f aim = params.parallel ? together : Unit(named.at[i] - params.point);
        if (params.toward)
            aim = aim * -1.0f;
        out[i] = Unit(named.normals[i] * (1.0f - blend) + aim * blend);
    }
    return out;
}

std::vector<Vector3f> Turned(const Named& named, const Quaternion& turn) {
    std::vector<Vector3f> out(named.corners.size());
    for (usize i = 0; i < out.size(); ++i)
        out[i] = Unit(turn.rotate_vector(named.normals[i]));
    return out;
}

std::vector<NormalLine> LinesOf(const Named& named, const std::vector<Vector3f>& values) {
    std::vector<NormalLine> lines;
    for (usize i = 0; i < named.corners.size(); ++i)
        lines.push_back({named.at[i], values[i], true, true});
    return lines;
}

/// The preview's surface: the views, read as they stand.
template <class F>
std::vector<NormalLine> Preview(const ElementScope& scope, MeshLevel level, F&& values) {
    const Views views = ViewsOf(scope);
    if (views.meshes.empty())
        return {};
    const shading::Surface surface = shading::Surface::ReadOnly(views.meshes);
    const Named named = NamedCorners(surface, PickedOf(scope.session, views.ids, level), LevelOf(level));
    return LinesOf(named, values(named));
}

} // namespace

std::vector<u32> NormalsMeshes(const ElementScope& scope) {
    std::vector<u32> meshes;
    for (u32 m = 0; m < scope.offered.size(); ++m)
        if (scope.offered[m] != 0 && scope.views.Of(m) != nullptr)
            meshes.push_back(m);
    return meshes;
}

// ---- Smoothing --------------------------------------------------------------------

NormalsSaid RunHardSoft(const ElementScope& scope, MeshLevel level, bool hard, bool mirrors) {
    const auto body = [&](const Body& body) {
        if (body.level != shading::Level::Mesh && !AnyPicked(body.picked))
            return Refuse("edit.normals.refused.empty");
        const shading::ShadingChange change = shading::Sharpen(body.surface, body.picked, body.level, hard);
        if (change.empty())
            return Refuse(hard ? "edit.normals.refused.already_hard" : "edit.normals.refused.already_soft");
        shading::FinishShading(body.surface, change.corners);
        return Said(hard ? "edit.normals.notice.hardened" : "edit.normals.notice.softened", change.edges);
    };
    return Run(scope, level, body, mirrors);
}

NormalsSaid RunGroup(const ElementScope& scope, MeshLevel level) {
    if (level != MeshLevel::Polygon && level != MeshLevel::Mesh)
        return Refuse("edit.normals.refused.polygons");
    return Run(scope, level, [&](const Body& body) {
        if (body.level == shading::Level::Polygon && !AnyPicked(body.picked))
            return Refuse("edit.normals.refused.polygons");
        u32 polygons = 0;
        for (const geom::ElementSet& set : body.picked)
            polygons += static_cast<u32>(set.faces.size());
        const shading::ShadingChange change = shading::Group(body.surface, body.picked, body.level);
        if (change.empty())
            return Refuse("edit.normals.refused.already_group");
        shading::FinishShading(body.surface, change.corners);
        return Said("edit.normals.notice.grouped", body.level == shading::Level::Mesh ? change.edges : polygons);
    });
}

namespace {

shading::AutoSmoothOptions OptionsOf(const AutoSmoothParams& params) {
    shading::AutoSmoothOptions options;
    options.angle = std::clamp(params.angleDeg, 0.0f, 180.0f) * kDegrees;
    options.keepHard = params.keepHard;
    options.hardAtUvSeams = params.hardAtUvSeams;
    return options;
}

/// Past this many faces a degree of the drag is no longer worked out at once.
constexpr u32 kMostPreviewFaces = 150000;

std::vector<u32> SharpEdges(const wem::Mesh& mesh) {
    std::vector<u32> out;
    const auto sharp = mesh.attributes.get<const u8>(geom::names::kSharp, geom::Domain::Edge);
    const geom::Topology& topology = mesh.topology();
    for (u32 e = 0; e < sharp.size() && e < topology.edgeCount(); ++e)
        if (sharp[e] != 0 && !topology.isDeleted(geom::EdgeId(e)))
            out.push_back(e);
    return out;
}

} // namespace

bool PreviewAutoSmooth(const ElementScope& scope, MeshLevel level, const AutoSmoothParams& params,
                       std::vector<std::vector<u32>>& hard) {
    const Views views = ViewsOf(scope);
    u64 faces = 0;
    for (const wem::Mesh* mesh : views.meshes)
        faces += mesh->topology().faceCount();
    if (views.meshes.empty() || faces > kMostPreviewFaces)
        return false;
    // The command itself, on copies.
    std::vector<wem::Mesh> copies;
    copies.reserve(views.meshes.size());
    for (const wem::Mesh* mesh : views.meshes)
        copies.push_back(*mesh);
    std::vector<wem::Mesh*> targets;
    for (wem::Mesh& mesh : copies)
        targets.push_back(&mesh);
    shading::Surface surface(targets);
    shading::Adopt(surface);
    shading::AutoSmooth(surface, PickedOf(scope.session, views.ids, level), LevelOf(level), OptionsOf(params));
    hard.assign(scope.offered.size(), {});
    for (usize i = 0; i < copies.size(); ++i)
        hard[views.ids[i]] = SharpEdges(copies[i]);
    return true;
}

NormalsSaid RunAutoSmooth(const ElementScope& scope, MeshLevel level, const AutoSmoothParams& params) {
    return Run(scope, level, [&](const Body& body) {
        const shading::ShadingChange change =
            shading::AutoSmooth(body.surface, body.picked, body.level, OptionsOf(params));
        if (change.empty())
            return Refuse("edit.normals.refused.already_smooth");
        shading::FinishShading(body.surface, change.corners);
        const shading::SmoothGroups groups = shading::GroupsOf(body.surface);
        return Said("edit.normals.notice.auto", change.edges, groups.hardEdges,
                    static_cast<u32>(std::lround(params.angleDeg)));
    });
}

NormalsSaid RunReshadeAll(const ElementScope& scope, f32 angleDeg) {
    return Run(scope, MeshLevel::Mesh, [&](const Body& body) {
        const std::vector<geom::ElementSet> everything(body.surface.meshCount());
        shading::AutoSmoothOptions options;
        options.angle = std::clamp(angleDeg, 0.0f, 180.0f) * kDegrees;
        shading::AutoSmooth(body.surface, everything, shading::Level::Mesh, options);
        // Every fan, custom or not: the model starts over.
        const u32 written =
            shading::ResetNormals(body.surface, shading::CornersOf(body.surface, everything, shading::Level::Mesh));
        return Said("edit.normals.notice.reshaded", written, shading::GroupsOf(body.surface).hardEdges,
                    static_cast<u32>(std::lround(angleDeg)));
    });
}

NormalsSaid RunWeighting(const ElementScope& scope, shading::Weighting weighting) {
    return Run(scope, MeshLevel::Mesh, [&](const Body& body) {
        const bool all = !AnyPicked(body.picked);
        u32 changed = 0;
        for (u32 m = 0; m < body.surface.meshCount(); ++m) {
            if ((all || !body.picked[m].empty()) && shading::WeightingOf(body.surface.mesh(m)) != weighting) {
                shading::SetWeighting(body.surface.mesh(m), weighting);
                ++changed;
            }
        }
        if (changed == 0)
            return Refuse("edit.normals.refused.same_weighting");
        shading::ReshadeAll(body.surface);
        return Said("edit.normals.notice.weighting", changed);
    });
}

// ---- Editing normals ----------------------------------------------------------------

namespace {

/// Aim's, Rotate's and Paste's shape: values for the corners the selection names.
template <class F>
NormalsSaid SetNamed(const ElementScope& scope, MeshLevel level, const char* notice, F&& values) {
    return Run(scope, level, [&](const Body& body) {
        const Named named = NamedCorners(body.surface, body.picked, body.level);
        if (named.corners.empty())
            return Refuse("edit.normals.refused.empty");
        shading::SetNormals(body.surface, named.corners, values(named));
        return Said(notice, static_cast<u32>(named.corners.size()));
    });
}

} // namespace

NormalsSaid RunAim(const ElementScope& scope, MeshLevel level, const AimParams& params) {
    return SetNamed(scope, level, "edit.normals.notice.aimed", [&](const Named& named) { return Aimed(named, params); });
}

NormalsSaid RunRotate(const ElementScope& scope, MeshLevel level, const Quaternion& turn) {
    return SetNamed(scope, level, "edit.normals.notice.rotated", [&](const Named& named) { return Turned(named, turn); });
}

NormalsSaid RunPaste(const ElementScope& scope, MeshLevel level, const Vector3f& normal) {
    return SetNamed(scope, level, "edit.normals.notice.pasted", [&](const Named& named) {
        return std::vector<Vector3f>(named.corners.size(), Unit(normal));
    });
}

NormalsSaid RunFavor(const ElementScope& scope, MeshLevel level) {
    if (level != MeshLevel::Polygon)
        return Refuse("edit.normals.refused.polygons");
    return Run(scope, level, [&](const Body& body) {
        if (!AnyPicked(body.picked))
            return Refuse("edit.normals.refused.polygons");
        const u32 written = shading::FavorFaces(body.surface, body.picked);
        return written != 0 ? Said("edit.normals.notice.favored", written) : Refuse("edit.normals.refused.nothing");
    });
}

NormalsSaid RunKeep(const ElementScope& scope, MeshLevel level) {
    return Run(scope, level, [&](const Body& body) {
        const Named named = NamedCorners(body.surface, body.picked, body.level);
        if (named.corners.empty())
            return Refuse("edit.normals.refused.empty");
        const u32 marked = shading::KeepNormals(body.surface, named.corners);
        return marked != 0 ? Said("edit.normals.notice.kept", marked) : Refuse("edit.normals.refused.already_custom");
    });
}

NormalsSaid RunReset(const ElementScope& scope, MeshLevel level) {
    return Run(scope, level, [&](const Body& body) {
        const Named named = NamedCorners(body.surface, body.picked, body.level);
        if (named.corners.empty())
            return Refuse("edit.normals.refused.empty");
        return Said("edit.normals.notice.reset", shading::ResetNormals(body.surface, named.corners));
    });
}

NormalsFrame FrameOfNormals(const ElementScope& scope, MeshLevel level) {
    NormalsFrame frame;
    const Views views = ViewsOf(scope);
    if (views.meshes.empty())
        return frame;
    const shading::Surface surface = shading::Surface::ReadOnly(views.meshes);
    const Named named = NamedCorners(surface, PickedOf(scope.session, views.ids, level), LevelOf(level));
    if (named.corners.empty())
        return frame;
    frame.any = true;
    frame.centre = named.centre;
    Vector3f mean{0.0f, 0.0f, 0.0f};
    for (usize i = 0; i < named.corners.size(); ++i) {
        mean = mean + named.normals[i];
        frame.radius = std::max(frame.radius, (named.at[i] - named.centre).length());
    }
    frame.mean = Unit(mean);
    return frame;
}

std::vector<NormalLine> PreviewAim(const ElementScope& scope, MeshLevel level, const AimParams& params) {
    return Preview(scope, level, [&](const Named& named) { return Aimed(named, params); });
}

std::vector<NormalLine> PreviewRotate(const ElementScope& scope, MeshLevel level, const Quaternion& turn) {
    return Preview(scope, level, [&](const Named& named) { return Turned(named, turn); });
}

// ---- Tangents ------------------------------------------------------------------------

namespace {

/// The UV set the document's normal maps read: the first of them, else 0.
u32 TangentSet(const EditSession& session) {
    const std::vector<u32> sets = NormalMapSets(session.Document(), session.ModelIndex());
    return sets.empty() ? 0u : sets.front();
}

/// Tangents for every mesh of @p body that has the UVs they are made from and none.
NormalsSaid BuildMissingTangents(const Body& body, u32 set) {
    u32 built = 0;
    for (u32 m = 0; m < body.surface.meshCount(); ++m) {
        wem::Mesh& mesh = body.surface.mesh(m);
        if (mesh.attributes.has(geom::names::kTangent, geom::Domain::Halfedge) ||
            !mesh.attributes.has(geom::names::uv(set), geom::Domain::Halfedge))
            continue;
        geom::RecomputeTangents(mesh, set);
        ++built;
    }
    return built != 0 ? Said("edit.normals.notice.built", built) : Refuse("edit.normals.refused.nothing");
}

/// The selection's tangents made again, or every mesh's with none, where there are any.
NormalsSaid RebuildTangents(const Body& body, u32 set) {
    const bool all = !AnyPicked(body.picked);
    const std::vector<geom::ElementSet> everything(body.surface.meshCount());
    const std::vector<shading::Corner> corners =
        all ? shading::CornersOf(body.surface, everything, shading::Level::Mesh)
            : shading::CornersOf(body.surface, body.picked, body.level);
    std::vector<std::vector<geom::HalfedgeId>> perMesh(body.surface.meshCount());
    for (const shading::Corner& corner : corners)
        perMesh[corner.mesh].push_back(geom::HalfedgeId(corner.halfedge));
    u32 rebuilt = 0, moved = 0, turned = 0;
    for (u32 m = 0; m < body.surface.meshCount(); ++m) {
        wem::Mesh& mesh = body.surface.mesh(m);
        if (perMesh[m].empty() || !mesh.attributes.has(geom::names::kTangent, geom::Domain::Halfedge))
            continue;
        const auto held = std::as_const(mesh).attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
        const std::vector<Vector4f> before(held.begin(), held.end());
        geom::detail::RecomputeTangentsAt(mesh, perMesh[m], set);
        const auto after = std::as_const(mesh).attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
        for (const geom::HalfedgeId h : perMesh[m]) {
            if (h.index() >= before.size() || h.index() >= after.size())
                continue;
            const Vector4f& a = before[h.index()];
            const Vector4f& b = after[h.index()];
            ++rebuilt;
            // More than a degree apart: cos(1 deg).
            moved += a.x * b.x + a.y * b.y + a.z * b.z < 0.99984769f ? 1 : 0;
            turned += (a.w < 0.0f) != (b.w < 0.0f) ? 1 : 0;
        }
    }
    if (rebuilt == 0)
        return Refuse("edit.normals.refused.no_uvs");
    if (moved == 0 && turned == 0)
        return Refuse("edit.normals.refused.tangents_same");
    return Said("edit.normals.notice.rebuilt", rebuilt, moved, turned);
}

} // namespace

NormalsSaid RunTangents(const ElementScope& scope, MeshLevel level) {
    const u32 set = TangentSet(scope.session);
    return Run(scope, level, [&](const Body& body) {
        const NormalsSaid built = BuildMissingTangents(body, set);
        return built.refused ? RebuildTangents(body, set) : built;
    });
}

NormalsSaid RunRebuildTangents(const ElementScope& scope, MeshLevel level) {
    const u32 set = TangentSet(scope.session);
    return Run(scope, level, [&](const Body& body) { return RebuildTangents(body, set); });
}

NormalsSaid RunBuildTangents(const ElementScope& scope) {
    const u32 set = TangentSet(scope.session);
    return Run(scope, MeshLevel::Mesh, [&](const Body& body) { return BuildMissingTangents(body, set); });
}

// ---- What the view and the panel read ----------------------------------------------

std::vector<std::vector<u32>> HardEdges(const ElementScope& scope) {
    std::vector<std::vector<u32>> out(scope.offered.size());
    const Views views = ViewsOf(scope);
    for (usize i = 0; i < views.meshes.size(); ++i)
        out[views.ids[i]] = SharpEdges(*views.meshes[i]);
    return out;
}

u32 ViewsStamp(const ElementScope& scope) {
    u32 stamp = scope.session.Generation() * 2654435761u;
    for (const u32 m : ViewsOf(scope).ids)
        stamp = (stamp ^ (m + 1u)) * 16777619u;
    return stamp;
}

namespace {

/// What the status and the rows of Check are read from, on its own: the meshes
/// share their arrays with the views'.
struct NormalsInput {
    std::vector<wem::Mesh> meshes;
    std::vector<u32> ids;
    usize offered = 0;
    u32 uvSet = 0;
    u32 lackTangents = 0;    ///< Meshes with the UVs tangents are made from, and none.
    bool normalMaps = false; ///< A material of the model samples a normal map.
    bool classic = false;

    shading::Surface Surface() const {
        std::vector<const wem::Mesh*> read;
        for (const wem::Mesh& mesh : meshes)
            read.push_back(&mesh);
        return shading::Surface::ReadOnly(read);
    }
};

NormalsInput TakeNormalsInput(const ElementScope& scope) {
    const EditSession& session = scope.session;
    const Views views = ViewsOf(scope);
    NormalsInput input;
    input.ids = views.ids;
    input.offered = scope.offered.size();
    input.uvSet = TangentSet(session);
    input.normalMaps = !NormalMapSets(session.Document(), session.ModelIndex()).empty();
    input.classic = session.Profile() == wem::ProfileId::Wc3Classic;
    for (const wem::Mesh* mesh : views.meshes) {
        input.meshes.push_back(*mesh);
        input.lackTangents += LacksTangents(*mesh, input.uvSet) ? 1 : 0;
    }
    return input;
}

/// Any thread.
NormalsStatus CountStatus(const NormalsInput& input) {
    NormalsStatus status;
    status.groupOf.resize(input.offered);
    status.mirrored.resize(input.offered);
    status.meshes = static_cast<u32>(input.meshes.size());
    if (input.meshes.empty())
        return status;
    shading::SmoothGroups groups = shading::GroupsOf(input.Surface());
    status.groups = groups.groups;
    status.hardEdges = groups.hardEdges;
    status.normalMaps = input.normalMaps;
    status.tangentsUnbuilt = input.lackTangents;
    bool anyUvs = false;
    for (usize i = 0; i < input.meshes.size(); ++i) {
        const wem::Mesh& mesh = input.meshes[i];
        status.adopted += shading::IsAdopted(mesh) ? 1 : 0;
        // A mesh nothing here has written yet: the weighting its normals fit,
        // which is the one adopting it will give it.
        ++status.weightings[static_cast<u32>(shading::IsAdopted(mesh) ? shading::WeightingOf(mesh)
                                                                      : shading::FitWeighting(mesh).weighting)];
        for (const u8 flag : mesh.attributes.get<const u8>(geom::names::kNormalCustom, geom::Domain::Halfedge))
            status.custom += flag != 0 ? 1 : 0;
        anyUvs = anyUvs || mesh.attributes.has(geom::names::uv(input.uvSet), geom::Domain::Halfedge);
        const auto tangents = mesh.attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
        std::vector<u32> mirrored(mesh.topology().faceCount(), 0);
        if (!tangents.empty()) {
            for (u32 f = 0; f < mirrored.size(); ++f) {
                if (mesh.topology().isDeleted(geom::FaceId(f)))
                    continue;
                const geom::HalfedgeId first = mesh.topology().halfedge(geom::FaceId(f));
                mirrored[f] = first.index() < tangents.size() && tangents[first.index()].w < 0.0f ? 1 : 0;
            }
        }
        status.mirrored[input.ids[i]] = std::move(mirrored);
    }
    status.groupOf = PerOffered(input.offered, input.ids, std::move(groups.groupOf));
    status.tangents = input.classic && !input.normalMaps ? TangentState::Classic
                      : !anyUvs                          ? TangentState::NoUvs
                      : status.tangentsUnbuilt != 0      ? TangentState::Missing
                                                         : TangentState::UpToDate;
    return status;
}

using StatusValue = DerivedValue<NormalsStatusKey, NormalsStatus>;

} // namespace

const NormalsStatus& StatusOf(const ElementScope& scope) {
    return scope.session.State<StatusValue>().Now({scope.session.Generation(), NormalsMeshes(scope)},
                                                  [&] { return CountStatus(TakeNormalsInput(scope)); });
}

Shown<NormalsStatusKey, NormalsStatus> LatestStatus(const ElementScope& scope) {
    return scope.session.State<StatusValue>().Latest(
        {scope.session.Generation(), NormalsMeshes(scope)}, scope.session.Workers(),
        [&] { return TakeNormalsInput(scope); }, [](NormalsInput input) { return CountStatus(input); });
}

std::vector<NormalLine> NormalLines(const ElementScope& scope, MeshLevel level, bool tangents, u32 most,
                                    bool& capped) {
    capped = false;
    std::vector<NormalLine> lines;
    const Views views = ViewsOf(scope);
    if (views.meshes.empty())
        return lines;
    const shading::Surface surface = shading::Surface::ReadOnly(views.meshes);
    const std::vector<geom::ElementSet> picked = PickedOf(scope.session, views.ids, level);
    const bool selection = AnyPicked(picked) && level != MeshLevel::Mesh;
    // The selection's corners, or one corner a fan: a fan holds one normal, and
    // a line a corner would draw each of them many times over.
    std::vector<shading::Corner> corners;
    if (selection) {
        corners = shading::CornersOf(surface, picked, LevelOf(level));
    } else {
        for (u32 fan = 0; fan < surface.fanCount(); ++fan)
            if (!surface.fan(fan).empty())
                corners.push_back(surface.fan(fan).front());
    }
    if (corners.size() > most) {
        capped = true;
        return lines;
    }
    for (const shading::Corner& corner : corners) {
        const wem::Mesh& mesh = surface.mesh(corner.mesh);
        const auto positions = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const u32 vertex = mesh.topology().from(geom::HalfedgeId(corner.halfedge)).value();
        if (vertex >= positions.size())
            continue;
        NormalLine line;
        line.at = positions[vertex];
        line.selected = selection;
        if (tangents) {
            const auto held = mesh.attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
            if (corner.halfedge >= held.size())
                continue;
            line.normal = Vector3f{held[corner.halfedge].x, held[corner.halfedge].y, held[corner.halfedge].z};
            line.custom = held[corner.halfedge].w < 0.0f; // the mirrored side, in the other colour
        } else {
            const auto held = mesh.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
            const auto custom = mesh.attributes.get<const u8>(geom::names::kNormalCustom, geom::Domain::Halfedge);
            if (corner.halfedge >= held.size())
                continue;
            line.normal = held[corner.halfedge];
            line.custom = corner.halfedge < custom.size() && custom[corner.halfedge] != 0;
        }
        lines.push_back(line);
    }
    return lines;
}

bool NormalOf(const ElementScope& scope, MeshLevel level, u32 mesh, u32 element, Vector3f& out) {
    const PreparedMesh* view = mesh < scope.offered.size() ? scope.views.Of(mesh) : nullptr;
    if (!view)
        return false;
    const wem::Mesh& held = view->View(scope.session.Document().models[scope.session.ModelIndex()], mesh);
    if (!held.hasConnectivity())
        return false;
    const geom::Topology& topology = held.topology();
    const auto normals = held.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    geom::HalfedgeId corner;
    if (level == MeshLevel::Polygon && element < topology.faceCount()) {
        corner = topology.halfedge(geom::FaceId(element));
    } else if (level == MeshLevel::Vertex && element < topology.vertexCount()) {
        for (const geom::HalfedgeId h : topology.voh(geom::VertexId(element)))
            if (!topology.isBoundary(h) && !corner.valid())
                corner = h;
    } else if (element < topology.edgeCount()) {
        corner = geom::Topology::halfedge(geom::EdgeId(element), 0);
        if (!topology.face(corner).valid())
            corner = geom::Topology::opposite(corner);
    }
    if (!corner.valid() || corner.index() >= normals.size())
        return false;
    out = normals[corner.index()];
    return true;
}

// ---- Selection ----------------------------------------------------------------------

u32 SelectHardEdges(const ElementScope& scope) {
    const std::vector<std::vector<u32>> hard = HardEdges(scope);
    ElementSelections& picks = scope.session.ElementPicksToChange();
    picks.ClearAt(MeshLevel::Edge);
    u32 count = 0;
    for (u32 m = 0; m < hard.size(); ++m) {
        if (hard[m].empty())
            continue;
        picks.Of(m).edges.SetAll(hard[m]);
        picks.primaryMesh = m;
        count += static_cast<u32>(hard[m].size());
    }
    return count;
}

namespace {

/// The faces of the smooth groups of @p seeds (per offered mesh), per offered mesh.
std::vector<std::vector<u32>> GroupsOfFaces(const ElementScope& scope, const std::vector<std::vector<u32>>& seeds) {
    const Views views = ViewsOf(scope);
    if (views.meshes.empty())
        return std::vector<std::vector<u32>>(scope.offered.size());
    const shading::Surface surface = shading::Surface::ReadOnly(views.meshes);
    std::vector<geom::ElementSet> picked(views.ids.size());
    for (usize i = 0; i < views.ids.size(); ++i)
        if (views.ids[i] < seeds.size())
            picked[i].faces = seeds[views.ids[i]];
    std::vector<std::vector<u32>> faces;
    for (geom::ElementSet& set : shading::GroupFaces(surface, picked))
        faces.push_back(std::move(set.faces));
    return PerOffered(scope.offered.size(), views.ids, std::move(faces));
}

} // namespace

u32 SelectGroups(const ElementScope& scope) {
    std::vector<std::vector<u32>> seeds(scope.offered.size());
    for (u32 m = 0; m < seeds.size(); ++m)
        if (const ElementSelection* selection = scope.session.ElementPicks().Find(m))
            seeds[m] = selection->polygons.Items();
    const std::vector<std::vector<u32>> groups = GroupsOfFaces(scope, seeds);
    ElementSelections& picks = scope.session.ElementPicksToChange();
    u32 count = 0;
    for (u32 m = 0; m < groups.size(); ++m) {
        if (groups[m].empty())
            continue;
        picks.Of(m).polygons.SetAll(groups[m]);
        count += static_cast<u32>(groups[m].size());
    }
    return count;
}

std::vector<std::vector<u32>> GroupOfFace(const ElementScope& scope, u32 mesh, u32 face) {
    std::vector<std::vector<u32>> seeds(scope.offered.size());
    if (mesh < seeds.size())
        seeds[mesh] = {face};
    return GroupsOfFaces(scope, seeds);
}

// ---- Check --------------------------------------------------------------------------

const char* NormalsRowKey(NormalsRow row) {
    switch (row) {
    case NormalsRow::Broken: return "edit.normals.check.broken";
    case NormalsRow::Seams: return "edit.normals.check.seams";
    case NormalsRow::InsideOut: return "edit.normals.check.inside_out";
    case NormalsRow::TangentsMissing: return "edit.normals.check.tangents_missing";
    case NormalsRow::TangentsBroken: return "edit.normals.check.tangents_broken";
    case NormalsRow::TangentsMirrored: return "edit.normals.check.tangents_mirrored";
    case NormalsRow::FaintHard: return "edit.normals.check.faint";
    case NormalsRow::Backwards: return "edit.normals.check.backwards";
    default: return "edit.normals.check.custom";
    }
}

namespace {

using ProblemsValue = DerivedValue<NormalsProblemsKey, std::vector<NormalsProblem>>;

NormalsProblemsKey KeyOf(const ElementScope& scope) {
    return {scope.session.Generation(), NormalsMeshes(scope), scope.session.State<NormalsViewOptions>().faintAngle};
}

/// Any thread.
std::vector<NormalsProblem> CheckProblems(const NormalsInput& input, f32 faintAngle) {
    std::vector<NormalsProblem> rows;
    if (input.meshes.empty())
        return rows;
    shading::CheckOptions options;
    options.faintAngle = faintAngle * kDegrees;
    options.uvSet = input.uvSet;
    shading::CheckReport report = shading::CheckNormals(input.Surface(), options);
    const auto add = [&](NormalsRow row, shading::CheckRow& found, bool edges, bool note) {
        NormalsProblem problem;
        problem.row = row;
        problem.count = found.count;
        problem.note = note;
        problem.level = edges ? MeshLevel::Edge : MeshLevel::Polygon;
        problem.found.resize(input.offered);
        for (usize i = 0; i < found.found.size() && i < input.ids.size(); ++i)
            problem.found[input.ids[i]] = std::move(edges ? found.found[i].edges : found.found[i].faces);
        rows.push_back(std::move(problem));
    };
    // Warnings are the rows Warcraft III's own models never show; the notes are
    // in nearly every one of them (tests/normals_census_test.cpp).
    add(NormalsRow::Broken, report.broken, false, false);
    add(NormalsRow::Seams, report.seams, true, false);
    add(NormalsRow::InsideOut, report.insideOut, false, false);
    {
        NormalsProblem missing;
        missing.row = NormalsRow::TangentsMissing;
        missing.level = MeshLevel::Mesh;
        missing.count = input.normalMaps ? input.lackTangents : 0;
        rows.push_back(std::move(missing));
    }
    add(NormalsRow::TangentsBroken, report.tangentsBroken, false, false);
    add(NormalsRow::TangentsMirrored, report.tangentsMirrored, false, false);
    add(NormalsRow::FaintHard, report.faintHard, true, true);
    add(NormalsRow::Backwards, report.backwards, false, true);
    add(NormalsRow::Custom, report.custom, false, true);
    return rows;
}

} // namespace

const std::vector<NormalsProblem>& NormalsProblems(const ElementScope& scope) {
    const NormalsProblemsKey key = KeyOf(scope);
    return scope.session.State<ProblemsValue>().Now(key, [&] { return CheckProblems(TakeNormalsInput(scope), key.faintAngle); });
}

Shown<NormalsProblemsKey, std::vector<NormalsProblem>> LatestNormalsProblems(const ElementScope& scope) {
    const NormalsProblemsKey key = KeyOf(scope);
    return scope.session.State<ProblemsValue>().Latest(
        key, scope.session.Workers(), [&] { return TakeNormalsInput(scope); },
        [angle = key.faintAngle](NormalsInput input) { return CheckProblems(input, angle); });
}

u32 SelectProblem(const ElementScope& scope, const NormalsProblem& problem) {
    if (problem.level == MeshLevel::Mesh)
        return 0;
    ElementSelections& picks = scope.session.ElementPicksToChange();
    picks.ClearAt(problem.level);
    u32 count = 0;
    for (u32 m = 0; m < problem.found.size(); ++m) {
        if (problem.found[m].empty())
            continue;
        picks.Of(m).At(problem.level).SetAll(problem.found[m]);
        picks.primaryMesh = m;
        count += static_cast<u32>(problem.found[m].size());
    }
    scope.session.SetLevel(problem.level);
    return count;
}

NormalsSaid FixProblem(const ElementScope& scope, NormalsRow row) {
    if (row == NormalsRow::TangentsMissing)
        return RunBuildTangents(scope);
    const std::vector<NormalsProblem>& rows = NormalsProblems(scope);
    const auto found = std::find_if(rows.begin(), rows.end(), [&](const NormalsProblem& p) { return p.row == row; });
    if (found == rows.end() || found->count == 0)
        return Refuse("edit.normals.refused.nothing");
    // The row's own elements, selected: the entry then holds what it fixed,
    // and Undo puts back what was selected before.
    const NormalsProblem problem = *found;
    SelectProblem(scope, problem);
    switch (row) {
    case NormalsRow::Broken:
    case NormalsRow::Seams:
    case NormalsRow::Backwards: return RunReset(scope, problem.level);
    case NormalsRow::FaintHard: return RunHardSoft(scope, problem.level, false);
    case NormalsRow::TangentsBroken:
    case NormalsRow::TangentsMirrored: return RunRebuildTangents(scope, problem.level);
    case NormalsRow::InsideOut: {
        const ToolRefusal flipped = RunFlip(scope, problem.level);
        return flipped.Refused() ? Refuse(RefusalKey(flipped)) : Said("edit.normals.notice.flipped", problem.count);
    }
    default: return Refuse("edit.normals.refused.nothing");
    }
}

} // namespace whiteout::flakes::edit
