#include "edit/pose_stage_edits.h"

#include "edit/edit_units.h"
#include "edit/ik_control_rests.h"
#include "edit/ik_curve.h"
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
    // What an older file calls a chain held along its length is a Chain now.
    if (kind == wem::StageKind::NChainIk)
        return false;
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

/// The @p k th control of the curve @p end's chain lies along
/// (EDIT_MODE_IK_SOLVERS_DESIGN.md §14.4): the rig's Goal, standing at
/// @p place, and declared at @p loose where nothing keys it.
u32 AddCurveControl(wem::Model& owner, u32 end, usize k, const char* goalName, const Vector3f& place,
                    const Vector3f* loose, std::span<const Matrix44f> unkeyed) {
    // A copy: adding a control may move the nodes.
    const std::string name = CurveControlName(owner.nodes.nodes[end].name, goalName, k);
    const u32 control = AddControl(owner, end, wem::RigRole::Goal, name, place);
    if (loose != nullptr && end < unkeyed.size()) {
        Matrix44f off = unkeyed[end];
        off.data[3][0] = loose->x;
        off.data[3][1] = loose->y;
        off.data[3][2] = loose->z;
        DeclareControlRest(owner, control, off, unkeyed);
    }
    return control;
}

/// @p stage put ahead of the first physics stage, its weight declared.
void InsertIkStage(wem::Model& owner, wem::PoseStage stage) {
    const auto at = std::find_if(owner.poseStages.begin(), owner.poseStages.end(),
                                 [](const wem::PoseStage& s) { return wem::IsPhysicsStage(s.kind); });
    DeclareWeight(owner, stage);
    owner.poseStages.insert(at, std::move(stage));
}

/// A @p kind setup over @p chain as *Add IK* makes it: as many controls as
/// `wem::IkControlCountFor` gives, spread along it; a pole where the kind
/// reads one; an Aim's joints above its End each half stiff (§6.2).
IkSetup DefaultSetup(const wem::NodeTree& tree, wem::StageKind kind, std::vector<u32> chain) {
    const wem::IkTraits& traits = *wem::IkTraitsOf(kind);
    IkSetup setup;
    setup.kind = kind;
    setup.chain = std::move(chain);
    const u32 joints = static_cast<u32>(setup.chain.size());
    const u32 inner = traits.maxInner > 0 ? wem::IkControlCountFor(kind, joints) - 1u : 0u;
    if (traits.holdsJoints)
        setup.holds = wem::SpreadHolds(tree, setup.chain, inner);
    else
        setup.holds.assign(inner, 0u);
    setup.pole = traits.pole;
    // A goal made now turns the End too (EDIT_MODE_ANIMATION_NEXT_PLAN.md Q2),
    // but a chain with controls along its length: its tip bends with it until
    // asked.
    setup.orient = traits.endTurn && inner == 0;
    if (!traits.reaches && joints > 1)
        setup.jointStiffness.assign(joints - 1, 0.5f);
    const wem::PoseStage defaults;
    setup.aimLimit = defaults.aimLimit;
    setup.give = defaults.give;
    return setup;
}

