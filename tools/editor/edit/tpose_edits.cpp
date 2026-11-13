#include "edit/tpose_edits.h"

#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

std::optional<wem::OptimizeOptions> OptimizeOptionsOf(const ConversionOptimize& choice, bool import) {
    if (!choice.any())
        return std::nullopt;
    wem::OptimizeOptions options;
    options.mergeMeshes = choice.meshes;
    options.mergeBlended = choice.blended;
    options.reduceNodes = choice.nodes;
    options.mergeMaterials = choice.materials;
    options.reduceKeys = choice.keys;
    // Optimized away, a hand is read along a finger and turns ~126°
    // (EDIT_MODE_REPOSING_PLAN.md §0 row 12).
    if (import && choice.nodes && choice.keepTPose)
        options.keepNodes = wem::TPoseNodes;
    return options;
}

SkinSetupEdit StoreTPose(wem::Model& model, const wem::TPoseResult& result) {
    // Limbs with no turn are a pose that is the bind: stored, not skipped.
    if (result.joints.empty() && result.limbs.empty())
        return {};

    SkinSetupCapture capture;
    // Storing one may add the slot, which resizes every node's lists, so every
    // node is captured along with the list itself — `SaveTestPose`'s rule.
    CaptureSkinPoses(capture, model);
    CaptureSkinAllNodes(capture, model);
    AddReposeSlot(model);

    std::vector<const wem::TPoseJoint*> turn(model.nodes.size(), nullptr);
    for (const wem::TPoseJoint& joint : result.joints)
        if (joint.node < model.nodes.size())
            turn[joint.node] = &joint;
    // Stored as the test pose it is: each turn in its parent's space.
    const std::vector<Quaternion> delta = wem::TPoseDeltaTurns(model.nodes, result);

    for (u32 n = 0; n < model.nodes.size(); ++n) {
        // Yours is kept whole (§3): the solve read it in its parent's space
        // and left it, and the translation it may carry is a move no solve
        // turns. So is a clip frame's joint no rule reached (D§3: onto the
        // stored deltas); one a rule did turn keeps the frame's move.
        const wem::TPoseSource was = ReposeSourceOf(model, n);
        const bool clip = was == wem::TPoseSource::Clips;
        if (was == wem::TPoseSource::You || (clip && (turn[n] == nullptr || turn[n]->source == was)))
            continue;
        // A joint the solve did not reach is the identity here, not a gap.
        const Vector3f moved = clip ? ReposeDeltaOf(model, n).translation : Vector3f{0, 0, 0};
        if (turn[n] == nullptr)
            WriteReposeDelta(model, n, wem::PoseDelta{}, wem::TPoseSource::None);
        else
            WriteReposeDelta(model, n, wem::PoseDelta{delta[n], moved}, turn[n]->source);
    }
    return MakeSkinSetupEdit(model, std::move(capture));
}

SkinSetupEdit SolveAndStoreTPose(wem::Document& document, u32 model, const wem::TPoseRules& rules,
                                 const wem::RigDirections* twin, wem::TPoseResult& solved) {
    solved = {};
    if (model >= document.models.size())
        return {};
    wem::TPoseInputs inputs;
    // A re-solve keeps every joint a person set by hand (§3.1), in the slot
    // however it was found: a pose adopted by name leaves `Model::tPose` unset.
    inputs.keep = ReposeSlotOf(document.models[model]);
    inputs.donor = twin;
    solved = wem::SolveTPose(document, model, rules, inputs);
    // No limb and no turn is a rig with nothing to offer; limbs with no turn
    // are a pose that is the bind, and are stored as one.
    if (solved.joints.empty() && solved.limbs.empty())
        return {};
    return StoreTPose(document.models[model], solved);
}

