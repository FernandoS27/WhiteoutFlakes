#include <algorithm>
#include "io/mdx_animation.h"
#include "renderer/animation/anim_math.h"
#include "whiteout/flakes/types.h"

using namespace whiteout;
using namespace whiteout::mdx;

namespace whiteout::flakes::io {

namespace {

Quaternion Wc3Slerp(const Quaternion& a, const Quaternion& b, f32 t) {
    f32 d = a.dot(b);
    d = std::clamp(d, -1.0f, 1.0f);

    Quaternion end = b;
    if (d < 0.0f) {
        d = -d;
        end.x = -end.x;
        end.y = -end.y;
        end.z = -end.z;
        end.w = -end.w;
    }

    const f32 DOT_THRESHOLD = 0.9f;
    if (d > DOT_THRESHOLD) {

        Quaternion result = Quaternion(a.x + t * (end.x - a.x), a.y + t * (end.y - a.y),
                                       a.z + t * (end.z - a.z), a.w + t * (end.w - a.w));
        return result.normalized();
    }

    f32 theta_0 = std::acos(d);
    f32 theta = theta_0 * t;

    f32 sin_theta = std::sin(theta);
    f32 sin_theta_0 = std::sin(theta_0);

    if (sin_theta_0 < 1e-6f)
        return a;

    f32 s0 = std::sin(theta_0 - theta) / sin_theta_0;
    f32 s1 = sin_theta / sin_theta_0;

    return Quaternion(a.x * s0 + end.x * s1, a.y * s0 + end.y * s1, a.z * s0 + end.z * s1,
                      a.w * s0 + end.w * s1);
}

Quaternion Wc3Squad(const Quaternion& start, const Quaternion& outtan, const Quaternion& inttan,
                    const Quaternion& end, f32 t) {
    Quaternion slerp1 = Wc3Slerp(start, end, t);
    Quaternion slerp2 = Wc3Slerp(outtan, inttan, t);
    return Wc3Slerp(slerp1, slerp2, 2 * t * (1 - t));
}

} // namespace

struct KeyBracket {
    i32 lo = -1;
    i32 hi = -1;
    f32 t = 0.0f;
};

// Timestamps are stored in a parallel `track.timestamps` vector since the
// WhiteoutLib MDX rework split them off the keyframe payload — this helper
// brackets timeMs against that timestamp array and returns the same lo/hi/t
// triple we used to compute from key.frame inline.
static KeyBracket FindBracket(const u32* timestamps, i32 count, i32 timeMs, i32 seqStart,
                              i32 seqEnd) {
    KeyBracket b;
    if (count == 0)
        return b;

    {
        i32 lo = 0, hi = count;
        while (lo < hi) {
            i32 m = (lo + hi) >> 1;
            if ((i32)timestamps[m] < seqStart)
                lo = m + 1;
            else
                hi = m;
        }
        b.lo = lo;
    }
    i32 rangeLo = b.lo;
    if (rangeLo >= count || (i32)timestamps[rangeLo] > seqEnd) {
        b.lo = -1;
        return b;
    }

    {
        i32 lo = rangeLo, hi = count;
        while (lo < hi) {
            i32 m = (lo + hi) >> 1;
            if ((i32)timestamps[m] <= seqEnd)
                lo = m + 1;
            else
                hi = m;
        }
        b.hi = lo - 1;
    }
    i32 rangeHi = b.hi;

    if (rangeLo == rangeHi) {
        b.lo = b.hi = rangeLo;
        return b;
    }

    i32 firstFrame = (i32)timestamps[rangeLo];
    i32 lastFrame = (i32)timestamps[rangeHi];

    if (timeMs < firstFrame || timeMs >= lastFrame) {
        i32 loopLen = seqEnd - seqStart;
        i32 segLen = (firstFrame - lastFrame) + loopLen;
        b.lo = rangeHi;
        b.hi = rangeLo;
        if (segLen <= 0)
            return b;
        i32 pos =
            (timeMs >= lastFrame) ? timeMs - lastFrame : (timeMs - seqStart) + (seqEnd - lastFrame);
        b.t = std::clamp((f32)pos / (f32)segLen, 0.0f, 1.0f);
        return b;
    }

    {
        i32 lo = rangeLo, hi = rangeHi;
        while (lo < hi) {
            i32 m = (lo + hi + 1) >> 1;
            if ((i32)timestamps[m] <= timeMs)
                lo = m;
            else
                hi = m - 1;
        }
        b.lo = lo;
        b.hi = lo + 1;
        i32 denom = (i32)timestamps[b.hi] - (i32)timestamps[b.lo];
        b.t = denom > 0 ? (f32)(timeMs - (i32)timestamps[b.lo]) / (f32)denom : 0.0f;
    }
    return b;
}

static f32 HermiteInterp(f32 a, f32 outTanA, f32 inTanB, f32 b, f32 t) {
    f32 t2 = t * t, t3 = t2 * t;
    f32 h1 = 2 * t3 - 3 * t2 + 1;
    f32 h2 = -2 * t3 + 3 * t2;
    f32 h3 = t3 - 2 * t2 + t;
    f32 h4 = t3 - t2;
    return h1 * a + h2 * b + h3 * outTanA + h4 * inTanB;
}

static f32 BezierInterp(f32 a, f32 outTanA, f32 inTanB, f32 b, f32 t) {
    f32 it = 1.0f - t;
    return it * it * it * a + 3 * it * it * t * outTanA + 3 * it * t * t * inTanB + t * t * t * b;
}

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
    const u32* timestamps = track.timestamps.data();
    i32 count = (i32)track.timestamps.size();
    if (count == 0)
        return defaultVal;

