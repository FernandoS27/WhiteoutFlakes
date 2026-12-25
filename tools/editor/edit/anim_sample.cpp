#include "edit/anim_sample.h"

#include "edit/anim_edits.h"
#include "edit/node_poser.h"
#include "io/mdx_eval_math.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/native/mdx_native.h>

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <optional>
#include <type_traits>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

using NF = ::whiteout::mdx::Node::NodeFlag;
using wem::MdxNodeFlags;

template <class T>
T Load(const u8* at) {
    T value{};
    std::memcpy(&value, at, sizeof(T));
    return value;
}

template <class T>
std::vector<u8> Bytes(const T& value) {
    std::vector<u8> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

} // namespace

namespace {

/// @p channel at @p when, or @p outside where the clip it plays in keys none of
/// it; nothing when no clip keys it at all.
std::optional<std::vector<u8>> SampleKeyed(const wem::Document& document, u32 model,
                                           const wem::AnimChannel& channel, const PoseTime& when,
                                           std::span<const u8> outside) {
    const wem::Clip* owner = wem::ClockOwner(document, model, channel.id);
    if (!owner)
        return std::nullopt;
    // A channel on a global loop runs on that loop's clock and no other; one on
    // the sequence timeline plays in the animation the actor is posed in.
    const wem::Clip* source = nullptr;
    if (IsGlobalLoop(*owner))
        source = owner;
    else if (IsModelClip(document, model, when.clip) && !IsGlobalLoop(document.clips[when.clip]))
        source = &document.clips[when.clip];
    const wem::SubTrack* track = source ? FindSubTrack(*source, channel.id) : nullptr;
    if (!track)
        return std::vector<u8>(outside.begin(), outside.end());
    const bool hold = IsGlobalLoop(*source) ? HoldsLoopEnds(document, model, when) : when.holdTrackEnds;
    return SampleSubTrack(*source, *track, channel.valueType, ClipWindow(*source, when.ms, when.globalMs, hold),
                          outside, HeldByRenderer(document, model, channel));
}

} // namespace

bool HoldsLoopEnds(const wem::Document& document, u32 model, const PoseTime& when) {
    return when.holdLoopEnds || (IsModelClip(document, model, when.clip) && IsGlobalLoop(document.clips[when.clip]));
}

std::vector<u8> RestValue(const wem::Document& document, u32 model, const TrackRow& row) {
    const wem::AnimChannel* channel =
        model < document.models.size() && row.channel != kNoChannel
            ? document.models[model].animChannels.find(row.channel)
            : nullptr;
    TrackRests rests = channel ? RestsOf(document, model, *channel, wem::GameOf(document.defaultProfile))
                               : RestsOf(document, model, row.target, row.type);
    return row.channel != kNoChannel && KeyedAnywhere(document, model, row.channel)
               ? std::move(rests.keyedElsewhere)
               : std::move(rests.unkeyed);
}

std::vector<u8> SampleChannel(const wem::Document& document, u32 model, const wem::AnimChannel& channel,
                              const PoseTime& when) {
    const std::vector<u8> rest = RestValue(document, model, channel);
    return SampleKeyed(document, model, channel, when, rest).value_or(rest);
}

bool SectionDrawn(const wem::Document& document, u32 model, const wem::MeshSection& section,
                  const wem::AnimChannel* alpha, const PoseTime& when) {
    // A keyed geoset alpha reads 1 outside its keys and ignores the static one
    // (`CalcGeosetColor`); only a geoset nothing keys shows its static alpha,
    // which a hidden section writes as 0.
    const std::optional<std::vector<u8>> value =
        alpha && alpha->valueType == wem::geom::AttrType::F32
            ? SampleKeyed(document, model, *alpha, when,
                          RestsOf(document, model, *alpha, wem::GameOf(document.defaultProfile)).keyedElsewhere)
            : std::nullopt;
    if (!value)
        return SectionStaticAlpha(section) > 0.0f;
    return value->size() == sizeof(f32) && Load<f32>(value->data()) > 0.0f;
}

