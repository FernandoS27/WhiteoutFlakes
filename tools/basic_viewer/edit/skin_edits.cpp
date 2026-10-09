#include "edit/skin_edits.h"

#include "edit/edit_session.h"
#include "edit/skin_state.h"
#include "edit/skin_view.h"

#include <algorithm>
#include <chrono>
#include <limits>
#include <utility>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;

namespace {

/// @p mesh's influences for @p vertex as a value, empty for a vertex the
/// binding does not reach.
std::vector<geom::Influence> InfluencesOf(const wem::Mesh& mesh, u32 vertex) {
    const std::span<const geom::Influence> span = mesh.skin.forVertex(vertex);
    return std::vector<geom::Influence>(span.begin(), span.end());
}

bool SameInfluences(std::span<const geom::Influence> a, std::span<const geom::Influence> b) {
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].bone != b[i].bone || a[i].weight != b[i].weight)
            return false;
    }
    return true;
}

/**
 * @brief Write a whole change list onto @p mesh in one pass.
 *
 * `assignVertex` splices, so it moves every later vertex's influences; calling
 * it once per vertex of a 60,000-vertex selection is quadratic. Rebuilding the
 * CSR once is linear, and a command that touches a whole leg is the normal
 * case here rather than the exception.
 */
void ApplyChanges(wem::Mesh& mesh, const std::vector<SkinVertexChange>& changes, bool after) {
    if (changes.empty())
        return;
    const u32 count = mesh.skin.vertexCount() != 0 ? mesh.skin.vertexCount() : mesh.vertexCount();
    if (count == 0)
        return;

    geom::SkinBinding rebuilt;
    rebuilt.offsets.reserve(static_cast<std::size_t>(count) + 1);
    rebuilt.influences.reserve(mesh.skin.influences.size());

    // The changes are ascending, so one cursor walks them beside the vertices.
    std::size_t next = 0;
    for (u32 v = 0; v < count; ++v) {
        rebuilt.offsets.push_back(static_cast<u32>(rebuilt.influences.size()));
        if (next < changes.size() && changes[next].vertex == v) {
            const std::vector<geom::Influence>& values =
                after ? changes[next].after : changes[next].before;
            rebuilt.influences.insert(rebuilt.influences.end(), values.begin(), values.end());
            ++next;
            continue;
        }
        const std::span<const geom::Influence> held = mesh.skin.forVertex(v);
        rebuilt.influences.insert(rebuilt.influences.end(), held.begin(), held.end());
    }
    rebuilt.offsets.push_back(static_cast<u32>(rebuilt.influences.size()));
    mesh.skin = std::move(rebuilt);
    mesh.skin.sortByWeight();
}

void StepSkin(wem::Document& document, const SkinEdit& edit, u32 model, bool after) {
    if (model >= document.models.size())
        return;
    wem::Model& mdl = document.models[model];
    for (const SkinMeshChange& change : edit.meshes) {
        if (change.mesh >= mdl.meshes.size())
            continue;
        wem::Mesh& mesh = mdl.meshes[change.mesh];
        const std::optional<geom::SkinBinding>& whole =
            after ? change.afterWhole : change.beforeWhole;
        if (whole.has_value()) {
            mesh.skin = *whole;
            continue;
        }
        ApplyChanges(mesh, change.vertices, after);
    }
}

} // namespace

void WriteVertexInfluences(wem::Mesh& mesh, u32 vertex,
                           std::span<const geom::Influence> influences) {
    if (mesh.skin.offsets.empty()) {
        // A mesh no file skinned at all. The first weight written to it is what
        // makes it skinned, and an empty binding is not the same as a binding
        // of empty vertices — `assignVertex` on the first would do nothing.
        if (influences.empty())
            return;
        mesh.skin.reset(mesh.vertexCount());
    }
    mesh.skin.assignVertex(vertex, influences);
}

// ---- Capture and make --------------------------------------------------------

SkinCapture CaptureSkin(const wem::Model& model, const SkinSelection& picks) {
    SkinCapture capture;
    for (u32 m = 0; m < picks.meshes.size() && m < model.meshes.size(); ++m) {
        const std::vector<u32>& items = picks.Of(m).Items();
        if (items.empty())
            continue;
        capture.meshes.push_back(CaptureSkinVertices(model, m, items).meshes.front());
    }
    return capture;
}

SkinCapture CaptureSkinVertices(const wem::Model& model, u32 mesh,
                                std::span<const u32> vertices) {
    SkinCapture capture;
    if (mesh >= model.meshes.size() || vertices.empty())
        return capture;
    const wem::Mesh& source = model.meshes[mesh];

    SkinCapture::MeshEntry entry;
    entry.mesh = mesh;
    entry.unskinned = source.skin.offsets.empty();
    entry.vertices.assign(vertices.begin(), vertices.end());
    std::sort(entry.vertices.begin(), entry.vertices.end());
    entry.vertices.erase(std::unique(entry.vertices.begin(), entry.vertices.end()),
                         entry.vertices.end());
    entry.before.reserve(entry.vertices.size());
    for (const u32 vertex : entry.vertices)
        entry.before.push_back(InfluencesOf(source, vertex));
    capture.meshes.push_back(std::move(entry));
    return capture;
}

SkinCapture CaptureSkinWhole(const wem::Model& model, std::span<const u32> meshes) {
    SkinCapture capture;
    for (const u32 mesh : meshes) {
        if (mesh >= model.meshes.size())
            continue;
        SkinCapture::MeshEntry entry;
        entry.mesh = mesh;
        entry.whole = model.meshes[mesh].skin;
        capture.meshes.push_back(std::move(entry));
    }
    return capture;
}

SkinEdit MakeSkinEdit(const wem::Model& model, SkinCapture capture) {
    SkinEdit edit;
    for (SkinCapture::MeshEntry& entry : capture.meshes) {
        if (entry.mesh >= model.meshes.size())
            continue;
        const wem::Mesh& mesh = model.meshes[entry.mesh];

        if (entry.whole.has_value()) {
            if (entry.whole->offsets == mesh.skin.offsets &&
                SameInfluences(entry.whole->influences, mesh.skin.influences))
                continue;
            SkinMeshChange change;
            change.mesh = entry.mesh;
            change.beforeWhole = std::move(entry.whole);
            change.afterWhole = mesh.skin;
            edit.meshes.push_back(std::move(change));
            continue;
        }

        if (entry.unskinned) {
            if (mesh.skin.offsets.empty())
                continue;
            SkinMeshChange change;
            change.mesh = entry.mesh;
            change.beforeWhole = geom::SkinBinding{};
            change.afterWhole = mesh.skin;
            edit.meshes.push_back(std::move(change));
            continue;
        }

        SkinMeshChange change;
        change.mesh = entry.mesh;
        for (std::size_t i = 0; i < entry.vertices.size(); ++i) {
            const u32 vertex = entry.vertices[i];
            const std::span<const geom::Influence> now = mesh.skin.forVertex(vertex);
            if (SameInfluences(entry.before[i], now))
                continue;
            SkinVertexChange vertexChange;
            vertexChange.vertex = vertex;
            vertexChange.before = std::move(entry.before[i]);
            vertexChange.after.assign(now.begin(), now.end());
            change.vertices.push_back(std::move(vertexChange));
        }
        if (!change.vertices.empty())
            edit.meshes.push_back(std::move(change));
    }
    return edit;
}

std::vector<u32> MeshesOf(const SkinEdit& edit) {
    std::vector<u32> meshes;
    meshes.reserve(edit.meshes.size());
    for (const SkinMeshChange& change : edit.meshes)
        meshes.push_back(change.mesh);
    std::sort(meshes.begin(), meshes.end());
    meshes.erase(std::unique(meshes.begin(), meshes.end()), meshes.end());
    return meshes;
}

void Undo(wem::Document& document, const SkinEdit& edit, u32 model) {
    StepSkin(document, edit, model, false);
}

void Redo(wem::Document& document, const SkinEdit& edit, u32 model) {
    StepSkin(document, edit, model, true);
}

// ---- The saved setup ---------------------------------------------------------

namespace {

std::optional<geom::AttrLayer> LayerOf(const wem::Mesh& mesh, const std::string& name) {
    const geom::AttrLayer* layer = mesh.attributes.layer(name, geom::Domain::Vertex);
    if (layer == nullptr)
        return std::nullopt;
    return *layer;
}

bool SameLayer(const std::optional<geom::AttrLayer>& a, const std::optional<geom::AttrLayer>& b) {
    if (a.has_value() != b.has_value())
        return false;
    if (!a.has_value())
        return true;
    return a->name == b->name && a->domain == b->domain && a->type == b->type &&
           a->storage == b->storage && a->data == b->data;
}

void RestoreLayer(wem::Mesh& mesh, const SkinLayerChange& change,
                  const std::optional<geom::AttrLayer>& target) {
    if (!target.has_value()) {
        mesh.attributes.remove(change.layer, geom::Domain::Vertex);
        return;
    }
    geom::AttrLayer& layer =
        mesh.attributes.create(target->name, target->domain, target->type, target->storage);
    layer.data = target->data;
}

void StepSetup(wem::Document& document, const SkinSetupEdit& edit, u32 model, bool after) {
    if (model >= document.models.size())
        return;
    wem::Model& mdl = document.models[model];

    // The pose list first: a node's `poseDeltas` is parallel to it, and putting
    // the records back against a list of the other length would leave the two
    // disagreeing for as long as the restore ran.
    const std::optional<std::vector<wem::TestPose>>& poses =
        after ? edit.posesAfter : edit.posesBefore;
    if (poses.has_value()) {
        mdl.testPoses = *poses;
        mdl.tPose = after ? edit.tPoseAfter : edit.tPoseBefore;
    }

    const std::vector<std::pair<u32, wem::NodeSkinSetup>>& nodes =
        after ? edit.nodesAfter : edit.nodesBefore;
    for (const auto& [node, setup] : nodes) {
        if (node >= mdl.nodes.size())
            continue;
        mdl.nodes.nodes[node].skin = setup;
    }

    for (const SkinLayerChange& change : edit.layers) {
        if (change.mesh >= mdl.meshes.size())
            continue;
        RestoreLayer(mdl.meshes[change.mesh], change, after ? change.after : change.before);
    }
}

} // namespace

