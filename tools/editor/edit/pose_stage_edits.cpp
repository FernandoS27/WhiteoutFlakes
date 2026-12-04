#include "edit/pose_stage_edits.h"

#include "edit/edit_units.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/followers.h>
#include <whiteout/models/wem/rigging/limbs.h>

#include <algorithm>
#include <span>
#include <string>

namespace whiteout::flakes::edit {

namespace {

bool ValidStage(const wem::Document& document, u32 model, u32 index) {
    return model < document.models.size() && index < document.models[model].poseStages.size();
}

/// Declares @p stage's weight channel on its first driven node: a stage runs
/// at full weight until something keys it.
void DeclareWeight(wem::Model& model, const wem::PoseStage& stage) {
    if (stage.driven.empty() || wem::StageWeightChannel(model, stage) != nullptr)
        return;
    wem::AnimChannel weight;
    weight.id = model.animChannels.nextFreeId();
    weight.target.kind = wem::TrackTarget::Kind::Node;
    weight.target.node = stage.driven.front();
    weight.target.channel = wem::Channel::StageWeight;
    weight.target.sub = stage.id;
    weight.valueType = wem::geom::AttrType::F32;
    model.animChannels.add(weight);
}

/// The ids of @p model's channels of stage @p id that @p which picks.
template <class Pick>
std::vector<u32> ChannelsOf(const wem::Model& model, u32 id, Pick which) {
    std::vector<u32> out;
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (wem::IsStageChannel(channel.target) && wem::StageOfSub(channel.target.sub) == id && which(channel.target))
            out.push_back(channel.id);
    return out;
}

/// @p channels gone from @p model, with their keys in every clip.
void EraseChannels(wem::Document& document, u32 model, const std::vector<u32>& channels) {
    const auto gone = [&](u32 id) { return std::find(channels.begin(), channels.end(), id) != channels.end(); };
    std::erase_if(document.models[model].animChannels.channels,
                  [&](const wem::AnimChannel& channel) { return gone(channel.id); });
    for (wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        for (wem::SubTrackContainer& container : clip.containers)
            std::erase_if(container.subTracks, [&](const wem::SubTrack& track) { return gone(track.channel); });
    }
}

u32 NextStageId(const wem::Model& model) {
    u32 next = 1;
    for (const wem::PoseStage& stage : model.poseStages)
        next = std::max(next, stage.id + 1);
    // Never reused, so a weight channel left keyed in a saved file cannot be
    // taken for a new stage's: past every weight's too.
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (wem::IsStageChannel(channel.target))
            next = std::max(next, wem::StageOfSub(channel.target.sub) + 1);
    return next;
}

/// One past every source id @p stage has had: its sources' and every one a
/// channel of it names, so a source a sweep dropped with its keys left behind
/// never hands them to a new one.
u32 NextSourceId(const wem::Model& model, const wem::PoseStage& stage) {
    u32 next = 1;
    for (const wem::StageSource& source : stage.sources)
        next = std::max(next, source.id + 1);
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (wem::IsStageChannel(channel.target) && wem::StageOfSub(channel.target.sub) == stage.id)
            next = std::max(next, wem::SourceOfSub(channel.target.sub) + 1);
    return next;
}

} // namespace

StageState CaptureStages(const wem::Document& document, u32 model, bool clips, bool nodes) {
    StageState state;
    if (model >= document.models.size())
        return state;
    state.stages = document.models[model].poseStages;
    state.channels = document.models[model].animChannels;
    state.keepsClips = clips;
    if (clips)
        state.clips = document.clips;
    state.keepsNodes = nodes;
    if (nodes)
        state.nodes = document.models[model].nodes;
    return state;
}

StageEdit FinishStages(const wem::Document& document, u32 model, StageState before) {
    StageEdit edit;
    edit.after = CaptureStages(document, model, before.keepsClips, before.keepsNodes);
    edit.changed = wem::ReflectBytes(edit.after.channels) != wem::ReflectBytes(before.channels) ||
                   edit.after.stages.size() != before.stages.size() || edit.after.keepsNodes;
    for (usize i = 0; !edit.changed && i < before.stages.size(); ++i)
        edit.changed = wem::ReflectBytes(before.stages[i]) != wem::ReflectBytes(edit.after.stages[i]);
    edit.before = std::move(before);
    return edit;
}

bool StageKindOffered(wem::ProfileId profile, wem::StageKind kind) {
    return !wem::IsGameStage(kind) ||
           (wem::Profile(profile).nativeStages & (1u << static_cast<u32>(kind))) != 0;
}

StageEdit AddStage(wem::Document& document, u32 model, wem::StageKind kind, std::vector<u32> driven,
                   std::vector<u32> nodes, const char* name) {
    if (model >= document.models.size() || driven.empty())
        return {};
    StageState before = CaptureStages(document, model, false);
    wem::Model& owner = document.models[model];
    wem::PoseStage stage;
    stage.id = NextStageId(owner);
    stage.name = std::string(name) + " " + std::to_string(stage.id);
    stage.kind = kind;
    stage.driven = std::move(driven);
    // IK starts off: an animation turns it on (EDIT_MODE_LIMB_IK_DESIGN.md §3.1).
    if (wem::IsIkStage(kind))
        stage.restWeight = 0.0f;
    if (wem::IsConstraint(kind)) {
        // A Link's sources start off, as 3ds Max's: it carries the node from
        // the frame an animation keys one on.
        for (const u32 node : nodes)
            stage.sources.push_back(wem::StageSource{static_cast<u32>(stage.sources.size()) + 1, node,
                                                     kind != wem::StageKind::Link ? 1.0f : 0.0f});
        stage.driven.resize(1);
    } else {
        stage.targets = std::move(nodes);
    }
    // StarCraft II's own (EDIT_MODE_SC2_PROFILE_PLAN.md S7.3). A leg is the
    // chain from the first picked node down to the last, as IKJT names its root
    // and end; one picked node is the end, with the two joints above it. A
    // turret drives one node, free to aim until the form limits it.
    if (kind == wem::StageKind::Sc2LegIk) {
        const wem::NodeTree& tree = owner.nodes;
        const u32 end = stage.driven.back();
        const u32 root = stage.driven.size() > 1 ? stage.driven.front() : wem::kInvalidNode;
        if (end >= tree.size())
            return {};
        std::vector<u32> chain{end};
        for (u32 at = tree.nodes[end].parent;
             at < tree.size() && (root == wem::kInvalidNode ? chain.size() < 3 : chain.back() != root);
             at = tree.nodes[at].parent)
            chain.push_back(at);
        if (chain.size() < 2 || (root != wem::kInvalidNode && chain.back() != root))
            return {};
        std::reverse(chain.begin(), chain.end());
        stage.driven = std::move(chain);
        stage.legIk = wem::Sc2LegIkParams{};
    } else if (kind == wem::StageKind::Sc2Turret) {
        stage.driven.resize(1);
        wem::Sc2TurretParams turret;
        turret.yawLimited = 0;
        turret.pitchLimited = 0;
        stage.turret = turret;
    }
    if (kind == wem::StageKind::Ragdoll || kind == wem::StageKind::Cloth)
        stage.gravity = wem::DefaultGravity(wem::GameOf(document.defaultProfile));
    wem::CaptureStageOffset(document, model, stage);
    // Constraints and IK run before physics (§5.1): a new one goes ahead of
    // the first physics stage.
    auto at = owner.poseStages.end();
    if (!wem::IsPhysicsStage(kind))
        at = std::find_if(owner.poseStages.begin(), owner.poseStages.end(),
                          [](const wem::PoseStage& s) { return wem::IsPhysicsStage(s.kind); });
    // The game runs its own stages whole: no switch is there to weigh.
    if (!wem::IsGameStage(kind))
        DeclareWeight(owner, stage);
    owner.poseStages.insert(at, std::move(stage));
    return FinishStages(document, model, std::move(before));
}

StageEdit SetStage(wem::Document& document, u32 model, u32 index, const wem::PoseStage& value) {
    if (!ValidStage(document, model, index))
        return {};
    StageState before = CaptureStages(document, model, false);
    wem::Model& owner = document.models[model];
    wem::PoseStage& stage = owner.poseStages[index];
    const u32 id = stage.id;
    stage = value;
    stage.id = id;
    // The weight rides the first driven node.
    for (wem::AnimChannel& channel : owner.animChannels.channels)
        if (wem::IsStageWeight(channel.target) && channel.target.sub == id && !stage.driven.empty())
            channel.target.node = stage.driven.front();
    DeclareWeight(owner, stage);
    return FinishStages(document, model, std::move(before));
}

StageEdit CaptureOffset(wem::Document& document, u32 model, u32 index) {
    if (!ValidStage(document, model, index))
        return {};
    StageState before = CaptureStages(document, model, false);
    wem::CaptureStageOffset(document, model, document.models[model].poseStages[index]);
    return FinishStages(document, model, std::move(before));
}

StageEdit RemoveStage(wem::Document& document, u32 model, u32 index) {
    if (!ValidStage(document, model, index))
        return {};
    StageState before = CaptureStages(document, model, true);
    wem::Model& owner = document.models[model];
    EraseChannels(document, model,
                  ChannelsOf(owner, owner.poseStages[index].id, [](const wem::TrackTarget&) { return true; }));
    owner.poseStages.erase(owner.poseStages.begin() + index);
    return FinishStages(document, model, std::move(before));
}

StageEdit AddSource(wem::Document& document, u32 model, u32 index, u32 node) {
    if (!ValidStage(document, model, index))
        return {};
    const wem::PoseStage& stage = document.models[model].poseStages[index];
    const bool world = node == wem::kInvalidNode && stage.kind == wem::StageKind::Link;
    if (!wem::IsConstraint(stage.kind) || (!world && node >= document.models[model].nodes.size()) ||
        std::any_of(stage.sources.begin(), stage.sources.end(),
                    [&](const wem::StageSource& source) { return source.node == node; }))
        return {};
    StageState before = CaptureStages(document, model, false);
    const u32 id = NextSourceId(document.models[model], stage);
    // A Link's waits for a key or a tick.
    const bool on = stage.kind != wem::StageKind::Link;
    document.models[model].poseStages[index].sources.push_back(wem::StageSource{id, node, on ? 1.0f : 0.0f});
    return FinishStages(document, model, std::move(before));
}

StageEdit RemoveSource(wem::Document& document, u32 model, u32 index, u32 id) {
    if (!ValidStage(document, model, index))
        return {};
    wem::PoseStage& stage = document.models[model].poseStages[index];
    const auto found = std::find_if(stage.sources.begin(), stage.sources.end(),
                                    [&](const wem::StageSource& source) { return source.id == id; });
    if (found == stage.sources.end())
        return {};
    StageState before = CaptureStages(document, model, true);
    stage.sources.erase(found);
    // Its weight or Enabled goes with it, keys and all.
    EraseChannels(document, model, ChannelsOf(document.models[model], stage.id, [&](const wem::TrackTarget& target) {
                      return wem::SourceOfSub(target.sub) == id;
                  }));
    return FinishStages(document, model, std::move(before));
}

namespace {

/// Whether a limb stage drives @p end already.
bool LimbStaged(const wem::Model& owner, u32 end) {
    return std::any_of(owner.poseStages.begin(), owner.poseStages.end(), [&](const wem::PoseStage& s) {
        return s.kind == wem::StageKind::LimbIk && std::find(s.driven.begin(), s.driven.end(), end) != s.driven.end();
    });
}

Vector3f OriginOf(const Matrix44f& frame) {
    return Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]};
}

