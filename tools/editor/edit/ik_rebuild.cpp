#include "edit/ik_rebuild.h"

#include "edit/anim_edits.h"
#include "edit/anim_keys.h"
#include "edit/auto_ik.h"
#include "edit/edit_session.h"
#include "edit/edit_step.h"
#include "edit/ik_goals.h"
#include "edit/node_edits.h"
#include "edit/pose_stage_edits.h"
#include "edit/rig_edits.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/rigging/ik_joints.h>
#include <whiteout/models/wem/rigging/limbs.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <set>

namespace whiteout::flakes::edit {

namespace {

/// A joint on its parent's pivot with one joint child: a 3ds Max connector,
/// not a joint of the limb (the plan's §1.3), as a share of the rig's height.
constexpr f32 kConnector = 0.02f;
/// How far a relinked node may stand off where it stood between its keys,
/// beyond what keys can hold there, before a key is added: a share of the
/// rig's height. Its turn counts as the move of a point `kProbe` of the
/// height off it.
constexpr f32 kKeyTolerance = 0.0005f;
constexpr f32 kProbe = 0.1f;
/// Rounds of keys added where a relink parts from the motion.
constexpr u32 kRefinePasses = 3;
/// A clip whose fit leaves the End this far off (or the Lower, its turn
/// counted as a distance, `IkReport`), as a share of the rig's height, plays
/// its own keys instead.
constexpr f32 kFitEnd = 0.002f;
constexpr f32 kFitLower = 0.005f;

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

template <class Edit>
void Emit(const StepSink& commit, Edit&& edit) {
    if (commit && !edit.empty())
        commit(EditStep(std::forward<Edit>(edit)));
}

template <class T>
void Append(std::vector<u8>& bytes, const T& value) {
    const u8* at = reinterpret_cast<const u8*>(&value);
    bytes.insert(bytes.end(), at, at + sizeof(T));
}

bool IsJoint(const wem::Node& node) {
    return node.kind == wem::NodeKind::Bone || node.kind == wem::NodeKind::Helper;
}

std::vector<u32> ModelClips(const wem::Document& document, u32 model) {
    std::vector<u32> out;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model && !wem::IsGlobalLoop(document.clips[c]))
            out.push_back(c);
    return out;
}

/// Whether an enabled pose stage of @p owner drives @p node, or reads it as a
/// goal, a pole or a source.
bool StageTouches(const wem::Model& owner, u32 node) {
    for (const wem::PoseStage& stage : owner.poseStages) {
        if (!stage.enabled)
            continue;
        if (std::find(stage.driven.begin(), stage.driven.end(), node) != stage.driven.end() ||
            std::find(stage.targets.begin(), stage.targets.end(), node) != stage.targets.end())
            return true;
        for (const wem::StageSource& source : stage.sources)
            if (source.node == node)
                return true;
    }
    return false;
}

bool KeyedInGlobalLoop(const wem::Document& document, u32 model, u32 node) {
    const wem::Model& owner = document.models[model];
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model || !wem::IsGlobalLoop(clip))
            continue;
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale})
            if (const wem::AnimChannel* channel = TrsChannel(owner, node, kind);
                channel && wem::FindSubTrack(clip, channel->id))
                return true;
    }
    return false;
}

/// @p node and every node above it.
std::vector<u32> LineOf(const wem::NodeTree& tree, u32 node) {
    std::vector<u32> out;
    for (u32 at = node, steps = 0; at < tree.size() && steps <= tree.size(); ++steps) {
        out.push_back(at);
        const u32 parent = tree.nodes[at].parent;
        if (parent == at)
            break;
        at = parent;
    }
    return out;
}

/// Every moment of @p clip at which a transform of one of @p nodes is keyed,
/// and both ends.
std::vector<u32> KeyedMoments(const wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes) {
    std::set<u32> at{0, wem::ClipMs(document.clips[clip])};
    for (const u32 node : nodes)
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale})
            if (const wem::AnimChannel* channel = TrsChannel(document.models[model], node, kind))
                for (const u32 t : KeyTimes(document, clip, channel->id))
                    at.insert(t);
    return std::vector<u32>(at.begin(), at.end());
}

