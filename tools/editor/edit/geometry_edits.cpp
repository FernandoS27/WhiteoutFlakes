#include "edit/geometry_edits.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/prepare.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/meshes/remove.h>
#include <whiteout/models/wem/physics/references.h>

#include <algorithm>
#include <map>
#include <tuple>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

void Write(wem::Document& document, const MeshGeometryEdit& edit, u32 model, bool forward) {
    if (model >= document.models.size())
        return;
    std::vector<wem::Mesh>& meshes = document.models[model].meshes;
    // Backwards, the added meshes go first and in reverse: each is the last
    // one, so removing them in that order never moves another index (§3.16).
    if (!forward) {
        for (auto change = edit.changes.rbegin(); change != edit.changes.rend(); ++change) {
            if (!change->before && change->after && change->mesh + 1 == meshes.size())
                meshes.pop_back();
        }
    }
    for (const MeshGeometryEdit::Change& change : edit.changes) {
        const std::shared_ptr<const wem::Mesh>& mesh = forward ? change.after : change.before;
        if (!mesh)
            continue;
        if (change.mesh < meshes.size()) {
            meshes[change.mesh] = *mesh;
        } else if (forward && !change.before && change.mesh == meshes.size()) {
            meshes.push_back(*mesh); // the mesh this entry added, put back
        }
    }
    if (edit.movesSoft)
        document.models[model].physics.soft = forward ? edit.softAfter : edit.softBefore;
    // The added meshes' channels, last in the table as they were added.
    if (!edit.addedChannels.empty()) {
        if (forward) {
            for (const MeshGeometryEdit::AddedChannel& added : edit.addedChannels) {
                document.models[model].animChannels.channels.push_back(added.channel);
                for (const MeshGeometryEdit::AddedChannel::Track& track : added.tracks)
                    if (track.clip < document.clips.size() &&
                        track.container < document.clips[track.clip].containers.size())
                        document.clips[track.clip].containers[track.container].subTracks.push_back(track.track);
            }
        } else {
            std::vector<u32> ids;
            for (const MeshGeometryEdit::AddedChannel& added : edit.addedChannels)
                ids.push_back(added.channel.id);
            wem::EraseChannels(document, model, ids);
        }
    }
}

} // namespace

void Undo(wem::Document& document, const MeshGeometryEdit& edit, u32 model) {
    Write(document, edit, model, false);
}

void Redo(wem::Document& document, const MeshGeometryEdit& edit, u32 model) {
    Write(document, edit, model, true);
}

void FollowSoftPlaces(wem::Document& document, u32 model, MeshGeometryEdit& edit) {
    if (!edit.renumbers || edit.movesSoft || model >= document.models.size() ||
        document.models[model].physics.soft.empty())
        return;
    wem::PhysicsSet& physics = document.models[model].physics;
    std::vector<wem::SoftBody> before;
    u32 moved = 0;
    for (const MeshGeometryEdit::Change& change : edit.changes) {
        // A mesh the entry added had no place on it.
        if (!change.before || !change.after)
            continue;
        if (moved == 0 && before.empty())
            before = physics.soft;
        moved += wem::SoftFollowRenumberedFaces(physics, change.mesh, *change.before, *change.after);
    }
    if (moved == 0)
        return;
    edit.softBefore = std::move(before);
    edit.softAfter = physics.soft;
    edit.movesSoft = true;
}

wem::Mesh UntouchedMesh(const wem::Mesh& before) {
    wem::Mesh untouched = before;
    if (!wem::geom::IsModelled(untouched))
        wem::geom::PrepareForModelling(untouched);
    return untouched;
}

std::vector<u32> MeshesOf(const MeshGeometryEdit& edit) {
    std::vector<u32> meshes;
    meshes.reserve(edit.changes.size());
    for (const MeshGeometryEdit::Change& change : edit.changes)
        meshes.push_back(change.mesh);
    return meshes;
}

namespace {

namespace geom = ::whiteout::models::wem::geom;

using Place = std::tuple<f32, f32, f32>;

Place PlaceOf(const Vector3f& p) {
    return {p.x, p.y, p.z};
}

} // namespace