/// Whether an IK stage of any kind drives @p node already.
bool IkDriven(const wem::Model& owner, u32 node) {
    return std::any_of(owner.poseStages.begin(), owner.poseStages.end(), [&](const wem::PoseStage& s) {
        return wem::IsIkStage(s.kind) && std::find(s.driven.begin(), s.driven.end(), node) != s.driven.end();
    });
}

/// Whether the joints a chain above @p end could run through lie in one plane
/// at rest, to 1 % of their length (§5.3): a flat solve shows them, and a
/// tail that curls sideways needs a Chain stage's.
bool FlatAtRest(const wem::NodeTree& tree, u32 end) {
    std::vector<u32> run = wem::ChainAbove(tree, end, wem::kIkChainJointsMax - 1u);
    run.push_back(end);
    const std::vector<Matrix44f> rest = wem::RestFrames(tree);
    std::vector<Vector3f> points;
    for (const u32 joint : run)
        points.push_back(OriginOf(rest[joint]));
    Vector3f normal{0, 0, 0};
    f32 length = 0.0f;
    for (usize i = 0; i + 1 < points.size(); ++i) {
        length += (points[i + 1] - points[i]).length();
        if (i + 2 < points.size())
            normal = normal + cross(points[i + 1] - points[i], points[i + 2] - points[i + 1]);
    }
    if (normal.length() <= 1e-6f * length * length)
        return true;
    normal = normal.normalized();
    return std::all_of(points.begin(), points.end(), [&](const Vector3f& p) {
        return std::abs((p - points.front()).dot(normal)) <= 0.01f * length;
    });
}