wem::Mix MixAt(u32 clip, u32 ms) {
    wem::Mix mix;
    mix.globals = false;
    mix.plays.push_back(wem::Play{clip, static_cast<f32>(ms) / 1000.0f, 1.0f, false});
    return mix;
}

/// How far a frame stands from another: its origin, and the ends of its axes
/// at @p reach, the farthest of the four.
f32 FrameDistance(const Matrix44f& a, const Matrix44f& b, f32 reach) {
    f32 worst = (OriginOf(a) - OriginOf(b)).length();
    for (int row = 0; row < 3; ++row) {
        const Vector3f da{a.data[row][0], a.data[row][1], a.data[row][2]};
        const Vector3f db{b.data[row][0], b.data[row][1], b.data[row][2]};
        worst = std::max(worst, (OriginOf(a) + da.normalized() * reach - OriginOf(b) - db.normalized() * reach).length());
    }
    return worst;
}

wem::TrackTarget WeightTargetOf(const wem::PoseStage& stage) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = stage.driven.front();
    target.channel = wem::Channel::StageWeight;
    target.sub = stage.id;
    return target;
}

u32 Remapped(const std::vector<u32>& remap, u32 node) {
    return remap.empty() || node >= remap.size() ? node : remap[node];
}

/// The joints from @p host up to the nearest branch, connectors skipped, host
/// first; empty when no branch is reached within three.
std::vector<u32> ChainAbove(const wem::NodeTree& tree, u32 host) {
    const u32 n = tree.size();
    std::vector<u32> jointChildren(n, 0);
    for (u32 i = 0; i < n; ++i)
        if (IsJoint(tree.nodes[i]) && tree.nodes[i].parent < n)
            ++jointChildren[tree.nodes[i].parent];
    const f32 connector = kConnector * RigHeight(tree);
    const auto rest = [&](u32 node) {
        return tree.rig == wem::RigConvention::PivotRelative ? tree.nodes[node].pivot
                                                              : tree.worldBind(node).translation;
    };
    std::vector<u32> chain;
    for (u32 at = host, steps = 0; at < n && steps <= n; ++steps) {
        if (!IsJoint(tree.nodes[at]))
            return {};
        if (at != host && jointChildren[at] >= 2)
            return chain;
        const u32 parent = tree.nodes[at].parent;
        const bool connector_ =
            at != host && parent < n && jointChildren[at] == 1 && (rest(at) - rest(parent)).length() < connector;
        if (!connector_)
            chain.push_back(at);
        if (chain.size() > 3 || parent >= n)
            return parent >= n && chain.size() <= 3 ? chain : std::vector<u32>{};
        at = parent;
    }
    return {};
}