void CaptureSkinNodes(SkinSetupCapture& capture, const wem::Model& model,
                      std::span<const u32> nodes) {
    for (const u32 node : nodes) {
        if (node >= model.nodes.size())
            continue;
        const auto held = std::find_if(capture.nodes.begin(), capture.nodes.end(),
                                       [&](const auto& pair) { return pair.first == node; });
        if (held != capture.nodes.end())
            continue;
        capture.nodes.emplace_back(node, model.nodes.nodes[node].skin);
    }
}

void CaptureSkinAllNodes(SkinSetupCapture& capture, const wem::Model& model) {
    std::vector<u32> all(model.nodes.size());
    for (u32 node = 0; node < all.size(); ++node)
        all[node] = node;
    CaptureSkinNodes(capture, model, all);
}

void CaptureSkinPoses(SkinSetupCapture& capture, const wem::Model& model) {
    if (!capture.poses.has_value()) {
        capture.poses = model.testPoses;
        capture.tPose = model.tPose;
    }
}

void CaptureSkinLayer(SkinSetupCapture& capture, const wem::Model& model, u32 mesh,
                      const std::string& layer) {
    if (mesh >= model.meshes.size())
        return;
    const auto held = std::find_if(capture.layers.begin(), capture.layers.end(),
                                   [&](const SkinSetupCapture::Layer& entry) {
                                       return entry.mesh == mesh && entry.layer == layer;
                                   });
    if (held != capture.layers.end())
        return;
    SkinSetupCapture::Layer entry;
    entry.mesh = mesh;
    entry.layer = layer;
    entry.before = LayerOf(model.meshes[mesh], layer);
    capture.layers.push_back(std::move(entry));
}

SkinSetupEdit MakeSkinSetupEdit(const wem::Model& model, SkinSetupCapture capture) {
    SkinSetupEdit edit;
    for (auto& [node, before] : capture.nodes) {
        if (node >= model.nodes.size())
            continue;
        const wem::NodeSkinSetup& now = model.nodes.nodes[node].skin;
        if (before == now)
            continue;
        edit.nodesBefore.emplace_back(node, std::move(before));
        edit.nodesAfter.emplace_back(node, now);
    }

    if (capture.poses.has_value() &&
        (*capture.poses != model.testPoses || capture.tPose != model.tPose)) {
        edit.posesBefore = std::move(capture.poses);
        edit.posesAfter = model.testPoses;
        edit.tPoseBefore = capture.tPose;
        edit.tPoseAfter = model.tPose;
    }

    for (SkinSetupCapture::Layer& entry : capture.layers) {
        if (entry.mesh >= model.meshes.size())
            continue;
        std::optional<geom::AttrLayer> now = LayerOf(model.meshes[entry.mesh], entry.layer);
        if (SameLayer(entry.before, now))
            continue;
        SkinLayerChange change;
        change.mesh = entry.mesh;
        change.layer = std::move(entry.layer);
        change.before = std::move(entry.before);
        change.after = std::move(now);
        edit.layers.push_back(std::move(change));
    }
    return edit;
}

void Undo(wem::Document& document, const SkinSetupEdit& edit, u32 model) {
    StepSetup(document, edit, model, false);
}

void Redo(wem::Document& document, const SkinSetupEdit& edit, u32 model) {
    StepSetup(document, edit, model, true);
}

std::vector<u32> NodesOf(const SkinSetupEdit& edit) {
    std::vector<u32> nodes;
    nodes.reserve(edit.nodesBefore.size());
    for (const auto& [node, setup] : edit.nodesBefore)
        nodes.push_back(node);
    return nodes;
}

// ---- The commands (§6.3) -------------------------------------------------------

namespace skinning = ::whiteout::models::wem::skinning;

namespace {

/// Whether @p op writes weight ONTO @p bone, which is what §6.4 restricts to
/// Bone nodes and what a bone lock refuses. Remove and Replace's source take
/// weight AWAY, and weight already sitting on a helper may always be removed.
bool WritesOntoBone(SkinOp op) {
    switch (op) {
    case SkinOp::Rigid:
    case SkinOp::Set:
    case SkinOp::Add:
    case SkinOp::Scale:
        return true;
    default:
        return false;
    }
}

bool NeedsBone(SkinOp op) {
    return WritesOntoBone(op) || op == SkinOp::Remove || op == SkinOp::Replace;
}

/// The vertices the scope will write: every member of every point in it. A
/// point is written whole (§3.2), so a member the user never clicked still
/// moves, and the journal has to hold it or an undo would leave a seam open.
std::vector<u32> MembersOf(const skinning::PointTable& table, std::span<const u32> scope) {
    std::vector<u32> vertices;
    for (const u32 point : scope) {
        const std::span<const u32> members = table.membersOf(point);
        vertices.insert(vertices.end(), members.begin(), members.end());
    }
    std::sort(vertices.begin(), vertices.end());
    vertices.erase(std::unique(vertices.begin(), vertices.end()), vertices.end());
    return vertices;
}

/// The points of @p scope no lock holds: what a command would actually write.
std::vector<u32> UnlockedOf(const wem::Mesh& mesh, const skinning::PointTable& table,
                            std::span<const u32> scope) {
    std::vector<u32> free;
    free.reserve(scope.size());
    for (const u32 point : scope) {
        if (!skinning::PointLocked(mesh, table, point))
            free.push_back(point);
    }
    return free;
}

skinning::SkinResult RunOne(wem::Mesh& mesh, const wem::NodeTree& nodes,
                            const skinning::PointTable& table, std::span<const u32> scope,
                            const SkinOpRequest& request) {
    const skinning::SkinScope span{scope, {}};
    switch (request.op) {
    case SkinOp::Rigid:
        return skinning::Rigid(mesh, nodes, table, span, request.bone);
    case SkinOp::Set:
        return skinning::Set(mesh, nodes, table, span, request.bone, request.value);
    case SkinOp::Add:
        return skinning::Add(mesh, nodes, table, span, request.bone, request.value);
    case SkinOp::Scale:
        return skinning::Scale(mesh, nodes, table, span, request.bone, request.value);
    case SkinOp::Remove:
        return skinning::Remove(mesh, nodes, table, span, request.bone);
    case SkinOp::Normalize:
        return skinning::Normalize(mesh, nodes, table, span);
    case SkinOp::Prune:
        return skinning::Prune(mesh, nodes, table, span, request.value);
    case SkinOp::Limit:
        return skinning::Limit(mesh, nodes, table, span, request.width);
    case SkinOp::Replace:
        return skinning::Replace(mesh, nodes, table, span, request.bone, request.target);
    case SkinOp::Unify:
        return skinning::Unify(mesh, nodes, table, span);
    case SkinOp::Smooth:
        return skinning::Smooth(mesh, nodes, table, span, request.value > 0.0f ? request.value : 0.5f, 1);
    case SkinOp::Lock:
    case SkinOp::Unlock:
        break;
    }
    return {};
}

} // namespace

SkinEdit QuantizeToClassic(wem::Model& model, const SkinSelection& picks,
                           std::span<const skinning::PointTable> points,
                           std::span<const wem::WrittenSkin> classic) {
    SkinCapture capture = CaptureSkinScope(model, picks, points);
    for (u32 m = 0; m < model.meshes.size() && m < classic.size(); ++m) {
        const std::vector<u32> scope = ScopeOf(picks, m, points);
        if (scope.empty())
            continue;
        wem::Mesh& mesh = model.meshes[m];
        for (const u32 point : scope) {
            // A locked point is never written (§6.2).
            if (skinning::PointLocked(mesh, points[m], point))
                continue;
            // The point's group, from the first member the file holds: repair
            // twins share a merge group and the geoset keeps one of them, and
            // every member of a point is written the same (§3.2).
            const std::span<const u32> members = points[m].membersOf(point);
            std::span<const wem::WrittenInfluence> written;
            for (const u32 vertex : members) {
                written = WrittenOf(classic[m], vertex);
                if (!written.empty())
                    break;
            }
            if (written.empty() || members.empty())
                continue; // A point the file binds to nothing keeps what it has.
            std::vector<geom::Influence> flat;
            flat.reserve(written.size());
            for (const wem::WrittenInfluence& one : written)
                flat.push_back({one.node, one.weight});
            // A locked bone's weight never moves either: a group that would
            // move one leaves the point as it is.
            const std::vector<geom::Influence> now = InfluencesOf(mesh, members.front());
            bool movesLock = false;
            for (u32 node = 0; node < model.nodes.size() && !movesLock; ++node) {
                if (!model.nodes.nodes[node].skin.locked)
                    continue;
                f32 was = 0.0f;
                f32 will = 0.0f;
                for (const geom::Influence& one : now)
                    was += one.bone == node ? one.weight : 0.0f;
                for (const geom::Influence& one : flat)
                    will += one.bone == node ? one.weight : 0.0f;
                movesLock = std::abs(was - will) > 1e-4f;
            }
            if (movesLock)
                continue;
            for (const u32 vertex : members)
                WriteVertexInfluences(mesh, vertex, flat);
        }
    }
    return MakeSkinEdit(model, std::move(capture));
}

