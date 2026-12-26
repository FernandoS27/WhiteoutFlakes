#include "face/model_frames.h"

#include <whiteout/models/mdx/mdx.h>
#if WDX_ENABLE_M3
#include <whiteout/models/m3/m3.h>
#endif

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace whiteout::flakes::face {

BindModel Warcraft3Frames(const mdx::Model& model) {
    std::vector<const mdx::Node*> nodes;
    const auto add = [&](const auto& records) {
        for (const auto& record : records)
            nodes.push_back(&record.node);
    };
    add(model.bones);
    add(model.helpers);
    add(model.attachments);
    add(model.lights);
    add(model.particleEmitters);
    add(model.particleEmitters2);
    add(model.ribbonEmitters);
    add(model.cornEmitters);
    add(model.eventObjects);
    add(model.collisionShapes);
    std::sort(nodes.begin(), nodes.end(), [](const mdx::Node* a, const mdx::Node* b) { return a->objectId < b->objectId; });
    std::set<u32> ids;
    for (const mdx::Node* node : nodes)
        ids.insert(node->objectId);
    std::set<u32> bones;
    for (const mdx::Bone& bone : model.bones)
        bones.insert(bone.node.objectId);
    std::map<u32, u32> indexOf;
    BindModel out;
    // Parents first: a node waits for its parent, where the file has it.
    std::vector<bool> placed(nodes.size(), false);
    for (bool progressed = true; progressed;) {
        progressed = false;
        for (usize i = 0; i < nodes.size(); ++i) {
            const mdx::Node& node = *nodes[i];
            const bool rooted = !ids.contains(node.parentId);
            if (placed[i] || (!rooted && !indexOf.contains(node.parentId)))
                continue;
            BindNode bind;
            bind.name = node.name;
            bind.parent = rooted ? kNoNode : indexOf.at(node.parentId);
            bind.id = node.objectId;
            bind.nameable = bones.contains(node.objectId);
            if (node.objectId < model.bindPoses.size()) {
                std::copy(model.bindPoses[node.objectId].begin(), model.bindPoses[node.objectId].end(),
                          bind.bind.begin());
            } else if (node.objectId < model.pivotPoints.size()) {
                const Vector3f& pivot = model.pivotPoints[node.objectId];
                bind.bind[9] = pivot.x;
                bind.bind[10] = pivot.y;
                bind.bind[11] = pivot.z;
            }
            indexOf[node.objectId] = static_cast<u32>(out.nodes.size());
            out.nodes.push_back(std::move(bind));
            placed[i] = progressed = true;
        }
    }
    return out;
}

#if WDX_ENABLE_M3

namespace {

/// Below this a bind's 3x3 is taken as not inverting.
constexpr f32 kSingular = 1e-12f;

/// Row-vector composition: @p local, then @p parent.
BindFrame Compose(const BindFrame& local, const BindFrame& parent) {
    BindFrame out{};
    for (usize r = 0; r < 4; ++r)
        for (usize c = 0; c < 3; ++c)
            out[r * 3 + c] = local[r * 3] * parent[c] + local[r * 3 + 1] * parent[3 + c] +
                             local[r * 3 + 2] * parent[6 + c] + (r == 3 ? parent[9 + c] : 0.0f);
    return out;
}

/// A local transform as a frame: each row its scaled axis's image, then its place.
BindFrame FrameOf(const BoneLocal& local) {
    const Quaternion& q = local.rotation;
    const Vector3f& s = local.scale;
    const Vector3f& t = local.position;
    const f32 xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const f32 xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const f32 wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    return {s.x * (1 - 2 * (yy + zz)), s.x * 2 * (xy + wz),       s.x * 2 * (xz - wy),
            s.y * 2 * (xy - wz),       s.y * (1 - 2 * (xx + zz)), s.y * 2 * (yz + wx),
            s.z * 2 * (xz + wy),       s.z * 2 * (yz - wx),       s.z * (1 - 2 * (xx + yy)),
            t.x,                       t.y,                       t.z};
}

/// The frame whose inverse is @p reference, an `IREF` entry; nothing when it
/// has none.
std::optional<BindFrame> FrameOf(const Matrix44f& reference) {
    const auto& m = reference.data;
    const f32 det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                    m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                    m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (!std::isfinite(det) || std::fabs(det) < kSingular)
        return std::nullopt;
    const Matrix44f bind = Matrix44f::inverse(reference);
    BindFrame frame{};
    for (usize r = 0; r < 4; ++r)
        for (usize c = 0; c < 3; ++c)
            frame[r * 3 + c] = bind.data[r][c];
    return frame;
}

} // namespace

BindModel StarCraft2Frames(const m3::Model& model) {
    BindModel out;
    constexpr u16 kRoot = 0xFFFF;
    const usize count = model.bones.size();
    std::vector<u32> indexOf(count, kNoNode);
    // Parents first, whatever order the file keeps.
    for (bool progressed = true; progressed;) {
        progressed = false;
        for (usize i = 0; i < count; ++i) {
            const m3::Bone& bone = model.bones[i];
            const bool rooted = bone.parentIndex == kRoot || bone.parentIndex >= count;
            if (indexOf[i] != kNoNode || (!rooted && indexOf[bone.parentIndex] == kNoNode))
                continue;
            BindNode node;
            node.name = bone.name.substr(0, bone.name.find('\0'));
            node.parent = rooted ? kNoNode : indexOf[bone.parentIndex];
            node.unkeyed = BoneLocal{bone.position.initValue, bone.rotation.initValue, bone.scale.initValue};
            std::optional<BindFrame> bind;
            if (i < model.initialReference.size())
                bind = FrameOf(model.initialReference[i].matrix);
            // No bind of its own: where its values stand it under its parent.
            node.bind = bind     ? *bind
                        : rooted ? FrameOf(*node.unkeyed)
                                 : Compose(FrameOf(*node.unkeyed), out.nodes[node.parent].bind);
            node.id = static_cast<i64>(i);
            indexOf[i] = static_cast<u32>(out.nodes.size());
            out.nodes.push_back(std::move(node));
            progressed = true;
        }
    }
    return out;
}

#endif // WDX_ENABLE_M3

} // namespace whiteout::flakes::face
