#include <algorithm>
#include "io/mdx_animation.h"
#include "io/mdx_eval_math.h"
#include "renderer/animation/anim_math.h"
#include "whiteout/flakes/types.h"

using namespace whiteout;
using namespace whiteout::mdx;

namespace whiteout::flakes::io {

template <typename ScalarFn>
static Vector3f ApplyV3(ScalarFn fn, const Vector3f& a, const Vector3f& ota, const Vector3f& itb,
                        const Vector3f& b, f32 t) {
    return {fn(a.x, ota.x, itb.x, b.x, t), fn(a.y, ota.y, itb.y, b.y, t),
            fn(a.z, ota.z, itb.z, b.z, t)};
}

template <typename ScalarFn>
static Vector4f ApplyV4(ScalarFn fn, const Vector4f& a, const Vector4f& ota, const Vector4f& itb,
                        const Vector4f& b, f32 t) {
    return {fn(a.x, ota.x, itb.x, b.x, t), fn(a.y, ota.y, itb.y, b.y, t),
            fn(a.z, ota.z, itb.z, b.z, t), fn(a.w, ota.w, itb.w, b.w, t)};
}

template <typename T, typename LerpFn, typename CurveFn>
static T EvaluateTrackImpl(const Track<T>& track, i32 timeMs, i32 seqStart, i32 seqEnd,
                           const T& defaultVal, LerpFn lerp, CurveFn curve,
                           bool forceNoInterp = false) {
    if (!track.isUsed || track.keyCount == 0)
        return defaultVal;

    const InterpolationType interp = track.interpolationType;
    const bool useCurve =
        (interp == InterpolationType::Hermite || interp == InterpolationType::Bezier);

    const u32* timestamps = track.timestamps.data();
    const i32 count = (i32)track.timestamps.size();

    auto& mut = const_cast<Track<T>&>(track);
    if (useCurve) {
        auto keys = mut.tangentKeys();
        auto br = FindBracket(timestamps, count, timeMs, seqStart, seqEnd);
        if (br.lo < 0)
            return defaultVal;
        if (br.lo == br.hi || forceNoInterp)
            return keys[br.lo].value;
        return curve(keys[br.lo].value, keys[br.lo].outTan, keys[br.hi].inTan, keys[br.hi].value,
                     br.t, interp);
    }
    // Linear / None: keys() returns span<T> directly (no Key wrapper anymore).
    auto keys = mut.keys();
    auto br = FindBracket(timestamps, count, timeMs, seqStart, seqEnd);
    if (br.lo < 0)
        return defaultVal;
    if (br.lo == br.hi || forceNoInterp || interp == InterpolationType::None)
        return keys[br.lo];
    return lerp(keys[br.lo], keys[br.hi], br.t);
}

TrackTime GlobalSequenceTime(u32 globalSequenceId, const std::vector<u32>& globalSequences, i32 timeMs,
                             i32 seqStart, i32 seqEnd, i32 globalTimeMs, bool holdEnd) {
    if (globalSequenceId == Track<f32>::kNoGlobalSequence || globalSequenceId >= globalSequences.size())
        return {timeMs, seqStart, seqEnd};
    const u32 duration = globalSequences[globalSequenceId];
    if (duration == 0)
        return {0, 0, 0x3FFFFFFF};
    const i32 loopTime = globalTimeMs >= 0 ? globalTimeMs : timeMs;
    i32 time = (i32)std::fmod((f32)loopTime, (f32)duration);
    if (holdEnd && loopTime > 0 && time == 0)
        time = (i32)duration;
    return {time, 0, (i32)duration};
}

f32 EvaluateTrackF32(const Track<f32>& track, i32 timeMs, i32 seqStart, i32 seqEnd, f32 defaultVal,
                     bool forceNoInterp) {
    return EvaluateTrackImpl<f32>(
        track, timeMs, seqStart, seqEnd, defaultVal,
        [](f32 a, f32 b, f32 t) { return a + (b - a) * t; },
        [](f32 a, f32 ota, f32 itb, f32 b, f32 t, InterpolationType it) {
            return it == InterpolationType::Hermite ? HermiteInterp(a, ota, itb, b, t)
                                                    : BezierInterp(a, ota, itb, b, t);
        },
        forceNoInterp);
}

Vector3f EvaluateTrackVec3(const Track<Vector3f>& track, i32 timeMs, i32 seqStart, i32 seqEnd,
                           Vector3f defaultVal) {
    return EvaluateTrackImpl<Vector3f>(
        track, timeMs, seqStart, seqEnd, defaultVal,
        [](const Vector3f& a, const Vector3f& b, f32 t) { return Vector3f::lerp(a, b, t); },
        [](const Vector3f& a, const Vector3f& ota, const Vector3f& itb, const Vector3f& b, f32 t,
           InterpolationType it) {
            return it == InterpolationType::Hermite ? ApplyV3(HermiteInterp, a, ota, itb, b, t)
                                                    : ApplyV3(BezierInterp, a, ota, itb, b, t);
        });
}

Vector4f EvaluateTrackVec4(const Track<Vector4f>& track, i32 timeMs, i32 seqStart, i32 seqEnd,
                           Vector4f defaultVal) {
    return EvaluateTrackImpl<Vector4f>(
        track, timeMs, seqStart, seqEnd, defaultVal,
        [](const Vector4f& a, const Vector4f& b, f32 t) { return Vector4f::lerp(a, b, t); },
        [](const Vector4f& a, const Vector4f& ota, const Vector4f& itb, const Vector4f& b, f32 t,
           InterpolationType it) {
            return it == InterpolationType::Hermite ? ApplyV4(HermiteInterp, a, ota, itb, b, t)
                                                    : ApplyV4(BezierInterp, a, ota, itb, b, t);
        });
}

Quaternion EvaluateTrackQuat(const Track<Quaternion>& track, i32 timeMs, i32 seqStart, i32 seqEnd,
                             Quaternion defaultVal) {
    return EvaluateTrackImpl<Quaternion>(
        track, timeMs, seqStart, seqEnd, defaultVal,
        [](const Quaternion& a, const Quaternion& b, f32 t) { return Wc3Slerp(a, b, t); },
        [](const Quaternion& a, const Quaternion& ota, const Quaternion& itb, const Quaternion& b,
           f32 t, InterpolationType) { return Wc3Squad(a, ota, itb, b, t); });
}

u32 EvaluateTrackU32(const Track<u32>& track, i32 timeMs, i32 seqStart, i32 seqEnd,
                     u32 defaultVal) {
    if (!track.isUsed || track.keyCount == 0)
        return defaultVal;
    auto keys = const_cast<Track<u32>&>(track).keys();
    // An integer is held from its "from" key whatever the controller says:
    // `InterpolateRetained<unsigned int>` writes the frame for a stepped track
    // and hands the others to empty functions. The "from" key is the float
    // tracks' (`FindBracket`), so before the window's first key it is the LAST
    // key, held until the first (EDIT_MODE_CURVE_EDITOR_DESIGN.md §8).
    const KeyBracket br = FindBracket(track.timestamps.data(), (i32)track.timestamps.size(), timeMs,
                                      seqStart, seqEnd);
    if (br.lo < 0 || br.lo >= (i32)keys.size())
        return defaultVal;
    return keys[br.lo];
}

Matrix44f BindPose3x4ToMatrix44f(const std::array<f32, 12>& bp) {
    Matrix44f m{};
    m.data[0] = {bp[0], bp[1], bp[2], 0.0f};
    m.data[1] = {bp[3], bp[4], bp[5], 0.0f};
    m.data[2] = {bp[6], bp[7], bp[8], 0.0f};
    m.data[3] = {bp[9], bp[10], bp[11], 1.0f};
    return m;
}

Matrix44f Vec3QuatScaleToMatrix44f(const Vector3f& t, const Quaternion& r, const Vector3f& s,
                                   const Vector3f& pivot) {
    return renderer::animation::ComposePivotSRT(t, r, s, pivot);
}

void MdxHierarchy::Build(const whiteout::mdx::Model& model) {
    nodes_.clear();
    objectIdToIdx_.clear();
    boneCount_ = (i32)model.bones.size();

    std::vector<u32> parentIds;

    auto addNode = [&](const Node& node, HierarchyNode::Source src, i32 srcIdx) {
        HierarchyNode hn;
        hn.objectId = (i32)node.objectId;
        hn.flags = (u32)node.flags;
        hn.translation = &node.translationTracks;
        hn.rotation = &node.rotationTracks;
        hn.scaling = &node.scalingTracks;
        hn.source = src;
        hn.sourceIndex = srcIdx;
        // The file's id, which may be anything, -1 too.
        if (node.objectId < model.pivotPoints.size())
            hn.pivot = model.pivotPoints[node.objectId];
        nodes_.push_back(hn);
        parentIds.push_back(node.parentId);
    };

    auto addAll = [&](const auto& arr, HierarchyNode::Source src) {
        for (usize i = 0; i < arr.size(); i++)
            addNode(arr[i].node, src, (i32)i);
    };

    addAll(model.bones, HierarchyNode::Source::Bone);
    addAll(model.helpers, HierarchyNode::Source::Helper);
    addAll(model.particleEmitters, HierarchyNode::Source::ParticleEmitter);
    addAll(model.particleEmitters2, HierarchyNode::Source::ParticleEmitter2);
    addAll(model.ribbonEmitters, HierarchyNode::Source::RibbonEmitter);
    addAll(model.collisionShapes, HierarchyNode::Source::CollisionShape);
    addAll(model.attachments, HierarchyNode::Source::Attachment);
    // CornEmitter (CornFx) nodes need their own palette slot for the
    // node-anim sweep — without this, MdxModelAdapter's nodeOf(ce.node)
    // returns -1 and CornEffectsEmitter::SetModelToWorld receives identity,
    // dumping every emitter at the model origin instead of following its
    // parented bone's animated transform.
    addAll(model.cornEmitters, HierarchyNode::Source::CornEmitter);
    addAll(model.lights, HierarchyNode::Source::Light);

    addAll(model.eventObjects, HierarchyNode::Source::EventObject);

    // The first node to take an id keeps it.
    for (i32 i = 0; i < (i32)nodes_.size(); i++)
        objectIdToIdx_.try_emplace(nodes_[i].objectId, i);

    for (usize i = 0; i < nodes_.size(); i++) {
        if (parentIds[i] == Node::NO_PARENT)
            continue;
        auto it = objectIdToIdx_.find((i32)parentIds[i]);
        if (it != objectIdToIdx_.end())
            nodes_[i].parentIdx = it->second;
    }

    std::vector<i32> sorted;
    std::vector<bool> placed(nodes_.size(), false);
    sorted.reserve(nodes_.size());
    const auto place = [&](i32 i) {
        sorted.push_back(i);
        placed[i] = true;
    };
    for (i32 i = 0; i < (i32)nodes_.size(); i++)
        if (nodes_[i].parentIdx < 0)
            place(i);

    usize head = 0;
    const auto placeChildren = [&] {
        for (; head < sorted.size(); head++) {
            const i32 cur = sorted[head];
            for (i32 i = 0; i < (i32)nodes_.size(); i++)
                if (nodes_[i].parentIdx == cur)
                    place(i);
        }
    };
    placeChildren();
    // What no root reaches hangs from a loop of parents. The loop is cut at its
    // first node in the file, which stands as a root, so every walk up ends.
    for (i32 i = 0; i < (i32)nodes_.size(); i++) {
        if (placed[i])
            continue;
        nodes_[i].parentIdx = -1;
        place(i);
        placeChildren();
    }

    std::vector<i32> newIdx(nodes_.size());
    for (i32 i = 0; i < (i32)sorted.size(); i++)
        newIdx[sorted[i]] = i;

    std::vector<HierarchyNode> sortedNodes(nodes_.size());
    for (i32 i = 0; i < (i32)sorted.size(); i++) {
        sortedNodes[i] = nodes_[sorted[i]];
        if (sortedNodes[i].parentIdx >= 0)
            sortedNodes[i].parentIdx = newIdx[sortedNodes[i].parentIdx];
    }
    nodes_ = std::move(sortedNodes);
    for (auto& [id, index] : objectIdToIdx_)
        index = newIdx[index];

    boneIdxToNodeIdx_.assign(boneCount_, -1);
    for (i32 i = 0; i < (i32)nodes_.size(); i++) {
        const auto& n = nodes_[i];
        if (n.source == HierarchyNode::Source::Bone && n.sourceIndex >= 0 &&
            n.sourceIndex < boneCount_) {
            boneIdxToNodeIdx_[n.sourceIndex] = i;
        }
    }
}

namespace {

constexpr f32 kBbThreshold = 0.001f;

constexpr u32 kBillboardAny = (u32)Node::NodeFlag::Billboarded |
                              (u32)Node::NodeFlag::BillboardedLockX |
                              (u32)Node::NodeFlag::BillboardedLockY |
                              (u32)Node::NodeFlag::BillboardedLockZ |
                              (u32)Node::NodeFlag::CameraAnchored;

// Apply MDX billboarding to a node's *stack* matrix (rows 0..2 = the node's
// axes, row 3 = its pivot world position). Because we do it here — inside the
// hierarchy traversal, writing the result back into stackM — every CHILD
// inherits it (a billboarded helper rotates its whole subtree). `parentPivWorld`
// is the (already-billboarded) parent's pivot, used by the camera-anchored mode.
//
// Transcribed from the 3.0 client (`TransformObjectView` 0x1403A1A70). Every
// mode strips the frame's rotation down to its row lengths (`MatrixRemove(4)`)
// and installs a basis built from the camera's look direction `d` (toward the
// eye), the same for every node of the model:
//   * free (`RotateViewBillboarded`): X = d, Y = up x X levelled, Z = X x Y —
//     the camera's own frame, so the node never rolls with the view or with
//     its parent. Its own rotation then turns inside that frame.
//   * locked (`RotateView{X,Y,Z}AxisBillboarded`): the node's current X or Y,
//     or world up for Z, survives, and `d` picks the facing around it. The
//     node's own rotation reaches the result only through that axis.
Matrix44f BillboardStack(const Matrix44f& M, u32 flags, const MdxBillboardCamera& camera,
                         const Vector3f& parentPivWorld, const Quaternion& localR) {
    using NF = Node::NodeFlag;
    const bool full = (flags & (u32)NF::Billboarded) != 0;
    const bool lockX = (flags & (u32)NF::BillboardedLockX) != 0;
    const bool lockY = (flags & (u32)NF::BillboardedLockY) != 0;
    const bool lockZ = (flags & (u32)NF::BillboardedLockZ) != 0;
    const bool anchored = (flags & (u32)NF::CameraAnchored) != 0;
    const Vector3f& camPos = camera.eye;

    auto rowVec = [](const Matrix44f& m, i32 r) {
        return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]};
    };
    const f32 sX = rowVec(M, 0).length();
    const f32 sY = rowVec(M, 1).length();
    const f32 sZ = rowVec(M, 2).length();