/// @p control resting at @p place, turned as @p turn, both in the model's
/// space, against whatever parent it has.
void PlaceControl(wem::NodeTree& tree, u32 control, const Vector3f& place, const Quaternion& turn) {
    wem::Node& node = tree.nodes[control];
    const wem::Transform parent = EffectiveParentBind(tree, control);
    if (tree.rig == wem::RigConvention::PivotRelative) {
        node.pivot = place;
        node.local.rotation = Quaternion{0, 0, 0, 1};
        node.local.translation = wem::TransformPoint(wem::Inverse(parent), place);
        return;
    }
    // Turned as the End is at rest, so a goal's rotation reads as the End's,
    // and not scaled as it is: a 3ds Max dummy's scale is no goal's.
    wem::Transform world;
    world.translation = place;
    world.rotation = turn.normalized();
    world.scale = Vector3f{1, 1, 1};
    node.local = wem::Compose(wem::Inverse(parent), world);
}

/// A control helper for @p end's limb: a node the rig calls @p role, so no
/// exported file holds it (EDIT_MODE_ANIMATION_NEXT_PLAN.md K2), set by hand
/// so Detect again leaves it, standing at @p place in the model's space.
u32 AddControl(wem::Model& owner, u32 end, wem::RigRole role, const std::string& name, const Vector3f& place) {
    const wem::Node& at = owner.nodes.nodes[end];
    wem::Node control;
    control.name = name;
    control.kind = wem::NodeKind::Helper;
    control.rig.role = role;
    control.rig.side = at.rig.side;
    control.rig.limb = at.rig.limb;
    control.rig.source = wem::RigSource::You;
    control.parent = IkControlParent(owner.nodes);
    const Quaternion turn = owner.nodes.worldBind(end).rotation;
    const u32 made = owner.nodes.add(control);
    PlaceControl(owner.nodes, made, place, turn);
    return made;
}

/// Where @p stage's pole rests with its chain at @p frames: off the knee
/// (`wem::IkControlsFor`), or, for a chain too straight to say, out the way
/// its limb bends by half its length (a leg forward, an arm back).
Vector3f PolePlace(const wem::NodeTree& tree, std::span<const Matrix44f> frames, const wem::PoseStage& stage) {
    if (const std::optional<Vector3f> pole = wem::IkControlsFor(tree, frames, stage).pole)
        return *pole;
    const u32 end = stage.driven.back();
    const Vector3f top = OriginOf(frames[stage.driven.front()]);
    const Vector3f knee = OriginOf(frames[stage.driven[stage.driven.size() - 2]]);
    const f32 reach = (knee - top).length() + (OriginOf(frames[end]) - knee).length();
    const bool leg = tree.nodes[end].rig.limb == wem::RigLimb::Leg;
    return knee + Vector3f{leg ? 1.0f : -1.0f, 0, 0} * (0.5f * reach);
}

