#include "edit/node_edits.h"

#include <algorithm>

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

    const std::vector<u32> affected = NodesTouchedBy(tree, nodes);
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

    for (usize i = 0; i < nodes.size(); ++i) {
        if (nodes[i] >= tree.size())
            continue;
        tree.nodes[nodes[i]].local = locals[i];
    }

    for (Moved& m : moved) {
        m.worldNew = wem::ToMatrix(tree.worldBind(m.node));
        m.localNew = wem::ToMatrix(tree.nodes[m.node].local);
        m.edited = std::find(nodes.begin(), nodes.end(), m.node) != nodes.end();
    }
    for (const Moved& m : moved)
        RewritePoses(tree, m);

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

} // namespace whiteout::flakes::edit