/// @p setup's stage over its chain, reading a new goal at its End and, as it
/// asks, a pole off its knee (EDIT_MODE_LIMB_IK_DESIGN.md §5.1), the controls
/// that hold its joints (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.2) or the points of
/// the curve it lies along (§14.4); an Aim's target out along the figure's
/// forward (§6.3). IK starts off (§3.1).
void AddIkStage(wem::Model& owner, const IkSetup& setup, const char* goalName, const char* poleName,
                std::span<const Matrix44f> unkeyed) {
    const wem::IkTraits& traits = *wem::IkTraitsOf(setup.kind);
    const u32 end = setup.chain.back();
    // A copy: adding a control may move the nodes.
    const std::string endName = owner.nodes.nodes[end].name;
    wem::PoseStage stage;
    stage.id = NextStageId(owner);
    stage.name = endName;
    stage.kind = setup.kind;
    stage.driven = setup.chain;
    stage.restWeight = 0.0f;
    stage.orient = traits.endTurn && setup.orient;
    stage.alongCurve = stage.orient && setup.kind == wem::StageKind::SplineIk && setup.alongCurve;
    stage.jointStiffness = setup.jointStiffness;
    stage.aimLimit = setup.aimLimit;
    stage.give = setup.give;
    stage.steadyFacing = true;
    const std::vector<Matrix44f> rest = wem::RestFrames(owner.nodes);
    if (!traits.reaches) {
        // The line of sight: the figure's forward, +X, as the End's rest frame
        // has it.
        const Vector3f forward{1, 0, 0};
        stage.axis = wem::FromMatrix(rest[end]).rotation.normalized().inverse().rotate_vector(forward);
        const Vector3f place = OriginOf(rest[end]) + forward * (0.25f * RigHeight(owner.nodes));
        const u32 target = AddControl(owner, end, wem::RigRole::Goal, endName + " " + goalName, place);
        stage.targets = {target};
        if (end < unkeyed.size())
            if (const std::optional<Vector3f> out = wem::IkControlsFor(owner.nodes, unkeyed, stage).goal) {
                Matrix44f at = unkeyed[end];
                at.data[3][0] = out->x;
                at.data[3][1] = out->y;
                at.data[3][2] = out->z;
                DeclareControlRest(owner, target, at, unkeyed);
            }
        InsertIkStage(owner, std::move(stage));
        return;
    }
    const u32 goal = AddHeldControl(owner, end, goalName, rest, unkeyed);
    stage.targets = {goal};
    if (traits.pole && setup.pole) {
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
    const u32 inner = static_cast<u32>(setup.holds.size());
    if (inner > 0) {
        if (traits.holdsJoints) {
            stage.holds = setup.holds;
            for (const u32 held : stage.holds)
                stage.targets.push_back(AddHeldControl(owner, stage.driven[held], goalName, rest, unkeyed));
        } else {
            const std::vector<Vector3f> places = CurvePlaces(rest, stage.driven, inner);
            const std::vector<Vector3f> loose =
                end < unkeyed.size() ? CurvePlaces(unkeyed, stage.driven, inner) : std::vector<Vector3f>{};
            for (usize k = 0; k < places.size(); ++k)
                stage.targets.push_back(AddCurveControl(owner, end, k, goalName, places[k],
                                                        k < loose.size() ? &loose[k] : nullptr, unkeyed));
        }
    }
    InsertIkStage(owner, std::move(stage));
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
        AddIkStage(owner, DefaultSetup(owner.nodes, wem::StageKind::LimbIk, {limb->upper, limb->lower, limb->end}),
                   goalName, poleName, unkeyed);
        added = true;
    }
    if (!added)
        return {};
    return FinishStages(document, model, std::move(before));
}

