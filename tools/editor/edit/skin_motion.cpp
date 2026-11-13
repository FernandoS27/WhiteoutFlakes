#include "edit/skin_motion.h"

#include "edit/anim_sample.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace whiteout::flakes::edit {

// ---- The bones moved by hand (§11.2) -----------------------------------------

namespace {

/// How far a delta may be from the identity and still count as none. A drag
/// that ends where it started, and a Flex at the middle of its swing, both land
/// here; leaving their entries in would make the pose a test pose for good.
constexpr f32 kIdentityEpsilon = 1e-6f;

} // namespace

bool NodeDelta::Identity() const {
    return std::abs(rotation.x) <= kIdentityEpsilon && std::abs(rotation.y) <= kIdentityEpsilon &&
           std::abs(rotation.z) <= kIdentityEpsilon &&
           std::abs(std::abs(rotation.w) - 1.0f) <= kIdentityEpsilon &&
           std::abs(translation.x) <= kIdentityEpsilon &&
           std::abs(translation.y) <= kIdentityEpsilon && std::abs(translation.z) <= kIdentityEpsilon;
}

const NodeDelta* FindDelta(std::span<const NodeDelta> deltas, u32 node) {
    for (const NodeDelta& delta : deltas)
        if (delta.node == node)
            return &delta;
    return nullptr;
}

void HoldForFlex(std::vector<NodeDelta>& held, std::span<const NodeDelta> deltas, u32 bone) {
    if (FindDelta(held, bone) != nullptr)
        return;
    const NodeDelta* carried = FindDelta(deltas, bone);
    NodeDelta before;
    before.node = bone;
    if (carried != nullptr)
        before = *carried;
    held.push_back(before);
}

void ReleaseFlex(std::vector<NodeDelta>& deltas, std::vector<NodeDelta>& held) {
    // `SetDelta` removes an identity entry, so a bone that carried nothing goes
    // back to carrying nothing.
    for (const NodeDelta& before : held)
        SetDelta(deltas, before);
    held.clear();
}

void SetDelta(std::vector<NodeDelta>& deltas, const NodeDelta& delta) {
    const auto at = std::find_if(deltas.begin(), deltas.end(),
                                 [&](const NodeDelta& held) { return held.node == delta.node; });
    if (delta.Identity()) {
        if (at != deltas.end())
            deltas.erase(at);
        return;
    }
    if (at != deltas.end())
        *at = delta;
    else
        deltas.push_back(delta);
}

void ForgetOverrides(std::vector<NodeOverride>& overrides, std::span<const i32> nodes) {
    if (nodes.empty() || overrides.empty())
        return;
    overrides.erase(std::remove_if(overrides.begin(), overrides.end(),
                                   [&](const NodeOverride& one) {
                                       return std::find(nodes.begin(), nodes.end(), one.node) !=
                                              nodes.end();
                                   }),
                    overrides.end());
}

// ---- Flex (§11.3) --------------------------------------------------------------

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

/// The 3x3 linear part of @p m, as a 4x4 with no translation.
Matrix44f Linear3(const Matrix44f& m) {
    Matrix44f out = Matrix44f::identity();
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            out.data[r][c] = m.data[r][c];
    return out;
}

/// @p v, given in the MODEL's space, as the parent's space sees it. A delta is
/// in the parent's space (§11.2), and the Along and Across axes are not.
Vector3f ToParentSpace(const wem::NodeTree& tree, const NodePose& pose, u32 bone,
                       const Vector3f& v) {
    const u32 parent = bone < tree.size() ? tree.nodes[bone].parent : wem::kInvalidNode;
    if (parent >= tree.size() || parent >= pose.frame.size())
        return v;
    const Vector3f turned =
        ::whiteout::transform_point(v, Matrix44f::inverse(Linear3(pose.frame[parent])));
    return turned.length_squared() > 1e-12f ? turned.normalized() : v;
}

/// Any unit vector perpendicular to @p a.
Vector3f AnyPerpendicular(const Vector3f& a) {
    const Vector3f other = std::abs(a.x) < 0.9f ? Vector3f{1, 0, 0} : Vector3f{0, 1, 0};
    const Vector3f out = ::whiteout::cross(a, other);
    return out.length_squared() > 1e-12f ? out.normalized() : Vector3f{0, 0, 1};
}

} // namespace