/// Every node's frame where nothing keys it, on a StarCraft II rig, whose
/// unkeyed bones play their BONE values rather than the bind; empty elsewhere.
std::vector<Matrix44f> UnkeyedFrames(const wem::Document& document, u32 model) {
    if (wem::GameOf(document.defaultProfile) != wem::Game::StarCraft ||
        document.models[model].nodes.rig != wem::RigConvention::ExplicitBind)
        return {};
    const wem::Animator animator(document, model);
    wem::Mix none;
    none.globals = false;
    wem::Pose pose;
    animator.evaluate(none, pose);
    return std::move(pose.frame);
}

/// @p control resting at @p world where nothing keys it, against its parent's
/// frame in @p unkeyed: a clip that keys neither it nor its limb (one whose
/// track sets leave the legs out) then plays them together. Its `local` stays
/// the bind, which the stage reads a goal's turn against.
void DeclareControlRest(wem::Model& owner, u32 control, const Matrix44f& world, std::span<const Matrix44f> unkeyed) {
    const u32 parent = owner.nodes.nodes[control].parent;
    const wem::Transform rest =
        wem::FromMatrix(parent < unkeyed.size() ? world * Matrix44f::inverse(unkeyed[parent]) : world);
    const Vector3f place = rest.translation;
    const Quaternion turn = rest.rotation.normalized();
    for (const wem::Channel which : {wem::Channel::Translation, wem::Channel::Rotation}) {
        wem::AnimChannel channel;
        channel.id = owner.animChannels.nextFreeId();
        channel.target.kind = wem::TrackTarget::Kind::Node;
        channel.target.node = control;
        channel.target.channel = which;
        const bool turned = which == wem::Channel::Rotation;
        channel.valueType = turned ? wem::geom::AttrType::Quat : wem::geom::AttrType::F32x3;
        const u8* bytes = turned ? reinterpret_cast<const u8*>(&turn) : reinterpret_cast<const u8*>(&place);
        channel.initValue.assign(bytes, bytes + (turned ? sizeof(Quaternion) : sizeof(Vector3f)));
        owner.animChannels.add(channel);
    }
}

/// A control that holds @p joint: the rig's Goal, named after the joint,
/// standing on it at @p rest, and declared there where nothing keys it.
u32 AddHeldControl(wem::Model& owner, u32 joint, const char* goalName, std::span<const Matrix44f> rest,
                   std::span<const Matrix44f> unkeyed) {
    // A copy: adding a control may move the nodes.
    const std::string name = owner.nodes.nodes[joint].name + " " + goalName;
    const u32 control = AddControl(owner, joint, wem::RigRole::Goal, name, OriginOf(rest[joint]));
    if (joint < unkeyed.size())
        DeclareControlRest(owner, control, unkeyed[joint], unkeyed);
    return control;
}

/// @p stage put ahead of the first physics stage, its weight declared.
void InsertIkStage(wem::Model& owner, wem::PoseStage stage) {
    const auto at = std::find_if(owner.poseStages.begin(), owner.poseStages.end(),
                                 [](const wem::PoseStage& s) { return wem::IsPhysicsStage(s.kind); });
    DeclareWeight(owner, stage);
    owner.poseStages.insert(at, std::move(stage));
}

/// A @p kind stage over @p driven, reading a new goal at its End and, where the
/// kind reads them, a pole off its knee (EDIT_MODE_LIMB_IK_DESIGN.md §5.1) or
/// the controls that hold its joints (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.2). IK
/// starts off (§3.1).
void AddIkStage(wem::Model& owner, wem::StageKind kind, std::vector<u32> driven, const char* goalName,
                const char* poleName, std::span<const Matrix44f> unkeyed) {
    const wem::IkTraits& traits = *wem::IkTraitsOf(kind);
    const u32 end = driven.back();
    // A copy: adding a control may move the nodes.
    const std::string endName = owner.nodes.nodes[end].name;
    wem::PoseStage stage;
    stage.id = NextStageId(owner);
    stage.name = endName;
    stage.kind = kind;
    stage.driven = std::move(driven);
    stage.restWeight = 0.0f;
    // A goal made now turns the End too (EDIT_MODE_ANIMATION_NEXT_PLAN.md Q2),
    // but a chain held along its length: its tip bends with it until asked.
    stage.orient = traits.endTurn && traits.maxInner == 0;
    const std::vector<Matrix44f> rest = wem::RestFrames(owner.nodes);
    const u32 goal = AddHeldControl(owner, end, goalName, rest, unkeyed);
    stage.targets = {goal};
    if (traits.pole) {
        const u32 pole =
            AddControl(owner, end, wem::RigRole::Pole, endName + " " + poleName, PolePlace(owner.nodes, rest, stage));
        stage.targets.push_back(pole);
        if (end < unkeyed.size()) {
            Matrix44f off = unkeyed[end];
            const Vector3f place = PolePlace(owner.nodes, unkeyed, stage);
            off.data[3][0] = place.x;
            off.data[3][1] = place.y;
            off.data[3][2] = place.z;
            DeclareControlRest(owner, pole, off, unkeyed);
        }
    }
    if (traits.maxInner > 0) {
        const u32 controls = std::clamp<u32>(wem::SplineControlsFor(static_cast<u32>(stage.driven.size())),
                                             traits.minInner + 1u, traits.maxInner + 1u);
        stage.holds = wem::SpreadHolds(owner.nodes, stage.driven, controls - 1);
        for (const u32 held : stage.holds)
            stage.targets.push_back(AddHeldControl(owner, stage.driven[held], goalName, rest, unkeyed));
    }
    InsertIkStage(owner, std::move(stage));
}