namespace {

/// The run of joints above @p end, top first: as far up as `wem::ChainAbove`
/// climbs while each joint carries the one below and no other chain (twist
/// bones, pads and props aside), so a tail's run stops where it leaves the body
/// (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.5). A classic rig hangs a mesh bone, a
/// joint that carries none, off every joint of a tail (§14.4): where @p end
/// carries one, those off the joints above it that the record gives no role
/// are no chain. An HD rig's face hangs so from the joint under its head, and
/// ends a helmet tail's run as before. And under a limb the record names: a
/// toe's run leaves the leg to its own IK.
std::vector<u32> RunAbove(const wem::NodeTree& tree, u32 end, u32 most) {
    const std::vector<u32> above = wem::ChainAbove(tree, end, most);
    const auto carries = [&](u32 joint) {
        for (u32 n = 0; n < tree.size(); ++n)
            if (!tree.nodes[n].removed && tree.nodes[n].parent == joint && wem::IsJoint(tree, n))
                return true;
        return false;
    };
    bool meshes = false;
    for (u32 n = 0; n < tree.size() && !meshes; ++n)
        meshes = !tree.nodes[n].removed && tree.nodes[n].parent == end && wem::IsJoint(tree, n) && !carries(n);
    const auto alone = [&](u32 joint, u32 below) {
        const bool bare = meshes && tree.nodes[joint].rig.role == wem::RigRole::None;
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
                !wem::IsAuthoringRole(role) && (!bare || carries(n)))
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
    // A tail's tip, a tentacle's: the whole run above it, of four joints or
    // more. Five lie along a curve (EDIT_MODE_IK_SOLVERS_DESIGN.md §14.4). Four
    // take two controls either way, and a curve through so few strays far from
    // what a wing or a leg plays (§14.6): those keep it, under a Chain whose
    // second control holds a joint.
    constexpr usize kHeldRun = 4;
    constexpr usize kCurveRun = 5;
    const wem::IkTraits& curve = *wem::IkTraitsOf(wem::StageKind::SplineIk);
    if (std::vector<u32> run = RunAbove(tree, node, curve.maxJoints - 1u); run.size() + 1 >= kHeldRun) {
        run.push_back(node);
        kind = run.size() >= kCurveRun ? wem::StageKind::SplineIk : wem::StageKind::ChainIk;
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
    AddIkStage(owner, DefaultSetup(owner.nodes, kind, std::move(chain)), goalName, poleName,
               UnkeyedFrames(document, model));
    return FinishStages(document, model, std::move(before));
}

namespace {

/// The joints a @p traits chain ending at @p end may run from, nearest the End
/// first.
std::vector<u32> TopsFor(const wem::NodeTree& tree, u32 end, const wem::IkTraits& traits) {
    if (end >= tree.size())
        return {};
    const std::vector<u32> above = wem::ChainAbove(tree, end, traits.maxJoints - 1u);
    std::vector<u32> out;
    // A kind that turns one joint may run from its End alone.
    if (traits.minJoints <= 1)
        out.push_back(end);
    for (usize joints = std::max<usize>(traits.minJoints, 2); joints - 1 <= above.size(); ++joints)
        out.push_back(above[above.size() - (joints - 1)]);
    return out;
}

/// The @p kind chain from @p top down to @p end, top first: from the Upper of
/// a limb the record names, a Limb's is that limb, its Hock riding. Empty for a
/// top `TopsFor` does not list.
std::vector<u32> ChainFrom(const wem::NodeTree& tree, u32 end, wem::StageKind kind, u32 top) {
    const wem::IkTraits* traits = wem::IkTraitsOf(kind);
    if (traits == nullptr)
        return {};
    const std::vector<u32> tops = TopsFor(tree, end, *traits);
    if (std::find(tops.begin(), tops.end(), top) == tops.end())
        return {};
    if (kind == wem::StageKind::LimbIk)
        if (const std::optional<wem::Limb> limb = wem::LimbOf(tree, end);
            limb && limb->end == end && limb->upper == top && limb->lower != wem::kInvalidNode)
            return {limb->upper, limb->lower, limb->end};
    std::vector<u32> above = wem::ChainAbove(tree, end, traits->maxJoints - 1u);
    std::vector<u32> out(std::find(above.begin(), above.end(), top), above.end());
    out.push_back(end);
    return out;
}

} // namespace

std::vector<u32> IkChainTops(const wem::Document& document, u32 model, u32 index) {
    if (!ValidStage(document, model, index))
        return {};
    const wem::Model& owner = document.models[model];
    const wem::PoseStage& stage = owner.poseStages[index];
    const wem::IkTraits* traits = wem::IkTraitsOf(stage.kind);
    if (traits == nullptr || stage.driven.empty())
        return {};
    return TopsFor(owner.nodes, stage.driven.back(), *traits);
}

std::vector<u32> IkChainFrom(const wem::Document& document, u32 model, u32 index, u32 top) {
    if (!ValidStage(document, model, index))
        return {};
    const wem::PoseStage& stage = document.models[model].poseStages[index];
    if (stage.driven.empty())
        return {};
    return ChainFrom(document.models[model].nodes, stage.driven.back(), stage.kind, top);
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
    const u32 end = was.driven.back();
    // A curve's controls hold no joint: @p holds says how many there are.
    const u32 count = static_cast<u32>(holds.size());
    const std::vector<Vector3f> places = traits->holdsJoints ? std::vector<Vector3f>{} : CurvePlaces(rest, was.driven, count);
    const std::vector<Vector3f> loose = traits->holdsJoints || end >= unkeyed.size()
                                            ? std::vector<Vector3f>{}
                                            : CurvePlaces(unkeyed, was.driven, count);
    // A copy: adding a control may move the nodes.
    const std::string endName = owner.nodes.nodes[end].name;
    std::vector<u32> targets{was.targets.front()};
    for (usize k = 0; k < holds.size(); ++k) {
        const u32 joint = was.driven[holds[k]];
        if (k + 1 >= was.targets.size() || was.targets[k + 1] >= owner.nodes.size()) {
            targets.push_back(traits->holdsJoints
                                  ? AddHeldControl(owner, joint, goalName, rest, unkeyed)
                                  : AddCurveControl(owner, end, k, goalName, k < places.size() ? places[k] : OriginOf(rest[end]),
                                                    k < loose.size() ? &loose[k] : nullptr, unkeyed));
            continue;
        }
        const u32 kept = was.targets[k + 1];
        // One the editor made is named after the joint it holds, or numbered
        // along its curve. The stage's own holds say what it held: one that
        // was a curve's point held nothing.
        if (owner.nodes.nodes[kept].rig.role == wem::RigRole::Goal) {
            if (!traits->holdsJoints)
                owner.nodes.nodes[kept].name = CurveControlName(endName, goalName, k);
            // None held where the stage has more controls than its kind reads
            // (a Spline's made a Rope's).
            else if (k >= held.size() || was.holds.size() != held.size() || held[k] != holds[k])
                owner.nodes.nodes[kept].name = owner.nodes.nodes[joint].name + " " + goalName;
        }
        targets.push_back(kept);
    }
    if (dropped)
        for (usize k = holds.size() + 1; k < was.targets.size(); ++k)
            if (was.targets[k] < owner.nodes.size() && wem::IsAuthoringRole(owner.nodes.nodes[was.targets[k]].rig.role))
                dropped->push_back(was.targets[k]);
    wem::PoseStage& stage = owner.poseStages[index];
    stage.targets = std::move(targets);
    if (traits->holdsJoints)
        stage.holds.assign(holds.begin(), holds.end());
    else
        stage.holds.clear();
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
    AddIkStage(owner, DefaultSetup(owner.nodes, wem::StageKind::AimIk, std::move(chain)), targetName, "",
               UnkeyedFrames(document, model));
    return FinishStages(document, model, std::move(before));
}

namespace {

/// The End *Add IK* sets a chain up to end at for @p node: the End of the limb
/// the record names it a joint of, else @p node itself.
u32 SetupEnd(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return wem::kInvalidNode;
    if (const std::optional<wem::Limb> limb = wem::LimbOf(tree, node);
        limb && limb->upper != wem::kInvalidNode && limb->lower != wem::kInvalidNode)
        return limb->end;
    return node;
}

/// Whether an IK stage may end at @p end: a bone or a helper no IK stage
/// drives, and no control of one.
bool EndFree(const wem::Model& owner, u32 end) {
    if (end >= owner.nodes.size())
        return false;
    const wem::Node& node = owner.nodes.nodes[end];
    return !node.removed && (node.kind == wem::NodeKind::Bone || node.kind == wem::NodeKind::Helper) &&
           !wem::IsAuthoringRole(node.rig.role) && !IkDriven(owner, end);
}

/// Whether *Add IK* makes @p setup on @p owner as it stands.
bool SetupFits(const wem::Model& owner, const IkSetup& setup) {
    const wem::IkTraits* traits = wem::IkTraitsOf(setup.kind);
    if (traits == nullptr || setup.kind == wem::StageKind::NChainIk || setup.chain.empty() ||
        !EndFree(owner, setup.chain.back()) ||
        ChainFrom(owner.nodes, setup.chain.back(), setup.kind, setup.chain.front()) != setup.chain)
        return false;
    const usize joints = setup.chain.size();
    const usize inner = setup.holds.size();
    if (inner < traits->minInner || inner > traits->maxInner || (inner > 0 && inner + 2 > joints))
        return false;
    if (traits->holdsJoints)
        for (usize k = 0; k < inner; ++k)
            if (setup.holds[k] < 1 || setup.holds[k] + 1 >= joints || (k > 0 && setup.holds[k] <= setup.holds[k - 1]))
                return false;
    const usize stiff = setup.jointStiffness.size();
    return stiff == 0 || stiff == (traits->reaches ? joints : joints - 1);
}

} // namespace

std::optional<IkSetup> IkSetupFor(const wem::Document& document, u32 model, u32 node, wem::StageKind kind) {
    const wem::IkTraits* traits = wem::IkTraitsOf(kind);
    if (model >= document.models.size() || traits == nullptr || kind == wem::StageKind::NChainIk)
        return std::nullopt;
    const wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const u32 end = SetupEnd(tree, node);
    if (!EndFree(owner, end))
        return std::nullopt;
    wem::StageKind made = wem::StageKind::LimbIk;
    const std::vector<u32> madeChain = NewIkChain(owner, node, made);
    std::vector<u32> chain;
    if (!madeChain.empty() && made == kind) {
        chain = madeChain;
    } else if (kind == wem::StageKind::AimIk) {
        chain = NewAimChain(owner, end);
    } else if (kind == wem::StageKind::LimbIk) {
        // The limb the record names, else the two joints above (§5.3).
        const std::vector<u32> tops = TopsFor(tree, end, *traits);
        if (!tops.empty())
            chain = ChainFrom(tree, end, kind, tops.front());
    } else {
        // From where the chain *Add IK* makes runs, where the kind takes it;
        // else as long as it, or the shortest the kind takes.
        const std::vector<u32> tops = TopsFor(tree, end, *traits);
        if (tops.empty())
            return std::nullopt;
        u32 top = tops.front();
        if (!madeChain.empty()) {
            for (const u32 each : tops)
                if (ChainFrom(tree, end, kind, each).size() <= madeChain.size())
                    top = each;
            if (std::find(tops.begin(), tops.end(), madeChain.front()) != tops.end())
                top = madeChain.front();
        }
        chain = ChainFrom(tree, end, kind, top);
    }
    if (chain.size() < traits->minJoints || chain.size() > traits->maxJoints)
        return std::nullopt;
    return DefaultSetup(tree, kind, std::move(chain));
}

std::optional<IkSetup> BestIkSetup(const wem::Document& document, u32 model, u32 node) {
    if (model >= document.models.size())
        return std::nullopt;
    const wem::Model& owner = document.models[model];
    const u32 end = SetupEnd(owner.nodes, node);
    if (end < owner.nodes.size() && owner.nodes.nodes[end].rig.role == wem::RigRole::Head)
        if (std::optional<IkSetup> aim = IkSetupFor(document, model, node, wem::StageKind::AimIk))
            return aim;
    wem::StageKind made = wem::StageKind::LimbIk;
    if (!NewIkChain(owner, node, made).empty())
        if (std::optional<IkSetup> setup = IkSetupFor(document, model, node, made))
            return setup;
    return IkSetupFor(document, model, node, wem::StageKind::AimIk);
}

std::vector<u32> IkTopsFor(const wem::Document& document, u32 model, u32 end, wem::StageKind kind) {
    const wem::IkTraits* traits = wem::IkTraitsOf(kind);
    if (model >= document.models.size() || traits == nullptr)
        return {};
    return TopsFor(document.models[model].nodes, end, *traits);
}

IkSetup IkSetupFrom(const wem::Document& document, u32 model, IkSetup setup, u32 top) {
    if (model >= document.models.size() || setup.chain.empty())
        return setup;
    const wem::NodeTree& tree = document.models[model].nodes;
    std::vector<u32> chain = ChainFrom(tree, setup.chain.back(), setup.kind, top);
    if (chain.empty())
        return setup;
    IkSetup fresh = DefaultSetup(tree, setup.kind, std::move(chain));
    fresh.pole = setup.pole;
    fresh.orient = setup.orient;
    fresh.alongCurve = setup.alongCurve;
    fresh.aimLimit = setup.aimLimit;
    fresh.give = setup.give;
    return fresh;
}

StageEdit AddIk(wem::Document& document, u32 model, const IkSetup& setup, const char* goalName,
                const char* poleName) {
    if (model >= document.models.size() || !SetupFits(document.models[model], setup))
        return {};
    StageState before = CaptureStages(document, model, false, true);
    AddIkStage(document.models[model], setup, goalName, poleName, UnkeyedFrames(document, model));
    return FinishStages(document, model, std::move(before));
}

} // namespace whiteout::flakes::edit
