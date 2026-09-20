#include "edit/node_edits.h"

#include <whiteout/models/wem/nodes/remove.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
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
// The payload alternatives are plain data with no `operator==`. Every one has a
// `reflect()`, so they are compared through it (`SameReflected`): the emitter
// systems (WEM §10.9) carry a hundred fields each, and a hand-written list would
// be one more to keep in step with the payload's own.

bool SamePayload(const wem::NodePayload& a, const wem::NodePayload& b) {
    if (a.index() != b.index())
        return false;
    return std::visit(
        [&](const auto& lhs) {
            using T = std::decay_t<decltype(lhs)>;
            return wem::SameReflected(lhs, std::get<T>(b));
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

// ---- Naming -----------------------------------------------------------------

bool NodeNameTaken(const NodeTree& tree, std::string_view name) {
    for (const Node& node : tree.nodes)
        if (node.name == name)
            return true;
    return false;
}

std::span<const char* const> AttachmentPointNames() {
    static constexpr const char* kPoints[] = {
        "Origin Ref",     "Overhead Ref",  "Head Ref",       "Chest Ref", "Hand Left Ref",
        "Hand Right Ref", "Foot Left Ref", "Foot Right Ref", "Weapon Ref",
    };
    return std::span<const char* const>(kPoints, std::size(kPoints));
}

std::string UniqueNodeName(const NodeTree& tree, std::string_view stem) {
    // The trailing digits are the counter, so a copy of "Bone07" starts looking
    // at "Bone08" rather than at "Bone0701".
    usize digits = stem.size();
    while (digits > 0 && stem[digits - 1] >= '0' && stem[digits - 1] <= '9')
        --digits;
    const std::string base(stem.substr(0, digits));
    const std::string_view counter = stem.substr(digits);
    u32 next = 1;
    usize width = 2;
    if (!counter.empty()) {
        width = counter.size();
        u64 value = 0;
        for (const char c : counter)
            value = std::min<u64>(value * 10 + static_cast<u64>(c - '0'), 1000000);
        next = static_cast<u32>(value) + 1;
    }
    for (u32 n = next; n < next + 100000; ++n) {
        char tail[24];
        std::snprintf(tail, sizeof(tail), "%0*u", static_cast<i32>(width), n);
        // C2: 79 bytes, and the STEM gives way — the counter is what makes the
        // name unique, so trimming that would defeat the loop.
        const usize used = std::strlen(tail);
        const usize room = kMaxNodeNameBytes > used ? kMaxNodeNameBytes - used : 0;
        std::string name = base.substr(0, std::min(base.size(), room)) + tail;
        if (!NodeNameTaken(tree, name))
            return name;
    }
    return base.substr(0, std::min<usize>(base.size(), kMaxNodeNameBytes));
}

// ---- Copying ----------------------------------------------------------------

wem::Transform MirroredTransform(const wem::Transform& transform, MirrorAxis axis) {
    // C1: a TRS cannot hold a reflection, so the reflection is applied to the
    // COMPONENTS. Conjugating a rotation by the reflection — S R S — is a proper
    // rotation again, and on the quaternion that is "keep w and the axis's own
    // component, negate the other two".
    const u32 k = static_cast<u32>(axis);
    wem::Transform out = transform;
    out.translation.data[k] = -out.translation.data[k];
    for (u32 c = 0; c < 3; ++c)
        if (c != k)
            out.rotation.data[c] = -out.rotation.data[c];
    return out;
}

namespace {

/// The reflection as a matrix, for the one value a TRS cannot carry: a shipped
/// `PoseStorage::Matrix` bind, whose shear has to survive the mirror exactly.
Matrix44f ReflectionMatrix(MirrorAxis axis) {
    Matrix44f m = Matrix44f::identity();
    m.data[static_cast<u32>(axis)][static_cast<u32>(axis)] = -1.0f;
    return m;
}

Vector3f MirroredPoint(const Vector3f& point, MirrorAxis axis) {
    Vector3f out = point;
    out.data[static_cast<u32>(axis)] = -out.data[static_cast<u32>(axis)];
    return out;
}

/// EDIT_MODE_WHEEL_PLAN.md §4.2's table: the payload values that are in MODEL
/// space and therefore ride the mirror, and nothing else.
///
/// A collision shape's vertices arrive from MDX `CLID` as absolute model-space
/// points (mdx_converter), so a box's two corners mirror the way the sphere's
/// centre does — and swap per axis, or the box comes out inside out. A radius, a
/// capsule's height and every emitter's own extent are sizes about the node and
/// are copied verbatim.
void MirrorPayload(wem::NodePayload& payload, MirrorAxis axis) {
    if (auto* collision = std::get_if<wem::CollisionPayload>(&payload)) {
        wem::CollisionShapeDesc& shape = collision->shape;
        shape.sphere.center = MirroredPoint(shape.sphere.center, axis);
        const Vector3f lo = MirroredPoint(shape.box.minimum, axis);
        const Vector3f hi = MirroredPoint(shape.box.maximum, axis);
        shape.box.minimum =
            Vector3f{std::min(lo.x, hi.x), std::min(lo.y, hi.y), std::min(lo.z, hi.z)};
        shape.box.maximum =
            Vector3f{std::max(lo.x, hi.x), std::max(lo.y, hi.y), std::max(lo.z, hi.z)};
        return;
    }
    if (auto* camera = std::get_if<wem::CameraPayload>(&payload))
        camera->target = MirroredPoint(camera->target, axis);
}

/// A copied node's bind poses. A MODEL-space row is the mirrored value exactly,
/// including a `Matrix` row's shear, which `S M S` carries and a TRS could not.
/// A `ParentRelative` row tracks the local, which is the rule WEM's own removal
/// recompose already follows (`remove.cpp`).
void MirrorPoses(NodeTree& tree, u32 node, MirrorAxis axis) {
    Node& self = tree.nodes[node];
    if (self.poses.empty() && self.poseMatrices.empty())
        return;
    const Matrix44f reflect = ReflectionMatrix(axis);
    for (usize i = 0; i < tree.poseSchema.size(); ++i) {
        const wem::PoseSchema& row = tree.poseSchema[i];
        if (row.space == PoseSpace::ParentRelative) {
            if (i < self.poses.size())
                self.poses[i] = row.inverse ? wem::Inverse(self.local) : self.local;
            if (row.storage == PoseStorage::Matrix && i < self.poseMatrices.size() &&
                i < self.poses.size())
                self.poseMatrices[i] = wem::ToMatrix(self.poses[i]);
            continue;
        }
        if (row.storage == PoseStorage::Matrix && i < self.poseMatrices.size()) {
            self.poseMatrices[i] = reflect * self.poseMatrices[i] * reflect;
            if (i < self.poses.size())
                self.poses[i] = wem::FromMatrix(self.poseMatrices[i]);
            continue;
        }
        // An inverse bind mirrors the same way its forward value does:
        // `inverse(S P S) == S inverse(P) S`.
        if (i < self.poses.size())
            self.poses[i] = MirroredTransform(self.poses[i], axis);
    }
}

/// §4.3: a name no node answers to, at most 79 bytes.
///
/// 1. Mirrored, and the name carries an L/R token: the swap, if it is free.
/// 2. An attachment: the first Warcraft III point nothing claims, because the
///    game finds one by name.
/// 3. Otherwise: the source name with its trailing digits bumped.
std::string CopyName(const NodeTree& tree, const Node& copy, bool mirrored) {
    if (mirrored) {
        const std::string swapped = wem::skinning::MirroredName(copy.name);
        if (!swapped.empty() && swapped.size() <= kMaxNodeNameBytes &&
            !NodeNameTaken(tree, swapped))
            return swapped;
    }
    if (copy.kind == wem::NodeKind::Attachment)
        for (const char* point : AttachmentPointNames())
            if (!NodeNameTaken(tree, point))
                return point;
    return UniqueNodeName(tree, copy.name);
}

} // namespace

NodeCopyEdit CopyNodes(NodeTree& tree, const std::vector<u32>& nodes,
                       std::optional<MirrorAxis> mirror) {
    NodeCopyEdit edit;
    std::vector<u32> sources;
    sources.reserve(nodes.size());
    for (const u32 node : nodes)
        if (node < tree.size())
            sources.push_back(node);
    std::sort(sources.begin(), sources.end());
    sources.erase(std::unique(sources.begin(), sources.end()), sources.end());
    if (sources.empty())
        return edit;

    const u32 first = tree.size();
    // Source -> its copy. Ascending, so a source that precedes another has its
    // copy before the other's and "parents precede children" holds for free.
    std::vector<u32> copyOf(tree.size(), wem::kInvalidNode);
    for (usize i = 0; i < sources.size(); ++i)
        copyOf[sources[i]] = first + static_cast<u32>(i);

    std::vector<u32> made;
    made.reserve(sources.size());
    for (const u32 source : sources) {
        Node copy = tree.nodes[source];
        const u32 parent = copy.parent;
        if (parent < copyOf.size() && copyOf[parent] != wem::kInvalidNode)
            copy.parent = copyOf[parent];
        copy.name = CopyName(tree, copy, mirror.has_value());
        if (mirror)
            MirrorPayload(copy.payload, *mirror);
        made.push_back(tree.add(std::move(copy)));
    }

    // The transforms, once every copy exists: a copy under a copy is solved
    // against the parent AS COPIED, which is what puts a mirrored chain under
    // the chest it came off rather than beside it. Ascending, so a parent copy
    // is already right when its children read it.
    if (mirror) {
        for (usize i = 0; i < made.size(); ++i) {
            const wem::Transform world = MirroredTransform(tree.worldBind(sources[i]), *mirror);
            const wem::Transform parent = EffectiveParentBind(tree, made[i]);
            tree.nodes[made[i]].local = wem::Compose(wem::Inverse(parent), world);
            MirrorPoses(tree, made[i], *mirror);
        }
    }
    // §9.3: the exporter reads the pivot, so it has to agree with the chain
    // that was just written. Nothing outside the copies moved.
    ConformPivots(tree, made);

    edit.first = first;
    edit.nodes.reserve(made.size());
    for (const u32 node : made)
        edit.nodes.push_back(tree.nodes[node]);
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

// ---- Stepping ---------------------------------------------------------------

void Undo(NodeTree& tree, const NodeRestEdit& edit) {
    RestoreNodeRest(tree, edit.before);
}

void Redo(NodeTree& tree, const NodeRestEdit& edit) {
    RestoreNodeRest(tree, edit.after);
}

void Undo(NodeTree& tree, const NodePropsEdit& edit) {
    RestoreNodeProps(tree, edit.node, edit.before);
    RestoreNodeRest(tree, edit.rest.before);
}

void Redo(NodeTree& tree, const NodePropsEdit& edit) {
    RestoreNodeProps(tree, edit.node, edit.after);
    RestoreNodeRest(tree, edit.rest.after);
}

void Undo(NodeTree& tree, const NodeAddEdit& edit) {
    // Only the LAST node can be dropped without remapping every referencer,
    // and the journal undoes in order, so it is the last node. Anything else
    // means the journal was stepped out of order, and the safe answer to
    // that is to leave the tree alone.
    if (edit.node != wem::kInvalidNode && edit.node + 1 == tree.size()) {
        tree.nodes.pop_back();
        tree.invalidateHierarchy();
    }
}

void Redo(NodeTree& tree, const NodeAddEdit& edit) {
    if (edit.node != wem::kInvalidNode && edit.node == tree.size())
        tree.add(edit.value);
}

void Undo(NodeTree& tree, const NodeCopyEdit& edit) {
    // `NodeAddEdit`'s rule over N nodes: only a run at the END of the tree can
    // be dropped without remapping every referencer, and the journal undoes in
    // order, so that is where it is. Anything else means the journal was
    // stepped out of order, and the safe answer is to leave the tree alone.
    if (edit.nodes.empty() || edit.first == wem::kInvalidNode ||
        edit.first + edit.nodes.size() != tree.size())
        return;
    tree.nodes.resize(edit.first);
    tree.invalidateHierarchy();
}

void Redo(NodeTree& tree, const NodeCopyEdit& edit) {
    if (edit.nodes.empty() || edit.first != tree.size())
        return;
    for (const Node& node : edit.nodes)
        tree.add(node);
}

void Undo(wem::Document& document, const NodeRestEdit& edit, u32 model) {
    if (model < document.models.size())
        Undo(document.models[model].nodes, edit);
}

void Redo(wem::Document& document, const NodeRestEdit& edit, u32 model) {
    if (model < document.models.size())
        Redo(document.models[model].nodes, edit);
}

void Undo(wem::Document& document, const NodePropsEdit& edit, u32 model) {
    if (model < document.models.size())
        Undo(document.models[model].nodes, edit);
}

void Redo(wem::Document& document, const NodePropsEdit& edit, u32 model) {
    if (model < document.models.size())
        Redo(document.models[model].nodes, edit);
}

void Undo(wem::Document& document, const NodeAddEdit& edit, u32 model) {
    if (model < document.models.size())
        Undo(document.models[model].nodes, edit);
}

void Redo(wem::Document& document, const NodeAddEdit& edit, u32 model) {
    if (model < document.models.size())
        Redo(document.models[model].nodes, edit);
}

void Undo(wem::Document& document, const NodeCopyEdit& edit, u32 model) {
    if (model < document.models.size())
        Undo(document.models[model].nodes, edit);
}

void Redo(wem::Document& document, const NodeCopyEdit& edit, u32 model) {
    if (model < document.models.size())
        Redo(document.models[model].nodes, edit);
}

void Undo(wem::Document& document, const NodeRemoveEdit& edit, u32 model) {
    RestoreGraph(document, model, edit.before);
}

void Redo(wem::Document& document, const NodeRemoveEdit& edit, u32 model) {
    RestoreGraph(document, model, edit.after);
}

void Undo(wem::Document& document, const NodeLinkEdit& edit, u32 model) {
    RestoreGraph(document, model, edit.before);
}

void Redo(wem::Document& document, const NodeLinkEdit& edit, u32 model) {
    RestoreGraph(document, model, edit.after);
}

} // namespace whiteout::flakes::edit