Vector3f BoneSegment(const wem::NodeTree& tree, u32 bone) {
    if (bone >= tree.size())
        return {0, 0, 0};
    // Where a node stands at rest: its pivot, or an explicit rig's bind frame
    // (EDIT_MODE_SC2_PROFILE_PLAN.md S3.3).
    const auto restOf = [&](u32 n) {
        return tree.rig == wem::RigConvention::PivotRelative ? tree.nodes[n].pivot : tree.worldBind(n).translation;
    };
    // The first child BONE, as §8.2's segments are measured: a helper hanging
    // off an elbow is not what the forearm points along.
    for (u32 child = 0; child < tree.size(); ++child) {
        if (tree.nodes[child].parent != bone || tree.nodes[child].kind != wem::NodeKind::Bone)
            continue;
        const Vector3f gap = restOf(child) - restOf(bone);
        if (gap.length_squared() > 1e-12f)
            return gap.normalized();
    }
    return {0, 0, 0};
}

NodeDelta FlexDelta(const wem::NodeTree& tree, const NodePose& pose, u32 bone,
                    const FlexState& flex, const Vector3f& across) {
    NodeDelta out;
    out.node = bone;
    if (bone >= tree.size())
        return out;

    // Where in the swing. Bend, Twist and Slide swing between the limits, which
    // `A · sin(ωt)` is the symmetric case of; Spin turns a whole revolution and
    // reads neither limit.
    const f32 sine = std::sin(2.0f * kPi * flex.phase);
    const f32 middle = 0.5f * (flex.low + flex.high);
    const f32 half = 0.5f * (flex.high - flex.low);
    const f32 amount = flex.motion == wem::JointMotion::Spin ? 360.0f * flex.phase
                                                             : middle + half * sine;

    const Vector3f segment = BoneSegment(tree, bone);
    bool inModel = true;
    Vector3f axis{1, 0, 0};
    switch (flex.axis) {
    case FlexAxis::X:
        axis = {1, 0, 0};
        inModel = !flex.parentSpace;
        break;
    case FlexAxis::Y:
        axis = {0, 1, 0};
        inModel = !flex.parentSpace;
        break;
    case FlexAxis::Z:
        axis = {0, 0, 1};
        inModel = !flex.parentSpace;
        break;
    case FlexAxis::Along:
        axis = segment;
        break;
    case FlexAxis::Across:
        // The stress test carries its own; the strip's comes from the view.
        axis = flex.stressAxis.length_squared() > 1e-12f ? flex.stressAxis : across;
        break;
    }
    // Twist is about the bone's own length whatever the axis combo says: that
    // is what the word means (§11.3).
    if (flex.motion == wem::JointMotion::Twist) {
        axis = segment;
        inModel = true;
    }
    if (axis.length_squared() <= 1e-12f)
        return out; // A leaf has no segment, and no twist to give.
    axis = axis.normalized();
    if (inModel)
        axis = ToParentSpace(tree, pose, bone, axis);

    if (flex.motion == wem::JointMotion::Slide) {
        out.translation = axis * amount;
        return out;
    }
    out.rotation = Quaternion::from_axis_angle(axis, amount * kPi / 180.0f);
    return out;
}

namespace {

const wem::Joint* BendJointOf(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return nullptr;
    const std::optional<wem::Joint>& joint = tree.nodes[node].skin.joint;
    return joint.has_value() && joint->motion == wem::JointMotion::Bend ? &*joint : nullptr;
}

/// The joint's axis as its record states it, at bind. A node's frame has turned
/// by nothing at rest, so the model's space and the parent's agree there and
/// one vector serves both — which is why Flex's two spaces coincide at rest.
Vector3f BindAxisOf(const wem::NodeTree& tree, u32 node, const wem::Joint& joint) {
    switch (joint.axis) {
    case wem::JointAxis::X:
        return {1, 0, 0};
    case wem::JointAxis::Y:
        return {0, 1, 0};
    case wem::JointAxis::Z:
        return {0, 0, 1};
    case wem::JointAxis::Along:
        return BoneSegment(tree, node);
    }
    return {0, 0, 0};
}

/// @p node's turn from bind to @p pose: its frame's rotation, the identity at
/// rest. The identity for no node, so a root's parent turns by nothing.
Quaternion MotionOf(const wem::NodeTree& tree, const NodePose& pose, u32 node) {
    if (node >= tree.size() || node >= pose.frame.size())
        return Quaternion::identity();
    return wem::FromMatrix(pose.frame[node]).rotation.normalized();
}

} // namespace

