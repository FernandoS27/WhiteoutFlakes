#include "edit/node_edits.h"

#include <whiteout/models/wem/nodes/remove.h>

#include <algorithm>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace {

using wem::Node;
using wem::NodeTree;
using wem::PoseSpace;
using wem::PoseStorage;
using wem::Transform;

/// What the delta rewrite needs to know about one node it is moving.
struct Moved {
    u32 node = wem::kInvalidNode;
    Matrix44f worldOld = Matrix44f::identity();
    Matrix44f worldNew = Matrix44f::identity();
    Matrix44f localOld = Matrix44f::identity();
    Matrix44f localNew = Matrix44f::identity();
    /// Whether this node's own `local` changed, or only its ancestor's did. The
    /// `ParentRelative` schema rows care: a descendant's local is untouched.
    bool edited = false;
};

bool Differs(const Transform& a, const Transform& b) {
    return a.translation != b.translation || a.rotation != b.rotation || a.scale != b.scale;
}

/// §9.2's table, one schema row at a time.
void RewritePoses(NodeTree& tree, const Moved& moved) {
    Node& node = tree.nodes[moved.node];
    if (node.poses.empty() && node.poseMatrices.empty())
        return;

    const Matrix44f worldOldInv = Matrix44f::inverse(moved.worldOld);
    const Matrix44f worldNewInv = Matrix44f::inverse(moved.worldNew);
    const Matrix44f localOldInv = Matrix44f::inverse(moved.localOld);

    const usize rows = std::min<usize>(tree.poseSchema.size(),
                                       std::max(node.poses.size(), node.poseMatrices.size()));
    for (usize i = 0; i < rows; ++i) {
        const wem::PoseSchema& schema = tree.poseSchema[i];
        const bool matrix = schema.storage == PoseStorage::Matrix && i < node.poseMatrices.size();
        if (!matrix && i >= node.poses.size())
            continue;

        const Matrix44f before = matrix ? node.poseMatrices[i] : wem::ToMatrix(node.poses[i]);
        Matrix44f after = before;
        if (schema.space == PoseSpace::Model) {
            // An inverse bind holds `skin = P * W` fixed; a plain model-space
            // rest pose follows the node instead.
            after = schema.inverse ? before * moved.worldOld * worldNewInv
                                   : before * worldOldInv * moved.worldNew;
        } else if (moved.edited) {
            after = before * localOldInv * moved.localNew;
        } else {
            continue; // parent-relative, and this node's own local did not move
        }

        if (matrix) {
            node.poseMatrices[i] = after;
            // The TRS beside it is the decomposition, kept so a TRS-only
            // consumer still gets a usable bind; refreshed here rather than
            // left stale beside the matrix that moved.
            if (i < node.poses.size())
                node.poses[i] = wem::FromMatrix(after);
        } else {
            node.poses[i] = wem::FromMatrix(after);
        }
    }
}

/// A collision sphere's centre is a model-space point (MDX writes it so, and
/// the renderer reads it so), so it follows its node's world bind the way a
/// model-space rest pose does. No other kind reads it: a collider that becomes
/// a sphere later is given one then (`SetCollisionKind`).
void CarrySphereCentre(NodeTree& tree, const Moved& moved) {
    auto* collision = std::get_if<wem::CollisionPayload>(&tree.nodes[moved.node].payload);
    if (!collision || collision->shape.kind != wem::CollisionShapeKind::Sphere)
        return;
    Vector3f& centre = collision->shape.sphere.center;
    centre = whiteout::transform_point(centre,
                                       Matrix44f::inverse(moved.worldOld) * moved.worldNew);
}