// ---- Saved test poses (§11.5) ----------------------------------------------------

SkinSetupEdit SaveTestPose(wem::Model& model, const std::string& name, u32 clip, f32 timeMs,
                           std::span<const NodeDelta> deltas) {
    if (name.empty())
        return {};
    SkinSetupCapture capture;
    // Saving one resizes EVERY node's `poseDeltas`, so every node is captured
    // along with the list (§13.1).
    CaptureSkinPoses(capture, model);
    CaptureSkinAllNodes(capture, model);

    wem::TestPose made;
    made.name = name;
    made.clip = clip;
    made.timeMs = timeMs;
    const auto at = std::find_if(model.testPoses.begin(), model.testPoses.end(),
                                 [&](const wem::TestPose& one) { return one.name == name; });
    u32 slot = 0;
    if (at != model.testPoses.end()) {
        slot = static_cast<u32>(at - model.testPoses.begin());
        *at = made;
    } else {
        slot = static_cast<u32>(model.testPoses.size());
        model.testPoses.push_back(made);
    }
    // Every node gets an entry, the identity where it was not moved: a node
    // whose list is short would otherwise read as a node added since. The
    // sources follow it one for one, and a pose saved by hand has none.
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        wem::NodeSkinSetup& skin = model.nodes.nodes[n].skin;
        skin.poseDeltas.resize(model.testPoses.size());
        const NodeDelta* moved = FindDelta(deltas, n);
        skin.poseDeltas[slot] =
            moved ? wem::PoseDelta{moved->rotation, moved->translation} : wem::PoseDelta{};
        if (!skin.poseSources.empty()) {
            skin.poseSources.resize(model.testPoses.size(), wem::TPoseSource::None);
            skin.poseSources[slot] = wem::TPoseSource::None;
        }
    }
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinSetupEdit RenameTestPose(wem::Model& model, u32 pose, const std::string& name) {
    if (pose >= model.testPoses.size() || name.empty() || model.testPoses[pose].name == name)
        return {};
    SkinSetupCapture capture;
    CaptureSkinPoses(capture, model);
    model.testPoses[pose].name = name;
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinSetupEdit DeleteTestPose(wem::Model& model, u32 pose) {
    if (pose >= model.testPoses.size())
        return {};
    SkinSetupCapture capture;
    CaptureSkinPoses(capture, model);
    CaptureSkinAllNodes(capture, model);
    model.testPoses.erase(model.testPoses.begin() + pose);
    // The T-pose is an index into that list, so it shifts with it and goes when
    // it is the one deleted.
    if (model.tPose == pose)
        model.tPose = wem::kInvalidIndex;
    else if (model.tPose != wem::kInvalidIndex && model.tPose > pose)
        --model.tPose;
    // The entry goes from every node with it: the lists are parallel, and a
    // node left one long would read the next pose's delta (§11.5).
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        wem::NodeSkinSetup& skin = model.nodes.nodes[n].skin;
        if (pose < skin.poseDeltas.size())
            skin.poseDeltas.erase(skin.poseDeltas.begin() + pose);
        if (skin.poseDeltas.size() > model.testPoses.size())
            skin.poseDeltas.resize(model.testPoses.size());
        if (pose < skin.poseSources.size())
            skin.poseSources.erase(skin.poseSources.begin() + pose);
        if (skin.poseSources.size() > skin.poseDeltas.size())
            skin.poseSources.resize(skin.poseDeltas.size());
    }
    return MakeSkinSetupEdit(model, std::move(capture));
}

std::vector<NodeDelta> TestPoseDeltas(const wem::Model& model, u32 pose) {
    std::vector<NodeDelta> out;
    if (pose >= model.testPoses.size())
        return out;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const std::vector<wem::PoseDelta>& held = model.nodes.nodes[n].skin.poseDeltas;
        if (pose >= held.size())
            continue;
        // The identity is not a hand move: a pose that leaves a bone alone must
        // leave `deltas` empty for it, or every bone would read as posed.
        SetDelta(out, {n, held[pose].rotation, held[pose].translation});
    }
    return out;
}

// ---- New Part (§9.2) and Soften (§9.4) ------------------------------------------

void Undo(wem::Document& document, const NewPartEdit& edit, u32 model) {
    // The weights name the bone, so they go back before it does.
    Undo(document, edit.skin, model);
    Undo(document, edit.node, model);
}

void Redo(wem::Document& document, const NewPartEdit& edit, u32 model) {
    Redo(document, edit.node, model);
    Redo(document, edit.skin, model);
}

void Undo(wem::NodeTree& tree, const NewPartEdit& edit) {
    Undo(tree, edit.node);
}

void Redo(wem::NodeTree& tree, const NewPartEdit& edit) {
    Redo(tree, edit.node);
}

NewPartEdit NewPart(wem::Model& model, const SkinSelection& picks,
                    std::span<const skinning::PointTable> points, u32 parent,
                    const Vector3f& pivot) {
    NewPartEdit out;
    if (picks.Empty() || parent >= model.nodes.size())
        return out;
    wem::Node made;
    made.kind = wem::NodeKind::Bone;
    made.parent = parent;
    // The hinge is a MODEL-space point, and a node's place is its local
    // transform: `AddNode` conforms the pivot from the bind chain, so setting
    // `pivot` directly would be overwritten. This is the same world-to-local
    // step the Nodes workspace's Create makes (`node_create.cpp`, C25).
    wem::Transform world;
    world.translation = pivot;
    made.local = wem::FromMatrix(wem::ToMatrix(world) *
                                 Matrix44f::inverse(wem::ToMatrix(model.nodes.worldBind(parent))));
    // `<parent>_PartNN`, the next free number (§9.2).
    made.name = UniqueNodeName(model.nodes, model.nodes.nodes[parent].name + "_Part");
    // Through the Nodes workspace's own path, so the bind poses are seeded and
    // the pivot conformed: it is the bone Create would have made (C25).
    out.node = AddNode(model.nodes, std::move(made));
    if (out.node.empty())
        return out;

    SkinOpRequest request;
    request.op = SkinOp::Rigid;
    request.bone = out.node.node;
    SkinCapture capture = CaptureSkinScope(model, picks, points);
    WriteSkin(model, picks, points, request);
    out.skin = MakeSkinEdit(model, std::move(capture));
    return out;
}

namespace {

/// The position a point stands at: its first member's. Every member shares it
/// to within the weld tolerance, which is what made them one point (§3.2).
Vector3f PositionOf(const wem::Mesh& mesh, const skinning::PointTable& table, u32 point) {
    const std::span<const Vector3f> positions =
        mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    const std::span<const u32> members = table.membersOf(point);
    if (members.empty() || members.front() >= positions.size())
        return {0, 0, 0};
    return positions[members.front()];
}

/// The one bone a point goes to wholly, or `kInvalidNode` when it is blended.
u32 WhollyOn(const wem::Mesh& mesh, const skinning::PointTable& table, u32 point) {
    const std::span<const u32> members = table.membersOf(point);
    u32 bone = wem::kInvalidNode;
    for (const u32 vertex : members) {
        if (vertex >= mesh.skin.vertexCount())
            continue;
        for (const wem::geom::Influence& influence : mesh.skin.forVertex(vertex)) {
            if (influence.weight < 0.999f)
                return wem::kInvalidNode;
            if (bone != wem::kInvalidNode && bone != influence.bone)
                return wem::kInvalidNode;
            bone = influence.bone;
        }
    }
    return bone;
}

/// The geodesic distance from every point of @p within to the nearest of
/// @p seeds, over the welded ring and through @p within alone: Dijkstra with
/// the edge lengths the mesh actually has, not a hop count, so a long thin
/// band and a short fat one soften the same way.
std::vector<f32> GeodesicFrom(const wem::Mesh& mesh, const skinning::PointTable& table,
                              const std::vector<u32>& within, const std::vector<u32>& seeds) {
    constexpr f32 kFar = std::numeric_limits<f32>::max();
    std::vector<f32> best(table.pointCount, kFar);
    std::vector<u8> inside(table.pointCount, 0);
    for (const u32 point : within)
        if (point < inside.size())
            inside[point] = 1;
    // A simple binary heap over (distance, point).
    std::vector<std::pair<f32, u32>> heap;
    for (const u32 seed : seeds) {
        if (seed >= best.size())
            continue;
        best[seed] = 0.0f;
        heap.push_back({0.0f, seed});
    }
    const auto worse = [](const std::pair<f32, u32>& a, const std::pair<f32, u32>& b) {
        return a.first > b.first;
    };
    std::make_heap(heap.begin(), heap.end(), worse);
    while (!heap.empty()) {
        std::pop_heap(heap.begin(), heap.end(), worse);
        const std::pair<f32, u32> at = heap.back();
        heap.pop_back();
        if (at.first > best[at.second])
            continue;
        const Vector3f here = PositionOf(mesh, table, at.second);
        for (const u32 next : table.ringOf(at.second)) {
            if (next >= inside.size() || !inside[next])
                continue;
            const f32 step = (PositionOf(mesh, table, next) - here).length();
            const f32 through = at.first + std::max(step, 1e-6f);
            if (through >= best[next])
                continue;
            best[next] = through;
            heap.push_back({through, next});
            std::push_heap(heap.begin(), heap.end(), worse);
        }
    }
    return best;
}

} // namespace