namespace {

/// The shortest turn from direction @p from onto direction @p to.
Quaternion Arc(const Vector3f& from, const Vector3f& to) {
    const Vector3f a = from.normalized(), b = to.normalized();
    const Vector3f axis = ::whiteout::cross(a, b);
    const f32 sine = axis.length();
    const f32 cosine = std::clamp(a.dot(b), -1.0f, 1.0f);
    if (sine < 1e-7f) {
        if (cosine > 0.0f)
            return Quaternion::identity();
        const Vector3f seed = std::fabs(a.x) < 0.9f ? Vector3f{1, 0, 0} : Vector3f{0, 1, 0};
        return Quaternion::from_axis_angle(::whiteout::cross(a, seed).normalized(), 3.14159265358979323846f);
    }
    return Quaternion::from_axis_angle(axis * (1.0f / sine), std::atan2(sine, cosine));
}

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

/// @p limb laid straight along the line from its Upper to its End: built, not
/// solved, because soft reach eases toward straight and never arrives — on two
/// equal bones it stops a degree short. A foot keeps the rotation it stood in.
void StraightenLimb(wem::Document& document, u32 model, const wem::Limb& limb) {
    wem::Model& owner = document.models[model];
    const NodePose press = PoseRepose(document, model);
    const Vector3f upper = OriginOf(press.frame[limb.upper]);
    const Vector3f line = OriginOf(press.frame[limb.end]) - upper;
    const Vector3f u = OriginOf(press.frame[limb.lower]) - upper;
    if (u.length() < 1e-6f || line.length() < 1e-6f)
        return;
    TurnReposeJoint(owner, limb.upper, press, Arc(u, line));
    // The Lower's bone, wherever the Upper's turn left it, onto the same line.
    const NodePose turned = PoseRepose(document, model);
    const Vector3f v = OriginOf(turned.frame[limb.end]) - OriginOf(turned.frame[limb.lower]);
    if (v.length() < 1e-6f)
        return;
    TurnReposeJoint(owner, limb.lower, turned, Arc(v, line));
    if (owner.nodes.nodes[limb.end].rig.limb != wem::RigLimb::Leg)
        return;
    const NodePose bent = PoseRepose(document, model);
    const Quaternion was = wem::FromMatrix(press.frame[limb.end]).rotation.normalized();
    const Quaternion is = wem::FromMatrix(bent.frame[limb.end]).rotation.normalized();
    TurnReposeJoint(owner, limb.end, bent, (was * is.conjugate()).normalized());
}

/// @p v in the world through @p basis's linear part: how far a node's origin
/// goes for a translation of @p v.
Vector3f ThroughBasis(const Matrix44f& basis, const Vector3f& v) {
    return Vector3f{v.x * basis.data[0][0] + v.y * basis.data[1][0] + v.z * basis.data[2][0],
                    v.x * basis.data[0][1] + v.y * basis.data[1][1] + v.z * basis.data[2][1],
                    v.x * basis.data[0][2] + v.y * basis.data[1][2] + v.z * basis.data[2][2]};
}

} // namespace

std::vector<u32> TPoseLimbJoints(const wem::Model& model, std::span<const u32> nodes) {
    std::vector<u32> joints;
    for (const u32 node : nodes) {
        if (node >= model.nodes.size())
            continue;
        if (const std::optional<wem::Limb> limb = wem::LimbOf(model.nodes, node)) {
            for (const u32 joint : {limb->upper, limb->lower, limb->hock, limb->end})
                if (joint < model.nodes.size() && std::find(joints.begin(), joints.end(), joint) == joints.end())
                    joints.push_back(joint);
        }
    }
    return joints;
}