    i32 rangeLo = -1, rangeHi = -1;
    for (i32 i = 0; i < count; i++) {
        i32 f = (i32)timestamps[i];
        if (f > seqEnd)
            break;
        if (f >= seqStart) {
            if (rangeLo < 0)
                rangeLo = i;
            rangeHi = i;
        }
    }
    if (rangeLo < 0)
        return defaultVal;

    u32 val = keys[rangeLo];
    for (i32 i = rangeLo; i <= rangeHi; i++) {
        if ((i32)timestamps[i] <= timeMs)
            val = keys[i];
        else
            break;
    }
    return val;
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
        if (hn.objectId < (i32)model.pivotPoints.size())
            hn.pivot = model.pivotPoints[hn.objectId];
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

    for (i32 i = 0; i < (i32)nodes_.size(); i++)
        objectIdToIdx_[nodes_[i].objectId] = i;

    for (usize i = 0; i < nodes_.size(); i++) {
        if (parentIds[i] == Node::NO_PARENT)
            continue;
        auto it = objectIdToIdx_.find((i32)parentIds[i]);
        if (it != objectIdToIdx_.end())
            nodes_[i].parentIdx = it->second;
    }

    std::vector<i32> sorted;
    sorted.reserve(nodes_.size());
    for (i32 i = 0; i < (i32)nodes_.size(); i++)
        if (nodes_[i].parentIdx < 0)
            sorted.push_back(i);

    for (i32 head = 0; head < (i32)sorted.size(); head++) {
        i32 cur = sorted[head];
        for (i32 i = 0; i < (i32)nodes_.size(); i++)
            if (nodes_[i].parentIdx == cur)
                sorted.push_back(i);
    }