u32 SoftenPartner(const wem::Model& model, const SkinSelection& picks,
                  std::span<const skinning::PointTable> points, u32 bone) {
    if (bone == wem::kInvalidNode || bone >= model.nodes.size())
        return wem::kInvalidNode;
    // The bone that holds the most points WHOLLY, just outside the band on the
    // other side (§9.4). Just outside is the band's one ring, less the band.
    std::vector<u32> held(model.nodes.size(), 0);
    for (u32 m = 0; m < picks.meshes.size() && m < model.meshes.size(); ++m) {
        const std::vector<u32> scope = ScopeOf(picks, m, points);
        if (scope.empty() || m >= points.size())
            continue;
        std::vector<u8> inBand(points[m].pointCount, 0);
        for (const u32 point : scope)
            if (point < inBand.size())
                inBand[point] = 1;
        for (const u32 point : skinning::GrowPoints(points[m], scope, 1)) {
            if (point < inBand.size() && inBand[point])
                continue;
            const u32 whole = WhollyOn(model.meshes[m], points[m], point);
            if (whole != wem::kInvalidNode && whole != bone && whole < held.size())
                ++held[whole];
        }
    }
    u32 best = wem::kInvalidNode;
    u32 most = 0;
    for (u32 n = 0; n < held.size(); ++n) {
        if (held[n] > most && model.nodes.nodes[n].kind == wem::NodeKind::Bone) {
            most = held[n];
            best = n;
        }
    }
    return best;
}

SkinRun Soften(wem::Model& model, const SkinSelection& picks,
               std::span<const skinning::PointTable> points, u32 boneA, u32 boneB) {
    SkinRun run;
    if (boneA == wem::kInvalidNode || boneB == wem::kInvalidNode || boneA == boneB)
        return run;
    SkinCapture capture = CaptureSkinScope(model, picks, points);
    for (u32 m = 0; m < picks.meshes.size() && m < model.meshes.size(); ++m) {
        const std::vector<u32> scope = ScopeOf(picks, m, points);
        if (scope.empty() || m >= points.size())
            continue;
        wem::Mesh& mesh = model.meshes[m];
        const skinning::PointTable& table = points[m];
        // Measured within the selection PLUS one ring, which is where the
        // anchors are: the band itself is blended, so nothing in it goes
        // wholly to either bone (§9.4).
        const std::vector<u32> reach = skinning::GrowPoints(table, scope, 1);
        std::vector<u32> anchorsA, anchorsB;
        for (const u32 point : reach) {
            const u32 whole = WhollyOn(mesh, table, point);
            if (whole == boneA)
                anchorsA.push_back(point);
            else if (whole == boneB)
                anchorsB.push_back(point);
        }
        if (anchorsA.empty() || anchorsB.empty())
            continue;
        const std::vector<f32> toA = GeodesicFrom(mesh, table, reach, anchorsA);
        const std::vector<f32> toB = GeodesicFrom(mesh, table, reach, anchorsB);

        std::vector<f32> strength;
        strength.reserve(scope.size());
        for (const u32 point : scope) {
            const f32 dA = toA[point];
            const f32 dB = toB[point];
            f32 t = 0.5f;
            if (dA < std::numeric_limits<f32>::max() && dB < std::numeric_limits<f32>::max() &&
                dA + dB > 1e-9f) {
                const f32 x = std::clamp(dA / (dA + dB), 0.0f, 1.0f);
                t = x * x * (3.0f - 2.0f * x); // smoothstep(0, 1, x)
            }
            strength.push_back(t);
        }
        // Rigid to A, then B written at `t`: §6.1 hands the remaining `1 - t`
        // to the only other unlocked influence, which is A. That is §9.4's
        // `Set(A, 1 - t)` and `Set(B, t)`, done through `ops` in two calls
        // rather than two per point.
        skinning::SkinScope whole;
        whole.points = scope;
        run.result += skinning::Rigid(mesh, model.nodes, table, whole, boneA);
        skinning::SkinScope blended;
        blended.points = scope;
        blended.strength = strength;
        run.result += skinning::Set(mesh, model.nodes, table, blended, boneB, 1.0f);
    }
    run.edit = MakeSkinEdit(model, std::move(capture));
    return run;
}

std::vector<u32> BonesOfSelection(const wem::Model& model, const SkinSelection& picks) {
    std::vector<u8> named(model.nodes.size(), 0);
    bool any = false;
    for (u32 m = 0; m < picks.meshes.size() && m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        for (const u32 vertex : picks.Of(m).Items()) {
            if (vertex >= mesh.skin.vertexCount())
                continue;
            any = true;
            for (const wem::geom::Influence& influence : mesh.skin.forVertex(vertex))
                if (influence.weight > 0.0f && influence.bone < named.size())
                    named[influence.bone] = 1;
        }
    }
    std::vector<u32> bones;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        if (model.nodes.nodes[n].kind != wem::NodeKind::Bone)
            continue;
        // Nothing selected means the whole model, as every other command here
        // reads it (§6.3).
        if (!any || named[n])
            bones.push_back(n);
    }
    return bones;
}

std::vector<u32> ScopeOf(const SkinSelection& picks, u32 mesh,
                         std::span<const skinning::PointTable> points) {
    std::vector<u32> scope;
    if (mesh >= points.size())
        return scope;
    const std::vector<u32>& items = picks.Of(mesh).Items();
    scope.reserve(items.size());
    for (const u32 vertex : items) {
        const u32 point = points[mesh].pointOfVertex(vertex);
        if (point != wem::kInvalidIndex)
            scope.push_back(point);
    }
    std::sort(scope.begin(), scope.end());
    scope.erase(std::unique(scope.begin(), scope.end()), scope.end());
    return scope;
}

const char* SkinRefusalKey(SkinRefusal refusal) {
    switch (refusal) {
    case SkinRefusal::None:
        return "";
    case SkinRefusal::NoSelection:
        return "skin.refuse.selection";
    case SkinRefusal::NoBone:
        return "skin.refuse.bone";
    case SkinRefusal::NotABone:
        return "skin.refuse.notabone";
    case SkinRefusal::NoTarget:
        return "skin.refuse.target";
    case SkinRefusal::SameBone:
        return "skin.refuse.samebone";
    case SkinRefusal::BoneLocked:
        return "skin.refuse.bonelocked";
    case SkinRefusal::AllLocked:
        return "skin.refuse.locked";
    case SkinRefusal::NoChange:
        return "skin.refuse.nochange";
    }
    return "";
}

SkinRefusal CheckSkinBone(const wem::Model& model, const SkinOpRequest& request) {
    if (NeedsBone(request.op)) {
        if (request.bone == wem::kInvalidNode || request.bone >= model.nodes.size())
            return SkinRefusal::NoBone;
        if (WritesOntoBone(request.op) &&
            model.nodes.nodes[request.bone].kind != wem::NodeKind::Bone)
            return SkinRefusal::NotABone;
        // Rigid, Set, Add and Scale write ONTO the bone; Remove takes weight
        // away from it. Either way a locked bone's weight never moves.
        if ((WritesOntoBone(request.op) || request.op == SkinOp::Remove) &&
            model.nodes.nodes[request.bone].skin.locked)
            return SkinRefusal::BoneLocked;
    }
    if (request.op == SkinOp::Replace) {
        if (request.target == wem::kInvalidNode || request.target >= model.nodes.size())
            return SkinRefusal::NoTarget;
        if (request.target == request.bone)
            return SkinRefusal::SameBone;
        if (model.nodes.nodes[request.target].kind != wem::NodeKind::Bone)
            return SkinRefusal::NotABone;
        if (model.nodes.nodes[request.target].skin.locked)
            return SkinRefusal::BoneLocked;
    }
    return SkinRefusal::None;
}

u32 WritableSkinPoints(const wem::Model& model, const SkinSelection& picks,
                       std::span<const skinning::PointTable> points,
                       const SkinOpRequest& request) {
    u32 writable = 0;
    for (u32 m = 0; m < picks.meshes.size() && m < model.meshes.size(); ++m) {
        const std::vector<u32> scope = ScopeOf(picks, m, points);
        if (scope.empty())
            continue;
        const wem::Mesh& mesh = model.meshes[m];
        if (request.op == SkinOp::Lock || request.op == SkinOp::Unlock) {
            const bool want = request.op == SkinOp::Lock;
            for (const u32 point : scope) {
                if (skinning::PointLocked(mesh, points[m], point) != want)
                    ++writable;
            }
            continue;
        }
        writable += static_cast<u32>(UnlockedOf(mesh, points[m], scope).size());
    }
    return writable;
}