/// A control of @p stage's that the editor made, with where it rests with the
/// chain at @p frames (`wem::IkControlsFor`): the goal on the End, or out on
/// its line of sight, turned as the End rests in the tree; the pole off the
/// knee; a control that holds a joint on it.
struct ControlRest {
    u32 node = wem::kInvalidNode;
    Vector3f place;
    Quaternion turn;
};

std::vector<ControlRest> ControlRestsOf(const wem::NodeTree& tree, std::span<const Matrix44f> frames,
                                        const wem::PoseStage& stage) {
    std::vector<ControlRest> out;
    if (!wem::IkReady(tree, stage) || frames.size() < tree.size())
        return out;
    const u32 end = stage.driven.back();
    const u32 goal = wem::IkGoalOf(tree, stage);
    const u32 pole = wem::IkPoleOf(tree, stage);
    const wem::IkControls at = wem::IkControlsFor(tree, frames, stage);
    const Quaternion turn = tree.worldBind(end).rotation.normalized();
    if (tree.nodes[goal].rig.role == wem::RigRole::Goal && at.goal)
        out.push_back(ControlRest{goal, *at.goal, turn});
    if (pole != wem::kInvalidNode && tree.nodes[pole].rig.role == wem::RigRole::Pole)
        out.push_back(ControlRest{pole, PolePlace(tree, frames, stage), turn});
    const std::vector<u32> inner = wem::IkInnerOf(tree, stage);
    const std::vector<u32> held = wem::IkHeldJoints(tree, stage);
    for (usize k = 0; k < inner.size() && k < held.size() && k < at.inner.size(); ++k)
        if (tree.nodes[inner[k]].rig.role == wem::RigRole::Goal)
            out.push_back(
                ControlRest{inner[k], at.inner[k], tree.worldBind(stage.driven[held[k]]).rotation.normalized()});
    return out;
}

/// @p stage's controls put where they rest with its chain at @p frames, those
/// not there already; their states join @p edit. Whether any moved.
bool PlaceControls(wem::NodeTree& tree, std::span<const Matrix44f> frames, const wem::PoseStage& stage,
                   NodeRestEdit& edit) {
    f32 length = 0.0f;
    for (usize j = 1; j < stage.driven.size(); ++j)
        length += (OriginOf(frames[stage.driven[j]]) - OriginOf(frames[stage.driven[j - 1]])).length();
    bool wrote = false;
    for (const ControlRest& rest : ControlRestsOf(tree, frames, stage)) {
        const wem::Transform was = tree.worldBind(rest.node);
        const bool turned = tree.rig != wem::RigConvention::PivotRelative &&
                            1.0f - std::abs(was.rotation.normalized().dot(rest.turn)) > 1e-7f;
        if ((OriginOf(frames[rest.node]) - rest.place).length() <= 1e-5f * std::max(length, 1.0f) && !turned)
            continue;
        // A control the edit moved already (with the figure's root) keeps
        // its state before and takes the one after.
        const usize in = static_cast<usize>(
            std::find_if(edit.before.begin(), edit.before.end(),
                         [&](const NodeRestState& state) { return state.node == rest.node; }) -
            edit.before.begin());
        const bool fresh = in == edit.before.size();
        if (fresh)
            edit.before.push_back(CaptureNodeRest(tree, rest.node));
        PlaceControl(tree, rest.node, rest.place, rest.turn);
        if (fresh)
            edit.after.push_back(CaptureNodeRest(tree, rest.node));
        else
            edit.after[in] = CaptureNodeRest(tree, rest.node);
        wrote = true;
    }
    return wrote;
}

} // namespace

StageEdit AddIkFromRig(wem::Document& document, u32 model, const char* goalName, const char* poleName) {
    if (model >= document.models.size())
        return {};
    StageState before = CaptureStages(document, model, false, true);
    const std::vector<Matrix44f> unkeyed = UnkeyedFrames(document, model);
    wem::Model& owner = document.models[model];
    const u32 count = owner.nodes.size();
    bool added = false;
    for (u32 end = 0; end < count; ++end) {
        if (owner.nodes.nodes[end].removed || owner.nodes.nodes[end].rig.role != wem::RigRole::End)
            continue;
        const std::optional<wem::Limb> limb = wem::LimbOf(owner.nodes, end);
        if (!limb || limb->upper == wem::kInvalidNode || limb->lower == wem::kInvalidNode || LimbStaged(owner, end))
            continue;
        AddIkStage(owner, wem::StageKind::LimbIk, {limb->upper, limb->lower, limb->end}, goalName, poleName, unkeyed);
        added = true;
    }
    if (!added)
        return {};
    return FinishStages(document, model, std::move(before));
}

