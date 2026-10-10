#pragma once

#include <cmath>
#include <span>
#include <vector>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/mdx/types.h>
#include <whiteout/vector_types.h>
#include "whiteout/flakes/model_types.h"
#include "whiteout/flakes/pose_request.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::io {

f32 EvaluateTrackF32(const whiteout::mdx::Track<whiteout::f32>& track, i32 timeMs, i32 seqStart,
                     i32 seqEnd, f32 defaultVal, bool forceNoInterp = false);

whiteout::u32 EvaluateTrackU32(const whiteout::mdx::Track<whiteout::u32>& track, i32 timeMs,
                               i32 seqStart, i32 seqEnd, whiteout::u32 defaultVal);

whiteout::Vector3f EvaluateTrackVec3(const whiteout::mdx::Track<whiteout::Vector3f>& track,
                                     i32 timeMs, i32 seqStart, i32 seqEnd,
                                     whiteout::Vector3f defaultVal);

whiteout::Vector4f EvaluateTrackVec4(const whiteout::mdx::Track<whiteout::Vector4f>& track,
                                     i32 timeMs, i32 seqStart, i32 seqEnd,
                                     whiteout::Vector4f defaultVal);

whiteout::Quaternion EvaluateTrackQuat(const whiteout::mdx::Track<whiteout::Quaternion>& track,
                                       i32 timeMs, i32 seqStart, i32 seqEnd,
                                       whiteout::Quaternion defaultVal);

/// A time and the window it is sampled in.
struct TrackTime {
    i32 time = 0;
    i32 start = 0;
    i32 end = 0;
};

/// Where a track on global sequence @p globalSequenceId samples: that loop's
/// time on @p globalTimeMs (or on @p timeMs while it is negative), over the
/// whole loop. A track on none, or on one the model does not list, samples
/// the playing sequence. With @p holdEnd, a loop the clock stands at the end
/// of is sampled at its end and not at the start the wrap gives
/// (`PoseRequest::holdGlobalEnd`).
TrackTime GlobalSequenceTime(whiteout::u32 globalSequenceId,
                             const std::vector<whiteout::u32>& globalSequences, i32 timeMs,
                             i32 seqStart, i32 seqEnd, i32 globalTimeMs, bool holdEnd = false);

struct HierarchyNode {
    i32 objectId = 0;
    i32 parentIdx = -1;
    whiteout::Vector3f pivot = {0, 0, 0};
    u32 flags = 0;

    const whiteout::mdx::Track<whiteout::Vector3f>* translation = nullptr;
    const whiteout::mdx::Track<whiteout::Quaternion>* rotation = nullptr;
    const whiteout::mdx::Track<whiteout::Vector3f>* scaling = nullptr;

    enum class Source {
        Bone,
        Helper,
        ParticleEmitter,
        ParticleEmitter2,
        RibbonEmitter,
        CollisionShape,
        Attachment,
        Light,
        EventObject,
        CornEmitter,
        Other
    };
    Source source = Source::Other;
    i32 sourceIndex = 0;
};

/// The camera a Warcraft III billboard is built from, in the model's space.
///
/// The client reads the camera's LOOK DIRECTION, one per model (`AnimInfo`
/// +104, `normalize(target - eye)`), not the eye: a model's billboards all
/// stay parallel to the screen. Only a camera-anchored node reads the eye.
struct MdxBillboardCamera {
    Vector3f eye = {0, 0, 0};
    /// Unit length.
    Vector3f forward = {1, 0, 0};
    /// World up, unit length: the free billboard's roll reference.
    Vector3f up = {0, 0, 1};
};

/// One clip of a Warcraft III sequence switch in flight: where it samples, and
/// how far it has blended in over the clips older than it.
struct MdxBlendClip {
    i32 timeMs = 0;
    i32 seqStart = 0;
    i32 seqEnd = 0;
    f32 weight = 1.0f;
};

class MdxHierarchy {
public:
    void Build(const whiteout::mdx::Model& model);

    /// @p bindPose evaluates every node at its REST — the pivot chain with no
    /// track sampled at all.
    ///
    /// Not the same as asking for time zero. MDX has no bind-pose branch of its
    /// own: a negative sequence index leaves the window at `[0, 0]`, and plenty
    /// of Warcraft III models key their first sequence at global time 0, so the
    /// tracks answer with that sequence's first frame instead of the rest. For
    /// a `RigConvention::PivotRelative` rig the rest is exactly "no track", and
    /// that is what this says. `M2ModelAdapter` has the same branch by name.
    ///
    /// @p overrides are a host's (pose_request.h). A `replace` override on
    /// node `i` is its model-space matrix: `allNodeMatrices[i]` is it, its frame
    /// is `T(pivot_i) · m`, and its children compose from that frame as from any
    /// other — so its own flags and billboard never come up. A composing
    /// override is not honoured here: no Warcraft III host writes one.
    ///
    /// @p transition is a switch in flight, newest clip first — the one the
    /// time parameters name. Each node's local T/R/S is folded up from the
    /// oldest clip still showing: `(1 - t)·from + t·clip` and a `Wc3Slerp`,
    /// `t` the newer clip's weight (`Blend` in `TransformObjectView`). Only the
    /// node transforms blend, as in the client.
    void Evaluate(i32 timeMs, i32 seqStart, i32 seqEnd,
                  const std::vector<whiteout::u32>& globalSequences,
                  std::vector<Matrix44f>& boneWorldMatrices,
                  std::vector<Matrix44f>& allNodeMatrices,
                  const MdxBillboardCamera* camera = nullptr,
                  i32 globalTimeMs = -1, bool bindPose = false,
                  std::span<const ::whiteout::flakes::NodeOverride> overrides = {},
                  std::span<const MdxBlendClip> transition = {},
                  bool holdGlobalEnd = false) const;

    i32 BoneCount() const {
        return boneCount_;
    }
    i32 NodeCount() const {
        return (i32)nodes_.size();
    }
    const std::vector<HierarchyNode>& Nodes() const {
        return nodes_;
    }

    i32 ObjectIdToNodeIndex(i32 objectId) const;

    i32 BoneIndexToNodeIndex(i32 boneIdx) const;

private:
    std::vector<HierarchyNode> nodes_;
    i32 boneCount_ = 0;
    std::unordered_map<i32, i32> objectIdToIdx_;
    std::vector<i32> boneIdxToNodeIdx_;
};

/// @brief One node's Warcraft III billboard, as the hierarchy walk applies it.
///
/// @p stack is the node's model-space matrix before billboarding (rows 0..2 its
/// axes, row 3 its pivot), @p flags its `mdx::Node::NodeFlag` bits, @p camera
/// the camera in model space, @p parentPivot the parent's already-billboarded
/// pivot (the camera-anchored slide measures from it) and @p localRotation the
/// node's own sampled rotation, which a free billboard turns by. Exposed for the
/// Warcraft III -> StarCraft II equivalence harness, which runs this and the
/// `.m3` solver on one bone.
Matrix44f MdxBillboardNodeMatrix(const Matrix44f& stack, u32 flags,
                                 const MdxBillboardCamera& camera, const Vector3f& parentPivot,
                                 const Quaternion& localRotation = {0, 0, 0, 1});

Matrix44f BindPose3x4ToMatrix44f(const std::array<whiteout::f32, 12>& bp);
Matrix44f Vec3QuatScaleToMatrix44f(const whiteout::Vector3f& t, const whiteout::Quaternion& r,
                                   const whiteout::Vector3f& s, const whiteout::Vector3f& pivot);

} // namespace whiteout::flakes::io