std::vector<i32> GeosetsUnseenAtStand(const wem::Document& document, u32 model,
                                      std::span<const std::vector<u32>> geosetsOfMesh) {
    std::vector<i32> out;
    if (model >= document.models.size())
        return out;
    u32 stand = wem::kInvalidIndex;
    for (u32 c = 0; c < document.clips.size() && stand == wem::kInvalidIndex; ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model || IsGlobalLoop(clip) || clip.name.size() < 5)
            continue;
        bool named = true;
        for (usize i = 0; i < 5; ++i)
            named = named && std::tolower(static_cast<unsigned char>(clip.name[i])) == "stand"[i];
        if (named)
            stand = c;
    }
    if (stand == wem::kInvalidIndex)
        return out;
    const wem::Model& owner = document.models[model];
    const PoseTime start{stand, 0, 0};
    for (u32 m = 0; m < owner.meshes.size() && m < geosetsOfMesh.size(); ++m) {
        const wem::Mesh& mesh = owner.meshes[m];
        for (u32 s = 0; s < mesh.sections.size() && s < geosetsOfMesh[m].size(); ++s) {
            const wem::AnimChannel* alpha = nullptr;
            for (const wem::AnimChannel& channel : owner.animChannels.channels)
                if (channel.target.kind == wem::TrackTarget::Kind::Section && channel.target.mesh == m &&
                    channel.target.sub == s && channel.target.channel == wem::Channel::Alpha)
                    alpha = &channel;
            // Keyed only: a geoset nothing keys shows its static alpha in every
            // clip, so rest already draws it as it plays.
            if (alpha && !SectionDrawn(document, model, mesh.sections[s], alpha, start))
                out.push_back(static_cast<i32>(geosetsOfMesh[m][s]));
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool Billboarded(const wem::NodeTree& tree, u32 node) {
    constexpr u32 kTurns = static_cast<u32>(NF::Billboarded) | static_cast<u32>(NF::BillboardedLockX) |
                           static_cast<u32>(NF::BillboardedLockY) |
                           static_cast<u32>(NF::BillboardedLockZ) | static_cast<u32>(NF::CameraAnchored);
    for (u32 at = node; at < tree.size(); at = tree.nodes[at].parent)
        if (MdxNodeFlags(tree.nodes[at]) & kTurns)
            return true;
    return false;
}

namespace {

/// The 3x3 linear part of @p m, as a 4x4 with no translation.
Matrix44f Linear3(const Matrix44f& m) {
    Matrix44f out = Matrix44f::identity();
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            out.data[r][c] = m.data[r][c];
    return out;
}

/// The rotation nearest @p m (§5.1): polar decomposition by Newton's
/// iteration, `R <- (R + R⁻ᵀ) / 2`, which converges for any non-singular
/// linear part and is the identity map on a rotation.
Matrix44f NearestRotation(Matrix44f m) {
    for (i32 k = 0; k < 12; ++k) {
        const Matrix44f inverse = Matrix44f::inverse(m);
        Matrix44f next = m;
        for (i32 r = 0; r < 3; ++r)
            for (i32 c = 0; c < 3; ++c)
                next.data[r][c] = 0.5f * (m.data[r][c] + inverse.data[c][r]);
        m = next;
    }
    return m;
}

} // namespace

Matrix44f TurnInBasis(const NodeSolveFrame& at, const Matrix44f& delta) {
    // The frame's linear part is `S · R · A_r`; turning it by D about its own
    // origin is `R' = R · (A_r · D · A_r⁻¹)`, S cancelling on the left.
    const Matrix44f basis = Linear3(at.rotateBasis);
    return NearestRotation(basis * Linear3(delta) * Matrix44f::inverse(basis));
}

Quaternion ComposeTurn(const Quaternion& rotation, const Matrix44f& turn) {
    const Matrix44f rowR = Matrix44f::rotation(rotation).transpose();
    const Matrix44f next = NearestRotation(Linear3(rowR) * turn);
    return wem::FromMatrix(next).rotation.normalized();
}

Vector3f StepInBasis(const NodeSolveFrame& at, const Matrix44f& delta) {
    // The origin moves by `Δt · A_t`, so the world displacement comes back
    // through A_t's inverse.
    const Vector3f d{delta.data[3][0], delta.data[3][1], delta.data[3][2]};
    const Matrix44f inverse = Matrix44f::inverse(Linear3(at.translateBasis));
    return whiteout::transform_point(d, inverse);
}

Quaternion ComposeDelta(const Quaternion& track, const Quaternion& delta) {
    if (delta.x == 0.0f && delta.y == 0.0f && delta.z == 0.0f && delta.w == 1.0f)
        return track;
    // The delta as the turn it is, in the same row convention `SolveKey` states.
    return ComposeTurn(track, Matrix44f::rotation(delta).transpose());
}

wem::Mix MixOf(const PoseTime& when) {
    if (when.mix) {
        wem::Mix mix = *when.mix;
        mix.holdLoopEnds = mix.holdLoopEnds || when.holdLoopEnds;
        mix.holdTrackEnds = mix.holdTrackEnds || when.holdTrackEnds;
        mix.held = mix.held || when.held;
        return mix;
    }
    wem::Mix mix;
    if (when.clip != wem::kInvalidIndex)
        mix.plays.push_back(wem::Play{when.clip, static_cast<f32>(when.ms) / 1000.0f, 1.0f, true});
    // A negative global clock reads every global loop at the animation's time.
    mix.worldSeconds = static_cast<f32>(when.globalMs >= 0 ? when.globalMs : static_cast<i32>(when.ms)) / 1000.0f;
    mix.globals = when.globals;
    mix.holdLoopEnds = when.holdLoopEnds;
    mix.holdTrackEnds = when.holdTrackEnds;
    mix.held = when.held;
    return mix;
}

bool Constrained(const wem::Document& document, u32 model) {
    if (model >= document.models.size())
        return false;
    const std::vector<wem::PoseStage>& stages = document.models[model].poseStages;
    return std::any_of(stages.begin(), stages.end(),
                       [](const wem::PoseStage& stage) { return stage.enabled && wem::IsConstraint(stage.kind); });
}

namespace {

NodePose PoseWith(const wem::Animator& animator, const wem::Document& document, u32 model, const PoseTime& when,
                  std::span<const NodeDelta> deltas, bool constrain) {
    NodePose pose;
    // The mix, each clip read by its own rule and the layers blended
    // (WEM_ANIMATION_RUNTIME_DESIGN.md §7.1): one clip at the playhead reads as
    // it did through the Warcraft III sampler, which `[a1]` holds.
    wem::Mix mix = MixOf(when);
    mix.holdLoopEnds = mix.holdLoopEnds || HoldsLoopEnds(document, model, when);
    wem::Pose sampled;
    animator.sample(mix, sampled, true);
    if (when.bind)
        animator.standAtBind(sampled);
    const u32 count = document.models[model].nodes.size();

    // The hand moves, on top of the animation and before anything composes: a
    // delta is about the node's own pivot in the parent's space, which is the
    // space the tracks are already in (§11.2).
    for (const NodeDelta& delta : deltas) {
        if (delta.node >= count)
            continue;
        wem::Transform& local = sampled.local[delta.node];
        local.rotation = ComposeDelta(local.rotation, delta.rotation);
        local.translation.x += delta.translation.x;
        local.translation.y += delta.translation.y;
        local.translation.z += delta.translation.z;
    }
    animator.compose(sampled);
    pose.t.resize(count);
    pose.r.resize(count);
    pose.s.resize(count);
    for (u32 n = 0; n < count; ++n) {
        pose.t[n] = sampled.local[n].translation;
        pose.r[n] = sampled.local[n].rotation;
        pose.s[n] = sampled.local[n].scale;
    }
    // The constraint and IK stages, which keep no state (§5.2); physics is the
    // pose feed's, which does. They rewrite the locals they place, which a key
    // must not take back in: a linked node would key its carrier twice.
    if (constrain && !document.models[model].poseStages.empty()) {
        wem::StageRunner(document, model).constrain(animator, mix, sampled);
        pose.linked.assign(count, 0);
        for (const wem::PoseStage& stage : document.models[model].poseStages)
            if (stage.enabled && stage.kind == wem::StageKind::Link && !stage.driven.empty() &&
                stage.driven.front() < count)
                pose.linked[stage.driven.front()] = 1;
    }
    pose.skin = std::move(sampled.skinning);
    pose.frame = std::move(sampled.frame);
    return pose;
}

} // namespace

NodePose PoseNodes(const wem::Document& document, u32 model, const PoseTime& when,
                   std::span<const NodeDelta> deltas, bool constrain) {
    if (model >= document.models.size())
        return {};
    return PoseWith(wem::Animator(document, model), document, model, when, deltas, constrain);
}

NodePoser::NodePoser(const wem::Document& document, u32 model)
    : document_(document), model_(model), animator_(document, model) {
    animator_.keepTracksPrepared();
}

NodePose NodePoser::At(const PoseTime& when) const {
    if (animator_.empty())
        return {};
    return PoseWith(animator_, document_, model_, when, {}, true);
}

NodeSolveFrame ComposeNodeOf(const wem::NodeTree& tree, const NodePose& pose, u32 node, const Vector3f& t,
                             const Quaternion& r, const Vector3f& s) {
    NodeSolveFrame out;
    out.t = t;
    out.r = r;
    out.s = s;
    if (node >= tree.size())
        return out;
    const wem::Node& self = tree.nodes[node];
    const u32 parent = self.parent;
    if (tree.rig != wem::RigConvention::PivotRelative) {
        // `Animator::composeNode`'s explicit arm, under `composition()`'s parent.
        const bool rooted = parent < tree.size() && parent != node && parent < pose.frame.size() &&
                            !wem::hasFlag(self.flags, wem::NodeFlags::ModelSpace);
        const Matrix44f parentFrame = rooted ? pose.frame[parent] : Matrix44f::identity();
        out.frame = wem::ToMatrix(wem::Transform{t, r, s}) * parentFrame;
        out.translateBasis = parentFrame;
        out.rotateBasis = parentFrame;
        return out;
    }
    const bool rooted = parent < tree.size() && parent != node && parent < pose.frame.size() &&
                        tree.nodes[parent].kind != wem::NodeKind::Camera;
    const io::ComposedNode composed =
        io::ComposeNode(rooted ? pose.frame[parent] : Matrix44f::identity(),
                        rooted ? tree.nodes[parent].pivot : Vector3f{0, 0, 0}, self.pivot, t, r, s, MdxNodeFlags(self));
    out.frame = composed.frame;
    out.translateBasis = composed.translateBasis;
    out.rotateBasis = composed.rotateBasis;
    return out;
}

NodeSolveFrame SolveFrameOf(const wem::NodeTree& tree, const NodePose& pose, u32 node) {
    NodeSolveFrame out;
    if (node >= tree.size() || node >= pose.frame.size())
        return out;
    // A Warcraft III camera has no parent and no turn: its offset is its world
    // displacement. Every other node composes.
    if (tree.rig == wem::RigConvention::PivotRelative && tree.nodes[node].kind == wem::NodeKind::Camera) {
        out.t = pose.t[node];
        out.r = pose.r[node];
        out.s = pose.s[node];
        out.frame = pose.frame[node];
        return out;
    }
    out = ComposeNodeOf(tree, pose, node, pose.t[node], pose.r[node], pose.s[node]);
    const Matrix44f composed = out.frame;
    out.frame = pose.frame[node];
    if (node < pose.linked.size() && pose.linked[node]) {
        // The Link stands the tracks' frame on its carrier, `F = F_tracks · L`,
        // L the same whatever the tracks say, so both bases go on through it.
        const Matrix44f carry = Matrix44f::inverse(composed) * out.frame;
        out.translateBasis = out.translateBasis * carry;
        out.rotateBasis = out.rotateBasis * carry;
    }
    return out;
}

std::vector<Matrix44f> PoseAt(const wem::Document& document, u32 model, const PoseTime& when) {
    return PoseNodes(document, model, when).skin;
}

wem::RigPoses RigPosesOf(const wem::Document& document, u32 model) {
    wem::RigPoses poses;
    if (model >= document.models.size())
        return poses;
    const std::vector<u32> animations = ListTimelineClips(document, model).animations;
    const wem::Document* doc = &document;
    poses.clipCount = [animations] { return static_cast<u32>(animations.size()); };
    // Where the roots have keys: what a rider, a weapon or a face does is
    // decided where the figure it rides is keyed. A clip keying no root still
    // has its two edges.
    poses.keyTimes = [doc, model, animations](u32 index) {
        std::vector<f32> times;
        if (index >= animations.size())
            return times;
        const wem::Clip& clip = doc->clips[animations[index]];
        const wem::Model& source = doc->models[model];
        for (u32 n = 0; n < source.nodes.size(); ++n) {
            if (source.nodes.nodes[n].parent < source.nodes.size())
                continue;
            for (const u8 kind : {kTrsTranslation, kTrsRotation}) {
                const wem::AnimChannel* channel = TrsChannel(source, n, kind);
                const wem::SubTrack* track = channel ? FindSubTrack(clip, channel->id) : nullptr;
                if (track == nullptr)
                    continue;
                for (const f32 t : track->times)
                    times.push_back(static_cast<f32>(Milliseconds(t)));
            }
        }
        if (times.empty())
            times = {0.0f, static_cast<f32>(ClipMs(clip))};
        std::sort(times.begin(), times.end());
        times.erase(std::unique(times.begin(), times.end()), times.end());
        return times;
    };
    poses.sampler = [doc, model, animations](u32 index) -> wem::RigPoses::Sampler {
        if (index >= animations.size())
            return [](f32) { return std::vector<Matrix44f>{}; };
        return [poser = std::make_shared<const NodePoser>(*doc, model), clip = animations[index]](f32 ms) {
            const u32 at = static_cast<u32>(std::max(0.0f, ms));
            return poser->At(PoseTime{clip, at, static_cast<i32>(at)}).frame;
        };
    };
    return poses;
}

} // namespace whiteout::flakes::edit