namespace {

/// The run of joints above @p end, top first: as far up as `wem::ChainAbove`
/// climbs while each joint carries the one below and no other (twist bones,
/// pads and props aside), so a tail's run stops where it leaves the body
/// (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.5). And under a limb the record names:
/// a toe's run leaves the leg to its own IK.
std::vector<u32> RunAbove(const wem::NodeTree& tree, u32 end, u32 most) {
    const std::vector<u32> above = wem::ChainAbove(tree, end, most);
    const auto alone = [&](u32 joint, u32 below) {
        // The child of `joint` on the way down to `below`.
        u32 via = below;
        for (u32 steps = 0; via < tree.size() && tree.nodes[via].parent != joint && steps <= tree.size(); ++steps)
            via = tree.nodes[via].parent;
        for (u32 n = 0; n < tree.size(); ++n) {
            const wem::Node& node = tree.nodes[n];
            if (n == via || node.removed || node.parent != joint ||
                (node.kind != wem::NodeKind::Bone && node.kind != wem::NodeKind::Helper))
                continue;
            const wem::RigRole role = node.rig.role;
            if (role != wem::RigRole::Twist && role != wem::RigRole::Pad && role != wem::RigRole::Prop &&
                !wem::IsAuthoringRole(role))
                return false;
        }
        return true;
    };
    usize from = above.size();
    for (u32 below = end; from > 0 && !wem::LimbOf(tree, above[from - 1]) && alone(above[from - 1], below); --from)
        below = above[from - 1];
    return std::vector<u32>(above.begin() + static_cast<std::ptrdiff_t>(from), above.end());
}

/// The chain *Add IK* makes for @p node, top first, and its kind; empty where
/// it makes none.
std::vector<u32> NewIkChain(const wem::Model& owner, u32 node, wem::StageKind& kind) {
    const wem::NodeTree& tree = owner.nodes;
    kind = wem::StageKind::LimbIk;
    if (node >= tree.size())
        return {};
    if (const std::optional<wem::Limb> limb = wem::LimbOf(tree, node);
        limb && limb->upper != wem::kInvalidNode && limb->lower != wem::kInvalidNode) {
        if (LimbStaged(owner, limb->end))
            return {};
        return {limb->upper, limb->lower, limb->end};
    }
    const wem::Node& end = tree.nodes[node];
    if (end.removed || (end.kind != wem::NodeKind::Bone && end.kind != wem::NodeKind::Helper) ||
        wem::IsAuthoringRole(end.rig.role) || IkDriven(owner, node))
        return {};
    // A tail's tip, a tentacle's: the whole run above it, held along its
    // length, when that is long enough to hold.
    const wem::IkTraits& held = *wem::IkTraitsOf(wem::StageKind::SplineIk);
    if (std::vector<u32> run = RunAbove(tree, node, held.maxJoints - 1u); run.size() + 1 >= held.minJoints) {
        run.push_back(node);
        kind = wem::StageKind::SplineIk;
        return run;
    }
    // Any End with two joints above it (§5.3).
    std::vector<u32> chain = wem::ChainAbove(tree, node, 2);
    if (chain.size() < 2)
        return {};
    chain.push_back(node);
    if (!FlatAtRest(tree, node))
        kind = wem::StageKind::ChainIk;
    return chain;
}

} // namespace

bool CanAddIk(const wem::Document& document, u32 model, u32 node) {
    wem::StageKind kind;
    return model < document.models.size() && !NewIkChain(document.models[model], node, kind).empty();
}

StageEdit AddIkForLimb(wem::Document& document, u32 model, u32 node, const char* goalName, const char* poleName) {
    if (model >= document.models.size())
        return {};
    wem::Model& owner = document.models[model];
    wem::StageKind kind;
    std::vector<u32> chain = NewIkChain(owner, node, kind);
    if (chain.empty())
        return {};
    StageState before = CaptureStages(document, model, false, true);
    AddIkStage(owner, kind, std::move(chain), goalName, poleName, UnkeyedFrames(document, model));
    return FinishStages(document, model, std::move(before));
}

std::vector<u32> IkChainTops(const wem::Document& document, u32 model, u32 index) {
    if (!ValidStage(document, model, index))
        return {};
    const wem::Model& owner = document.models[model];
    const wem::PoseStage& stage = owner.poseStages[index];
    const wem::IkTraits* traits = wem::IkTraitsOf(stage.kind);
    if (traits == nullptr || stage.driven.empty() || stage.driven.back() >= owner.nodes.size())
        return {};
    const std::vector<u32> above = wem::ChainAbove(owner.nodes, stage.driven.back(), traits->maxJoints - 1u);
    std::vector<u32> out;
    // A kind that turns one joint may run from its End alone.
    if (traits->minJoints <= 1)
        out.push_back(stage.driven.back());
    for (usize joints = std::max<usize>(traits->minJoints, 2); joints - 1 <= above.size(); ++joints)
        out.push_back(above[above.size() - (joints - 1)]);
    return out;
}

std::vector<u32> IkChainFrom(const wem::Document& document, u32 model, u32 index, u32 top) {
    const std::vector<u32> tops = IkChainTops(document, model, index);
    if (std::find(tops.begin(), tops.end(), top) == tops.end())
        return {};
    const wem::Model& owner = document.models[model];
    const wem::PoseStage& stage = owner.poseStages[index];
    const u32 end = stage.driven.back();
    if (stage.kind == wem::StageKind::LimbIk)
        if (const std::optional<wem::Limb> limb = wem::LimbOf(owner.nodes, end);
            limb && limb->end == end && limb->upper == top && limb->lower != wem::kInvalidNode)
            return {limb->upper, limb->lower, limb->end};
    std::vector<u32> above = wem::ChainAbove(owner.nodes, end, wem::IkTraitsOf(stage.kind)->maxJoints - 1u);
    std::vector<u32> out(std::find(above.begin(), above.end(), top), above.end());
    out.push_back(end);
    return out;
}