    Vector3f pivWorld = {M.data[3][0], M.data[3][1], M.data[3][2]};
    if (anchored) {
        // Slide the pivot along the parent→camera ray, keeping its rest distance
        // from the parent — the node tracks the camera but stays attached.
        Vector3f toCamDir = camPos - parentPivWorld;
        const f32 camLen = toCamDir.length();
        if (camLen > kBbThreshold) {
            toCamDir = toCamDir.normalized();
            const f32 restDist = (pivWorld - parentPivWorld).length();
            pivWorld = parentPivWorld +
                       Vector3f{toCamDir.x * restDist, toCamDir.y * restDist, toCamDir.z * restDist};
        }
    }

    if (camera.forward.length() <= kBbThreshold) {
        Matrix44f out = M;
        out.data[3][0] = pivWorld.x;
        out.data[3][1] = pivWorld.y;
        out.data[3][2] = pivWorld.z;
        return out;
    }

    // Named for what the old point-at-eye construction called it: the axis a
    // billboard turns toward the viewer, which is against the look.
    const Vector3f toCam = camera.forward.normalized() * -1.0f;
    const Vector3f worldUp = camera.up;

    Matrix44f bb = {};
    bb.data[3][3] = 1.0f;
    bool haveRot = false;

    if (full) {
        const Vector3f xp = toCam;
        Vector3f yp = whiteout::cross(worldUp, xp);
        // Looking straight along up: the client nudges the look off the axis,
        // which lands Y on +Y.
        yp = (yp.length() < kBbThreshold) ? Vector3f{0, 1, 0} : yp.normalized();
        const Vector3f zp = whiteout::cross(xp, yp);
        bb.data[0][0] = xp.x; bb.data[0][1] = xp.y; bb.data[0][2] = xp.z;
        bb.data[1][0] = yp.x; bb.data[1][1] = yp.y; bb.data[1][2] = yp.z;
        bb.data[2][0] = zp.x; bb.data[2][1] = zp.y; bb.data[2][2] = zp.z;
        // `RotateView` after the basis: the node's own rotation, in its frame.
        if (localR.x != 0.0f || localR.y != 0.0f || localR.z != 0.0f || localR.w != 1.0f)
            bb = Matrix44f::rotation(localR).transpose() * bb;
        haveRot = true;
    } else if (lockX) {
        Vector3f xp = rowVec(M, 0);
        xp = (xp.length() < kBbThreshold) ? Vector3f{1, 0, 0} : xp.normalized();
        Vector3f zp = whiteout::cross(toCam, xp);
        zp = (zp.length() < kBbThreshold) ? Vector3f{0, 0, 1} : zp.normalized();
        const Vector3f yp = whiteout::cross(xp, zp);
        bb.data[0][0] = xp.x; bb.data[0][1] = xp.y; bb.data[0][2] = xp.z;
        bb.data[1][0] = yp.x; bb.data[1][1] = yp.y; bb.data[1][2] = yp.z;
        bb.data[2][0] = zp.x; bb.data[2][1] = zp.y; bb.data[2][2] = zp.z;
        haveRot = true;
    } else if (lockY) {
        Vector3f yp = rowVec(M, 1);
        yp = (yp.length() < kBbThreshold) ? Vector3f{0, 1, 0} : yp.normalized();
        Vector3f zp = whiteout::cross(toCam, yp);
        zp = (zp.length() < kBbThreshold) ? Vector3f{0, 0, 1} : zp.normalized();
        const Vector3f xp = whiteout::cross(yp, zp);
        bb.data[0][0] = xp.x; bb.data[0][1] = xp.y; bb.data[0][2] = xp.z;
        bb.data[1][0] = yp.x; bb.data[1][1] = yp.y; bb.data[1][2] = yp.z;
        bb.data[2][0] = zp.x; bb.data[2][1] = zp.y; bb.data[2][2] = zp.z;
        haveRot = true;
    } else if (lockZ) {
        const Vector3f zp = worldUp;
        Vector3f yp = whiteout::cross(zp, toCam);
        yp = (yp.length() < kBbThreshold) ? Vector3f{0, 1, 0} : yp.normalized();
        const Vector3f xp = whiteout::cross(yp, zp);
        bb.data[0][0] = xp.x; bb.data[0][1] = xp.y; bb.data[0][2] = xp.z;
        bb.data[1][0] = yp.x; bb.data[1][1] = yp.y; bb.data[1][2] = yp.z;
        bb.data[2][0] = zp.x; bb.data[2][1] = zp.y; bb.data[2][2] = zp.z;
        haveRot = true;
    }