SkinSetupEdit MirrorTPoseLimbs(wem::Document& document, u32 model, std::span<const u32> nodes) {
    if (model >= document.models.size())
        return {};
    wem::Model& owner = document.models[model];
    const u32 slot = ReposeSlotOf(owner);
    if (slot == wem::kInvalidIndex)
        return {};
    const wem::NodeTree& tree = owner.nodes;
    const std::vector<wem::skinning::BoneMirror> mirror =
        wem::skinning::BuildBoneMirror(tree, wem::skinning::MirrorAxis::Y);
    // Turns are reflected as the rows they are, in the model's space: a delta
    // lives in its parent's space, and the two sides' parents need not mirror.
    // Across the plane the figure stands in (§0 row 11), as the moves are: on a
    // DE rig bound yawed the model's own plane is 26-60 degrees off it.
    wem::TPoseResult rows = StoredTPose(owner);
    const auto rowOf = [&](u32 node) {
        for (const wem::TPoseJoint& joint : rows.joints)
            if (joint.node == node)
                return joint.turn;
        return Quaternion::identity();
    };
    const NodePose before = PoseRepose(document, model);
    const Vector3f across = MirrorNormalOf(document, model).normalized();
    struct Write {
        u32 joint;
        Quaternion turn;
        Vector3f step; ///< The partner's move, reflected, in the world.
    };
    // Every partner read before any is written, so two limbs picked together
    // each take the other's as it was.
    std::vector<Write> writes;
    for (const u32 joint : TPoseLimbJoints(owner, nodes)) {
        const u32 partner = joint < mirror.size() ? mirror[joint].node : wem::kInvalidNode;
        if (partner >= tree.size() || partner == joint)
            continue;
        // A turn's axis is a pseudovector: reflected, it comes back negated.
        const Quaternion q = rowOf(partner);
        const Vector3f axis{q.x, q.y, q.z};
        const Vector3f turned = across * (2.0f * axis.dot(across)) - axis;
        const Vector3f moved =
            ThroughBasis(SolveFrameOf(tree, before, partner).translateBasis, ReposeDeltaOf(owner, partner).translation);
        writes.push_back({joint, Quaternion{turned.x, turned.y, turned.z, q.w},
                          moved - across * (2.0f * moved.dot(across))});
    }
    if (writes.empty())
        return {};

    SkinSetupCapture capture;
    CaptureSkinAllNodes(capture, owner);
    for (const Write& write : writes) {
        std::erase_if(rows.joints, [&](const wem::TPoseJoint& row) { return row.node == write.joint; });
        wem::TPoseJoint row;
        row.node = write.joint;
        row.turn = write.turn;
        row.source = wem::TPoseSource::You;
        rows.joints.push_back(row);
    }
    // Every node's turn from the rows, as a store writes them; each keeps the
    // translation it holds.
    const std::vector<Quaternion> turns = wem::TPoseDeltaTurns(tree, rows);
    for (u32 n = 0; n < tree.size(); ++n) {
        wem::PoseDelta delta = ReposeDeltaOf(owner, n);
        delta.rotation = turns[n];
        WriteReposeDelta(owner, n, delta, ReposeSourceOf(owner, n));
    }
    // Then the moves, into each joint's parent's frame as the turns now stand.
    const NodePose turned = PoseRepose(document, model);
    for (const Write& write : writes) {
        wem::PoseDelta delta = ReposeDeltaOf(owner, write.joint);
        delta.translation = StepInBasis(SolveFrameOf(tree, turned, write.joint), Matrix44f::translation(write.step));
        WriteReposeDelta(owner, write.joint, delta, wem::TPoseSource::You);
    }
    return MakeSkinSetupEdit(owner, std::move(capture));
}

SkinSetupEdit StraightenTPoseLimbs(wem::Document& document, u32 model, std::span<const u32> nodes) {
    if (model >= document.models.size() || ReposeSlotOf(document.models[model]) == wem::kInvalidIndex)
        return {};
    wem::Model& owner = document.models[model];
    std::vector<wem::Limb> limbs;
    for (const u32 node : nodes)
        if (node < owner.nodes.size())
            if (const std::optional<wem::Limb> limb = wem::LimbOf(owner.nodes, node))
                if (std::none_of(limbs.begin(), limbs.end(),
                                 [&](const wem::Limb& one) { return one.end == limb->end; }))
                    limbs.push_back(*limb);
    if (limbs.empty())
        return {};
    std::vector<u32> ends;
    for (const wem::Limb& limb : limbs)
        ends.push_back(limb.end);
    SkinSetupCapture capture;
    CaptureSkinNodes(capture, owner, TPoseLimbJoints(owner, ends));
    // Pressed where the pose stands NOW, each one after the last.
    for (const wem::Limb& limb : limbs)
        StraightenLimb(document, model, limb);
    return MakeSkinSetupEdit(owner, std::move(capture));
}

wem::TPoseResult StoredTPose(const wem::Model& model) {
    return wem::TPoseFromDeltas(model, ReposeSlotOf(model));
}

} // namespace whiteout::flakes::edit