SkinCommandCheck CanRunSkin(const wem::Model& model, const SkinSelection& picks,
                            std::span<const skinning::PointTable> points,
                            const SkinOpRequest& request) {
    if (picks.Empty())
        return {SkinRefusal::NoSelection, 0};
    // The bone, before the points: a command with no bone is refused whatever
    // is selected, "pick a bone" is the more useful of the two messages, and
    // the scope walk is the expensive half.
    const SkinRefusal bone = CheckSkinBone(model, request);
    if (bone != SkinRefusal::None)
        return {bone, 0};

    SkinCommandCheck check;
    check.points = WritableSkinPoints(model, picks, points, request);
    if (check.points == 0) {
        check.refusal = (request.op == SkinOp::Lock || request.op == SkinOp::Unlock)
                            ? SkinRefusal::NoChange
                            : SkinRefusal::AllLocked;
    }
    return check;
}

SkinCapture CaptureSkinScope(const wem::Model& model, const SkinSelection& picks,
                             std::span<const skinning::PointTable> points) {
    SkinCapture capture;
    for (u32 m = 0; m < picks.meshes.size() && m < model.meshes.size(); ++m) {
        const std::vector<u32> scope = ScopeOf(picks, m, points);
        if (scope.empty())
            continue;
        SkinCapture one = CaptureSkinVertices(model, m, MembersOf(points[m], scope));
        if (!one.meshes.empty())
            capture.meshes.push_back(std::move(one.meshes.front()));
    }
    return capture;
}

skinning::SkinResult WriteSkin(wem::Model& model, const SkinSelection& picks,
                               std::span<const skinning::PointTable> points,
                               const SkinOpRequest& request) {
    skinning::SkinResult result;
    if (request.op == SkinOp::Lock || request.op == SkinOp::Unlock)
        return result;
    if (!CanRunSkin(model, picks, points, request).ok())
        return result;
    for (u32 m = 0; m < picks.meshes.size() && m < model.meshes.size(); ++m) {
        const std::vector<u32> scope = ScopeOf(picks, m, points);
        if (scope.empty())
            continue;
        result += RunOne(model.meshes[m], model.nodes, points[m], scope, request);
    }
    return result;
}

SkinRun RunSkin(wem::Model& model, const SkinSelection& picks,
                std::span<const skinning::PointTable> points, const SkinOpRequest& request) {
    SkinRun run;
    if (!CanRunSkin(model, picks, points, request).ok())
        return run;

    if (request.op == SkinOp::Lock || request.op == SkinOp::Unlock) {
        SkinSetupCapture setup;
        for (u32 m = 0; m < picks.meshes.size() && m < model.meshes.size(); ++m) {
            const std::vector<u32> scope = ScopeOf(picks, m, points);
            if (scope.empty())
                continue;
            CaptureSkinLayer(setup, model, m, wem::geom::names::kSkinLocked);
            run.result.changed += skinning::SetPointsLocked(model.meshes[m], points[m], scope,
                                                            request.op == SkinOp::Lock);
        }
        run.setup = MakeSkinSetupEdit(model, std::move(setup));
        return run;
    }

    SkinCapture capture = CaptureSkinScope(model, picks, points);
    run.result = WriteSkin(model, picks, points, request);
    run.edit = MakeSkinEdit(model, std::move(capture));
    return run;
}

std::optional<SkinOpRequest> SkinFixOf(u8 kind, u32 width) {
    SkinOpRequest request;
    if (kind == kSkinProblemUnnormalised)
        request.op = SkinOp::Normalize;
    else if (kind == kSkinProblemOverLimit)
        request.op = SkinOp::Limit;
    else if (kind == kSkinProblemPointDisagrees)
        request.op = SkinOp::Unify;
    else
        return std::nullopt;
    request.width = width;
    return request;
}

// ============================================================================
// Organic:the brush, the clipboard, the mirror, the transfer and the envelopes
// (EDIT_MODE_SKIN_DESIGN.md §7, §8.2)
// ============================================================================

namespace {

/// @p mesh's rest positions, empty when it has none.
std::span<const Vector3f> PositionsOf(const wem::Mesh& mesh) {
    return mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
}

/// A point's rest position.
Vector3f PointAt(const wem::Mesh& mesh, const skinning::PointTable& table, u32 point) {
    const std::span<const Vector3f> positions = PositionsOf(mesh);
    const std::span<const u32> members = table.membersOf(point);
    if (members.empty() || members[0] >= positions.size())
        return Vector3f{0, 0, 0};
    return positions[members[0]];
}

/// Every point of @p table, in order: what a command with nothing selected
/// works over.
std::vector<u32> EveryPoint(const skinning::PointTable& table) {
    std::vector<u32> out(table.pointCount);
    for (u32 point = 0; point < table.pointCount; ++point)
        out[point] = point;
    return out;
}

/// The scope of a command over @p mesh: the selection, or every point when
/// nothing is selected at all -- the meaning "the selection" has everywhere
/// else in this workspace.
std::vector<u32> ScopeOrAll(const wem::Model& model, const SkinSelection& picks,
                            std::span<const skinning::PointTable> points, u32 mesh) {
    if (mesh >= points.size() || mesh >= model.meshes.size())
        return {};
    if (picks.Empty())
        return EveryPoint(points[mesh]);
    return ScopeOf(picks, mesh, points);
}

/// Add @p scope's vertices to @p capture, each recorded once: the first reading
/// is the one the gesture started at (§7.2).
void CapturePoints(SkinCapture& capture, const wem::Model& model, u32 mesh,
                   const skinning::PointTable& table, std::span<const u32> scope) {
    if (mesh >= model.meshes.size() || scope.empty())
        return;
    SkinCapture::MeshEntry* entry = nullptr;
    for (SkinCapture::MeshEntry& held : capture.meshes) {
        if (held.mesh == mesh) {
            entry = &held;
            break;
        }
    }
    if (entry == nullptr) {
        SkinCapture::MeshEntry made;
        made.mesh = mesh;
        made.unskinned = model.meshes[mesh].skin.offsets.empty();
        capture.meshes.push_back(std::move(made));
        entry = &capture.meshes.back();
    }
    const wem::Mesh& source = model.meshes[mesh];
    for (const u32 point : scope) {
        for (const u32 vertex : table.membersOf(point)) {
            const auto at =
                std::lower_bound(entry->vertices.begin(), entry->vertices.end(), vertex);
            if (at != entry->vertices.end() && *at == vertex)
                continue;
            const std::size_t index = static_cast<std::size_t>(at - entry->vertices.begin());
            entry->vertices.insert(at, vertex);
            entry->before.insert(entry->before.begin() + static_cast<std::ptrdiff_t>(index),
                                 InfluencesOf(source, vertex));
        }
    }
}

/// The same set written to every point of @p scope: what Paste and a uniform
/// assignment hand `skinning::Assign`.
skinning::PointWeights RepeatedWeights(std::span<const geom::Influence> set, std::size_t count) {
    skinning::PointWeights given;
    for (std::size_t i = 0; i < count; ++i)
        given.add(set);
    return given;
}

f32 AxisOf(const Vector3f& p, skinning::MirrorAxis axis) {
    switch (axis) {
    case skinning::MirrorAxis::X:
        return p.x;
    case skinning::MirrorAxis::Z:
        return p.z;
    case skinning::MirrorAxis::Y:
    default:
        break;
    }
    return p.y;
}

} // namespace

// ---- Paint (§7.2) -----------------------------------------------------------

void CaptureDab(SkinCapture& capture, const wem::Model& model, u32 mesh,
                std::span<const skinning::PointTable> points, const BrushDab& dab) {
    if (mesh >= points.size())
        return;
    CapturePoints(capture, model, mesh, points[mesh], dab.points);
}

skinning::SkinResult WriteDab(wem::Model& model, u32 mesh,
                              std::span<const skinning::PointTable> points, const BrushDab& dab,
                              BrushMode mode, const SkinOpRequest& request, bool limit) {
    skinning::SkinResult result;
    if (mesh >= model.meshes.size() || mesh >= points.size() || dab.empty() ||
        mode == BrushMode::Select)
        return result;
    wem::Mesh& target = model.meshes[mesh];
    const skinning::PointTable& table = points[mesh];
    skinning::SkinScope scope;
    scope.points = dab.points;
    scope.strength = dab.strength;

    // Smooth and Sharpen take their strength PER POINT from the scope, so the
    // operation's own is 1 and the falloff is the whole of it (§7.1).
    switch (mode) {
    case BrushMode::Add:
        result = skinning::Add(target, model.nodes, table, scope, request.bone, 1.0f);
        break;
    case BrushMode::Subtract:
        result = skinning::Add(target, model.nodes, table, scope, request.bone, -1.0f);
        break;
    case BrushMode::Set:
        result = skinning::Set(target, model.nodes, table, scope, request.bone, request.value);
        break;
    case BrushMode::Smooth:
        result = skinning::Smooth(target, model.nodes, table, scope, 1.0f);
        break;
    case BrushMode::Sharpen:
        result = skinning::Sharpen(target, model.nodes, table, scope, 1.0f);
        break;
    case BrushMode::Select:
    default:
        return result;
    }
    if (limit) {
        skinning::SkinScope whole;
        whole.points = dab.points;
        skinning::Limit(target, model.nodes, table, whole);
    }
    return result;
}