/// Names the limb ending at @p end whose tip is @p host where the record does
/// not: Upper and Lower (and a Hock) from the chain above it, the End, their
/// side and kind from where the End stands at rest.
bool NameLimb(wem::Document& document, u32 model, u32 end, u32 host, const StepSink& commit) {
    wem::Model& owner = document.models[model];
    const std::vector<u32> chain = ChainAbove(owner.nodes, host);
    const std::optional<wem::Limb> named = wem::LimbOf(owner.nodes, end);
    const bool whole = named && named->upper != wem::kInvalidNode && named->lower != wem::kInvalidNode;
    if (chain.size() < 2 || chain.size() > 3)
        return whole;
    // Named as the chain the joint was found on stands: kept. Detection can
    // read a three-joint leg from its knee down, and then the thigh no stage
    // turns; the chain wins.
    if (whole && named->upper == chain.back() && named->lower == chain[chain.size() - 2] &&
        (chain.size() == 2 || named->hock == chain[0]))
        return true;
    const wem::NodeTree& tree = owner.nodes;
    const f32 height = RigHeight(tree);
    const auto rest = [&](u32 node) {
        return tree.rig == wem::RigConvention::PivotRelative ? tree.nodes[node].pivot
                                                              : tree.worldBind(node).translation;
    };
    // +Y is the figure's left in the Blizzard space; a leg's End stands low.
    const Vector3f at = rest(end);
    const wem::RigSide side = at.y > 0.01f * height    ? wem::RigSide::Left
                              : at.y < -0.01f * height ? wem::RigSide::Right
                                                       : wem::RigSide::Centre;
    f32 low = at.z;
    for (u32 i = 0; i < tree.size(); ++i)
        if (IsJoint(tree.nodes[i]))
            low = std::min(low, rest(i).z);
    const wem::RigLimb kind = at.z - low < 0.25f * height ? wem::RigLimb::Leg : wem::RigLimb::Arm;
    const u32 upper = chain.back();
    const u32 lower = chain[chain.size() - 2];
    std::vector<u32> joints{upper, lower, end};
    const auto role = [&](u32 node, wem::RigRole value) {
        const u32 one[] = {node};
        Emit(commit, SetRig(owner, one, RigField::Role, static_cast<u32>(value)));
    };
    role(upper, wem::RigRole::Upper);
    role(lower, wem::RigRole::Lower);
    if (chain.size() == 3) {
        role(chain[0], wem::RigRole::Hock);
        joints.push_back(chain[0]);
    }
    role(end, wem::RigRole::End);
    Emit(commit, SetRig(owner, joints, RigField::Side, static_cast<u32>(side)));
    Emit(commit, SetRig(owner, joints, RigField::Limb, static_cast<u32>(kind)));
    const std::optional<wem::Limb> limb = wem::LimbOf(owner.nodes, end);
    return limb && limb->upper != wem::kInvalidNode && limb->lower != wem::kInvalidNode;
}

} // namespace

StepSink CommitTo(EditSession& session) {
    return [&session](EditStep&& step) { session.Commit(std::move(step)); };
}