StageEdit AddIkPole(wem::Document& document, u32 model, u32 index, const char* poleName) {
    if (!ValidStage(document, model, index))
        return {};
    wem::Model& owner = document.models[model];
    const wem::PoseStage stage = owner.poseStages[index];
    const wem::IkTraits* traits = wem::IkTraitsOf(stage.kind);
    if (traits == nullptr || !traits->pole || !wem::IkReady(owner.nodes, stage) ||
        wem::IkPoleOf(owner.nodes, stage) != wem::kInvalidNode)
        return {};
    StageState before = CaptureStages(document, model, false, true);
    const u32 end = stage.driven.back();
    const std::string endName = owner.nodes.nodes[end].name;
    const Vector3f place = PolePlace(owner.nodes, wem::RestFrames(owner.nodes), stage);
    const u32 pole = AddControl(owner, end, wem::RigRole::Pole, endName + " " + poleName, place);
    std::vector<u32>& targets = owner.poseStages[index].targets;
    targets.resize(1);
    targets.push_back(pole);
    return FinishStages(document, model, std::move(before));
}

StageEdit SetIkHolds(wem::Document& document, u32 model, u32 index, std::span<const u32> holds, const char* goalName,
                     std::vector<u32>* dropped) {
    if (!ValidStage(document, model, index))
        return {};
    wem::Model& owner = document.models[model];
    const wem::PoseStage was = owner.poseStages[index];
    const wem::IkTraits* traits = wem::IkTraitsOf(was.kind);
    if (traits == nullptr || traits->maxInner == 0 || was.targets.empty() ||
        was.targets.front() >= owner.nodes.size() || holds.size() < traits->minInner ||
        holds.size() > traits->maxInner || holds.size() + 2 > was.driven.size())
        return {};
    for (usize k = 0; k < holds.size(); ++k)
        if (holds[k] < 1 || holds[k] + 1 >= was.driven.size() || (k > 0 && holds[k] <= holds[k - 1]))
            return {};
    const std::vector<u32> held = wem::IkHeldJoints(owner.nodes, was);
    StageState before = CaptureStages(document, model, false, true);
    const std::vector<Matrix44f> unkeyed = UnkeyedFrames(document, model);
    const std::vector<Matrix44f> rest = wem::RestFrames(owner.nodes);
    std::vector<u32> targets{was.targets.front()};
    for (usize k = 0; k < holds.size(); ++k) {
        const u32 joint = was.driven[holds[k]];
        if (k + 1 >= was.targets.size() || was.targets[k + 1] >= owner.nodes.size()) {
            targets.push_back(AddHeldControl(owner, joint, goalName, rest, unkeyed));
            continue;
        }
        const u32 kept = was.targets[k + 1];
        // One the editor made is named after the joint it holds.
        if (owner.nodes.nodes[kept].rig.role == wem::RigRole::Goal && (k >= held.size() || held[k] != holds[k]))
            owner.nodes.nodes[kept].name = owner.nodes.nodes[joint].name + " " + goalName;
        targets.push_back(kept);
    }
    if (dropped)
        for (usize k = holds.size() + 1; k < was.targets.size(); ++k)
            if (was.targets[k] < owner.nodes.size() && wem::IsAuthoringRole(owner.nodes.nodes[was.targets[k]].rig.role))
                dropped->push_back(was.targets[k]);
    wem::PoseStage& stage = owner.poseStages[index];
    stage.targets = std::move(targets);
    stage.holds.assign(holds.begin(), holds.end());
    return FinishStages(document, model, std::move(before));
}

namespace {

/// The chain *Add Aim* makes for @p node, top first: a Head with the Neck
/// joints above it and the Spine joint they hang from, by role; any other
/// joint alone. Empty where it makes none.
std::vector<u32> NewAimChain(const wem::Model& owner, u32 node) {
    const wem::NodeTree& tree = owner.nodes;
    if (node >= tree.size())
        return {};
    const wem::Node& end = tree.nodes[node];
    if (end.removed || (end.kind != wem::NodeKind::Bone && end.kind != wem::NodeKind::Helper) ||
        wem::IsAuthoringRole(end.rig.role) || IkDriven(owner, node))
        return {};
    std::vector<u32> chain{node};
    if (end.rig.role != wem::RigRole::Head)
        return chain;
    const usize most = wem::IkTraitsOf(wem::StageKind::AimIk)->maxJoints;
    for (u32 up = end.parent, steps = 0; up < tree.size() && chain.size() < most && steps <= tree.size();
         up = tree.nodes[up].parent, ++steps) {
        const wem::RigRole role = tree.nodes[up].rig.role;
        if (role != wem::RigRole::Neck && role != wem::RigRole::Spine)
            break;
        chain.push_back(up);
        if (role == wem::RigRole::Spine)
            break;
    }
    std::reverse(chain.begin(), chain.end());
    return chain;
}

} // namespace

bool CanAddAim(const wem::Document& document, u32 model, u32 node) {
    return model < document.models.size() && !NewAimChain(document.models[model], node).empty();
}