/// Runs @p mutate, then carries §9.2's pose delta and §9.3's pivot re-derive
/// over the subtrees of @p roots. The two rules live here once, so a move and a
/// flag flip mean the same thing to every exporter.
///
/// @p edited names the nodes whose OWN `local` the mutation writes: a
/// `ParentRelative` pose row follows only those, because a descendant's local is
/// by definition untouched by an ancestor moving.
template <class Mutate>
NodeRestEdit ApplyToSubtrees(NodeTree& tree, const std::vector<u32>& roots,
                             const std::vector<u32>& edited, Mutate&& mutate) {
    NodeRestEdit edit;
    const std::vector<u32> affected = NodesTouchedBy(tree, roots);
    if (affected.empty())
        return edit;

    std::vector<Moved> moved;
    moved.reserve(affected.size());
    for (const u32 index : affected) {
        Moved m;
        m.node = index;
        m.worldOld = wem::ToMatrix(tree.worldBind(index));
        m.localOld = wem::ToMatrix(tree.nodes[index].local);
        moved.push_back(m);
        edit.before.push_back(CaptureNodeRest(tree, index));
    }

    mutate();

    for (Moved& m : moved) {
        m.worldNew = wem::ToMatrix(tree.worldBind(m.node));
        m.localNew = wem::ToMatrix(tree.nodes[m.node].local);
        m.edited = std::find(edited.begin(), edited.end(), m.node) != edited.end();
    }
    for (const Moved& m : moved) {
        RewritePoses(tree, m);
        CarrySphereCentre(tree, m);
    }

    // The exporter reads the pivot, so the pivot is what has to agree with the
    // chain that was just rewritten (§9.3). Over the moved set only: every
    // other node's ancestors are untouched, so its pivot cannot have changed —
    // and writing one anyway would put it outside the journal's reach.
    ConformPivots(tree, affected);

    edit.after.reserve(affected.size());
    for (const u32 index : affected)
        edit.after.push_back(CaptureNodeRest(tree, index));
    return edit;
}

// ---- Payload equality -------------------------------------------------------
//
// The payload alternatives are plain data with no `operator==`, and a variant
// only compares when all of its alternatives do. Spelling it out per kind is
// what lets a form say "this changed nothing" and journal nothing for it.

bool Same(const wem::Sphere& a, const wem::Sphere& b) {
    return a.center == b.center && a.radius == b.radius;
}
bool Same(const wem::Extent& a, const wem::Extent& b) {
    return a.minimum == b.minimum && a.maximum == b.maximum && a.sphereRadius == b.sphereRadius;
}
bool Same(const wem::AssetKey& a, const wem::AssetKey& b) {
    return a.group == b.group && a.id == b.id && a.path == b.path;
}
bool Same(const wem::HelperPayload&, const wem::HelperPayload&) {
    return true;
}
bool Same(const wem::BonePayload& a, const wem::BonePayload& b) {
    return Same(a.bounds, b.bounds) && Same(a.sphere, b.sphere);
}
bool Same(const wem::AttachmentPayload& a, const wem::AttachmentPayload& b) {
    return Same(a.asset, b.asset) && a.model == b.model;
}
bool Same(const wem::LightPayload& a, const wem::LightPayload& b) {
    return a.kind == b.kind && a.color == b.color && a.intensity == b.intensity &&
           a.attenuationStart == b.attenuationStart && a.attenuationEnd == b.attenuationEnd &&
           a.hotSpot == b.hotSpot && a.falloff == b.falloff;
}
bool Same(const wem::CameraPayload& a, const wem::CameraPayload& b) {
    return a.fov == b.fov && a.nearClip == b.nearClip && a.farClip == b.farClip;
}
bool Same(const wem::ParticlePayload& a, const wem::ParticlePayload& b) {
    return Same(a.system, b.system);
}
bool Same(const wem::RibbonPayload& a, const wem::RibbonPayload& b) {
    return Same(a.system, b.system);
}
bool Same(const wem::EventPayload& a, const wem::EventPayload& b) {
    return a.id == b.id;
}
bool Same(const wem::CollisionShapeDesc& a, const wem::CollisionShapeDesc& b) {
    return a.kind == b.kind && Same(a.box, b.box) && Same(a.sphere, b.sphere) &&
           a.height == b.height;
}
bool Same(const wem::CollisionPayload& a, const wem::CollisionPayload& b) {
    return Same(a.shape, b.shape);
}

/// Every field a `reflect()` names, as bytes: equal bytes, equal payload. The
/// emitter systems (WEM §10.9) carry a hundred fields each, and spelling them
/// out here would be one more list to keep in step with the payload's own.
class FieldBytes {
public:
    static constexpr bool kReading = false;
    std::vector<u8> bytes;

