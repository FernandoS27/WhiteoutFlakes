#include "edit/anim_chain.h"

#include "edit/ik_solve.h"
#include "edit/node_limbs.h"

#include <cstring>

namespace whiteout::flakes::edit {

namespace {

/// @p q about @p origin, as the gizmo hands a delta over: world space, row
/// vectors.
Matrix44f TurnAboutPoint(const Quaternion& q, const Vector3f& origin) {
    const Matrix44f column = Matrix44f::rotation(q);
    Matrix44f linear = Matrix44f::identity();
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            linear.data[r][c] = column.data[c][r];
    return Matrix44f::translation(-origin) * linear * Matrix44f::translation(origin);
}

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

/// @p node's rotation keyed at @p when to where @p delta turns it, measured
/// from @p pose — and "before" is what it showed there, for §5.3's key at 0.
void KeyTurn(wem::Document& document, u32 model, u32 clip, u32 node, const PoseTime& when,
             const NodePose& pose, const Matrix44f& delta) {
    const NodeSolveFrame at = SolveFrameOf(document.models[model].nodes, pose, node);
    const std::vector<u8> value = SolveKey(at, KeyTool::Rotate, delta, Vector3f{1, 1, 1});
    std::vector<u8> before(sizeof(Quaternion));
    std::memcpy(before.data(), &at.r, sizeof(Quaternion));
    WriteKey(document, model, clip, node, kTrsRotation, when.ms, value, before);
}

} // namespace

std::optional<ChainNodes> ChainOf(const wem::NodeTree& tree, u32 tip) {
    if (tip >= tree.size())
        return std::nullopt;
    const u32 mid = tree.nodes[tip].parent;
    if (mid >= tree.size() || BranchesAway(tree, mid, tip))
        return std::nullopt;
    const u32 root = tree.nodes[mid].parent;
    if (root < tree.size() && !BranchesAway(tree, root, mid))
        return ChainNodes{root, mid};
    return ChainNodes{wem::kInvalidNode, mid};
}

bool DragChain(wem::Document& document, u32 model, const KeyDrag& drag, const ChainNodes& chain,
               u32 tip, const PoseTime& when, const Vector3f& target) {
    ResetKeyDrag(document, model, drag);
    if (model >= document.models.size())
        return false;
    const u32 count = document.models[model].nodes.size();
    if (chain.mid >= count || tip >= count || (chain.TwoBone() && chain.root >= count))
        return false;
    const NodePose pressed = PoseNodes(document, model, when);
    if (!chain.TwoBone()) {
        const Vector3f pivot = OriginOf(pressed.frame[chain.mid]);
        const OneBoneSolve aim = SolveOneBone(pivot, OriginOf(pressed.frame[tip]), target);
        if (!aim.ok)
            return false;
        KeyTurn(document, model, drag.clip, chain.mid, when, pressed, TurnAboutPoint(aim.delta, pivot));
        return true;
    }
    const TwoBoneSolve solve =
        SolveTwoBone(OriginOf(pressed.frame[chain.root]), OriginOf(pressed.frame[chain.mid]),
                     OriginOf(pressed.frame[tip]), target);
    if (!solve.ok)
        return false;
    KeyTurn(document, model, drag.clip, chain.root, when, pressed,
            TurnAboutPoint(solve.rootDelta, OriginOf(pressed.frame[chain.root])));
    // Re-posed after the root's key, so the mid turns about where it now IS:
    // under a parent that does not scale evenly that is not quite where the
    // solve put it, and turning about the solve's point would carry the error.
    const NodePose turned = PoseNodes(document, model, when);
    KeyTurn(document, model, drag.clip, chain.mid, when, turned,
            TurnAboutPoint(solve.midDelta, OriginOf(turned.frame[chain.mid])));
    return true;
}

} // namespace whiteout::flakes::edit