void RestoreSkin(wem::Model& model, const SkinCapture& capture) {
    for (const SkinCapture::MeshEntry& entry : capture.meshes) {
        if (entry.mesh >= model.meshes.size())
            continue;
        wem::Mesh& mesh = model.meshes[entry.mesh];
        if (entry.whole.has_value()) {
            mesh.skin = *entry.whole;
            continue;
        }
        if (entry.unskinned) {
            mesh.skin = geom::SkinBinding{};
            continue;
        }
        std::vector<SkinVertexChange> changes;
        changes.reserve(entry.vertices.size());
        for (std::size_t i = 0; i < entry.vertices.size() && i < entry.before.size(); ++i) {
            SkinVertexChange change;
            change.vertex = entry.vertices[i];
            change.after = entry.before[i];
            changes.push_back(std::move(change));
        }
        ApplyChanges(mesh, changes, /*after=*/true);
    }
}

// ---- Copy and Paste (§7.4) ----------------------------------------------------

SkinClipboard CopySkin(const wem::Model& model, const SkinSelection& picks,
                       std::span<const skinning::PointTable> points, bool wholeSelection) {
    SkinClipboard clip;
    clip.names.reserve(model.nodes.size());
    for (const wem::Node& node : model.nodes.nodes)
        clip.names.push_back(node.name);
    const auto takePoint = [&](u32 mesh, u32 point) {
        const skinning::PointTable& table = points[mesh];
        const std::span<const u32> members = table.membersOf(point);
        if (members.empty())
            return;
        std::vector<geom::Influence> weights = InfluencesOf(model.meshes[mesh], members[0]);
        if (weights.empty())
            return;
        clip.at.push_back(PointAt(model.meshes[mesh], table, point));
        clip.weights.push_back(std::move(weights));
    };

    if (!wholeSelection) {
        const u32 mesh = picks.primaryMesh;
        if (mesh >= model.meshes.size() || mesh >= points.size())
            return clip;
        const u32 point = points[mesh].pointOfVertex(picks.primaryVertex);
        if (point != wem::kInvalidIndex)
            takePoint(mesh, point);
        return clip;
    }
    // The PRIMARY point first, so `weights.front()` is what Paste writes and
    // the rest are what Paste Nearest chooses from: one Copy serves both.
    const u32 primaryPoint = picks.primaryMesh < points.size()
                                 ? points[picks.primaryMesh].pointOfVertex(picks.primaryVertex)
                                 : wem::kInvalidIndex;
    if (primaryPoint != wem::kInvalidIndex && picks.primaryMesh < model.meshes.size())
        takePoint(picks.primaryMesh, primaryPoint);
    for (u32 mesh = 0; mesh < model.meshes.size() && mesh < points.size(); ++mesh) {
        for (const u32 point : ScopeOf(picks, mesh, points)) {
            if (mesh == picks.primaryMesh && point == primaryPoint)
                continue;
            takePoint(mesh, point);
        }
    }
    return clip;
}

namespace {

/// @p weights with each bone found by its name in @p model (the same index
/// first, so a rig with two joints of one name keeps the one it had). A bone
/// the model has no Bone of that name for is dropped, and `Assign` spreads what
/// is left over the unlocked share.
std::vector<geom::Influence> Resolved(const wem::Model& model, const SkinClipboard& clipboard,
                                      std::span<const geom::Influence> weights) {
    std::vector<geom::Influence> out;
    out.reserve(weights.size());
    const auto isBone = [&model](u32 node) {
        return node < model.nodes.size() && model.nodes.nodes[node].kind == wem::NodeKind::Bone;
    };
    for (const geom::Influence& influence : weights) {
        u32 bone = wem::kInvalidNode;
        if (clipboard.names.empty()) {
            bone = influence.bone;
        } else if (influence.bone < clipboard.names.size()) {
            const std::string& name = clipboard.names[influence.bone];
            if (isBone(influence.bone) && model.nodes.nodes[influence.bone].name == name) {
                bone = influence.bone;
            } else {
                for (u32 node = 0; node < model.nodes.size(); ++node) {
                    if (isBone(node) && model.nodes.nodes[node].name == name) {
                        bone = node;
                        break;
                    }
                }
            }
        }
        if (isBone(bone))
            out.push_back({bone, influence.weight});
    }
    return out;
}

} // namespace

SkinRun PasteSkin(wem::Model& model, const SkinSelection& picks,
                  std::span<const skinning::PointTable> points, const SkinClipboard& clipboard) {
    SkinRun run;
    if (clipboard.empty() || picks.Empty())
        return run;
    const std::vector<geom::Influence> first = Resolved(model, clipboard, clipboard.weights.front());
    SkinCapture capture;
    for (u32 mesh = 0; mesh < model.meshes.size() && mesh < points.size(); ++mesh) {
        const std::vector<u32> scope = ScopeOf(picks, mesh, points);
        if (scope.empty())
            continue;
        CapturePoints(capture, model, mesh, points[mesh], scope);
        const skinning::PointWeights given = RepeatedWeights(first, scope.size());
        skinning::SkinScope span;
        span.points = scope;
        run.result +=
            skinning::Assign(model.meshes[mesh], model.nodes, points[mesh], span, given);
    }
    run.edit = MakeSkinEdit(model, std::move(capture));
    return run;
}

SkinRun PasteNearestSkin(wem::Model& model, const SkinSelection& picks,
                         std::span<const skinning::PointTable> points,
                         const SkinClipboard& clipboard) {
    SkinRun run;
    if (clipboard.empty() || picks.Empty())
        return run;
    SkinCapture capture;
    for (u32 mesh = 0; mesh < model.meshes.size() && mesh < points.size(); ++mesh) {
        const std::vector<u32> scope = ScopeOf(picks, mesh, points);
        if (scope.empty())
            continue;
        CapturePoints(capture, model, mesh, points[mesh], scope);
        skinning::PointWeights given;
        for (const u32 point : scope) {
            const Vector3f at = PointAt(model.meshes[mesh], points[mesh], point);
            std::size_t best = 0;
            f32 bestDistance = std::numeric_limits<f32>::max();
            for (std::size_t i = 0; i < clipboard.at.size(); ++i) {
                const Vector3f gap{clipboard.at[i].x - at.x, clipboard.at[i].y - at.y,
                                   clipboard.at[i].z - at.z};
                const f32 distance = gap.x * gap.x + gap.y * gap.y + gap.z * gap.z;
                if (distance < bestDistance) {
                    bestDistance = distance;
                    best = i;
                }
            }
            given.add(Resolved(model, clipboard, clipboard.weights[best]));
        }
        skinning::SkinScope span;
        span.points = scope;
        run.result +=
            skinning::Assign(model.meshes[mesh], model.nodes, points[mesh], span, given);
    }
    run.edit = MakeSkinEdit(model, std::move(capture));
    return run;
}

// ---- Mirror (§7.5) ------------------------------------------------------------

MirrorRun MirrorSkin(wem::Model& model, const SkinSelection& picks,
                     std::span<const skinning::PointTable> points,
                     const MirrorRequest& request) {
    MirrorRun out;
    out.unmappedVertices.resize(model.meshes.size());
    const std::vector<skinning::BoneMirror> bones =
        skinning::BuildBoneMirror(model.nodes, request.axis);
    const auto mirrorBone = [&bones](u32 bone) {
        if (bone < bones.size() && bones[bone].node != wem::kInvalidNode)
            return bones[bone].node;
        return bone;
    };

    SkinCapture capture;
    for (u32 mesh = 0; mesh < model.meshes.size() && mesh < points.size(); ++mesh) {
        const std::vector<u32> scope = ScopeOrAll(model, picks, points, mesh);
        if (scope.empty())
            continue;
        const skinning::PointTable& table = points[mesh];
        const std::vector<u32> map =
            request.topology ? skinning::BuildPointMirrorTopology(model.meshes[mesh], table,
                                                                  request.axis)
                             : skinning::BuildPointMirror(model.meshes[mesh], table, request.axis);
        // The plane's own width: the same thousandth of the diagonal the point
        // map matches within, so a point that maps to ITSELF is exactly a point
        // the plane runs through.
        const f32 epsilon = table.weldTolerance > 0.0f ? table.weldTolerance * 100.0f : 1e-3f;

        std::vector<u32> wrote;
        skinning::PointWeights given;
        for (const u32 point : scope) {
            if (point >= table.pointCount)
                continue;
            const f32 side = AxisOf(PointAt(model.meshes[mesh], table, point), request.axis);
            const bool onPlane = std::abs(side) <= epsilon;
            // The source side keeps what it has: Mirror writes the DESTINATION
            // from the source, and a command that wrote both would be an
            // average dressed up as a mirror.
            if (!onPlane && ((side > 0.0f) == request.positive))
                continue;
            const u32 other = point < map.size() ? map[point] : wem::kInvalidIndex;
            if (other == wem::kInvalidIndex || other >= table.pointCount) {
                ++out.unmapped;
                const std::span<const u32> members = table.membersOf(point);
                out.unmappedVertices[mesh].insert(out.unmappedVertices[mesh].end(),
                                                  members.begin(), members.end());
                continue;
            }
            const std::span<const u32> theirs = table.membersOf(other);
            if (theirs.empty())
                continue;
            std::vector<geom::Influence> mirrored;
            for (const geom::Influence& influence :
                 model.meshes[mesh].skin.forVertex(theirs[0])) {
                const u32 bone = mirrorBone(influence.bone);
                bool merged = false;
                for (geom::Influence& held : mirrored) {
                    if (held.bone == bone) {
                        held.weight += influence.weight;
                        merged = true;
                        break;
                    }
                }
                if (!merged)
                    mirrored.push_back({bone, influence.weight});
            }
            if (onPlane) {
                // §7.5's symmetric average: half what it holds and half what
                // its own mirror does, which for a point on the plane is the
                // bone-mirrored reading of itself.
                for (geom::Influence& held : mirrored)
                    held.weight *= 0.5f;
                for (const geom::Influence& influence :
                     model.meshes[mesh].skin.forVertex(table.membersOf(point)[0])) {
                    bool merged = false;
                    for (geom::Influence& held : mirrored) {
                        if (held.bone == influence.bone) {
                            held.weight += influence.weight * 0.5f;
                            merged = true;
                            break;
                        }
                    }
                    if (!merged)
                        mirrored.push_back({influence.bone, influence.weight * 0.5f});
                }
            }
            if (mirrored.empty())
                continue;
            wrote.push_back(point);
            given.add(mirrored);
        }
        if (wrote.empty())
            continue;
        CapturePoints(capture, model, mesh, table, wrote);
        skinning::SkinScope span;
        span.points = wrote;
        out.run.result += skinning::Assign(model.meshes[mesh], model.nodes, table, span, given);
    }
    out.run.edit = MakeSkinEdit(model, std::move(capture));
    return out;
}