RelinkResult RelinkKeepingMotion(wem::Document& document, u32 model, u32 node, u32 parent, const StepSink& commit) {
    RelinkResult out;
    if (model >= document.models.size()) {
        out.refusal = "no such model";
        return out;
    }
    const wem::NodeTree& tree = document.models[model].nodes;
    const u32 n = tree.size();
    if (node >= n || parent >= n || node == parent) {
        out.refusal = "no such node";
        return out;
    }
    if (tree.rig == wem::RigConvention::PivotRelative) {
        out.refusal = "a pivot rig composes through its pivots";
        return out;
    }
    const wem::NodeFlags self = tree.nodes[node].flags;
    if (wem::hasFlag(self, wem::NodeFlags::ModelSpace) || wem::hasFlag(self, wem::NodeFlags::DontInheritTranslation) ||
        wem::hasFlag(self, wem::NodeFlags::DontInheritRotation) || wem::hasFlag(self, wem::NodeFlags::DontInheritScale)) {
        out.refusal = "it does not take its parent's transform";
        return out;
    }
    std::vector<u32> lines = LineOf(tree, node);
    for (const u32 above : LineOf(tree, parent))
        lines.push_back(above);
    for (const u32 at : lines)
        if (KeyedInGlobalLoop(document, model, at) || StageTouches(document.models[model], at)) {
            out.refusal = "a global loop or a pose stage moves '" + tree.nodes[at].name + "'";
            return out;
        }

    // Where the node and its new parent stand, before: at every moment either
    // line keys a transform, and at the quarters between, where the new keys
    // are checked and, where they part from it, added.
    const std::vector<u32> clips = ModelClips(document, model);
    struct Sampled {
        u32 clip = 0;
        std::vector<u32> ms; ///< Every moment read, ascending.
        std::vector<Matrix44f> node, parent;
        std::vector<u8> keyed;
        std::vector<wem::Transform> local;
        std::vector<f32> shear;
    };
    std::vector<Sampled> sampled;
    // And where they stand where nothing keys them: a clip that keys neither
    // line plays the node's rest, which its channels may declare apart from
    // the T-pose `local` the link rebases (an `.m3`'s BONE values).
    bool declared = false;
    for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale})
        if (const wem::AnimChannel* channel = TrsChannel(document.models[model], node, kind))
            declared |= channel->hasInitValue();
    Matrix44f restNode = Matrix44f::identity(), restParent = Matrix44f::identity();
    {
        wem::Animator animator(document, model);
        animator.keepTracksPrepared();
        wem::Pose pose;
        wem::Mix none;
        none.globals = false;
        animator.sample(none, pose, true);
        animator.compose(pose);
        restNode = pose.frame[node];
        restParent = pose.frame[parent];
        for (const u32 clip : clips) {
            Sampled s;
            s.clip = clip;
            const std::vector<u32> keyed = KeyedMoments(document, model, clip, lines);
            std::set<u32> all(keyed.begin(), keyed.end());
            for (std::size_t i = 1; i < keyed.size(); ++i)
                for (u32 q = 1; q < 4; ++q)
                    all.insert(keyed[i - 1] + (keyed[i] - keyed[i - 1]) * q / 4);
            for (const u32 t : all) {
                animator.sample(MixAt(clip, t), pose, true);
                animator.compose(pose);
                s.ms.push_back(t);
                s.node.push_back(pose.frame[node]);
                s.parent.push_back(pose.frame[parent]);
                s.keyed.push_back(std::binary_search(keyed.begin(), keyed.end(), t) ? 1 : 0);
            }
            sampled.push_back(std::move(s));
        }
    }

    NodeLinkEdit link = LinkNodes(document, model, std::vector<u32>{node}, parent);
    if (link.empty()) {
        out.refusal = "it cannot hang there";
        return out;
    }
    out.remap = link.remap;
    out.node = Remapped(out.remap, node);
    out.parent = Remapped(out.remap, parent);
    Emit(commit, std::move(link));

    // Its local under the new parent at each moment: the frame it had, brought
    // into the parent's (`S·R·T` onto the parent), and how far the nearest
    // local keys can hold is from it.
    wem::Model& owner = document.models[model];
    const f32 reach = kProbe * RigHeight(owner.nodes);
    const f32 tolerance = kKeyTolerance * RigHeight(owner.nodes);
    // One entry over the keys, the channels made for them and the node's mark:
    // its keys now mean its new parent, which a `.m3` export says with new
    // animation ids (`wem::kNodeRelinked`).
    StageState before = CaptureStages(document, model, true, true);
    owner.nodes.nodes[out.node].native.set(wem::kNodeRelinked, 1);
    bool scaled = TrsChannel(owner, out.node, kTrsScale) != nullptr;
    for (Sampled& s : sampled)
        for (std::size_t i = 0; i < s.ms.size(); ++i) {
            wem::Transform local = wem::FromMatrix(s.node[i] * Matrix44f::inverse(s.parent[i]));
            local.rotation = local.rotation.normalized();
            s.shear.push_back(FrameDistance(wem::ToMatrix(local) * s.parent[i], s.node[i], reach));
            out.shear = std::max(out.shear, s.shear.back());
            scaled |= (local.scale - Vector3f{1, 1, 1}).length() > 1e-4f;
            s.local.push_back(local);
        }
    u32 channels[3] = {};
    const u8 kinds[3] = {kTrsTranslation, kTrsRotation, kTrsScale};
    const u32 used = scaled ? 3 : 2;
    for (u32 k = 0; k < used; ++k) {
        if (const wem::AnimChannel* channel = TrsChannel(owner, out.node, kinds[k])) {
            channels[k] = channel->id;
            continue;
        }
        wem::AnimChannel made;
        made.id = owner.animChannels.nextFreeId();
        made.target = TrsTarget(out.node, kinds[k]);
        made.valueType = kinds[k] == kTrsRotation ? wem::geom::AttrType::Quat : wem::geom::AttrType::F32x3;
        channels[k] = owner.animChannels.add(made);
    }
    // A declared rest, brought under the new parent on every channel.
    if (declared) {
        wem::Transform rest = wem::FromMatrix(restNode * Matrix44f::inverse(restParent));
        rest.rotation = rest.rotation.normalized();
        for (u32 k = 0; k < used; ++k) {
            wem::AnimChannel* channel = owner.animChannels.find(channels[k]);
            if (!channel)
                continue;
            channel->initValue.clear();
            if (kinds[k] == kTrsTranslation)
                Append(channel->initValue, rest.translation);
            else if (kinds[k] == kTrsRotation)
                Append(channel->initValue, rest.rotation);
            else if (channel->valueType == wem::geom::AttrType::F32)
                Append(channel->initValue, rest.scale.x);
            else
                Append(channel->initValue, rest.scale);
        }
    }
    // Each clip's tracks, from its keyed moments; into the layer that keyed
    // the channel, else the clip's first.
    const auto write = [&](const Sampled& s) {
        wem::Clip& clip = document.clips[s.clip];
        for (u32 k = 0; k < used; ++k) {
            u32 into = 0;
            bool found = false;
            for (u32 l = 0; l < clip.containers.size(); ++l) {
                std::vector<wem::SubTrack>& tracks = clip.containers[l].subTracks;
                const auto at = std::find_if(tracks.begin(), tracks.end(),
                                             [&](const wem::SubTrack& t) { return t.channel == channels[k]; });
                if (at == tracks.end())
                    continue;
                if (!found)
                    into = l, found = true;
                tracks.erase(at);
            }
            wem::SubTrack track;
            track.channel = channels[k];
            track.interp = wem::Interpolation::Linear;
            Quaternion last{0, 0, 0, 1};
            for (std::size_t i = 0; i < s.ms.size(); ++i) {
                if (!s.keyed[i])
                    continue;
                const wem::Transform& local = s.local[i];
                const bool first = track.times.empty();
                track.times.push_back(static_cast<f32>(s.ms[i]) / 1000.0f);
                if (kinds[k] == kTrsTranslation) {
                    Append(track.values, local.translation);
                } else if (kinds[k] == kTrsScale) {
                    Append(track.values, local.scale);
                } else {
                    // One hemisphere, so neither a slerp nor a raw lerp
                    // between two keys goes the long way.
                    Quaternion q = local.rotation;
                    if (!first && q.x * last.x + q.y * last.y + q.z * last.z + q.w * last.w < 0.0f)
                        q = Quaternion{-q.x, -q.y, -q.z, -q.w};
                    last = q;
                    Append(track.values, q);
                }
            }
            if (clip.containers.empty())
                clip.containers.emplace_back();
            clip.containers[into].subTracks.push_back(std::move(track));
        }
    };
    // Keys where the motion keys it, then wherever a quarter between two of
    // them stands off what it showed by more than keys can hold there.
    for (u32 pass = 0; pass <= kRefinePasses; ++pass) {
        for (const Sampled& s : sampled)
            write(s);
        wem::Animator animator(document, model);
        animator.keepTracksPrepared();
        wem::Pose pose;
        bool added = false;
        out.driftAtKeys = out.driftBetween = 0.0f;
        for (Sampled& s : sampled)
            for (std::size_t i = 0; i < s.ms.size(); ++i) {
                animator.sample(MixAt(s.clip, s.ms[i]), pose, true);
                animator.compose(pose);
                const f32 d = FrameDistance(pose.frame[out.node], s.node[i], reach);
                if (s.keyed[i]) {
                    out.driftAtKeys = std::max(out.driftAtKeys, d);
                } else if (pass < kRefinePasses && d > s.shear[i] + tolerance) {
                    s.keyed[i] = 1;
                    added = true;
                } else {
                    out.driftBetween = std::max(out.driftBetween, d);
                }
            }
        if (!added)
            break;
    }
    for (const Sampled& s : sampled)
        for (const u8 keyed : s.keyed)
            out.keys += keyed * used;
    Emit(commit, FinishStages(document, model, std::move(before)));
    out.driftBetween = std::max(out.driftBetween, out.driftAtKeys);
    out.ok = true;
    return out;
}

