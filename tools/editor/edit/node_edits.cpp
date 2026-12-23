#include "edit/node_edits.h"

#include "edit/edit_scope.h"
#include "edit/game_names.h"

#include <whiteout/models/wem/nodes/remove.h>
#include <whiteout/models/wem/optimize.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <cstring>
#include <span>
#include <string>
#include <type_traits>
#include <unordered_map>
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

bool SameMatrix(const Matrix44f& a, const Matrix44f& b) {
    return std::memcmp(&a, &b, sizeof(Matrix44f)) == 0;
}

/// Whether two rest states hold the same values, every field.
bool SameRest(const NodeRestState& a, const NodeRestState& b) {
    if (a.pivot != b.pivot || Differs(a.local, b.local) || a.sphereCentre != b.sphereCentre ||
        a.cameraTarget != b.cameraTarget || a.poses.size() != b.poses.size() ||
        a.poseMatrices.size() != b.poseMatrices.size())
        return false;
    for (usize i = 0; i < a.poses.size(); ++i)
        if (Differs(a.poses[i], b.poses[i]))
            return false;
    for (usize i = 0; i < a.poseMatrices.size(); ++i)
        if (!SameMatrix(a.poseMatrices[i], b.poseMatrices[i]))
            return false;
    return true;
}

/// Whether @p edit changed nothing but bones' and helpers' pose rows, which no
/// renderer reads: their bind frames.
bool RowsOnly(const NodeRestEdit& edit, const NodeTree& tree) {
    // An explicit rig skins through its bind, which `toM3` writes as `IREF`:
    // there a row draws (EDIT_MODE_SC2_PROFILE_PLAN.md S3.3).
    if (tree.rig != wem::RigConvention::PivotRelative)
        return false;
    for (usize i = 0; i < edit.before.size() && i < edit.after.size(); ++i) {
        const NodeRestState& a = edit.before[i];
        const NodeRestState& b = edit.after[i];
        if (SameRest(a, b))
            continue;
        if (a.node >= tree.size() || (tree.nodes[a.node].kind != wem::NodeKind::Bone &&
                                      tree.nodes[a.node].kind != wem::NodeKind::Helper))
            return false;
        if (a.pivot != b.pivot || Differs(a.local, b.local) || a.sphereCentre != b.sphereCentre ||
            a.cameraTarget != b.cameraTarget || a.poseMatrices.size() != b.poseMatrices.size())
            return false;
        for (usize m = 0; m < a.poseMatrices.size(); ++m)
            if (!SameMatrix(a.poseMatrices[m], b.poseMatrices[m]))
                return false;
    }
    return true;
}

/// @p node's value in schema row @p entry, made where it has none: the value
/// `poseOf` answered for it, so nothing that read it moves.
Transform& RowValue(NodeTree& tree, u32 node, u32 entry) {
    Node& target = tree.nodes[node];
    if (target.poses.size() <= entry) {
        std::vector<Transform> filled = target.poses;
        for (u32 p = static_cast<u32>(filled.size()); p <= entry; ++p)
            filled.push_back(tree.poseOf(node, p));
        if (!target.poseMatrices.empty())
            for (usize p = target.poseMatrices.size(); p < filled.size(); ++p)
                target.poseMatrices.push_back(wem::ToMatrix(filled[p]));
        target.poses = std::move(filled);
    }
    return target.poses[entry];
}