MirrorRun MirrorFromSelection(wem::Model& model, const SkinSelection& picks,
                              std::span<const skinning::PointTable> points,
                              const MirrorRequest& request) {
    if (picks.Empty())
        return MirrorSkin(model, picks, points, request);
    // Which side the selection is on, by MirrorSkin's own plane width.
    u32 above = 0;
    u32 below = 0;
    for (u32 mesh = 0; mesh < model.meshes.size() && mesh < points.size(); ++mesh) {
        const skinning::PointTable& table = points[mesh];
        const f32 epsilon = table.weldTolerance > 0.0f ? table.weldTolerance * 100.0f : 1e-3f;
        for (const u32 point : ScopeOf(picks, mesh, points)) {
            const f32 side = AxisOf(PointAt(model.meshes[mesh], table, point), request.axis);
            if (side > epsilon)
                ++above;
            else if (side < -epsilon)
                ++below;
        }
    }
    // Both sides, or only the plane: no side is the source, so the direction
    // the user set decides, as it always did.
    if ((above == 0) == (below == 0))
        return MirrorSkin(model, picks, points, request);

    // One side: the selection is the source and its mirror image is written.
    // The scope handed on is both, and MirrorSkin leaves the source side as it
    // is, so the selection keeps its weights (bar a point on the plane itself,
    // which takes the symmetric average, as it always did).
    MirrorRequest across = request;
    across.positive = above > 0;
    SkinSelection image;
    image.Resize(static_cast<u32>(model.meshes.size()));
    std::vector<std::vector<u32>> lonely(model.meshes.size());
    u32 unmapped = 0;
    for (u32 mesh = 0; mesh < model.meshes.size() && mesh < points.size(); ++mesh) {
        const std::vector<u32> scope = ScopeOf(picks, mesh, points);
        if (scope.empty())
            continue;
        const skinning::PointTable& table = points[mesh];
        const std::vector<u32> map =
            request.topology ? skinning::BuildPointMirrorTopology(model.meshes[mesh], table, request.axis)
                             : skinning::BuildPointMirror(model.meshes[mesh], table, request.axis);
        std::vector<u32> both = scope;
        for (const u32 point : scope) {
            const u32 other = point < map.size() ? map[point] : wem::kInvalidIndex;
            if (other == wem::kInvalidIndex || other >= table.pointCount) {
                ++unmapped;
                const std::span<const u32> members = table.membersOf(point);
                lonely[mesh].insert(lonely[mesh].end(), members.begin(), members.end());
                continue;
            }
            both.push_back(other);
        }
        image.Of(mesh).AddAll(MembersOf(table, both));
    }
    MirrorRun out = MirrorSkin(model, image, points, across);
    out.unmapped += unmapped;
    for (u32 mesh = 0; mesh < lonely.size() && mesh < out.unmappedVertices.size(); ++mesh)
        out.unmappedVertices[mesh].insert(out.unmappedVertices[mesh].end(), lonely[mesh].begin(),
                                          lonely[mesh].end());
    return out;
}

SkinSetupEdit SetMirrorOverride(wem::Model& model, u32 bone, u32 other) {
    if (bone >= model.nodes.size())
        return {};
    SkinSetupCapture capture;
    const u32 nodes[1]{bone};
    CaptureSkinNodes(capture, model, nodes);
    model.nodes.nodes[bone].skin.mirror = other;
    return MakeSkinSetupEdit(model, std::move(capture));
}

// ---- Transfer (§7.6) -----------------------------------------------------------

std::vector<u32> DefaultTransferSources(const wem::Model& model, const SkinSelection& picks) {
    std::vector<u32> out;
    for (u32 mesh = 0; mesh < model.meshes.size(); ++mesh) {
        if (mesh < picks.meshes.size() && !picks.Of(mesh).Items().empty())
            continue;
        out.push_back(mesh);
    }
    return out;
}

namespace {

/// One mesh's transfer, capturing what it is about to write. Shared by Transfer
/// and To LODs, which differ only in which meshes they take from.
void TransferInto(wem::Model& model, u32 mesh, const skinning::PointTable& table,
                  std::span<const u32> scope, std::span<const u32> sources, f32 maxDistance,
                  SkinCapture& capture, TransferRun& out) {
    if (scope.empty() || sources.empty())
        return;
    std::vector<const wem::Mesh*> from;
    from.reserve(sources.size());
    for (const u32 source : sources) {
        if (source < model.meshes.size() && source != mesh)
            from.push_back(&model.meshes[source]);
    }
    if (from.empty())
        return;
    CapturePoints(capture, model, mesh, table, scope);
    skinning::TransferOptions options;
    options.maxDistance = maxDistance;
    const skinning::TransferResult result =
        skinning::Transfer(model.meshes[mesh], model.nodes, table, scope, from, options);
    out.run.result += result.weights;
    out.transferred += result.transferred;
    out.unreached += result.unreached;
}

} // namespace

TransferRun TransferSkin(wem::Model& model, const SkinSelection& picks,
                         std::span<const skinning::PointTable> points,
                         std::span<const u32> sources, f32 maxDistance) {
    TransferRun out;
    SkinCapture capture;
    for (u32 mesh = 0; mesh < model.meshes.size() && mesh < points.size(); ++mesh) {
        if (std::find(sources.begin(), sources.end(), mesh) != sources.end())
            continue;
        const std::vector<u32> scope = ScopeOrAll(model, picks, points, mesh);
        TransferInto(model, mesh, points[mesh], scope, sources, maxDistance, capture, out);
    }
    out.run.edit = MakeSkinEdit(model, std::move(capture));
    return out;
}

// ---- Asking before destroying (EDIT_MODE_SKIN_UX_DESIGN.md §9) -----------------

SkinAsk SkinAskOf(SkinAskCommand command, const wem::Model& model, const SkinSelection& picks,
                  std::span<const skinning::PointTable> points, const MirrorRequest& mirror,
                  std::span<const u32> sources, bool alsoReforged) {
    SkinAsk out;
    bool weighted = false;
    // One mesh's share of the scope: counted, and searched for one influence
    // until one is found. A point's members all hold the same influences
    // (§3.2), so its first member answers for it.
    const auto take = [&](u32 mesh, const std::vector<u32>& scope) {
        if (scope.empty())
            return;
        out.points += static_cast<u32>(scope.size());
        ++out.meshes;
        const wem::Mesh& skinned = model.meshes[mesh];
        for (u32 i = 0; i < scope.size() && !weighted; ++i) {
            const std::span<const u32> members = points[mesh].membersOf(scope[i]);
            weighted = !members.empty() && members[0] < skinned.skin.vertexCount() &&
                       !skinned.skin.forVertex(members[0]).empty();
        }
    };
    const u32 count = static_cast<u32>(std::min<usize>(model.meshes.size(), points.size()));
    switch (command) {
    case SkinAskCommand::Auto:
        // With a selection the generator writes that and nothing else.
        if (!picks.Empty())
            return out;
        for (u32 mesh = 0; mesh < count; ++mesh)
            take(mesh, EveryPoint(points[mesh]));
        break;
    case SkinAskCommand::MirrorModel:
        if (!picks.Empty())
            return out;
        for (u32 mesh = 0; mesh < count; ++mesh) {
            // The half MirrorSkin writes, by its own test: the destination
            // side and the plane's width, never the source side.
            const skinning::PointTable& table = points[mesh];
            const f32 epsilon = table.weldTolerance > 0.0f ? table.weldTolerance * 100.0f : 1e-3f;
            std::vector<u32> written;
            for (u32 point = 0; point < table.pointCount; ++point) {
                const f32 side = AxisOf(PointAt(model.meshes[mesh], table, point), mirror.axis);
                if (std::abs(side) <= epsilon || (side > 0.0f) != mirror.positive)
                    written.push_back(point);
            }
            take(mesh, written);
        }
        break;
    case SkinAskCommand::TransferModel:
        if (!picks.Empty())
            return out;
        for (u32 mesh = 0; mesh < count; ++mesh) {
            if (std::find(sources.begin(), sources.end(), mesh) == sources.end())
                take(mesh, EveryPoint(points[mesh]));
        }
        break;
    case SkinAskCommand::Quantize:
        // The selection is what Quantize writes, and on a Classic-only
        // document that is exactly what the user sees change.
        if (!alsoReforged)
            return out;
        for (u32 mesh = 0; mesh < count; ++mesh)
            take(mesh, ScopeOf(picks, mesh, points));
        break;
    case SkinAskCommand::Count:
        break;
    }
    out.ask = weighted;
    return out;
}