std::vector<wem::IkJoint> OfferedIkJoints(const wem::Document& document, u32 model) {
    std::vector<wem::IkJoint> out;
    for (wem::IkJoint& joint : wem::FindIkJoints(document, model))
        if (joint.part != wem::kInvalidNode && joint.held >= 0.5f)
            out.push_back(std::move(joint));
    std::stable_sort(out.begin(), out.end(),
                     [](const wem::IkJoint& a, const wem::IkJoint& b) { return a.chain && !b.chain; });
    return out;
}

IkRebuildReport RebuildIkLimbs(wem::Document& document, u32 model, std::span<const wem::IkJoint> joints,
                               const IkRebuildOptions& options, const StepSink& commit) {
    IkRebuildReport report;
    if (model >= document.models.size())
        return report;
    struct Work {
        wem::IkJoint joint;
        std::size_t limb = 0;
    };
    std::vector<Work> work;
    for (const wem::IkJoint& joint : joints)
        work.push_back(Work{joint, 0});
    const auto remapAll = [&](const std::vector<u32>& remap) {
        if (remap.empty())
            return;
        for (Work& w : work) {
            w.joint.node = Remapped(remap, w.joint.node);
            w.joint.host = Remapped(remap, w.joint.host);
            w.joint.part = Remapped(remap, w.joint.part);
        }
        for (IkRebuiltLimb& limb : report.limbs)
            limb.end = Remapped(remap, limb.end);
    };

    using Clock = std::chrono::steady_clock;
    const auto msSince = [](Clock::time_point at) {
        return std::chrono::duration<f64, std::milli>(Clock::now() - at).count();
    };
    Clock::time_point started = Clock::now();
    // R3: every joint's node under its host first, so each later relink reads
    // the others' final lines. The node, not the part: its pivot is the joint
    // (`IkJoint::chain`), where a part Max's dummy carries has its own.
    std::vector<std::size_t> relinked;
    for (std::size_t i = 0; i < work.size(); ++i) {
        IkRebuiltLimb limb;
        const wem::IkJoint& joint = work[i].joint;
        const wem::NodeTree& tree = document.models[model].nodes;
        limb.name = joint.node < tree.size() ? tree.nodes[joint.node].name : std::string();
        limb.dummyEnd = joint.part != joint.node;
        work[i].limb = report.limbs.size();
        if (joint.part >= tree.size()) {
            limb.skipped = "nothing skinned rides it: a goal over a whole chain";
        } else {
            const RelinkResult relink = RelinkKeepingMotion(document, model, joint.node, joint.host, commit);
            if (!relink.ok) {
                limb.skipped = relink.refusal;
            } else {
                remapAll(relink.remap);
                limb.end = relink.node;
                limb.driftAtKeys = relink.driftAtKeys;
                limb.shear = relink.shear;
                limb.drift = relink.driftBetween;
                relinked.push_back(i);
            }
        }
        report.limbs.push_back(std::move(limb));
    }
    report.relinkMs = msSince(started);
    if (relinked.empty())
        return report;

    // The limbs named: detected again over the new lines, then written where
    // detection still leaves one unnamed.
    started = Clock::now();
    Emit(commit, DetectAgain(document, model));
    std::vector<std::size_t> named;
    for (const std::size_t i : relinked) {
        IkRebuiltLimb& limb = report.limbs[work[i].limb];
        if (!NameLimb(document, model, limb.end, work[i].joint.host, commit)) {
            limb.skipped = "no limb of two or three joints hangs above it";
            continue;
        }
        // The skinned part a dummy End carries turns with it, below it.
        if (limb.dummyEnd && work[i].joint.part < document.models[model].nodes.size()) {
            const u32 part[] = {work[i].joint.part};
            Emit(commit, SetRig(document.models[model], part, RigField::Role, static_cast<u32>(wem::RigRole::Toe)));
        }
        const std::optional<wem::Limb> found = wem::LimbOf(document.models[model].nodes, limb.end);
        limb.upper = found->upper;
        limb.lower = found->lower;
        named.push_back(i);
        ++report.rebuilt;
    }
    report.nameMs = msSince(started);
    if (!options.fitGoals)
        return report;

    // R4: a stage on each, reading a new goal.
    started = Clock::now();
    const std::vector<u32> clips = ModelClips(document, model);
    for (const std::size_t i : named) {
        IkRebuiltLimb& limb = report.limbs[work[i].limb];
        StageEdit added = AddIkForLimb(document, model, limb.end, false, "IK Goal", "IK Pole");
        if (added.empty()) {
            limb.skipped = "a stage drives it already";
            continue;
        }
        Emit(commit, std::move(added));
        const std::vector<u32> stages = IkStagesOf(document, model, limb.end);
        if (stages.empty())
            continue;
        limb.stage = stages.back();
        const wem::PoseStage stage = document.models[model].poseStages[limb.stage];
        limb.goal = stage.targets.front();

        // The fewest keys first. A clip that still misses is fitted again
        // with a key wherever the limb is keyed, and one that misses even so
        // stays held, its miss reported (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md
        // §13): the artist held it, and a goal that does nothing in a Walk is
        // no goal. On an unevenly scaled Max leg that is a toe a few tenths
        // of a percent of the height off.
        const std::vector<u32>& held = work[i].joint.clips;
        const f32 height = RigHeight(document.models[model].nodes);
        const auto missing = [&](const IkReport& r) {
            return r.endMiss > kFitEnd * height || r.lowerMiss > kFitLower * height;
        };
        FitOptions fit;
        fit.keys = FitKeys::Fewest;
        fit.tolerance = options.tolerance;
        std::vector<IkReport> fits;
        Emit(commit, FitIkGoals(document, model, std::span<const u32>(&limb.stage, 1), held, fit, &fits));
        std::vector<u32> again;
        for (const IkReport& r : fits)
            if (missing(r))
                again.push_back(r.clip);
        std::vector<IkReport> refits;
        if (!again.empty()) {
            fit.keys = FitKeys::AsAnimation;
            Emit(commit, FitIkGoals(document, model, std::span<const u32>(&limb.stage, 1), again, fit, &refits));
        }
        for (const IkReport& r : refits)
            for (IkReport& first : fits)
                if (first.clip == r.clip)
                    first = r;
        for (const IkReport& r : fits) {
            if (missing(r))
                limb.missed.push_back({r.clip, r.endMiss, r.lowerMiss});
            limb.fitted.emplace_back(r.clip, r.endMiss);
            limb.endMiss = std::max(limb.endMiss, r.endMiss);
            limb.lowerMiss = std::max(limb.lowerMiss, r.lowerMiss);
        }
        limb.heldClips = static_cast<u32>(held.size());

        // The clips that let the goal go play their own keys (Q5).
        const AnimCapture capture = CaptureClips(document, model, clips);
        std::vector<u8> off, on;
        Append(off, 0.0f);
        Append(on, 1.0f);
        for (const u32 clip : clips) {
            if (std::find(held.begin(), held.end(), clip) != held.end())
                continue;
            WriteTrackKey(document, model, clip, WeightTargetOf(stage), wem::geom::AttrType::F32, 0, off, on);
            ++limb.letGoClips;
        }
        Emit(commit, DiffClips(document, model, capture));
    }
    report.fitMs = msSince(started);
    return report;
}

} // namespace whiteout::flakes::edit