    Matrix44f out = M;
    if (haveRot) {
        out.data[0][0] = bb.data[0][0] * sX; out.data[0][1] = bb.data[0][1] * sX; out.data[0][2] = bb.data[0][2] * sX;
        out.data[1][0] = bb.data[1][0] * sY; out.data[1][1] = bb.data[1][1] * sY; out.data[1][2] = bb.data[1][2] * sY;
        out.data[2][0] = bb.data[2][0] * sZ; out.data[2][1] = bb.data[2][1] * sZ; out.data[2][2] = bb.data[2][2] * sZ;
    } else if (anchored) {
        // Camera-anchored with no billboard rotation: position-track only,
        // rotation stripped to a plain scale.
        out = {};
        out.data[0][0] = sX;
        out.data[1][1] = sY;
        out.data[2][2] = sZ;
    } else {
        return M;
    }
    out.data[3][0] = pivWorld.x;
    out.data[3][1] = pivWorld.y;
    out.data[3][2] = pivWorld.z;
    out.data[3][3] = 1.0f;
    return out;
}

} // namespace

Matrix44f MdxBillboardNodeMatrix(const Matrix44f& stack, u32 flags,
                                 const MdxBillboardCamera& camera, const Vector3f& parentPivot,
                                 const Quaternion& localRotation) {
    return BillboardStack(stack, flags, camera, parentPivot, localRotation);
}