SelectionPlaces PlacesOf(const ElementSelection& selection, const wem::Mesh& mesh) {
    SelectionPlaces places;
    if (!mesh.hasConnectivity())
        return places;
    const geom::Topology& topology = mesh.topology();
    const auto at = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    for (const u32 v : selection.vertices.Items())
        if (v < at.size())
            places.vertices.push_back(at[v]);
    const auto ends = [&](const IndexSelection& edges, std::vector<std::pair<Vector3f, Vector3f>>& out) {
        for (const u32 e : edges.Items()) {
            if (e >= topology.edgeCount() || topology.isDeleted(geom::EdgeId(e)))
                continue;
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            out.emplace_back(at[topology.from(h).value()], at[topology.to(h).value()]);
        }
    };
    ends(selection.edges, places.edges);
    ends(selection.borders, places.borders);
    for (const u32 f : selection.polygons.Items()) {
        if (f >= topology.faceCount() || topology.isDeleted(geom::FaceId(f)))
            continue;
        std::vector<Vector3f>& corners = places.polygons.emplace_back();
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
            corners.push_back(at[topology.from(h).value()]);
    }
    return places;
}

void SelectAt(ElementSelection& selection, const SelectionPlaces& places, wem::Mesh& mesh) {
    selection.Clear();
    if (!mesh.hasConnectivity() && !mesh.ensureConnectivity().ok())
        return;
    const geom::Topology& topology = std::as_const(mesh).topology();
    const auto at = std::as_const(mesh).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    // Exact places: a vertex a renumbering only moved keeps its position's bits.
    std::map<Place, std::vector<u32>> by;
    for (u32 v = 0; v < at.size() && v < topology.vertexCount(); ++v)
        if (!topology.isDeleted(geom::VertexId(v)))
            by[PlaceOf(at[v])].push_back(v);
    const auto vertsAt = [&](const Vector3f& p) -> const std::vector<u32>* {
        const auto found = by.find(PlaceOf(p));
        return found == by.end() ? nullptr : &found->second;
    };
    std::vector<u32> vertices;
    for (const Vector3f& p : places.vertices)
        if (const std::vector<u32>* all = vertsAt(p))
            vertices.insert(vertices.end(), all->begin(), all->end());
    const auto edgeBetween = [&](const Vector3f& a, const Vector3f& b, bool border) -> u32 {
        const std::vector<u32>* from = vertsAt(a);
        const std::vector<u32>* to = vertsAt(b);
        if (!from || !to)
            return wem::kInvalidIndex;
        for (const u32 x : *from)
            for (const u32 y : *to) {
                const geom::HalfedgeId h = topology.findHalfedge(geom::VertexId(x), geom::VertexId(y));
                if (h.valid() && (!border || topology.isBoundary(geom::Topology::edge(h))))
                    return geom::Topology::edge(h).value();
            }
        return wem::kInvalidIndex;
    };
    std::vector<u32> edges, borders, polygons;
    for (const auto& [a, b] : places.edges)
        if (const u32 e = edgeBetween(a, b, false); e != wem::kInvalidIndex)
            edges.push_back(e);
    for (const auto& [a, b] : places.borders)
        if (const u32 e = edgeBetween(a, b, true); e != wem::kInvalidIndex)
            borders.push_back(e);
    for (const std::vector<Vector3f>& corners : places.polygons) {
        const std::vector<u32>* first = corners.empty() ? nullptr : vertsAt(corners.front());
        if (!first)
            continue;
        std::vector<Place> want;
        for (const Vector3f& p : corners)
            want.push_back(PlaceOf(p));
        std::sort(want.begin(), want.end());
        u32 found = wem::kInvalidIndex;
        for (const u32 v : *first) {
            for (const geom::FaceId f : topology.vf(geom::VertexId(v))) {
                if (!f.valid() || found != wem::kInvalidIndex)
                    continue;
                std::vector<Place> has;
                for (const geom::HalfedgeId h : topology.fh(f))
                    has.push_back(PlaceOf(at[topology.from(h).value()]));
                std::sort(has.begin(), has.end());
                if (has == want)
                    found = f.value();
            }
        }
        if (found != wem::kInvalidIndex)
            polygons.push_back(found);
    }
    const auto set = [](IndexSelection& level, std::vector<u32> ids) {
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        level.SetAll(ids);
    };
    set(selection.vertices, std::move(vertices));
    set(selection.edges, std::move(edges));
    set(selection.borders, std::move(borders));
    set(selection.polygons, std::move(polygons));
}

} // namespace whiteout::flakes::edit
