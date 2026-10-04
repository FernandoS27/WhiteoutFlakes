#include "edit/pose_sheet.h"

#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/euler.h"

#include <cstring>

namespace whiteout::flakes::edit {

namespace {

constexpr u32 kStep = 1000;

std::vector<u8> RotationBytes(const Quaternion& q) {
    std::vector<u8> out(sizeof(Quaternion));
    std::memcpy(out.data(), &q, sizeof(Quaternion));
    return out;
}

Vector3f Origin(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

} // namespace

PoseSheet StagePoseSheet(wem::Document& document, u32 model) {
    PoseSheet sheet;
    sheet.tiles.push_back({"rest", 0});
    if (model >= document.models.size())
        return sheet;
    const wem::NodeTree& tree = document.models[model].nodes;
    // Each pose: which limb role it bends, and the turn (degrees, Euler XYZ in
    // the parent's frame) for the left side; the right is its mirror in Y.
    struct Bend {
        const char* label;
        wem::RigLimb limb;
        wem::RigRole role;
        Vector3f left;
    };
    static constexpr Bend kBends[] = {
        {"arms raised 60", wem::RigLimb::Arm, wem::RigRole::Upper, {60.0f, 0.0f, 0.0f}},
        {"elbows bent 90", wem::RigLimb::Arm, wem::RigRole::Lower, {0.0f, -90.0f, 0.0f}},
        {"hips forward 60", wem::RigLimb::Leg, wem::RigRole::Upper, {0.0f, -60.0f, 0.0f}},
        {"knees bent 90", wem::RigLimb::Leg, wem::RigRole::Lower, {0.0f, 90.0f, 0.0f}},
    };
    struct Keyed {
        u32 node;
        u32 pose;
        Quaternion turn;
    };
    std::vector<Keyed> keyed;
    for (u32 b = 0; b < std::size(kBends); ++b) {
        bool any = false;
        for (u32 n = 0; n < tree.size(); ++n) {
            const wem::Node& node = tree.nodes[n];
            if (node.removed || node.rig.limb != kBends[b].limb || node.rig.role != kBends[b].role)
                continue;
            const Vector3f e = kBends[b].left;
            // The mirror in Y keeps the turn about Y and flips the others.
            const Vector3f turn = node.rig.side == wem::RigSide::Right ? Vector3f{-e.x, e.y, -e.z} : e;
            keyed.push_back({n, b + 1, QuaternionFromEulerDeg(turn)});
            any = true;
        }
        if (any)
            sheet.tiles.push_back({kBends[b].label, (b + 1) * kStep});
    }
    if (keyed.empty())
        return sheet;
    NewClip spec;
    spec.name = "Agent Pose Sheet";
    spec.looping = false;
    spec.duration = static_cast<f32>((std::size(kBends) + 1) * kStep) / 1000.0f;
    const ClipAddEdit added = AddClip(document, model, spec);
    if (added.empty())
        return sheet;
    sheet.clip = static_cast<u32>(document.clips.size() - 1);
    sheet.name = spec.name;
    PoseTime rest;
    rest.clip = sheet.clip;
    const NodePose before = PoseNodes(document, model, rest, {}, /*constrain=*/false);
    // Every bent joint keyed at every pose's time: its bend at its own, rest at
    // the others, so each tile shows one bend alone.
    for (const Keyed& k : keyed)
        for (u32 pose = 0; pose <= std::size(kBends); ++pose) {
            const Quaternion value = pose == k.pose ? k.turn : Quaternion{0, 0, 0, 1};
            WriteKey(document, model, sheet.clip, k.node, kTrsRotation, pose * kStep, RotationBytes(value),
                     RotationBytes(before.r[k.node]));
        }
    return sheet;
}

std::vector<RigSegment> RigSegments(const wem::Document& document, u32 model, u32 clip, u32 ms,
                                      std::vector<Vector3f>& joints) {
    std::vector<RigSegment> out;
    joints.clear();
    if (model >= document.models.size())
        return out;
    const wem::NodeTree& tree = document.models[model].nodes;
    PoseTime when;
    when.clip = clip;
    when.ms = ms;
    const NodePose pose = PoseNodes(document, model, when);
    for (u32 n = 0; n < tree.size() && n < pose.frame.size(); ++n) {
        const wem::Node& node = tree.nodes[n];
        if (node.removed || node.kind != wem::NodeKind::Bone)
            continue;
        joints.push_back(Origin(pose.frame[n]));
        u32 up = node.parent;
        while (up != wem::kInvalidNode && up < tree.size() && tree.nodes[up].kind != wem::NodeKind::Bone)
            up = tree.nodes[up].parent;
        if (up != wem::kInvalidNode && up < pose.frame.size())
            out.push_back({Origin(pose.frame[up]), Origin(pose.frame[n])});
    }
    return out;
}

} // namespace whiteout::flakes::edit