void MdxHierarchy::Evaluate(i32 timeMs, i32 seqStart, i32 seqEnd,
                            const std::vector<u32>& globalSequences,
                            std::vector<Matrix44f>& boneWorldMatrices,
                            std::vector<Matrix44f>& allNodeMatrices,
                            const MdxBillboardCamera* camera,
                            i32 globalTimeMs, bool bindPose,
                            std::span<const ::whiteout::flakes::NodeOverride> overrides,
                            std::span<const MdxBlendClip> transition, bool holdGlobalEnd) const {
    i32 nc = (i32)nodes_.size();
    allNodeMatrices.resize(nc);

    // A host's replacement per node, the last one given winning.
    std::vector<const ::whiteout::flakes::NodeOverride*> replaced;
    for (const auto& o : overrides) {
        if (!o.replace || o.node < 0 || o.node >= nc)
            continue;
        if (replaced.empty())
            replaced.assign(nc, nullptr);
        replaced[o.node] = &o;
    }

    static const Vector3f defaultT = {0, 0, 0};
    static const Quaternion defaultR = {0, 0, 0, 1};
    static const Vector3f defaultS = {1, 1, 1};

    std::vector<Matrix44f> stackM(nc, Matrix44f::identity());

    auto effTime = [&](const auto* track) -> TrackTime {
        if (!track || !track->isUsed)
            return {timeMs, seqStart, seqEnd};
        return GlobalSequenceTime(track->globalSequenceId, globalSequences, timeMs, seqStart, seqEnd,
                                  globalTimeMs, holdGlobalEnd);
    };

    // At the rest pose a node contributes nothing: the pivot chain IS the bind
    // for this rig, so every track answers with its default (see the header).
    auto evalVec3 = [&](const Track<Vector3f>* tr, const Vector3f& def) {
        if (!tr || bindPose)
            return def;
        auto e = effTime(tr);
        return EvaluateTrackVec3(*tr, e.time, e.start, e.end, def);
    };
    auto evalQuat = [&](const Track<Quaternion>* tr, const Quaternion& def) {
        if (!tr || bindPose)
            return def;
        auto e = effTime(tr);
        return EvaluateTrackQuat(*tr, e.time, e.start, e.end, def);
    };

    // The older clips of a switch in flight sample by the primary's rules. A
    // global-sequence track reads the live clock in every one of them, where
    // the client's frozen pose holds the value it had: a looping part runs on
    // through the blend instead of easing from where it stopped.
    // A clip fully blended in hides every older one: the fold starts from the
    // newest such, and a settled primary folds nothing.
    usize base = transition.empty() ? 0 : transition.size() - 1;
    for (usize k = 0; k < transition.size(); ++k) {
        if (transition[k].weight >= 1.0f) {
            base = k;
            break;
        }
    }
    const bool blending = base > 0 && !bindPose;
    auto clipTime = [&](const auto* track, const MdxBlendClip& c) -> TrackTime {
        if (!track->isUsed)
            return {c.timeMs, c.seqStart, c.seqEnd};
        return GlobalSequenceTime(track->globalSequenceId, globalSequences, c.timeMs, c.seqStart,
                                  c.seqEnd, globalTimeMs, holdGlobalEnd);
    };
    auto clipVec3 = [&](const MdxBlendClip& c, const Track<Vector3f>* tr, const Vector3f& def) {
        if (!tr)
            return def;
        const TrackTime e = clipTime(tr, c);
        return EvaluateTrackVec3(*tr, e.time, e.start, e.end, def);
    };
    auto clipQuat = [&](const MdxBlendClip& c, const Track<Quaternion>* tr, const Quaternion& def) {
        if (!tr)
            return def;
        const TrackTime e = clipTime(tr, c);
        return EvaluateTrackQuat(*tr, e.time, e.start, e.end, def);
    };
    // `Blend(C3Vector)`'s arithmetic, term order included.
    auto blendVec3 = [](const Vector3f& from, const Vector3f& to, f32 t) {
        return Vector3f{(1.0f - t) * from.x + t * to.x, (1.0f - t) * from.y + t * to.y,
                        (1.0f - t) * from.z + t * to.z};
    };
    auto keyed = [](const auto* track) { return track && track->isUsed; };

    for (i32 i = 0; i < nc; i++) {
        const auto& n = nodes_[i];
        if (!replaced.empty() && replaced[i]) {
            stackM[i] = FrameFromSkin(replaced[i]->m, n.pivot);
            allNodeMatrices[i] = replaced[i]->m;
            continue;
        }

        Vector3f localT = evalVec3(n.translation, defaultT);
        Quaternion localR = evalQuat(n.rotation, defaultR);
        Vector3f localS = evalVec3(n.scaling, defaultS);
        if (blending && (keyed(n.translation) || keyed(n.rotation) || keyed(n.scaling))) {
            const MdxBlendClip& oldest = transition[base];
            Vector3f t = clipVec3(oldest, n.translation, defaultT);
            Quaternion r = clipQuat(oldest, n.rotation, defaultR);
            Vector3f s = clipVec3(oldest, n.scaling, defaultS);
            for (usize k = base; k-- > 0;) {
                const MdxBlendClip& c = transition[k];
                const f32 w = std::clamp(c.weight, 0.0f, 1.0f);
                // The newest clip is the primary, already sampled above.
                t = blendVec3(t, k == 0 ? localT : clipVec3(c, n.translation, defaultT), w);
                r = Wc3Slerp(r, k == 0 ? localR : clipQuat(c, n.rotation, defaultR), w);
                s = blendVec3(s, k == 0 ? localS : clipVec3(c, n.scaling, defaultS), w);
            }
            localT = t;
            localR = r;
            localS = s;
        }

        const Vector3f& currPivot = n.pivot;
        Vector3f parentPivot = {0, 0, 0};
        Matrix44f parentFrame = Matrix44f::identity();
        if (n.parentIdx >= 0 && n.parentIdx < nc) {
            parentFrame = stackM[n.parentIdx];
            parentPivot = nodes_[n.parentIdx].pivot;
        }
        // The composition is shared with the editor's host sampler
        // (io/mdx_eval_math.h), so the two agree about every flag.
        Matrix44f M =
            ComposeNode(parentFrame, parentPivot, currPivot, localT, localR, localS, n.flags).frame;

        // Billboard the node's frame here (not as a later per-bone pass) so the
        // result lands in stackM and every descendant inherits it — billboarding
        // is part of the world transform, and a billboarded helper must turn its
        // whole subtree. M's translation already holds the node's pivot world.
        if (camera && (n.flags & kBillboardAny)) {
            Vector3f parentPivWorld = {0, 0, 0};
            if (n.parentIdx >= 0 && n.parentIdx < nc) {
                const Matrix44f& pM = stackM[n.parentIdx];
                parentPivWorld = {pM.data[3][0], pM.data[3][1], pM.data[3][2]};
            }
            M = BillboardStack(M, n.flags, *camera, parentPivWorld, localR);
        }

        stackM[i] = M;
        allNodeMatrices[i] = SkinFromFrame(M, currPivot);
    }

    boneWorldMatrices.resize(boneCount_);
    for (i32 i = 0; i < nc; i++) {
        if (nodes_[i].source == HierarchyNode::Source::Bone && nodes_[i].sourceIndex < boneCount_) {
            boneWorldMatrices[nodes_[i].sourceIndex] = allNodeMatrices[i];
        }
    }
}

i32 MdxHierarchy::ObjectIdToNodeIndex(i32 objectId) const {
    auto it = objectIdToIdx_.find(objectId);
    return it != objectIdToIdx_.end() ? it->second : -1;
}

i32 MdxHierarchy::BoneIndexToNodeIndex(i32 boneIdx) const {
    if (boneIdx < 0 || boneIdx >= (i32)boneIdxToNodeIdx_.size())
        return -1;
    return boneIdxToNodeIdx_[boneIdx];
}

} // namespace whiteout::flakes::io