    template <class T>
    void field(const char* name, const T& value) {
        if constexpr (std::is_same_v<T, std::string>) {
            raw(value.size());
            bytes.insert(bytes.end(), value.begin(), value.end());
        } else if constexpr (wem::kIsVector<T>) {
            raw(value.size());
            for (const auto& element : value)
                field(name, element);
        } else if constexpr (wem::kHasReflect<T>) {
            const_cast<T&>(value).reflect(*this);
        } else if constexpr (std::is_same_v<T, bool>) {
            bytes.push_back(value ? 1 : 0);
        } else {
            raw(value);
        }
    }
    FieldBytes& since(u32) {
        return *this;
    }

private:
    template <class T>
    void raw(const T& value) {
        const auto* at = reinterpret_cast<const u8*>(&value);
        bytes.insert(bytes.end(), at, at + sizeof(T));
    }
};

template <class Payload>
bool SameFields(const Payload& a, const Payload& b) {
    FieldBytes left;
    FieldBytes right;
    const_cast<Payload&>(a).reflect(left);
    const_cast<Payload&>(b).reflect(right);
    return left.bytes == right.bytes;
}

bool Same(const wem::Wc3ParticleEmitter1Payload& a, const wem::Wc3ParticleEmitter1Payload& b) {
    return SameFields(a, b);
}
bool Same(const wem::Wc3ParticleEmitter2Payload& a, const wem::Wc3ParticleEmitter2Payload& b) {
    return SameFields(a, b);
}
bool Same(const wem::Wc3RibbonEmitterPayload& a, const wem::Wc3RibbonEmitterPayload& b) {
    return SameFields(a, b);
}
bool Same(const wem::Sc2ParticleEmitterPayload& a, const wem::Sc2ParticleEmitterPayload& b) {
    return SameFields(a, b);
}
bool Same(const wem::Sc2RibbonEmitterPayload& a, const wem::Sc2RibbonEmitterPayload& b) {
    return SameFields(a, b);
}

bool SamePayload(const wem::NodePayload& a, const wem::NodePayload& b) {
    if (a.index() != b.index())
        return false;
    return std::visit(
        [&](const auto& lhs) {
            using T = std::decay_t<decltype(lhs)>;
            return Same(lhs, std::get<T>(b));
        },
        a);
}

/// A new Bone in a tree that HAS a bind-pose schema needs one value per row, and
/// it has no shipped one to carry: the row's own space, read off where the node
/// was just placed, is the only defensible answer. Writes nothing in the
/// Warcraft III scope, whose schema is empty.
void SeedPoses(NodeTree& tree, u32 index) {
    Node& node = tree.nodes[index];
    if (node.kind != wem::NodeKind::Bone || tree.poseSchema.empty())
        return;
    node.poses.assign(tree.poseSchema.size(), Transform::identity());
    bool anyMatrix = false;
    for (usize i = 0; i < tree.poseSchema.size(); ++i) {
        const wem::PoseSchema& row = tree.poseSchema[i];
        const Transform value = row.space == PoseSpace::Model ? tree.worldBind(index) : node.local;
        node.poses[i] = row.inverse ? wem::Inverse(value) : value;
        anyMatrix |= row.storage == PoseStorage::Matrix;
    }
    if (!anyMatrix) {
        node.poseMatrices.clear();
        return;
    }
    node.poseMatrices.assign(tree.poseSchema.size(), Matrix44f::identity());
    for (usize i = 0; i < tree.poseSchema.size(); ++i)
        node.poseMatrices[i] = wem::ToMatrix(node.poses[i]);
}

} // namespace