StageEdit AddAim(wem::Document& document, u32 model, u32 node, const char* targetName) {
    if (model >= document.models.size())
        return {};
    wem::Model& owner = document.models[model];
    std::vector<u32> chain = NewAimChain(owner, node);
    if (chain.empty())
        return {};
    StageState before = CaptureStages(document, model, false, true);
    const std::vector<Matrix44f> unkeyed = UnkeyedFrames(document, model);
    const std::vector<Matrix44f> rest = wem::RestFrames(owner.nodes);
    // A copy: adding a control may move the nodes.
    const std::string endName = owner.nodes.nodes[node].name;
    wem::PoseStage stage;
    stage.id = NextStageId(owner);
    stage.name = endName;
    stage.kind = wem::StageKind::AimIk;
    stage.driven = std::move(chain);
    stage.restWeight = 0.0f;
    // The line of sight: the figure's forward, +X, as the End's rest frame
    // has it.
    const Vector3f forward{1, 0, 0};
    stage.axis = wem::FromMatrix(rest[node]).rotation.normalized().inverse().rotate_vector(forward);
    // Each joint above the End takes half an even share of the turn (§6.2).
    stage.jointStiffness.assign(stage.driven.size() - 1, 0.5f);
    const Vector3f place = OriginOf(rest[node]) + forward * (0.25f * RigHeight(owner.nodes));
    const u32 target = AddControl(owner, node, wem::RigRole::Goal, endName + " " + targetName, place);
    stage.targets = {target};
    if (node < unkeyed.size())
        if (const std::optional<Vector3f> out = wem::IkControlsFor(owner.nodes, unkeyed, stage).goal) {
            Matrix44f at = unkeyed[node];
            at.data[3][0] = out->x;
            at.data[3][1] = out->y;
            at.data[3][2] = out->z;
            DeclareControlRest(owner, target, at, unkeyed);
        }
    InsertIkStage(owner, std::move(stage));
    return FinishStages(document, model, std::move(before));
}

u32 IkControlParent(const wem::NodeTree& tree) {
    for (u32 n = 0; n < tree.size(); ++n) {
        if (tree.nodes[n].removed || tree.nodes[n].rig.role != wem::RigRole::Body)
            continue;
        u32 top = n;
        for (u32 up = tree.nodes[n].parent, steps = 0; up < tree.size() && up != top && steps < tree.size();
             up = tree.nodes[up].parent, ++steps)
            top = up;
        return top != n ? top : wem::kInvalidNode;
    }
    return wem::kInvalidNode;
}

bool IsIkControl(const wem::Model& owner, u32 node) {
    const wem::NodeTree& tree = owner.nodes;
    if (node >= tree.size() || !wem::IsAuthoringRole(tree.nodes[node].rig.role))
        return false;
    return std::any_of(owner.poseStages.begin(), owner.poseStages.end(), [&](const wem::PoseStage& stage) {
        const std::vector<u32> controls = wem::IkControlNodes(tree, stage);
        return std::find(controls.begin(), controls.end(), node) != controls.end();
    });
}

void FollowIkControlRests(wem::Document& document, u32 model, NodeRestEdit& edit) {
    if (model >= document.models.size() || edit.empty())
        return;
    wem::Model& owner = document.models[model];
    wem::NodeTree& tree = owner.nodes;
    const auto same = [](const wem::Transform& a, const wem::Transform& b) {
        return a.translation == b.translation && a.rotation == b.rotation && a.scale == b.scale;
    };
    std::vector<bool> moved(tree.size(), false);
    bool any = false;
    for (usize i = 0; i < edit.before.size() && i < edit.after.size(); ++i) {
        const u32 node = edit.before[i].node;
        if (node < tree.size() &&
            (edit.before[i].pivot != edit.after[i].pivot || !same(edit.before[i].local, edit.after[i].local)))
            moved[node] = any = true;
    }
    if (!any)
        return;
    const std::vector<Matrix44f> frames = wem::RestFrames(tree);
    bool wrote = false;
    for (const wem::PoseStage& stage : owner.poseStages) {
        if (!wem::IkReady(tree, stage))
            continue;
        // A joint of the chain, or a node above it, moved.
        bool follows = false;
        for (u32 at = stage.driven.back(), steps = 0; at < tree.size() && steps <= tree.size() && !follows;
             at = tree.nodes[at].parent, ++steps)
            follows = moved[at];
        if (follows)
            wrote = PlaceControls(tree, frames, stage, edit) || wrote;
    }
    if (wrote)
        edit.drawsNothing = false;
}

void PlaceIkControls(wem::Document& document, u32 model, u32 index, NodeRestEdit& edit) {
    if (!ValidStage(document, model, index))
        return;
    wem::Model& owner = document.models[model];
    if (PlaceControls(owner.nodes, wem::RestFrames(owner.nodes), owner.poseStages[index], edit))
        edit.drawsNothing = false;
}

void IkControlRestsAt(const wem::Model& owner, std::vector<wem::Transform>& rest) {
    const wem::NodeTree& tree = owner.nodes;
    if (rest.size() != tree.size())
        return;
    std::vector<Matrix44f> frames(rest.size());
    for (usize n = 0; n < rest.size(); ++n) {
        wem::Transform frame = rest[n];
        frame.scale = Vector3f{1, 1, 1};
        frames[n] = wem::ToMatrix(frame);
    }
    for (const wem::PoseStage& stage : owner.poseStages)
        for (const ControlRest& control : ControlRestsOf(tree, frames, stage)) {
            rest[control.node].translation = control.place;
            rest[control.node].rotation = Quaternion{0, 0, 0, 1};
        }
}

} // namespace whiteout::flakes::edit