    if (sorted.size() == nodes_.size()) {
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

        objectIdToIdx_.clear();
        for (i32 i = 0; i < (i32)nodes_.size(); i++)
            objectIdToIdx_[nodes_[i].objectId] = i;
    }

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
// axes, row 3 = its pivot world position). Mirrors WC3: billboarding rotates
// the node's frame to face the camera, and because we do it here — inside the
// hierarchy traversal, writing the result back into stackM — every CHILD
// inherits it (a billboarded helper rotates its whole subtree). `parentPivWorld`
// is the (already-billboarded) parent's pivot, used by the camera-anchored mode.
Matrix44f BillboardStack(const Matrix44f& M, u32 flags, const Vector3f& camPos,
                         const Vector3f& parentPivWorld) {
    using NF = Node::NodeFlag;
    const bool full = (flags & (u32)NF::Billboarded) != 0;
    const bool lockX = (flags & (u32)NF::BillboardedLockX) != 0;
    const bool lockY = (flags & (u32)NF::BillboardedLockY) != 0;
    const bool lockZ = (flags & (u32)NF::BillboardedLockZ) != 0;
    const bool anchored = (flags & (u32)NF::CameraAnchored) != 0;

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

    const Vector3f toCamera = camPos - pivWorld;
    const f32 dist = toCamera.length();
    if (dist <= kBbThreshold) {
        Matrix44f out = M;
        out.data[3][0] = pivWorld.x;
        out.data[3][1] = pivWorld.y;
        out.data[3][2] = pivWorld.z;
        return out;
    }

    const Vector3f toCam = toCamera.normalized();
    const Vector3f worldUp = {0, 0, 1};

    Matrix44f bb = {};
    bb.data[3][3] = 1.0f;
    bool haveRot = false;

    if (full) {
        // Local X faces the camera; in-plane roll from the node's animated Y so
        // a spinning billboard keeps its spin instead of freezing.
        Vector3f xp = toCam;
        Vector3f upRef = rowVec(M, 1);
        if (upRef.length() < kBbThreshold)
            upRef = worldUp;
        else
            upRef = upRef.normalized();
        Vector3f zp = whiteout::cross(xp, upRef);
        if (zp.length() < kBbThreshold) {
            zp = whiteout::cross(xp, worldUp);
            if (zp.length() < kBbThreshold)
                zp = {0, 0, 1};
        }
        zp = zp.normalized();
        const Vector3f yp = whiteout::cross(zp, xp);
        bb.data[0][0] = xp.x; bb.data[0][1] = xp.y; bb.data[0][2] = xp.z;
        bb.data[1][0] = yp.x; bb.data[1][1] = yp.y; bb.data[1][2] = yp.z;
        bb.data[2][0] = zp.x; bb.data[2][1] = zp.y; bb.data[2][2] = zp.z;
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

Matrix44f MdxBillboardNodeMatrix(const Matrix44f& stack, u32 flags, const Vector3f& camPos,
                                 const Vector3f& parentPivot) {
    return BillboardStack(stack, flags, camPos, parentPivot);
}

void MdxHierarchy::Evaluate(i32 timeMs, i32 seqStart, i32 seqEnd,
                            const std::vector<u32>& globalSequences,
                            std::vector<Matrix44f>& boneWorldMatrices,
                            std::vector<Matrix44f>& allNodeMatrices, const Vector3f* cameraPos,
                            i32 globalTimeMs, bool bindPose) const {
    i32 nc = (i32)nodes_.size();
    allNodeMatrices.resize(nc);

    static const Vector3f defaultT = {0, 0, 0};
    static const Quaternion defaultR = {0, 0, 0, 1};
    static const Vector3f defaultS = {1, 1, 1};

    std::vector<Matrix44f> stackM(nc, Matrix44f::identity());

    struct EffTime {
        i32 time;
        i32 start;
        i32 end;
    };
    auto effTime = [&](const auto* track) -> EffTime {
        EffTime e{timeMs, seqStart, seqEnd};
        if (!track || !track->isUsed)
            return e;
        if (track->globalSequenceId == Track<f32>::kNoGlobalSequence)
            return e;
        u32 gsId = track->globalSequenceId;
        if (gsId >= (u32)globalSequences.size())
            return e;
        u32 duration = globalSequences[gsId];
        if (duration == 0) {
            e.start = 0;
            e.end = 0x3FFFFFFF;
            e.time = 0;
            return e;
        }
        i32 gsTime = (globalTimeMs >= 0) ? globalTimeMs : timeMs;
        e.start = 0;
        e.end = (i32)duration;
        e.time = (i32)std::fmod((f32)gsTime, (f32)duration);
        return e;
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

    for (i32 i = 0; i < nc; i++) {
        const auto& n = nodes_[i];

        const Vector3f localT = evalVec3(n.translation, defaultT);
        const Quaternion localR = evalQuat(n.rotation, defaultR);
        const Vector3f localS = evalVec3(n.scaling, defaultS);

        const u32 flags = n.flags;
        using NF = Node::NodeFlag;
        const bool rmT = flags & (u32)NF::DontInheritTranslation;
        const bool rmR = flags & (u32)NF::DontInheritRotation;
        const bool rmS = flags & (u32)NF::DontInheritScaling;

        const Vector3f& currPivot = n.pivot;
        Vector3f parentPivot = {0, 0, 0};
        Matrix44f M = Matrix44f::identity();
        if (n.parentIdx >= 0 && n.parentIdx < nc) {
            M = stackM[n.parentIdx];
            parentPivot = nodes_[n.parentIdx].pivot;
        }

        auto applyTranslate = [&](f32 tx, f32 ty, f32 tz) {
            M.data[3][0] += tx * M.data[0][0] + ty * M.data[1][0] + tz * M.data[2][0];
            M.data[3][1] += tx * M.data[0][1] + ty * M.data[1][1] + tz * M.data[2][1];
            M.data[3][2] += tx * M.data[0][2] + ty * M.data[1][2] + tz * M.data[2][2];
        };

        auto stripTranslation = [&]() {
            M.data[3][0] = 0;
            M.data[3][1] = 0;
            M.data[3][2] = 0;
        };
        auto stripRotationKeepScale = [&]() {
            for (i32 r = 0; r < 3; ++r) {
                f32 mx = M.data[r][0], my = M.data[r][1], mz = M.data[r][2];
                f32 mag = std::sqrt(mx * mx + my * my + mz * mz);
                M.data[r][0] = 0;
                M.data[r][1] = 0;
                M.data[r][2] = 0;
                M.data[r][r] = mag;
            }
        };
        auto stripScaleKeepRotation = [&]() {
            for (i32 r = 0; r < 3; ++r) {
                f32 mx = M.data[r][0], my = M.data[r][1], mz = M.data[r][2];
                f32 mag = std::sqrt(mx * mx + my * my + mz * mz);
                if (mag > 1e-8f) {
                    f32 inv = 1.0f / mag;
                    M.data[r][0] = mx * inv;
                    M.data[r][1] = my * inv;
                    M.data[r][2] = mz * inv;
                }
            }
        };
        auto stripRotationAndScale = [&]() {
            for (i32 r = 0; r < 3; ++r) {
                M.data[r][0] = 0;
                M.data[r][1] = 0;
                M.data[r][2] = 0;
                M.data[r][r] = 1.0f;
            }
        };

        Vector3f tTrans = localT;
        if (rmT) {
            stripTranslation();
            if (rmR && rmS)
                stripRotationAndScale();
            else if (rmR)
                stripRotationKeepScale();
            else if (rmS)
                stripScaleKeepRotation();
            tTrans.x += parentPivot.x;
            tTrans.y += parentPivot.y;
            tTrans.z += parentPivot.z;
        }
        tTrans.x += currPivot.x - parentPivot.x;
        tTrans.y += currPivot.y - parentPivot.y;
        tTrans.z += currPivot.z - parentPivot.z;
        applyTranslate(tTrans.x, tTrans.y, tTrans.z);

        if (rmR && !rmT && !rmS) {
            stripRotationKeepScale();
        }
        if (localR.x != 0.0f || localR.y != 0.0f || localR.z != 0.0f || localR.w != 1.0f) {

            M = Matrix44f::rotation(localR).transpose() * M;
        }

        if (rmS && !rmT) {
            if (rmR)
                stripRotationAndScale();
            else
                stripScaleKeepRotation();
        }
        if (localS.x != 1.0f || localS.y != 1.0f || localS.z != 1.0f) {
            for (i32 c = 0; c < 4; ++c)
                M.data[0][c] *= localS.x;
            for (i32 c = 0; c < 4; ++c)
                M.data[1][c] *= localS.y;
            for (i32 c = 0; c < 4; ++c)
                M.data[2][c] *= localS.z;
        }

        // Billboard the node's frame here (not as a later per-bone pass) so the
        // result lands in stackM and every descendant inherits it — billboarding
        // is part of the world transform, and a billboarded helper must turn its
        // whole subtree. M's translation already holds the node's pivot world.
        if (cameraPos && (n.flags & kBillboardAny)) {
            Vector3f parentPivWorld = {0, 0, 0};
            if (n.parentIdx >= 0 && n.parentIdx < nc) {
                const Matrix44f& pM = stackM[n.parentIdx];
                parentPivWorld = {pM.data[3][0], pM.data[3][1], pM.data[3][2]};
            }
            M = BillboardStack(M, n.flags, *cameraPos, parentPivWorld);
        }

        stackM[i] = M;

        Matrix44f worldM = M;
        worldM.data[3][0] -= currPivot.x * worldM.data[0][0] + currPivot.y * worldM.data[1][0] +
                             currPivot.z * worldM.data[2][0];
        worldM.data[3][1] -= currPivot.x * worldM.data[0][1] + currPivot.y * worldM.data[1][1] +
                             currPivot.z * worldM.data[2][1];
        worldM.data[3][2] -= currPivot.x * worldM.data[0][2] + currPivot.y * worldM.data[1][2] +
                             currPivot.z * worldM.data[2][2];

        allNodeMatrices[i] = worldM;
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