/// §9.2's table, one schema row at a time. The rows in @p keep are left alone:
/// a turn writes the bind frame outright.
void RewritePoses(NodeTree& tree, const Moved& moved, std::span<const u32> keep = {}) {
    Node& node = tree.nodes[moved.node];
    if (node.poses.empty() && node.poseMatrices.empty())
        return;

    const Matrix44f worldOldInv = Matrix44f::inverse(moved.worldOld);
    const Matrix44f worldNewInv = Matrix44f::inverse(moved.worldNew);
    const Matrix44f localOldInv = Matrix44f::inverse(moved.localOld);

    const usize rows = std::min<usize>(tree.poseSchema.size(),
                                       std::max(node.poses.size(), node.poseMatrices.size()));
    for (usize i = 0; i < rows; ++i) {
        if (std::find(keep.begin(), keep.end(), static_cast<u32>(i)) != keep.end())
            continue;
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
/// The schema index of the row named @p name, or `kInvalidIndex`.
u32 RowNamed(const NodeTree& tree, const char* name) {
    for (u32 i = 0; i < tree.poseSchema.size(); ++i)
        if (tree.poseSchema[i].name == name)
            return i;
    return wem::kInvalidIndex;
}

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
    // A re-bind: the frames the FaceFX actor was fitted at stay (P8).
    const u32 keep[] = {RowNamed(tree, kFaceFxFitRow)};
    for (const Moved& m : moved) {
        RewritePoses(tree, m, keep);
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

/// The node's StarCraft II records beside its payload, alike.
bool SameSc2Records(const NodeProps& a, const NodeProps& b) {
    if (a.billboards.size() != b.billboards.size() || a.shadowBox.has_value() != b.shadowBox.has_value())
        return false;
    for (usize i = 0; i < a.billboards.size(); ++i)
        if (!wem::SameReflected(a.billboards[i], b.billboards[i]))
            return false;
    return !a.shadowBox || wem::SameReflected(*a.shadowBox, *b.shadowBox);
}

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
    if (const auto* camera = std::get_if<wem::CameraPayload>(&source.payload))
        state.cameraTarget = camera->target;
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
        if (auto* camera = std::get_if<wem::CameraPayload>(&node.payload); camera && state.cameraTarget)
            camera->target = *state.cameraTarget;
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

RigMove BeginRigMove(const NodeTree& tree, std::span<const u32> nodes) {
    RigMove move;
    std::vector<u8> in(tree.size(), 0);
    for (const u32 node : nodes)
        if (node < tree.size())
            in[node] = 1;
    for (u32 node = 0; node < tree.size(); ++node)
        if (in[node]) {
            move.moved.push_back(node);
            move.movedWorld.push_back(wem::ToMatrix(tree.worldBind(node)));
        }
    for (const u32 node : move.moved)
        for (const u32 child : tree.children(node))
            if (!in[child])
                move.kept.push_back(child);
    std::sort(move.kept.begin(), move.kept.end());
    for (const u32 child : move.kept)
        move.keptWorld.push_back(wem::ToMatrix(tree.worldBind(child)));
    return move;
}

NodeRestEdit ApplyRigMove(NodeTree& tree, const RigMove& move, std::span<const Matrix44f> targets) {
    if (move.empty() || targets.size() != move.moved.size())
        return {};
    // Ascending, so a parent stands where it goes before a child is solved
    // against it: parents precede children (tree.h).
    std::vector<std::pair<u32, Matrix44f>> places;
    for (usize i = 0; i < move.moved.size(); ++i)
        places.emplace_back(move.moved[i], targets[i]);
    for (usize i = 0; i < move.kept.size(); ++i)
        places.emplace_back(move.kept[i], move.keptWorld[i]);
    std::sort(places.begin(), places.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<u32> edited;
    edited.reserve(places.size());
    for (const auto& [node, world] : places)
        edited.push_back(node);
    return ApplyToSubtrees(tree, move.moved, edited, [&] {
        for (const auto& [node, world] : places)
            tree.nodes[node].local =
                wem::FromMatrix(world * Matrix44f::inverse(wem::ToMatrix(EffectiveParentBind(tree, node))));
    });
}

NodeRestEdit ApplyRigMove(NodeTree& tree, const RigMove& move, const Matrix44f& delta) {
    std::vector<Matrix44f> targets;
    targets.reserve(move.movedWorld.size());
    for (const Matrix44f& world : move.movedWorld)
        targets.push_back(world * delta);
    return ApplyRigMove(tree, move, targets);
}

// ---- Turns ------------------------------------------------------------------

NodeRestEdit TurnRests(NodeTree& tree, const std::vector<u32>& roots, const Matrix44f& delta, TurnMode mode) {
    NodeRestEdit edit;
    const u32 entry = tree.bindFrameEntry();
    if (tree.rig != wem::RigConvention::PivotRelative || entry == wem::kInvalidIndex)
        return edit;
    std::vector<u32> touched;
    if (mode == TurnMode::Rotate) {
        touched = NodesTouchedBy(tree, roots);
    } else {
        for (const u32 root : roots)
            if (root < tree.size())
                touched.push_back(root);
        std::sort(touched.begin(), touched.end());
        touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
    }
    if (touched.empty())
        return edit;

    edit.before = CaptureNodeRests(tree, touched);
    std::vector<Moved> moved;
    moved.reserve(touched.size());
    for (const u32 index : touched) {
        Moved m;
        m.node = index;
        m.worldOld = wem::ToMatrix(tree.worldBind(index));
        m.localOld = wem::ToMatrix(tree.nodes[index].local);
        moved.push_back(m);
    }

    if (mode == TurnMode::Orient) {
        // The axes turn in place: the frame's own position is kept.
        Matrix44f turn = delta;
        turn.data[3][0] = turn.data[3][1] = turn.data[3][2] = 0.0f;
        for (const u32 index : touched) {
            Transform& frame = RowValue(tree, index, entry);
            const Vector3f at = frame.translation;
            frame.translation = Vector3f{0, 0, 0};
            frame = wem::FromMatrix(wem::ToMatrix(frame) * turn);
            frame.translation = at;
        }
    } else {
        for (const u32 index : touched) {
            Transform& frame = RowValue(tree, index, entry);
            frame = wem::FromMatrix(wem::ToMatrix(frame) * delta);
            Node& node = tree.nodes[index];
            node.pivot = whiteout::transform_point(node.pivot, delta);
            if (auto* collision = std::get_if<wem::CollisionPayload>(&node.payload);
                collision && collision->shape.kind == wem::CollisionShapeKind::Sphere)
                collision->shape.sphere.center = whiteout::transform_point(collision->shape.sphere.center, delta);
        }
        // Parents first, so each local is solved under where its parent now
        // stands; no rest turn is left in one.
        for (const u32 index : touched) {
            Node& node = tree.nodes[index];
            node.local.rotation = Quaternion{0, 0, 0, 1};
            node.local.translation = wem::TransformPoint(wem::Inverse(EffectiveParentBind(tree, index)), node.pivot);
        }
        // Every other row follows its node, as a move's does; the FaceFX fit
        // stays, as at any re-bind.
        const u32 keep[] = {entry, RowNamed(tree, kFaceFxFitRow)};
        for (Moved& m : moved) {
            m.worldNew = wem::ToMatrix(tree.worldBind(m.node));
            m.localNew = wem::ToMatrix(tree.nodes[m.node].local);
            m.edited = !SameMatrix(m.localOld, m.localNew);
            RewritePoses(tree, m, keep);
        }
    }

    edit.after = CaptureNodeRests(tree, touched);
    bool changed = false;
    for (usize i = 0; i < touched.size(); ++i)
        changed = changed || !SameRest(edit.before[i], edit.after[i]);
    if (!changed)
        return {};
    edit.drawsNothing = RowsOnly(edit, tree);
    return edit;
}

Matrix44f NodeFrame(const NodeTree& tree, u32 node, const Matrix44f* posed) {
    const Matrix44f base = posed ? *posed : wem::ToMatrix(tree.worldBind(node));
    // A camera is drawn by where it looks, and an imported one's frame says
    // nothing the file reads.
    if (tree.rig != wem::RigConvention::PivotRelative || node >= tree.size() ||
        tree.nodes[node].kind == wem::NodeKind::Camera)
        return base;
    Transform turn;
    turn.rotation = wem::FromMatrix(tree.bindFrame(node)).rotation;
    return wem::ToMatrix(turn) * base;
}

bool AimsAlongX(const Node& node) {
    return (node.kind == wem::NodeKind::Bone || node.kind == wem::NodeKind::Helper) &&
           wem::IsWarcraftLookAtBoneName(node.name);
}

bool TurnsOwnFrame(const NodeTree& tree, u32 node, TurnMode mode) {
    return node < tree.size() && (mode == TurnMode::Orient || tree.children(node).empty());
}

bool ScalesRests(wem::ProfileId profile, const NodeTree& tree) {
    return wem::GameOf(profile) == wem::Game::StarCraft && tree.rig == wem::RigConvention::ExplicitBind;
}

OrientVerdict OrientRefusal(const wem::Document& document, wem::ProfileId profile, const NodeTree& tree, u32 node) {
    OrientVerdict verdict;
    if (node >= tree.size())
        return verdict;
    const Node& self = tree.nodes[node];
    if (wem::hasFlag(self.flags, wem::NodeFlags::Billboarded) || wem::hasFlag(self.flags, wem::NodeFlags::BillboardLockX) ||
        wem::hasFlag(self.flags, wem::NodeFlags::BillboardLockY) || wem::hasFlag(self.flags, wem::NodeFlags::BillboardLockZ)) {
        verdict.refused = "edit.node.orient_billboarded";
        return verdict;
    }
    if (self.kind == wem::NodeKind::Camera) {
        verdict.refused = "edit.node.orient_camera";
        return verdict;
    }
    // A carrier's turn is its keys' in every profile (P2).
    if ((self.kind == wem::NodeKind::Bone || self.kind == wem::NodeKind::Helper) &&
        profile == wem::ProfileId::Wc3Classic) {
        if (CarriesWc3Hd(document))
            verdict.note = "edit.node.orient_classic_note";
        else
            verdict.refused = "edit.node.orient_needs_hd";
    }
    if (!verdict.refused && AimsAlongX(self))
        verdict.aim = "edit.node.lookat_note";
    return verdict;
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
    props.billboards = source.sc2Billboards;
    props.shadowBox = source.sc2ShadowBox;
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
    target.sc2Billboards = props.billboards;
    target.sc2ShadowBox = props.shadowBox;
}

namespace {

NodePropsEdit WriteNodeProps(NodeTree& tree, u32 node, NodeProps props, bool keepWorld) {
    NodePropsEdit edit;
    if (node >= tree.size())
        return edit;

    NodeProps before = CaptureNodeProps(tree, node);
    if (before.name == props.name && before.flags == props.flags &&
        before.uniformScaleOnly == props.uniformScaleOnly &&
        SamePayload(before.payload, props.payload) && SameSc2Records(before, props))
        return edit;

    // Through the same machinery a move goes through, for the inherit bits:
    // flipping one moves this node's world bind without touching a single
    // `local`, and the pose rows and the pivots have to follow it. Kept in
    // place, the node's own local is what moves instead, so it is `edited`.
    // With the bits as they were it stands where it does: worked out again it
    // would come back rounded.
    const bool relocal = keepWorld && before.flags != props.flags;
    const Matrix44f world = wem::ToMatrix(tree.worldBind(node));
    const std::vector<u32> edited = relocal ? std::vector<u32>{node} : std::vector<u32>{};
    edit.rest = ApplyToSubtrees(tree, {node}, edited, [&] {
        Node& target = tree.nodes[node];
        target.name = props.name;
        target.flags = props.flags;
        target.uniformScaleOnly = props.uniformScaleOnly;
        target.payload = props.payload;
        target.sc2Billboards = props.billboards;
        target.sc2ShadowBox = props.shadowBox;
        if (relocal)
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

std::span<const char* const> AttachmentPointNames(wem::ProfileId profile) {
    static constexpr const char* kPoints[] = {
        "Origin Ref",     "Overhead Ref",  "Head Ref",       "Chest Ref", "Hand Left Ref",
        "Hand Right Ref", "Foot Left Ref", "Foot Right Ref", "Weapon Ref",
    };
    if (wem::IsStarCraft(profile)) {
        // The table's positions (`Pos_`) come first; its points run to the end.
        const std::span<const char* const> names = GameNames(profile, GameNameList::Attachments);
        for (usize i = 0; i < names.size(); ++i)
            if (std::string_view(names[i]).starts_with("Ref_"))
                return names.subspan(i);
    }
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

std::optional<wem::Transform> MirrorKeyFrame(const wem::NodeTree& tree, u32 from, u32 onto, MirrorAxis axis) {
    if (tree.rig != wem::RigConvention::ExplicitBind || from >= tree.size() || onto >= tree.size())
        return std::nullopt;
    return wem::Compose(wem::Inverse(EffectiveParentBind(tree, onto)),
                        MirroredTransform(EffectiveParentBind(tree, from), axis));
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
/// 2. An attachment: the first point of @p profile's game nothing claims,
///    because the game finds one by name.
/// 3. Otherwise: the source name with its trailing digits bumped.
std::string CopyName(const NodeTree& tree, const Node& copy, bool mirrored, wem::ProfileId profile) {
    if (mirrored) {
        const std::string swapped = wem::skinning::MirroredName(copy.name);
        if (!swapped.empty() && swapped.size() <= kMaxNodeNameBytes &&
            !NodeNameTaken(tree, swapped))
            return swapped;
    }
    if (copy.kind == wem::NodeKind::Attachment)
        for (const char* point : AttachmentPointNames(profile))
            if (!NodeNameTaken(tree, point))
                return point;
    return UniqueNodeName(tree, copy.name);
}

/// What a copy takes of @p nodes: those that exist, ascending, once each. The
/// copy of `sources[i]` is appended at `first + i`.
std::vector<u32> CopySources(const NodeTree& tree, const std::vector<u32>& nodes) {
    std::vector<u32> sources;
    sources.reserve(nodes.size());
    for (const u32 node : nodes)
        if (node < tree.size())
            sources.push_back(node);
    std::sort(sources.begin(), sources.end());
    sources.erase(std::unique(sources.begin(), sources.end()), sources.end());
    return sources;
}

/// How one copy's keys cross the mirror (W6): the axis, and for an
/// `ExplicitBind` copy left under a parent that was not copied, the fixed
/// frame its rest local was solved in, `parent⁻¹ ∘ mirror(parent)`. Everything
/// else is the bare reflection, and is kept bare so that a key with no frame to
/// cross comes out as exactly the reflected bytes.
struct KeyMirror {
    MirrorAxis axis = MirrorAxis::X;
    std::optional<Transform> frame;
};

Quaternion MirroredKeyRotation(const Quaternion& rotation, const KeyMirror& mirror) {
    Transform bare;
    bare.rotation = rotation;
    const Quaternion reflected = MirroredTransform(bare, mirror.axis).rotation;
    return mirror.frame ? mirror.frame->rotation * reflected : reflected;
}

/// @p value reflected and brought into the frame. A Hermite tangent is a
/// derivative, which the frame's translation does not reach: @p affine false.
Vector3f MirroredKeyTranslation(const Vector3f& value, const KeyMirror& mirror, bool affine) {
    const Vector3f reflected = MirroredPoint(value, mirror.axis);
    if (!mirror.frame)
        return reflected;
    const Transform& frame = *mirror.frame;
    const Vector3f scaled{reflected.x * frame.scale.x, reflected.y * frame.scale.y,
                          reflected.z * frame.scale.z};
    const Vector3f turned = frame.rotation.rotate_vector(scaled);
    return affine ? frame.translation + turned : turned;
}

/// One element of a transform channel's values, in place. `slot` is its place
/// in the key: 0 the value, 1 and 2 the Hermite tangents or Bezier controls.
void MirrorKeyElement(u8* element, wem::Channel channel, wem::geom::AttrType type,
                      wem::Interpolation interp, u32 slot, const KeyMirror& mirror) {
    using wem::geom::AttrType;
    if (channel == wem::Channel::Translation && type == AttrType::F32x3) {
        Vector3f value;
        std::memcpy(&value, element, sizeof(value));
        const bool affine = slot == 0 || interp != wem::Interpolation::Hermite;
        value = MirroredKeyTranslation(value, mirror, affine);
        std::memcpy(element, &value, sizeof(value));
        return;
    }
    // Both halves of a squad segment are quaternions on the curve's own sphere,
    // and a left product and a reflection each carry a slerp to a slerp: every
    // element takes the value's map.
    if (channel == wem::Channel::Rotation && type == AttrType::Quat) {
        Quaternion value;
        std::memcpy(&value, element, sizeof(value));
        value = MirroredKeyRotation(value, mirror);
        std::memcpy(element, &value, sizeof(value));
        return;
    }
    // A reflection leaves a scale alone (C1); only a frame's own scale reaches
    // it, and that is linear, so tangents and controls go the same way.
    if (channel == wem::Channel::Scale && type == AttrType::F32x3 && mirror.frame) {
        Vector3f value;
        std::memcpy(&value, element, sizeof(value));
        const Vector3f& by = mirror.frame->scale;
        value = Vector3f{value.x * by.x, value.y * by.y, value.z * by.z};
        std::memcpy(element, &value, sizeof(value));
    }
}

/// A cloned channel's rest through the mirror, as a key's value goes. This and
/// `MirrorTrackValues` leave a channel that is not a node's transform as it is.
void MirrorInitValue(wem::AnimChannel& channel, const KeyMirror& mirror) {
    if (channel.hasInitValue())
        MirrorKeyElement(channel.initValue.data(), channel.target.channel, channel.valueType,
                         wem::Interpolation::Linear, 0, mirror);
}

void MirrorTrackValues(wem::SubTrack& track, const wem::AnimChannel& channel, const KeyMirror& mirror) {
    // A sub-track whose bytes do not fit its channel is left as it was:
    // guessing where its keys start would write over the wrong ones.
    if (!track.wellSized(channel.valueType))
        return;
    const usize size = wem::geom::AttrTypeSize(channel.valueType);
    const u32 per = wem::ValuesPerKey(track.interp);
    for (usize key = 0; key < track.keyCount(); ++key)
        for (u32 slot = 0; slot < per; ++slot)
            MirrorKeyElement(track.values.data() + (key * per + slot) * size, channel.target.channel,
                             channel.valueType, track.interp, slot, mirror);
}

/// Where a cloned channel came from, for its sub-tracks to find.
struct ClonedChannel {
    u32 id = 0;
    u32 copy = 0; ///< Index into the copy's sources.
    wem::AnimChannel source;
};

/// W6: the copies' animation, appended to @p document and recorded on @p edit.
void CopyAnimation(wem::Document& document, u32 model, const std::vector<u32>& sources,
                   std::optional<MirrorAxis> mirror, NodeCopyEdit& edit) {
    wem::Model& target = document.models[model];
    const NodeTree& tree = target.nodes;
    // Source node -> its place in `sources`, whose copy is `first + place`.
    std::vector<u32> placeOf(edit.first, wem::kInvalidNode);
    for (usize i = 0; i < sources.size(); ++i)
        placeOf[sources[i]] = static_cast<u32>(i);
    const auto copied = [&](u32 node) { return node < placeOf.size() && placeOf[node] != wem::kInvalidNode; };

    std::vector<KeyMirror> mirrors(sources.size());
    if (mirror) {
        for (usize i = 0; i < sources.size(); ++i) {
            mirrors[i].axis = *mirror;
            const u32 parent = tree.nodes[sources[i]].parent;
            if (tree.rig != wem::RigConvention::ExplicitBind || parent >= tree.size() || copied(parent))
                continue;
            mirrors[i].frame = MirrorKeyFrame(tree, sources[i], edit.first + static_cast<u32>(i), *mirror);
        }
    }

    // The channels, in table order, each under the next id nothing has used.
    wem::AnimChannelTable& table = target.animChannels;
    std::unordered_map<u32, ClonedChannel> clones;
    u32 nextId = table.nextFreeId();
    const usize existing = table.channels.size();
    for (usize c = 0; c < existing; ++c) {
        const wem::AnimChannel& channel = table.channels[c];
        if (channel.target.kind != wem::TrackTarget::Kind::Node || !copied(channel.target.node))
            continue;
        const u32 place = placeOf[channel.target.node];
        wem::AnimChannel clone = channel;
        clone.id = nextId++;
        clone.target.node = edit.first + place;
        if (mirror)
            MirrorInitValue(clone, mirrors[place]);
        clones.emplace(channel.id, ClonedChannel{clone.id, place, channel});
        edit.channels.push_back(clone);
    }
    for (const wem::AnimChannel& clone : edit.channels)
        table.add(clone);

    for (usize c = 0; c < document.clips.size(); ++c) {
        wem::Clip& clip = document.clips[c];
        if (clip.model != model)
            continue;
        for (usize k = 0; k < clip.containers.size(); ++k) {
            std::vector<wem::SubTrack>& tracks = clip.containers[k].subTracks;
            const usize count = tracks.size();
            for (usize t = 0; t < count; ++t) {
                const auto found = clones.find(tracks[t].channel);
                if (found == clones.end())
                    continue;
                wem::SubTrack copy = tracks[t];
                copy.channel = found->second.id;
                if (mirror)
                    MirrorTrackValues(copy, found->second.source, mirrors[found->second.copy]);
                tracks.push_back(copy);
                edit.tracks.push_back(CopiedTrack{static_cast<u32>(c), static_cast<u32>(k), std::move(copy)});
            }
        }
        // The node is the where and the key is the when, so a copied event
        // node fires when its source does. The importer names an event after
        // its node, and the copy's keeps that true.
        const usize count = clip.events.size();
        for (usize e = 0; e < count; ++e) {
            const wem::ClipEvent& event = clip.events[e];
            if (!copied(event.node))
                continue;
            wem::ClipEvent copy = event;
            const u32 made = edit.first + placeOf[event.node];
            if (copy.name == tree.nodes[event.node].name)
                copy.name = tree.nodes[made].name;
            copy.node = made;
            clip.events.push_back(copy);
            edit.events.push_back(CopiedEvent{static_cast<u32>(c), std::move(copy)});
        }
    }
}

} // namespace

NodeCopyEdit CopyNodes(NodeTree& tree, const std::vector<u32>& nodes,
                       std::optional<MirrorAxis> mirror, wem::ProfileId profile) {
    NodeCopyEdit edit;
    const std::vector<u32> sources = CopySources(tree, nodes);
    if (sources.empty())
        return edit;

    const u32 first = tree.size();
    // Source -> its copy. Ascending, so a source that precedes another has its
    // copy before the other's: the copies keep whatever order the sources had,
    // "parents precede children" included where the source kept it.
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
        copy.name = CopyName(tree, copy, mirror.has_value(), profile);
        if (mirror) {
            MirrorPayload(copy.payload, *mirror);
            // A tip in the node's frame mirrors as a point does: the copy's
            // turn is the source's conjugated by the same reflection.
            copy.display.tip = MirroredPoint(copy.display.tip, *mirror);
        }
        // The rig record comes along (EDIT_MODE_AUTO_IK_PLAN.md A2): a rider
        // copied with what it rides rides the copy, and a copy mirrored across
        // the figure's left-right plane is the other side.
        const u32 rides = copy.rig.ridesWith;
        if (rides < copyOf.size() && copyOf[rides] != wem::kInvalidNode)
            copy.rig.ridesWith = copyOf[rides];
        if (mirror == MirrorAxis::Y)
            copy.rig.side = wem::MirroredSide(copy.rig.side);
        made.push_back(tree.add(std::move(copy)));
    }

    // The transforms, once every copy exists: a copy under a copy is solved
    // against the parent AS COPIED, which is what puts a mirrored chain under
    // the chest it came off rather than beside it.
    //
    // Parents first, and NOT in index order: an `.mdx` import numbers the bones
    // ahead of the helpers they hang from, so a copy can come before its
    // parent's, and one solved first would be solved against a parent copy
    // still holding its source's unreflected local.
    if (mirror) {
        enum : u8 { kTodo, kBusy, kDone };
        std::vector<u8> state(made.size(), kTodo);
        std::vector<usize> stack;
        for (usize start = 0; start < made.size(); ++start) {
            stack.push_back(start);
            while (!stack.empty()) {
                const usize i = stack.back();
                if (state[i] == kDone) {
                    stack.pop_back();
                    continue;
                }
                const u32 parent = tree.nodes[made[i]].parent;
                const usize up = parent >= first && parent - first < made.size() ? parent - first : made.size();
                // A cycle, which nothing can compose, is cut where it is found.
                if (up < made.size() && state[up] == kTodo && state[i] == kTodo) {
                    state[i] = kBusy;
                    stack.push_back(up);
                    continue;
                }
                stack.pop_back();
                const wem::Transform world = MirroredTransform(tree.worldBind(sources[i]), *mirror);
                const wem::Transform parentBind = EffectiveParentBind(tree, made[i]);
                tree.nodes[made[i]].local = wem::Compose(wem::Inverse(parentBind), world);
                MirrorPoses(tree, made[i], *mirror);
                state[i] = kDone;
            }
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

NodeCopyEdit CopyNodes(wem::Document& document, u32 model, const std::vector<u32>& nodes,
                       std::optional<MirrorAxis> mirror) {
    if (model >= document.models.size())
        return {};
    NodeTree& tree = document.models[model].nodes;
    const std::vector<u32> sources = CopySources(tree, nodes);
    NodeCopyEdit edit = CopyNodes(tree, sources, mirror, document.defaultProfile);
    if (!edit.empty())
        CopyAnimation(document, model, sources, mirror, edit);
    return edit;
}

bool CreatableNodeKind(wem::ProfileId profile, wem::NodeKind kind) {
    if (!wem::CarriesNodeKind(profile, kind))
        return false;
    // StarCraft II and Heroes make the kinds both games share and their own
    // emitters, fields, warps and projectors (EDIT_MODE_SC2_PROFILE_PLAN.md
    // S3.9, S5, S7) and event objects; a hit test is a collision shape the
    // Create tab offers as a tool of its own (`ToolOffered`).
    if (wem::IsStarCraft(profile))
        return kind == wem::NodeKind::Bone || kind == wem::NodeKind::Helper || kind == wem::NodeKind::Attachment ||
               kind == wem::NodeKind::Event || kind == wem::NodeKind::Light || kind == wem::NodeKind::Camera ||
               kind == wem::NodeKind::Sc2ParticleEmitter || kind == wem::NodeKind::Sc2RibbonEmitter ||
               kind == wem::NodeKind::ForceField || kind == wem::NodeKind::VertexWarp ||
               kind == wem::NodeKind::Projector;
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
    state.channelSubs.reserve(source.animChannels.channels.size());
    for (const wem::AnimChannel& channel : source.animChannels.channels) {
        state.channelNodes.push_back(channel.target.node);
        state.channelSubs.push_back(channel.target.sub);
    }
    state.eventNodes.resize(document.clips.size());
    state.blastNodes.resize(document.clips.size());
    for (usize c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        for (const wem::ClipEvent& event : document.clips[c].events)
            state.eventNodes[c].push_back(event.node);
        if (document.clips[c].physics)
            for (const wem::BakeWorldForce& force : document.clips[c].physics->world)
                state.blastNodes[c].push_back(force.centreNode);
    }
    state.stagesKept = true;
    state.stages = source.poseStages;
    state.physics = source.physics;
    state.poses = source.poses;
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
    for (usize c = 0; c < channels.size() && c < state.channelSubs.size(); ++c)
        channels[c].target.sub = state.channelSubs[c];
    for (usize c = 0; c < document.clips.size() && c < state.eventNodes.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        std::vector<wem::ClipEvent>& events = document.clips[c].events;
        for (usize e = 0; e < events.size() && e < state.eventNodes[c].size(); ++e)
            events[e].node = state.eventNodes[c][e];
        if (document.clips[c].physics && c < state.blastNodes.size()) {
            std::vector<wem::BakeWorldForce>& world = document.clips[c].physics->world;
            for (usize f = 0; f < world.size() && f < state.blastNodes[c].size(); ++f)
                world[f].centreNode = state.blastNodes[c][f];
        }
    }
    if (state.stagesKept) {
        target.poseStages = state.stages;
        target.physics = state.physics;
        target.poses = state.poses;
    }
}

/// `ClipEvent::node` and a blast's `centreNode` through @p remap, by hand: WEM
/// takes the clips as one span, and this model's clips are wherever they are in
/// the document's list.
void RemapClipEvents(wem::Document& document, u32 model, const std::vector<u32>& remap) {
    for (wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        for (wem::ClipEvent& event : clip.events)
            if (event.node != wem::kInvalidNode)
                event.node = event.node < remap.size() ? remap[event.node] : wem::kInvalidNode;
        wem::RemapClipWorldNodes(clip, remap);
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
    referencers.stages = &target.poseStages;
    referencers.physics = &target.physics;
    referencers.poses = &target.poses;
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
        referencers.stages = &target.poseStages;
        referencers.physics = &target.physics;
        referencers.poses = &target.poses;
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
        changed |= !SameRest(after.back(), state);
    }
    if (!changed)
        return edit;
    edit.before = std::move(before);
    edit.after = std::move(after);
    edit.drawsNothing = RowsOnly(edit, tree);
    return edit;
}

NodePropsEdit MakePropsEdit(const NodeTree& tree, u32 node, NodeProps before) {
    NodePropsEdit edit;
    if (node >= tree.size())
        return edit;
    NodeProps after = CaptureNodeProps(tree, node);
    if (before.name == after.name && before.flags == after.flags &&
        before.uniformScaleOnly == after.uniformScaleOnly &&
        SamePayload(before.payload, after.payload) && SameSc2Records(before, after))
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

namespace {

void DropCopiedNodes(NodeTree& tree, const NodeCopyEdit& edit) {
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

void AppendCopiedNodes(NodeTree& tree, const NodeCopyEdit& edit) {
    if (edit.nodes.empty() || edit.first != tree.size())
        return;
    for (const Node& node : edit.nodes)
        tree.add(node);
}

/// The same rule for the animation: every list the copy appended to is trimmed
/// back in the reverse of the order it grew, and only where its end is still
/// what the copy put there.
void DropCopiedAnimation(wem::Document& document, const NodeCopyEdit& edit, u32 model) {
    for (auto e = edit.events.rbegin(); e != edit.events.rend(); ++e) {
        if (e->clip >= document.clips.size())
            continue;
        std::vector<wem::ClipEvent>& events = document.clips[e->clip].events;
        if (!events.empty() && events.back().node == e->event.node)
            events.pop_back();
    }
    for (auto t = edit.tracks.rbegin(); t != edit.tracks.rend(); ++t) {
        if (t->clip >= document.clips.size() || t->container >= document.clips[t->clip].containers.size())
            continue;
        std::vector<wem::SubTrack>& tracks = document.clips[t->clip].containers[t->container].subTracks;
        if (!tracks.empty() && tracks.back().channel == t->track.channel)
            tracks.pop_back();
    }
    std::vector<wem::AnimChannel>& channels = document.models[model].animChannels.channels;
    const usize count = edit.channels.size();
    if (count == 0 || channels.size() < count)
        return;
    const bool last = std::equal(edit.channels.begin(), edit.channels.end(), channels.end() - count,
                                 [](const wem::AnimChannel& a, const wem::AnimChannel& b) { return a.id == b.id; });
    if (last)
        channels.resize(channels.size() - count);
}

void AppendCopiedAnimation(wem::Document& document, const NodeCopyEdit& edit, u32 model) {
    for (const wem::AnimChannel& channel : edit.channels)
        document.models[model].animChannels.add(channel);
    for (const CopiedTrack& copied : edit.tracks)
        if (copied.clip < document.clips.size() && copied.container < document.clips[copied.clip].containers.size())
            document.clips[copied.clip].containers[copied.container].subTracks.push_back(copied.track);
    for (const CopiedEvent& copied : edit.events)
        if (copied.clip < document.clips.size())
            document.clips[copied.clip].events.push_back(copied.event);
}

} // namespace

void Undo(NodeTree& tree, const NodeCopyEdit& edit) {
    if (!edit.Animated())
        DropCopiedNodes(tree, edit);
}

void Redo(NodeTree& tree, const NodeCopyEdit& edit) {
    if (!edit.Animated())
        AppendCopiedNodes(tree, edit);
}

namespace {

/// @p edit's followed tracks set to their values before or after.
void PutFollowed(wem::Document& document, const NodeRestEdit& edit, bool after) {
    for (const NodeRestEdit::FollowedTrack& followed : edit.followed) {
        if (followed.clip >= document.clips.size() ||
            followed.container >= document.clips[followed.clip].containers.size())
            continue;
        std::vector<wem::SubTrack>& tracks = document.clips[followed.clip].containers[followed.container].subTracks;
        if (followed.track < tracks.size())
            tracks[followed.track].values = after ? followed.after : followed.before;
    }
}

/// One key element of a transform track moved as its rest moved. A Hermite
/// translation tangent is a derivative, which the step does not reach.
void FollowElement(u8* element, wem::Channel channel, bool value, const Vector3f& step, const Quaternion& turn,
                   const Vector3f& grow) {
    if (channel == wem::Channel::Translation) {
        Vector3f v;
        std::memcpy(&v, element, sizeof(v));
        if (value)
            v = v + step;
        std::memcpy(element, &v, sizeof(v));
    } else if (channel == wem::Channel::Rotation) {
        Quaternion q;
        std::memcpy(&q, element, sizeof(q));
        q = (turn * q).normalized();
        std::memcpy(element, &q, sizeof(q));
    } else if (channel == wem::Channel::Scale) {
        Vector3f v;
        std::memcpy(&v, element, sizeof(v));
        v = Vector3f{v.x * grow.x, v.y * grow.y, v.z * grow.z};
        std::memcpy(element, &v, sizeof(v));
    }
}

} // namespace

void FollowRestChannels(wem::Document& document, u32 model, NodeRestEdit& edit) {
    if (model >= document.models.size() || !edit.followed.empty() ||
        document.models[model].nodes.rig != wem::RigConvention::ExplicitBind)
        return;
    const wem::AnimChannelTable& table = document.models[model].animChannels;
    const auto ratio = [](f32 now, f32 was) { return std::abs(was) > 1e-12f ? now / was : 1.0f; };
    for (usize i = 0; i < edit.before.size() && i < edit.after.size(); ++i) {
        const wem::Transform& was = edit.before[i].local;
        const wem::Transform& now = edit.after[i].local;
        const u32 node = edit.after[i].node;
        const Vector3f step = now.translation - was.translation;
        const Quaternion turn = (now.rotation * was.rotation.inverse()).normalized();
        const Vector3f grow{ratio(now.scale.x, was.scale.x), ratio(now.scale.y, was.scale.y),
                            ratio(now.scale.z, was.scale.z)};
        const bool moved = step.length_squared() > 0.0f || 1.0f - std::abs(turn.w) > 1e-7f ||
                           grow.x != 1.0f || grow.y != 1.0f || grow.z != 1.0f;
        if (!moved)
            continue;
        for (const wem::AnimChannel& channel : table.channels) {
            const wem::TrackTarget& target = channel.target;
            const bool vector = channel.valueType == wem::geom::AttrType::F32x3;
            if (target.kind != wem::TrackTarget::Kind::Node || target.node != node ||
                !((target.channel == wem::Channel::Translation && vector) ||
                  (target.channel == wem::Channel::Scale && vector) ||
                  (target.channel == wem::Channel::Rotation && channel.valueType == wem::geom::AttrType::Quat)))
                continue;
            const usize size = wem::geom::AttrTypeSize(channel.valueType);
            for (u32 c = 0; c < document.clips.size(); ++c) {
                if (document.clips[c].model != model)
                    continue;
                for (u32 k = 0; k < document.clips[c].containers.size(); ++k) {
                    std::vector<wem::SubTrack>& tracks = document.clips[c].containers[k].subTracks;
                    for (u32 t = 0; t < tracks.size(); ++t) {
                        wem::SubTrack& track = tracks[t];
                        if (track.channel != channel.id || !track.wellSized(channel.valueType))
                            continue;
                        NodeRestEdit::FollowedTrack followed{c, k, t, track.values, {}};
                        const u32 per = wem::ValuesPerKey(track.interp);
                        for (usize key = 0; key < track.keyCount(); ++key)
                            for (u32 slot = 0; slot < per; ++slot)
                                FollowElement(track.values.data() + (key * per + slot) * size, target.channel,
                                              slot == 0 || track.interp != wem::Interpolation::Hermite, step, turn,
                                              grow);
                        followed.after = track.values;
                        edit.followed.push_back(std::move(followed));
                    }
                }
            }
        }
    }
}

void Undo(wem::Document& document, const NodeRestEdit& edit, u32 model) {
    if (model < document.models.size())
        Undo(document.models[model].nodes, edit);
    PutFollowed(document, edit, false);
}

void Redo(wem::Document& document, const NodeRestEdit& edit, u32 model) {
    if (model < document.models.size())
        Redo(document.models[model].nodes, edit);
    PutFollowed(document, edit, true);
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
    if (model >= document.models.size())
        return;
    // The animation first, the way it was appended last: nothing then names a
    // node that is no longer there.
    DropCopiedAnimation(document, edit, model);
    DropCopiedNodes(document.models[model].nodes, edit);
}

void Redo(wem::Document& document, const NodeCopyEdit& edit, u32 model) {
    if (model >= document.models.size())
        return;
    AppendCopiedNodes(document.models[model].nodes, edit);
    AppendCopiedAnimation(document, edit, model);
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