// ---- Envelopes (§8.2) ---------------------------------------------------------

namespace {

/// Every mesh of the model, paired with its table: what an envelope is measured
/// over. ONE capsule per bone (§8.2), so measuring on the mesh the pointer
/// happens to be in would give a shoulder no radius at all whenever that mesh
/// is the one the shoulder does not reach.
std::vector<skinning::MeshPoints> AllMeshes(const wem::Model& model,
                                            std::span<const skinning::PointTable> points) {
    std::vector<skinning::MeshPoints> out;
    for (u32 mesh = 0; mesh < model.meshes.size() && mesh < points.size(); ++mesh) {
        if (points[mesh].pointCount != 0)
            out.push_back({&model.meshes[mesh], &points[mesh]});
    }
    return out;
}

} // namespace

wem::Envelope MeasuredEnvelope(const wem::Model& model,
                               std::span<const skinning::PointTable> points,
                               const SkinSelection& picks, u32 bone,
                               skinning::EnvelopePreset preset) {
    (void)picks;
    if (bone >= model.nodes.size())
        return {};
    const std::vector<skinning::MeshPoints> meshes = AllMeshes(model, points);
    if (meshes.empty())
        return {};
    const skinning::BoneSegments segments = skinning::BuildBoneSegments(model.nodes, {});
    return skinning::MeasureEnvelope(meshes, segments, bone, preset);
}

wem::Envelope EnvelopeOf(const wem::Model& model, std::span<const skinning::PointTable> points,
                         const SkinSelection& picks, u32 bone) {
    if (bone < model.nodes.size() && model.nodes.nodes[bone].skin.envelope.has_value())
        return *model.nodes.nodes[bone].skin.envelope;
    return MeasuredEnvelope(model, points, picks, bone, skinning::EnvelopePreset::Organic);
}

SkinSetupEdit SaveEnvelope(wem::Model& model, u32 bone, const wem::Envelope& envelope) {
    if (bone >= model.nodes.size())
        return {};
    SkinSetupCapture capture;
    const u32 nodes[1]{bone};
    CaptureSkinNodes(capture, model, nodes);
    model.nodes.nodes[bone].skin.envelope = envelope;
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinSetupEdit ClearEnvelope(wem::Model& model, u32 bone) {
    if (bone >= model.nodes.size())
        return {};
    SkinSetupCapture capture;
    const u32 nodes[1]{bone};
    CaptureSkinNodes(capture, model, nodes);
    model.nodes.nodes[bone].skin.envelope.reset();
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinRun ApplyEnvelopes(wem::Model& model, const SkinSelection& picks,
                       std::span<const skinning::PointTable> points, std::span<const u32> bones) {
    SkinRun run;
    skinning::GenerateOptions options;
    options.bones.assign(bones.begin(), bones.end());
    // The defaults are measured ONCE, over every mesh: a bone's envelope is one
    // capsule, so the same bone must not get a different one per mesh (§8.2).
    const std::vector<skinning::MeshPoints> meshes = AllMeshes(model, points);
    const skinning::BoneSegments segments = skinning::BuildBoneSegments(model.nodes, options.bones);
    options.defaults = skinning::MeasureEnvelopes(meshes, segments,
                                                  skinning::EnvelopePreset::Organic);

    SkinCapture capture;
    for (u32 mesh = 0; mesh < model.meshes.size() && mesh < points.size(); ++mesh) {
        const std::vector<u32> scope = ScopeOrAll(model, picks, points, mesh);
        if (scope.empty())
            continue;
        CapturePoints(capture, model, mesh, points[mesh], scope);
        const skinning::GenerateResult result = skinning::EnvelopeWeights(
            model.meshes[mesh], model.nodes, points[mesh], scope, options);
        run.result += result.weights;
    }
    run.edit = MakeSkinEdit(model, std::move(capture));
    return run;
}

// ---- Heat and Geodesic (§8.4-8.5) ----------------------------------------

RigidIslandRun RunRigidPerIsland(wem::Model& model, const SkinSelection& picks,
                                 std::span<const wem::skinning::PointTable> points, bool splitIslands) {
    RigidIslandRun out;
    std::vector<u32> meshes;
    for (u32 m = 0; m < model.meshes.size(); ++m)
        if (picks.Empty() || !picks.Of(m).Items().empty())
            meshes.push_back(m);
    if (meshes.empty())
        return out;
    SkinCapture capture = CaptureSkinWhole(model, meshes);
    wem::skinning::GenerateOptions options;
    options.splitIslands = splitIslands;
    for (const u32 m : meshes) {
        if (m >= points.size())
            continue;
        // The selection is the scope, and an empty one is the whole mesh.
        const std::vector<u32> scope = ScopeOf(picks, m, points);
        const wem::skinning::GenerateResult one =
            wem::skinning::RigidPerIsland(model.meshes[m], model.nodes, points[m], scope, options);
        out.run.result += one.weights;
        out.islands += one.islands;
        out.unreached += one.unreached;
    }
    out.run.edit = MakeSkinEdit(model, std::move(capture));
    return out;
}

SkinGenerateJob PrepareSkinGenerate(const wem::Model& model, const SkinSelection& picks,
                                    std::span<const skinning::PointTable> points,
                                    SkinGenerator method, u32 revision) {
    SkinGenerateJob job;
    job.method = method;
    job.revision = revision;
    for (u32 mesh = 0; mesh < model.meshes.size() && mesh < points.size(); ++mesh) {
        // The selection is the scope, and an empty one is every point of every
        // mesh (§8.1). A mesh the selection does not reach is not in the run.
        std::vector<u32> scope;
        if (!picks.Empty()) {
            scope = ScopeOf(picks, mesh, points);
            if (scope.empty())
                continue;
        } else if (points[mesh].pointCount == 0) {
            continue;
        }
        job.meshes.push_back(mesh);
        job.snapshot.push_back(model.meshes[mesh]);
        job.points.push_back(points[mesh]);
        job.scopes.push_back(std::move(scope));
    }
    if (!job.meshes.empty())
        job.nodes = model.nodes;
    return job;
}

void SolveSkinGenerate(SkinGenerateJob& job, const skinning::GenerateControl& control) {
    std::vector<skinning::MeshScope> meshes;
    meshes.reserve(job.meshes.size());
    for (std::size_t i = 0; i < job.meshes.size(); ++i)
        meshes.push_back({&job.snapshot[i], &job.points[i], job.scopes[i]});
    const auto started = std::chrono::steady_clock::now();
    job.run = job.method == SkinGenerator::Heat
                  ? skinning::SolveHeat(meshes, job.nodes, job.options, control)
                  : skinning::SolveGeodesic(meshes, job.nodes, job.options, control);
    job.seconds =
        std::chrono::duration<f64>(std::chrono::steady_clock::now() - started).count();
}

SkinGenerateRun FinishSkinGenerate(wem::Model& model,
                                   std::span<const skinning::PointTable> points,
                                   const SkinGenerateJob& job, u32 revision) {
    SkinGenerateRun out;
    if (job.run.cancelled || job.run.meshes.size() != job.meshes.size())
        return out;
    if (revision != job.revision) {
        // An undo, a redo or a commit landed while the task ran: the weights
        // were solved for geometry, locks and a selection that may no longer
        // be there, and writing them over what is would be a guess.
        out.stale = true;
        return out;
    }
    // One entry for the whole run, captured whole as every generator is
    // (§8.1): it touches most of each mesh anyway.
    SkinCapture capture = CaptureSkinWhole(model, job.meshes);
    for (std::size_t i = 0; i < job.meshes.size(); ++i) {
        const u32 mesh = job.meshes[i];
        if (mesh >= model.meshes.size() || mesh >= points.size())
            continue;
        const skinning::GenerateResult result = skinning::WriteGenerated(
            model.meshes[mesh], model.nodes, points[mesh], job.run.meshes[i], job.options);
        out.run.result += result.weights;
        out.islands += result.islands;
        out.unreached += result.unreached;
    }
    out.run.edit = MakeSkinEdit(model, std::move(capture));
    return out;
}

} // namespace whiteout::flakes::edit