Vector3f JointHingeAxis(const wem::NodeTree& tree, const NodePose& pose, u32 node) {
    const wem::Joint* joint = BendJointOf(tree, node);
    if (joint == nullptr)
        return {0, 0, 0};
    const Vector3f axis = BindAxisOf(tree, node, *joint);
    if (axis.length_squared() <= 1e-12f)
        return {0, 0, 0};
    const Vector3f carried =
        MotionOf(tree, pose, tree.nodes[node].parent).rotate_vector(axis.normalized());
    return carried.normalized();
}

f32 JointBendDeg(const wem::NodeTree& tree, const NodePose& pose, u32 node) {
    const wem::Joint* joint = BendJointOf(tree, node);
    if (joint == nullptr)
        return 0.0f;
    const Vector3f axis = BindAxisOf(tree, node, *joint);
    if (axis.length_squared() <= 1e-12f)
        return 0.0f;
    // The node's turn against its parent's, both from bind: the bend, and
    // whatever else it has, in the bind's terms. Its twist about the axis is
    // the bend alone, and a world turn about the carried hinge adds to it one
    // for one.
    const Vector3f unit = axis.normalized();
    const Quaternion relative =
        MotionOf(tree, pose, tree.nodes[node].parent).inverse() * MotionOf(tree, pose, node);
    f32 along = relative.x * unit.x + relative.y * unit.y + relative.z * unit.z;
    f32 w = relative.w;
    if (w < 0.0f) {
        along = -along;
        w = -w;
    }
    return 2.0f * std::atan2(along, w) * 180.0f / kPi;
}

FlexState FlexOfJoint(const wem::Joint& joint) {
    FlexState flex;
    flex.motion = joint.motion;
    flex.axis = static_cast<FlexAxis>(joint.axis);
    flex.parentSpace = joint.parentSpace;
    flex.low = joint.low;
    flex.high = joint.high;
    return flex;
}

bool JointOfFlex(const FlexState& flex, wem::Joint& joint) {
    // Across depends on the view, so there is no joint that means it (§9.3).
    if (flex.axis == FlexAxis::Across)
        return false;
    joint.motion = flex.motion;
    joint.axis = static_cast<wem::JointAxis>(flex.axis);
    joint.parentSpace = flex.parentSpace;
    joint.low = flex.low;
    joint.high = flex.high;
    return true;
}

std::vector<FlexState> StressStages(const wem::NodeTree& tree, u32 bone,
                                    const wem::NodeSkinSetup& setup) {
    // A bone that says how it moves moves that way and no other: a turret is
    // spun, never bent, and a hull that tears when the turret is bent sideways
    // is not a fault (§9.3).
    if (setup.joint.has_value())
        return {FlexOfJoint(*setup.joint)};

    std::vector<FlexState> stages;
    const Vector3f segment = BoneSegment(tree, bone);
    // Any other bone bends ±60° about the two axes ACROSS it, then twists ±45°.
    // A leaf has no segment, so its two axes are two of the model's.
    const Vector3f first =
        segment.length_squared() > 1e-12f ? AnyPerpendicular(segment) : Vector3f{1, 0, 0};
    const Vector3f second = segment.length_squared() > 1e-12f
                                ? ::whiteout::cross(segment, first).normalized()
                                : Vector3f{0, 1, 0};
    for (const Vector3f& axis : {first, second}) {
        FlexState bend;
        bend.motion = wem::JointMotion::Bend;
        bend.axis = FlexAxis::Across;
        bend.low = -60.0f;
        bend.high = 60.0f;
        // Across is the caller's axis, and here the caller is this function:
        // the stage carries its axis in `stressAxis` rather than asking the
        // view for one, so a stress run reads the same from every camera.
        bend.stressAxis = axis;
        stages.push_back(bend);
    }
    if (segment.length_squared() > 1e-12f) {
        FlexState twist;
        twist.motion = wem::JointMotion::Twist;
        twist.axis = FlexAxis::Along;
        twist.low = -45.0f;
        twist.high = 45.0f;
        stages.push_back(twist);
    }
    return stages;
}

} // namespace whiteout::flakes::edit
