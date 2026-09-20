#include "edit/skin_edits.h"

#include "edit/edit_session.h"

#include <algorithm>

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
    if (poses.has_value())
        mdl.testPoses = *poses;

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
    if (!capture.poses.has_value())
        capture.poses = model.testPoses;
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

    if (capture.poses.has_value() && *capture.poses != model.testPoses) {
        edit.posesBefore = std::move(capture.poses);
        edit.posesAfter = model.testPoses;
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
    case SkinOp::Lock:
    case SkinOp::Unlock:
        break;
    }
    return {};
}

} // namespace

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

} // namespace whiteout::flakes::edit