std::vector<u32> NodesTouchedBy(const NodeTree& tree, const std::vector<u32>& roots) {
    std::vector<u8> seen(tree.nodes.size(), 0);
    std::vector<u32> out;
    for (const u32 root : roots) {
        if (root >= tree.size())
            continue;
        for (const u32 node : tree.subtree(root)) {
            if (seen[node])
                continue;
            seen[node] = 1;
            out.push_back(node);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<NodeRestState> CaptureNodeRests(const NodeTree& tree, const std::vector<u32>& nodes) {
    std::vector<NodeRestState> out;
    out.reserve(nodes.size());
    for (const u32 node : nodes)
        out.push_back(CaptureNodeRest(tree, node));
    return out;
}

NodeRestState CaptureNodeRest(const NodeTree& tree, u32 node) {
    NodeRestState state;
    if (node >= tree.size())
        return state;
    const Node& source = tree.nodes[node];
    state.node = node;
    state.pivot = source.pivot;
    state.local = source.local;
    state.poses = source.poses;
    state.poseMatrices = source.poseMatrices;
    if (const auto* collision = std::get_if<wem::CollisionPayload>(&source.payload))
        state.sphereCentre = collision->shape.sphere.center;
    return state;
}

void RestoreNodeRest(NodeTree& tree, const std::vector<NodeRestState>& states) {
    for (const NodeRestState& state : states) {
        if (state.node >= tree.size())
            continue;
        Node& node = tree.nodes[state.node];
        node.pivot = state.pivot;
        node.local = state.local;
        node.poses = state.poses;
        node.poseMatrices = state.poseMatrices;
        if (auto* collision = std::get_if<wem::CollisionPayload>(&node.payload);
            collision && state.sphereCentre)
            collision->shape.sphere.center = *state.sphereCentre;
    }
}

wem::Transform EffectiveParentBind(const NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return Transform::identity();
    const Node& self = tree.nodes[node];
    if (wem::hasFlag(self.flags, wem::NodeFlags::ModelSpace))
        return Transform::identity();
    if (self.parent == wem::kInvalidNode || self.parent >= tree.size() || self.parent == node)
        return Transform::identity();

    Transform parent = tree.worldBind(self.parent);
    if (wem::hasFlag(self.flags, wem::NodeFlags::DontInheritTranslation))
        parent.translation = Vector3f{0, 0, 0};
    if (wem::hasFlag(self.flags, wem::NodeFlags::DontInheritRotation))
        parent.rotation = Quaternion{0, 0, 0, 1};
    if (wem::hasFlag(self.flags, wem::NodeFlags::DontInheritScale))
        parent.scale = Vector3f{1, 1, 1};
    return parent;
}

void ConformPivots(NodeTree& tree) {
    if (tree.rig != wem::RigConvention::PivotRelative)
        return;
    for (u32 i = 0; i < tree.size(); ++i)
        tree.nodes[i].pivot = tree.worldBind(i).translation;
}

void ConformPivots(NodeTree& tree, const std::vector<u32>& nodes) {
    if (tree.rig != wem::RigConvention::PivotRelative)
        return;
    for (const u32 node : nodes)
        if (node < tree.size())
            tree.nodes[node].pivot = tree.worldBind(node).translation;
}

NodeRestEdit SetNodeLocal(NodeTree& tree, u32 node, const Transform& local) {
    return SetNodeLocals(tree, {node}, {local});
}

NodeRestEdit SetNodeLocals(NodeTree& tree, const std::vector<u32>& nodes,
                           const std::vector<Transform>& locals) {
    NodeRestEdit edit;
    if (nodes.size() != locals.size() || nodes.empty())
        return edit;

    // Nothing to do when every requested local is already what the node holds:
    // a drag that ended where it started journals nothing.
    bool anyChange = false;
    for (usize i = 0; i < nodes.size(); ++i) {
        if (nodes[i] >= tree.size())
            continue;
        anyChange |= Differs(tree.nodes[nodes[i]].local, locals[i]);
    }
    if (!anyChange)
        return edit;

    return ApplyToSubtrees(tree, nodes, nodes, [&] {
        for (usize i = 0; i < nodes.size(); ++i) {
            if (nodes[i] >= tree.size())
                continue;
            tree.nodes[nodes[i]].local = locals[i];
        }
    });
}

// ---- Properties -------------------------------------------------------------

NodeProps CaptureNodeProps(const NodeTree& tree, u32 node) {
    NodeProps props;
    if (node >= tree.size())
        return props;
    const Node& source = tree.nodes[node];
    props.name = source.name;
    props.flags = source.flags;
    props.uniformScaleOnly = source.uniformScaleOnly;
    props.payload = source.payload;
    return props;
}

void RestoreNodeProps(NodeTree& tree, u32 node, const NodeProps& props) {
    if (node >= tree.size())
        return;
    Node& target = tree.nodes[node];
    target.name = props.name;
    target.flags = props.flags;
    target.uniformScaleOnly = props.uniformScaleOnly;
    target.payload = props.payload;
}

namespace {

NodePropsEdit WriteNodeProps(NodeTree& tree, u32 node, NodeProps props, bool keepWorld) {
    NodePropsEdit edit;
    if (node >= tree.size())
        return edit;

    NodeProps before = CaptureNodeProps(tree, node);
    if (before.name == props.name && before.flags == props.flags &&
        before.uniformScaleOnly == props.uniformScaleOnly &&
        SamePayload(before.payload, props.payload))
        return edit;

    // Through the same machinery a move goes through, for the inherit bits:
    // flipping one moves this node's world bind without touching a single
    // `local`, and the pose rows and the pivots have to follow it. Kept in
    // place, the node's own local is what moves instead, so it is `edited`.
    const Matrix44f world = wem::ToMatrix(tree.worldBind(node));
    const std::vector<u32> edited = keepWorld ? std::vector<u32>{node} : std::vector<u32>{};
    edit.rest = ApplyToSubtrees(tree, {node}, edited, [&] {
        Node& target = tree.nodes[node];
        target.name = props.name;
        target.flags = props.flags;
        target.uniformScaleOnly = props.uniformScaleOnly;
        target.payload = props.payload;
        if (keepWorld)
            target.local = wem::FromMatrix(
                world * Matrix44f::inverse(wem::ToMatrix(EffectiveParentBind(tree, node))));
    });
    edit.node = node;
    edit.before = std::move(before);
    edit.after = std::move(props);
    return edit;
}

} // namespace

NodePropsEdit SetNodeProps(NodeTree& tree, u32 node, NodeProps props) {
    return WriteNodeProps(tree, node, std::move(props), false);
}

NodePropsEdit SetNodePropsInPlace(NodeTree& tree, u32 node, NodeProps props) {
    return WriteNodeProps(tree, node, std::move(props), true);
}

void SetCollisionKind(const NodeTree& tree, u32 node, wem::CollisionShapeDesc& shape,
                      wem::CollisionShapeKind kind) {
    if (kind == wem::CollisionShapeKind::Sphere && shape.kind != kind)
        shape.sphere.center = tree.worldBind(node).translation;
    shape.kind = kind;
}

// ---- Creation ---------------------------------------------------------------

NodeAddEdit AddNode(NodeTree& tree, Node node) {
    NodeAddEdit edit;
    if (node.parent != wem::kInvalidNode && node.parent >= tree.size())
        return edit;
    if (!node.payloadMatchesKind())
        node.resetPayloadForKind();

    const u32 index = tree.add(std::move(node));
    SeedPoses(tree, index);
    ConformPivots(tree, {index});
    edit.node = index;
    edit.value = tree.nodes[index];
    return edit;
}

bool CreatableNodeKind(wem::ProfileId profile, wem::NodeKind kind) {
    if (!wem::CarriesNodeKind(profile, kind))
        return false;
    const bool particle = kind == wem::NodeKind::ParticleEmitter;
    const bool ribbon = kind == wem::NodeKind::RibbonEmitter;
    if (!particle && !ribbon)
        return true;
    for (u32 k = 0; k < static_cast<u32>(wem::NodeKind::Count); ++k) {
        const auto system = static_cast<wem::NodeKind>(k);
        if (system == kind || !wem::CarriesNodeKind(profile, system))
            continue;
        if (particle ? wem::IsParticleEmitterKind(system) : wem::IsRibbonEmitterKind(system))
            return false;
    }
    return true;
}

// ---- Removal ----------------------------------------------------------------

namespace {

/// Everything but the node list into @p state. Left empty, `RestoreGraph`
/// restores the node list alone: a link that renumbered nothing wrote nothing
/// else.
void CaptureReferencers(const wem::Document& document, u32 model, NodeGraphState& state) {
    const wem::Model& source = document.models[model];
    state.skins.reserve(source.meshes.size());
    state.sections.reserve(source.meshes.size());
    for (const wem::Mesh& mesh : source.meshes) {
        state.skins.push_back(mesh.skin);
        state.sections.push_back(mesh.sections);
    }
    state.channelNodes.reserve(source.animChannels.channels.size());
    for (const wem::AnimChannel& channel : source.animChannels.channels)
        state.channelNodes.push_back(channel.target.node);
    state.eventNodes.resize(document.clips.size());
    for (usize c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        for (const wem::ClipEvent& event : document.clips[c].events)
            state.eventNodes[c].push_back(event.node);
    }
}

NodeGraphState CaptureGraph(const wem::Document& document, u32 model, bool referencers = true) {
    NodeGraphState state;
    state.nodes = document.models[model].nodes.nodes;
    if (referencers)
        CaptureReferencers(document, model, state);
    return state;
}

void RestoreGraph(wem::Document& document, u32 model, const NodeGraphState& state) {
    if (model >= document.models.size())
        return;
    wem::Model& target = document.models[model];
    target.nodes.nodes = state.nodes;
    target.nodes.invalidateHierarchy();
    for (usize m = 0; m < target.meshes.size() && m < state.skins.size(); ++m) {
        target.meshes[m].skin = state.skins[m];
        target.meshes[m].sections = state.sections[m];
    }
    std::vector<wem::AnimChannel>& channels = target.animChannels.channels;
    for (usize c = 0; c < channels.size() && c < state.channelNodes.size(); ++c)
        channels[c].target.node = state.channelNodes[c];
    for (usize c = 0; c < document.clips.size() && c < state.eventNodes.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        std::vector<wem::ClipEvent>& events = document.clips[c].events;
        for (usize e = 0; e < events.size() && e < state.eventNodes[c].size(); ++e)
            events[e].node = state.eventNodes[c][e];
    }
}

/// `ClipEvent::node` through @p remap, by hand: WEM takes the clips as one span,
/// and this model's clips are wherever they are in the document's list.
void RemapClipEvents(wem::Document& document, u32 model, const std::vector<u32>& remap) {
    for (wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        for (wem::ClipEvent& event : clip.events)
            if (event.node != wem::kInvalidNode)
                event.node = event.node < remap.size() ? remap[event.node] : wem::kInvalidNode;
    }
}

/// Put @p node back where @p world says it was, against whatever parent it has
/// now: the one step a removal's orphans and a link's nodes share.
void KeepWorld(NodeTree& tree, u32 index, const Matrix44f& world) {
    Node& node = tree.nodes[index];
    Moved m;
    m.node = index;
    m.worldOld = world;
    m.localOld = wem::ToMatrix(node.local);
    node.local =
        wem::FromMatrix(world * Matrix44f::inverse(wem::ToMatrix(EffectiveParentBind(tree, index))));
    m.worldNew = wem::ToMatrix(tree.worldBind(index));
    m.localNew = wem::ToMatrix(node.local);
    m.edited = true;
    RewritePoses(tree, m);
}

} // namespace

NodeRemoveEdit RemoveNodes(wem::Document& document, u32 model, const std::vector<u32>& nodes) {
    NodeRemoveEdit edit;
    if (model >= document.models.size())
        return edit;
    wem::Model& target = document.models[model];
    NodeTree& tree = target.nodes;

    std::vector<u32> wanted;
    for (const u32 node : nodes)
        if (node < tree.size())
            wanted.push_back(node);
    std::sort(wanted.begin(), wanted.end());
    wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
    if (wanted.empty())
        return edit;

    edit.before = CaptureGraph(document, model);

    // Where everything stood, before anything is reparented: a survivor keeps
    // the world it had, and the only way to know it afterwards is to ask now.
    std::vector<Matrix44f> worlds(tree.size());
    std::vector<u32> parents(tree.size());
    for (u32 i = 0; i < tree.size(); ++i) {
        worlds[i] = wem::ToMatrix(tree.worldBind(i));
        parents[i] = tree.nodes[i].parent;
    }

    wem::NodeReferencers referencers;
    referencers.meshes = std::span<wem::Mesh>(target.meshes);
    referencers.channels = &target.animChannels;
    for (const u32 node : wanted) {
        // Already taken with an earlier one: a StarCraft II copy goes with the
        // emitter it copies.
        if (wem::IsNodeRemoved(tree, node))
            continue;
        // `preserveWorld` off: its recompose goes through the parent's plain
        // world bind, which is wrong for a child with an inherit bit or
        // `ModelSpace`. The survivors are re-solved below instead.
        wem::RemoveNode(tree, node, wem::RemovePolicy::ReparentChildren,
                        wem::SkinPolicy::ReassignToParent, /*preserveWorld=*/false, referencers);
    }

    // In index order, so a reparented node's new parent — itself possibly
    // reparented — is already back where it was when its child asks.
    for (u32 i = 0; i < tree.size(); ++i) {
        const Node& node = tree.nodes[i];
        if (node.removed || node.parent == parents[i])
            continue;
        KeepWorld(tree, i, worlds[i]);
    }

    wem::Diagnostics diagnostics;
    const wem::NodeRemaps remaps = wem::CompactNodes(tree, referencers, diagnostics);
    RemapClipEvents(document, model, remaps.nodes);

    for (u32 i = 0; i < remaps.nodes.size(); ++i)
        if (remaps.nodes[i] == wem::kInvalidNode)
            edit.removed.push_back(i);
    if (edit.removed.empty()) {
        RestoreGraph(document, model, edit.before);
        return NodeRemoveEdit{};
    }
    edit.remap = remaps.nodes;
    for (const wem::geom::SkinBinding& skin : edit.before.skins)
        for (const wem::geom::Influence& influence : skin.influences)
            if (influence.bone < edit.remap.size() && edit.remap[influence.bone] == wem::kInvalidNode)
                ++edit.reassigned;
    edit.after = CaptureGraph(document, model);
    return edit;
}

// ---- Linking ----------------------------------------------------------------

bool CanLinkTo(const NodeTree& tree, const std::vector<u32>& nodes, u32 parent) {
    if (parent == wem::kInvalidNode)
        return true;
    u32 guard = 0;
    for (u32 walk = parent; walk < tree.size(); walk = tree.nodes[walk].parent) {
        if (std::find(nodes.begin(), nodes.end(), walk) != nodes.end())
            return false;
        if (++guard > tree.size())
            return false; // the tree is already a loop; do not make it a worse one
    }
    return parent < tree.size();
}

NodeLinkEdit LinkNodes(wem::Document& document, u32 model, const std::vector<u32>& nodes,
                       u32 parent) {
    NodeLinkEdit edit;
    if (model >= document.models.size())
        return edit;
    wem::Model& target = document.models[model];
    NodeTree& tree = target.nodes;
    if (!CanLinkTo(tree, nodes, parent))
        return edit;

    std::vector<u32> wanted;
    for (const u32 node : nodes)
        if (node < tree.size() && tree.nodes[node].parent != parent)
            wanted.push_back(node);
    std::sort(wanted.begin(), wanted.end());
    wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
    if (wanted.empty())
        return edit;

    edit.before = CaptureGraph(document, model, /*referencers=*/false);

    // Every world first: the new parent is under none of the linked nodes
    // (`CanLinkTo`), so its world cannot move, but a linked node under another
    // linked node would be asked for its world after its ancestor's had moved.
    std::vector<Matrix44f> worlds;
    worlds.reserve(wanted.size());
    for (const u32 node : wanted)
        worlds.push_back(wem::ToMatrix(tree.worldBind(node)));
    for (const u32 node : wanted)
        tree.nodes[node].parent = parent;
    tree.invalidateHierarchy();
    for (usize i = 0; i < wanted.size(); ++i)
        KeepWorld(tree, wanted[i], worlds[i]);

    // A node linked under a later one breaks the order, and the renumbering
    // that restores it is the only step that writes more than the node list —
    // so the rest of the graph, untouched so far, is captured only now.
    if (!tree.parentsPrecedeChildren()) {
        CaptureReferencers(document, model, edit.before);
        std::vector<u32> remap = tree.sortParentsFirst();
        if (remap.empty()) { // a loop `CanLinkTo` should have refused
            RestoreGraph(document, model, edit.before);
            return NodeLinkEdit{};
        }
        wem::NodeReferencers referencers;
        referencers.meshes = std::span<wem::Mesh>(target.meshes);
        referencers.channels = &target.animChannels;
        wem::Diagnostics diagnostics;
        wem::RemapNodeReferencers(tree, remap, referencers, diagnostics);
        RemapClipEvents(document, model, remap);
        edit.remap = std::move(remap);
    }

    edit.nodes = std::move(wanted);
    edit.parent = parent;
    edit.after = CaptureGraph(document, model, !edit.remap.empty());
    return edit;
}

// ---- Gestures ---------------------------------------------------------------

NodeRestEdit MakeRestEdit(std::vector<NodeRestState> before, const NodeTree& tree) {
    NodeRestEdit edit;
    std::vector<NodeRestState> after;
    after.reserve(before.size());
    bool changed = false;
    for (const NodeRestState& state : before) {
        after.push_back(CaptureNodeRest(tree, state.node));
        changed |= after.back().pivot != state.pivot || Differs(after.back().local, state.local);
    }
    if (!changed)
        return edit;
    edit.before = std::move(before);
    edit.after = std::move(after);
    return edit;
}

NodePropsEdit MakePropsEdit(const NodeTree& tree, u32 node, NodeProps before) {
    NodePropsEdit edit;
    if (node >= tree.size())
        return edit;
    NodeProps after = CaptureNodeProps(tree, node);
    if (before.name == after.name && before.flags == after.flags &&
        before.uniformScaleOnly == after.uniformScaleOnly &&
        SamePayload(before.payload, after.payload))
        return edit;
    edit.node = node;
    edit.before = std::move(before);
    edit.after = std::move(after);
    return edit;
}

// ---- What the journal stores ------------------------------------------------

bool Empty(const NodeEdit& edit) {
    if (const auto* rest = std::get_if<NodeRestEdit>(&edit))
        return rest->empty();
    if (const auto* props = std::get_if<NodePropsEdit>(&edit))
        return props->empty();
    if (const auto* add = std::get_if<NodeAddEdit>(&edit))
        return add->empty();
    if (const auto* remove = std::get_if<NodeRemoveEdit>(&edit))
        return remove->empty();
    if (const auto* link = std::get_if<NodeLinkEdit>(&edit))
        return link->empty();
    return true;
}

void UndoEdit(wem::Document& document, const NodeEdit& edit, u32 model) {
    if (const auto* remove = std::get_if<NodeRemoveEdit>(&edit)) {
        RestoreGraph(document, model, remove->before);
        return;
    }
    if (const auto* link = std::get_if<NodeLinkEdit>(&edit)) {
        RestoreGraph(document, model, link->before);
        return;
    }
    if (model < document.models.size())
        UndoEdit(document.models[model].nodes, edit);
}

void RedoEdit(wem::Document& document, const NodeEdit& edit, u32 model) {
    if (const auto* remove = std::get_if<NodeRemoveEdit>(&edit)) {
        RestoreGraph(document, model, remove->after);
        return;
    }
    if (const auto* link = std::get_if<NodeLinkEdit>(&edit)) {
        RestoreGraph(document, model, link->after);
        return;
    }
    if (model < document.models.size())
        RedoEdit(document.models[model].nodes, edit);
}

void UndoEdit(NodeTree& tree, const NodeEdit& edit) {
    if (const auto* rest = std::get_if<NodeRestEdit>(&edit)) {
        RestoreNodeRest(tree, rest->before);
    } else if (const auto* props = std::get_if<NodePropsEdit>(&edit)) {
        RestoreNodeProps(tree, props->node, props->before);
        RestoreNodeRest(tree, props->rest.before);
    } else if (const auto* add = std::get_if<NodeAddEdit>(&edit)) {
        // Only the LAST node can be dropped without remapping every referencer,
        // and the journal undoes in order, so it is the last node. Anything else
        // means the journal was stepped out of order, and the safe answer to
        // that is to leave the tree alone.
        if (add->node != wem::kInvalidNode && add->node + 1 == tree.size()) {
            tree.nodes.pop_back();
            tree.invalidateHierarchy();
        }
    }
}

void RedoEdit(NodeTree& tree, const NodeEdit& edit) {
    if (const auto* rest = std::get_if<NodeRestEdit>(&edit)) {
        RestoreNodeRest(tree, rest->after);
    } else if (const auto* props = std::get_if<NodePropsEdit>(&edit)) {
        RestoreNodeProps(tree, props->node, props->after);
        RestoreNodeRest(tree, props->rest.after);
    } else if (const auto* add = std::get_if<NodeAddEdit>(&edit)) {
        if (add->node != wem::kInvalidNode && add->node == tree.size())
            tree.add(add->value);
    }
}

} // namespace whiteout::flakes::edit
