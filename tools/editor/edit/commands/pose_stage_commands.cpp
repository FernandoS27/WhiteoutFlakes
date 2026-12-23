// Pose stages as commands (MCP_NEXT_PLAN.md 5.4): added, removed, their
// sources, their offset, and IK from the rig, each one journal entry. A stage's
// own fields are record_set's.

#include "edit/commands/command_args.h"

#include "edit/anim_edits.h"
#include "edit/edit_session.h"
#include "edit/ik_goals.h"
#include "edit/node_edits.h"
#include "edit/pose_stage_edits.h"

#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/rigging/record.h>

#include <algorithm>
#include <optional>
#include <span>

namespace whiteout::flakes::edit::commands {

namespace {

/// The stage @p json's "stage" names: its index or its name.
std::optional<u32> StageArg(const EditSession& session, const json::Value& json, std::string& error) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const json::Value* given = json.find("stage");
    if (given && given->isNumber() && given->asNumber() >= 0 && given->asNumber() < model.poseStages.size())
        return given->asU32();
    if (given && given->isString())
        for (u32 i = 0; i < model.poseStages.size(); ++i)
            if (model.poseStages[i].name == given->asString())
                return i;
    error = "stage names no pose stage: give its index or name (scene_query {\"kind\":\"stages\"} lists them).";
    return std::nullopt;
}

json::Value Nodes(const EditSession& session, const std::vector<u32>& nodes) {
    json::Value list = json::Value::array();
    for (const u32 node : nodes)
        list.push(Str(node == wem::kInvalidNode ? std::string("world")
                                                : session.Handles().HandleOf(HandleKind::Node, node)));
    return list;
}

json::Value StageSummary(const EditSession& session, u32 index) {
    const wem::PoseStage& stage = session.Document().models[session.ModelIndex()].poseStages[index];
    json::Value out = json::Value::object();
    out.set("stage", Num(index));
    out.set("name", Str(stage.name));
    out.set("kind", Str(wem::ToString(stage.kind)));
    out.set("driven", Nodes(session, stage.driven));
    out.set("targets", Nodes(session, stage.targets));
    json::Value sources = json::Value::array();
    for (const wem::StageSource& source : stage.sources) {
        json::Value s = json::Value::object();
        s.set("id", Num(source.id));
        s.set("node", Nodes(session, {source.node}).at(0));
        s.set("weight", Num(source.weight));
        sources.push(std::move(s));
    }
    out.set("sources", std::move(sources));
    return out;
}

const char* EnglishName(wem::StageKind kind) {
    switch (kind) {
    case wem::StageKind::Position:
        return "Position";
    case wem::StageKind::Orientation:
        return "Orientation";
    case wem::StageKind::LookAt:
        return "Look At";
    case wem::StageKind::Link:
        return "Link";
    case wem::StageKind::LimbIk:
        return "Limb IK";
    case wem::StageKind::ChainIk:
    case wem::StageKind::NChainIk:
        return "Chain IK";
    case wem::StageKind::SplineIk:
        return "Spline IK";
    case wem::StageKind::RopeIk:
        return "Rope IK";
    case wem::StageKind::AimIk:
        return "Aim";
    case wem::StageKind::Spring:
        return "Spring";
    case wem::StageKind::Ragdoll:
        return "Ragdoll";
    case wem::StageKind::Sc2LegIk:
        return "Leg IK";
    case wem::StageKind::Sc2Turret:
        return "Turret";
    default:
        return "Cloth";
    }
}

CommandResult Committed(EditSession& session, StageEdit edit, u32 index, const std::string& done) {
    session.Commit(std::move(edit));
    CommandResult result;
    if (index < session.Document().models[session.ModelIndex()].poseStages.size())
        result.data = StageSummary(session, index);
    result.text = done;
    return result;
}

CommandResult StageAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const wem::StageKind kind = args.Enum("kind",
                                          {{"position", wem::StageKind::Position},
                                           {"orientation", wem::StageKind::Orientation},
                                           {"look_at", wem::StageKind::LookAt},
                                           {"link", wem::StageKind::Link},
                                           {"limb_ik", wem::StageKind::LimbIk},
                                           {"chain_ik", wem::StageKind::ChainIk},
                                           // What scripts written before the two were one call it.
                                           {"n_chain_ik", wem::StageKind::ChainIk},
                                           {"spline_ik", wem::StageKind::SplineIk},
                                           {"rope_ik", wem::StageKind::RopeIk},
                                           {"aim_ik", wem::StageKind::AimIk},
                                           {"spring", wem::StageKind::Spring},
                                           {"ragdoll", wem::StageKind::Ragdoll},
                                           {"cloth", wem::StageKind::Cloth},
                                           {"sc2_leg_ik", wem::StageKind::Sc2LegIk},
                                           {"sc2_turret", wem::StageKind::Sc2Turret}},
                                          wem::StageKind::Count);
    const std::vector<u32> driven = args.Handles(HandleKind::Node, "driven");
    const std::vector<u32> nodes = args.Has("sources") ? args.Handles(HandleKind::Node, "sources") : std::vector<u32>{};
    const std::string name = args.String("name", EnglishName(kind));
    if (!args.Ok())
        return args.Failed();
    if (kind == wem::StageKind::Count)
        return CommandResult::Fail("kind is required.");
    if (!StageKindOffered(session.Profile(), kind))
        return CommandResult::Fail("A " + std::string(EnglishName(kind)) +
                                   " stage is StarCraft II's and Heroes' own: profile_set to one of them first.");
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<wem::PoseStage> before = document.models[model].poseStages;
    StageEdit edit = AddStage(document, model, kind, driven, nodes, name.c_str());
    if (edit.empty())
        return CommandResult::Fail(kind == wem::StageKind::Sc2LegIk
                                       ? "No stage was added: a leg is the parent chain from its first driven node "
                                         "down to its last."
                                       : "No stage was added: driven names the node(s) it moves.");
    const std::vector<wem::PoseStage>& after = document.models[model].poseStages;
    u32 index = 0;
    while (index < after.size() && std::any_of(before.begin(), before.end(), [&](const wem::PoseStage& s) {
               return s.id == after[index].id;
           }))
        ++index;
    const bool constraint = wem::IsConstraint(kind);
    std::string done = "Added the " + std::string(EnglishName(kind)) + " stage '" + after[index].name + "'.";
    if (constraint && driven.size() > 1)
        done += " A constraint drives one node: the first.";
    return Committed(session, std::move(edit), index, done);
}

CommandResult StageRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    const std::string name = session.Document().models[session.ModelIndex()].poseStages[*stage].name;
    StageEdit edit = RemoveStage(session.Document(), session.ModelIndex(), *stage);
    return Committed(session, std::move(edit), wem::kInvalidIndex,
                     "Removed the stage '" + name + "', its weight channels and their keys.");
}

CommandResult StageSourceAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    Args args(json, session);
    const u32 node = args.Has("node") ? args.Handle(HandleKind::Node, "node") : wem::kInvalidNode;
    if (!args.Ok())
        return args.Failed();
    StageEdit edit = AddSource(session.Document(), session.ModelIndex(), *stage, node);
    if (edit.empty())
        return CommandResult::Fail("No source was added: only a constraint (position, orientation, look_at, link) "
                                   "takes sources, a node may be one only once, and the world (no node) is a "
                                   "Link's alone.");
    return Committed(session, std::move(edit), *stage,
                     node == wem::kInvalidNode ? "The world is a source." : "Added the source.");
}

CommandResult StageSourceRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    Args args(json, session);
    const wem::PoseStage& picked = session.Document().models[session.ModelIndex()].poseStages[*stage];
    u32 id = static_cast<u32>(args.Number("source", 0.0f));
    if (args.Has("node")) {
        const u32 node = args.Handle(HandleKind::Node, "node");
        for (const wem::StageSource& source : picked.sources)
            if (source.node == node)
                id = source.id;
    }
    if (!args.Ok())
        return args.Failed();
    StageEdit edit = RemoveSource(session.Document(), session.ModelIndex(), *stage, id);
    if (edit.empty())
        return CommandResult::Fail("No such source on that stage: give source (its id) or node, as stage_edit's "
                                   "results and scene_query {\"kind\":\"stages\"} list them.");
    return Committed(session, std::move(edit), *stage, "Removed the source, its weight channels and their keys.");
}

CommandResult StageCaptureOffset(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    StageEdit edit = CaptureOffset(session.Document(), session.ModelIndex(), *stage);
    if (edit.empty())
        return CommandResult::Fail("The offset is already the one at rest (only a position or orientation stage "
                                   "keeps one).");
    return Committed(session, std::move(edit), *stage, "Captured the offset where the nodes stand at rest.");
}

CommandResult StageIkFromRig(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::string goal = args.String("goal_name", "IK Goal");
    const std::string pole = args.String("pole_name", "IK Pole");
    StageEdit edit = AddIkFromRig(session.Document(), session.ModelIndex(), goal.c_str(), pole.c_str());
    if (edit.empty())
        return CommandResult::Fail("No limb without an IK stage: the rig names no Upper-Lower-End chain that "
                                   "lacks one. rig_detect or rig_set labels the limbs first.");
    return Committed(session, std::move(edit), wem::kInvalidIndex,
                     "Added a Limb IK stage for each of the rig's limbs, each with a goal at its end and a pole off "
                     "its knee; IK is off until an animation turns it on.");
}

// ---- The light control rig (EDIT_MODE_ANIMATION_NEXT_PLAN.md K3) ---------------

/// The animations a call names, or every one of the model's.
std::vector<u32> ClipsArg(Args& args, const EditSession& session) {
    const wem::Document& document = session.Document();
    std::vector<u32> clips;
    if (args.Has("clips")) {
        for (const u32 clip : args.Handles(HandleKind::Clip, "clips"))
            if (document.clips[clip].model == session.ModelIndex())
                clips.push_back(clip);
        return clips;
    }
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (IsModelClip(document, session.ModelIndex(), c) && !IsGlobalLoop(document.clips[c]))
            clips.push_back(c);
    return clips;
}

FitOptions FitArgs(Args& args) {
    FitOptions options;
    options.keys = args.Enum("keys", {{"fewest", FitKeys::Fewest}, {"as_animation", FitKeys::AsAnimation}},
                             FitKeys::Fewest);
    return options;
}

json::Value Misses(const EditSession& session, const std::vector<IkReport>& reports) {
    json::Value rows = json::Value::array();
    for (const IkReport& report : reports) {
        json::Value row = json::Value::object();
        row.set("clip", Str(session.Handles().HandleOf(HandleKind::Clip, report.clip)));
        row.set("end_miss", Approx(report.endMiss));
        row.set("lower_miss", Approx(report.lowerMiss));
        row.set("keys", Num(report.keys));
        rows.push(std::move(row));
    }
    return rows;
}

f32 WorstMiss(const std::vector<IkReport>& reports) {
    f32 worst = 0.0f;
    for (const IkReport& report : reports)
        worst = std::max(worst, std::max(report.endMiss, report.lowerMiss));
    return worst;
}

/// *Add IK*'s window's choices (EDIT_MODE_IK_SOLVERS_DESIGN.md §18) laid
/// over the setup it starts on; empty, with @p error, where one does not fit.
std::optional<IkSetup> SetupArgs(EditSession& session, Args& args, u32 node, std::string& error) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::StageKind kind = args.Enum("kind",
                                          {{"limb", wem::StageKind::LimbIk},
                                           {"chain", wem::StageKind::ChainIk},
                                           {"spline", wem::StageKind::SplineIk},
                                           {"rope", wem::StageKind::RopeIk},
                                           {"aim", wem::StageKind::AimIk}},
                                          wem::StageKind::Count);
    const u32 top = args.Has("top") ? args.Handle(HandleKind::Node, "top") : wem::kInvalidNode;
    const std::vector<u32> joints = args.Has("joints") ? args.Handles(HandleKind::Node, "joints") : std::vector<u32>{};
    const u32 count = static_cast<u32>(std::max(0.0f, args.Number("count", 0.0f)));
    const bool pole = args.Bool("pole", true);
    const bool withGoal = args.Bool("with_goal", false);
    const bool alongCurve = args.Bool("along_curve", false);
    if (!args.Ok())
        return std::nullopt;
    std::optional<IkSetup> setup = kind == wem::StageKind::Count ? BestIkSetup(document, model, node)
                                                                  : IkSetupFor(document, model, node, kind);
    if (!setup) {
        error = "No such IK can end here: the joint is no bone or helper, an IK stage drives it already, or the "
                "kind takes no chain that ends at it.";
        return std::nullopt;
    }
    const wem::IkTraits& traits = *wem::IkTraitsOf(setup->kind);
    if (top != wem::kInvalidNode) {
        const std::vector<u32> tops = IkTopsFor(document, model, setup->chain.back(), setup->kind);
        if (std::find(tops.begin(), tops.end(), top) == tops.end()) {
            error = "top is no joint this kind's chain may run from, up from its end.";
            return std::nullopt;
        }
        setup = IkSetupFrom(document, model, std::move(*setup), top);
    }
    if (!joints.empty()) {
        // A joint off the chain lands past its end, and AddIk refuses it.
        setup->holds.clear();
        for (const u32 joint : joints)
            setup->holds.push_back(static_cast<u32>(std::find(setup->chain.begin(), setup->chain.end(), joint) -
                                                    setup->chain.begin()));
        std::sort(setup->holds.begin(), setup->holds.end());
    } else if (count > 0) {
        if (traits.holdsJoints)
            setup->holds = wem::SpreadHolds(document.models[model].nodes, setup->chain, count - 1);
        else
            setup->holds.assign(count - 1, 0u);
        // SpreadHolds stops at the joints the chain has.
        if (setup->holds.size() + 1 != count) {
            error = "count is more controls than the chain has joints between its ends, plus one.";
            return std::nullopt;
        }
    }
    if (args.Has("pole"))
        setup->pole = pole;
    if (args.Has("with_goal"))
        setup->orient = withGoal;
    if (args.Has("along_curve"))
        setup->alongCurve = alongCurve;
    return setup;
}

CommandResult IkGoalAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "end");
    const bool fit = args.Bool("fit", true);
    const FitOptions options = FitArgs(args);
    const std::string goalName = args.String("goal_name", "IK Goal");
    const std::string poleName = args.String("pole_name", "IK Pole");
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    // Shaped as *Add IK*'s window shapes it, or as *Add IK* made it alone.
    const bool shaped = args.Has("kind") || args.Has("top") || args.Has("count") || args.Has("joints") ||
                        args.Has("pole") || args.Has("with_goal") || args.Has("along_curve");
    std::string error;
    const std::optional<IkSetup> setup = shaped ? SetupArgs(session, args, node, error) : std::nullopt;
    if (shaped && !setup)
        return args.Ok() ? CommandResult::Fail(error) : args.Failed();
    std::vector<u32> stages;
    std::vector<IkReport> reports;
    bool added = false;
    if (setup && fit) {
        // As the window's *Turn on in every animation* makes it.
        if (const std::optional<u32> made = AddIkFitted(session, *setup, ClipsArg(args, session), goalName.c_str(),
                                                        poleName.c_str(), "Add IK goal", options, &reports)) {
            stages.push_back(*made);
            added = true;
        }
    } else {
        session.BeginGroup("Add IK goal");
        StageEdit add = setup ? AddIk(document, model, *setup, goalName.c_str(), poleName.c_str())
                              : AddIkForLimb(document, model, node, goalName.c_str(), poleName.c_str());
        if (!add.empty()) {
            added = true;
            session.Commit(std::move(add));
            // The new stage stands before the physics stages: found by its joint.
            stages = IkStagesOf(document, model, node);
            if (fit && !stages.empty()) {
                const std::vector<u32> clips = ClipsArg(args, session);
                AnimEdit fitted =
                    FitIkGoals(document, model, std::span<const u32>(&stages.back(), 1), clips, options, &reports);
                if (!fitted.empty())
                    session.Commit(std::move(fitted));
            }
        }
        session.EndGroup();
    }
    if (!added) {
        if (setup)
            return CommandResult::Fail("The controls are none the kind takes: count, the goal counted, within what "
                                       "the kind and the chain take (a Spline two at least, a Rope two, never more "
                                       "than the chain has joints between its ends plus one); joints, a Chain's or a "
                                       "Rope's, each between the chain's top and its end, once.");
        return CommandResult::Fail("'" + std::string(session.Handles().HandleOf(HandleKind::Node, node)) +
                                   "' is no joint of a limb the rig names nor a joint with two joints above it, "
                                   "or an IK stage drives it already. rig_set labels a limb's upper, lower and end.");
    }
    CommandResult result;
    if (!stages.empty())
        result.data = StageSummary(session, stages.back());
    result.data.set("fits", Misses(session, reports));
    const wem::PoseStage* made = stages.empty() ? nullptr : &document.models[model].poseStages[stages.back()];
    const wem::StageKind kind = made ? made->kind : wem::StageKind::ChainIk;
    const bool held = made && made->targets.size() > 1;
    const std::string joints = made ? std::to_string(made->driven.size()) : std::string("?");
    std::string what;
    switch (kind) {
    case wem::StageKind::LimbIk:
        what = held ? "Added a Limb IK stage with a goal and a pole" : "Added a Limb IK stage with a goal, no pole";
        break;
    case wem::StageKind::SplineIk:
        what = "Added a Spline IK stage over " + joints +
               " joints: the chain lies along the curve through its control points, the goal the last";
        break;
    case wem::StageKind::RopeIk:
        what = "Added a Rope IK stage over " + joints +
               " joints, with a goal and a control that holds a joint between";
        break;
    case wem::StageKind::AimIk:
        what = "Added an Aim stage over " + joints + " joint(s), with a target ahead of it";
        break;
    default:
        what = held ? "Added a Chain IK stage over " + joints +
                          " joints, with a goal and controls that hold joints between"
                    : "Added a Chain IK stage with a goal (its joints bend no one way, so no pole)";
        break;
    }
    result.text = what + (fit ? "; IK on and fitted in " + std::to_string(reports.size()) +
                                    " animation(s), the worst miss " + std::to_string(WorstMiss(reports)) + "."
                              : "; IK is off until an animation turns it on.");
    return result;
}

CommandResult IkGoalFit(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    Args args(json, session);
    const FitOptions options = FitArgs(args);
    const std::vector<u32> clips = ClipsArg(args, session);
    if (!args.Ok())
        return args.Failed();
    std::vector<IkReport> reports;
    StageEdit faced = FaceSteadily(session.Document(), session.ModelIndex(), *stage, clips);
    AnimEdit edit =
        FitIkGoals(session.Document(), session.ModelIndex(), std::span<const u32>(&*stage, 1), clips, options, &reports);
    if (edit.empty() && reports.empty()) {
        if (!faced.empty())
            Undo(session.Document(), faced, session.ModelIndex());
        return CommandResult::Fail("Nothing to fit: the stage is no limb stage with a goal, or the clips are global "
                                   "loops, which a stage may not drive.");
    }
    // The stage with the poles keyed for it, one step.
    const bool grouped = !faced.empty();
    if (grouped) {
        session.BeginGroup("Fit IK goal");
        session.Commit(std::move(faced));
    }
    if (!edit.empty())
        session.Commit(std::move(edit));
    if (grouped)
        session.EndGroup();
    CommandResult result;
    result.data = StageSummary(session, *stage);
    result.data.set("fits", Misses(session, reports));
    result.text = "Fitted the goal to " + std::to_string(reports.size()) + " animation(s); the stage plays within " +
                  std::to_string(WorstMiss(reports)) + " of each.";
    return result;
}

CommandResult IkBake(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    Args args(json, session);
    const FitOptions options = FitArgs(args);
    const bool all = !args.Has("clips");
    const std::vector<u32> clips = ClipsArg(args, session);
    const bool remove = args.Bool("remove", false);
    if (!args.Ok())
        return args.Failed();
    if (remove && !all)
        return CommandResult::Fail("remove takes the stage away, so it needs every animation baked: leave clips out.");
    std::vector<IkReport> reports;
    if (remove) {
        if (!RemoveIk(session, *stage, "Remove IK", options, &reports))
            return CommandResult::Fail("The stage is no IK stage.");
    } else {
        AnimEdit edit = BakeIkToBones(session.Document(), session.ModelIndex(), std::span<const u32>(&*stage, 1),
                                      clips, options, &reports);
        if (!edit.empty())
            session.Commit(std::move(edit));
    }
    CommandResult result;
    result.data.set("bakes", Misses(session, reports));
    result.text = "Baked the stage into rotation keys in " + std::to_string(reports.size()) +
                  " animation(s) where IK is on, within " + std::to_string(WorstMiss(reports)) + " of what it played" +
                  (remove ? "; the stage, its goal and its pole are gone." : "; its weight is keyed off there.");
    return result;
}

CommandResult IkSnap(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    Args args(json, session);
    const u32 clip = args.Handle(HandleKind::Clip, "clip");
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    const bool toGoal = args.Enum("to", {{"goal", true}, {"limb", false}}, true);
    if (!args.Ok())
        return args.Failed();
    AnimEdit edit = SnapIk(session.Document(), session.ModelIndex(), *stage, clip, ms, toGoal);
    if (edit.empty())
        return CommandResult::Fail("Nothing to snap: the stage is no limb stage with a goal, or the clip is a global "
                                   "loop.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = toGoal ? "Keyed the goal where the limb is." : "Keyed the limb where the goal has it.";
    return result;
}

CommandResult IkSwitch(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    Args args(json, session);
    const u32 clip = args.Handle(HandleKind::Clip, "clip");
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    const bool on = args.Bool("on", true);
    if (!args.Ok())
        return args.Failed();
    AnimEdit edit = SwitchIk(session.Document(), session.ModelIndex(), *stage, clip, ms, on);
    if (edit.empty())
        return CommandResult::Fail("Nothing to switch: the stage is no limb stage with a goal, or the clip is a "
                                   "global loop.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = std::string(on ? "IK takes the limb" : "The keys take the limb") + " from " + std::to_string(ms) +
                  " ms, with no jump.";
    return result;
}

CommandResult IkWeight(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    Args args(json, session);
    const u32 clip = args.Handle(HandleKind::Clip, "clip");
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    const f32 value = std::clamp(args.Number("value", 1.0f), 0.0f, 1.0f);
    const bool step = args.Bool("step", false);
    const bool match = args.Bool("match", true);
    if (!args.Ok())
        return args.Failed();
    IkReport report;
    AnimEdit edit = SetIkWeight(session.Document(), session.ModelIndex(), *stage, clip, ms, value, step, match, &report);
    if (edit.empty())
        return CommandResult::Fail("Nothing to key: the stage is no IK stage with a goal, the clip is a global loop, "
                                   "or the weight is that value there already.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.data.set("miss", Approx(std::max(report.endMiss, report.lowerMiss)));
    result.text = "Keyed the weight to " + std::to_string(value) + " at " + std::to_string(ms) + " ms" +
                  (step ? ", the old value held a millisecond before" : "") +
                  (match ? "; both sides show the pose there." : "; nothing else keyed.");
    return result;
}

CommandResult IkChain(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    Args args(json, session);
    const u32 top = args.Handle(HandleKind::Node, "top");
    const std::string goalName = args.String("goal_name", "IK Goal");
    if (!args.Ok())
        return args.Failed();
    std::vector<IkReport> reports;
    if (!SetIkChain(session, *stage, top, goalName.c_str(), "Chain from", &reports)) {
        std::string tops;
        for (const u32 node : IkChainTops(session.Document(), session.ModelIndex(), *stage))
            tops += std::string(tops.empty() ? "" : ", ") + "'" +
                    std::string(session.Handles().HandleOf(HandleKind::Node, node)) + "'";
        return CommandResult::Fail("The chain cannot run from there, or already does. It may run from: " +
                                   (tops.empty() ? std::string("nothing (no IK stage)") : tops) + ".");
    }
    CommandResult result;
    result.data = StageSummary(session, *stage);
    result.data.set("fits", Misses(session, reports));
    result.text = "The chain runs from '" + std::string(session.Handles().HandleOf(HandleKind::Node, top)) +
                  "' now; refitted in " + std::to_string(reports.size()) +
                  " animation(s) where IK is on, the worst miss " + std::to_string(WorstMiss(reports)) + ".";
    return result;
}

CommandResult IkControlsSet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    Args args(json, session);
    const wem::Model& owner = session.Document().models[session.ModelIndex()];
    const std::vector<u32> driven = owner.poseStages[*stage].driven;
    std::vector<u32> holds;
    if (args.Has("joints")) {
        // A joint off the chain lands past its end, and is refused below.
        for (const u32 node : args.Handles(HandleKind::Node, "joints"))
            holds.push_back(static_cast<u32>(std::find(driven.begin(), driven.end(), node) - driven.begin()));
        std::sort(holds.begin(), holds.end());
    } else {
        const u32 count = static_cast<u32>(std::max(0.0f, args.Number("count", 0.0f)));
        holds = wem::SpreadHolds(owner.nodes, driven, count > 0 ? count - 1 : 0);
        if (holds.size() + 1 != count)
            holds.clear();
    }
    const std::string goalName = args.String("goal_name", "IK Goal");
    if (!args.Ok())
        return args.Failed();
    std::vector<IkReport> reports;
    if (!SetIkControls(session, *stage, holds, goalName.c_str(), "Controls", &reports))
        return CommandResult::Fail("The controls stay as they are: only a Spline, a Chain or a Rope IK stage has "
                                   "controls along its chain, up to eight with the goal (a Spline two at least, a "
                                   "Chain its goal alone, a Rope two) and never more than its chain has joints "
                                   "between its ends; joints (a Chain's or a Rope's) names joints between the "
                                   "chain's top and its end, each once; or the stage has those controls already.");
    CommandResult result;
    result.data = StageSummary(session, *stage);
    result.data.set("fits", Misses(session, reports));
    result.text = "The stage has " + std::to_string(holds.size() + 1) +
                  " controls now, the goal counted; refitted in " + std::to_string(reports.size()) +
                  " animation(s) where IK is on, the worst miss " + std::to_string(WorstMiss(reports)) + ".";
    return result;
}

CommandResult IkKindSet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    Args args(json, session);
    const wem::StageKind kind = args.Enum("kind",
                                          {{"limb", wem::StageKind::LimbIk},
                                           {"chain", wem::StageKind::ChainIk},
                                           {"n_chain", wem::StageKind::ChainIk},
                                           {"spline", wem::StageKind::SplineIk},
                                           {"rope", wem::StageKind::RopeIk}},
                                          wem::StageKind::Count);
    const std::string goalName = args.String("goal_name", "IK Goal");
    const std::string poleName = args.String("pole_name", "IK Pole");
    if (!args.Ok())
        return args.Failed();
    if (kind == wem::StageKind::Count)
        return CommandResult::Fail("kind is required.");
    std::vector<IkReport> reports;
    if (!SetIkKind(session, *stage, kind, poleName.c_str(), goalName.c_str(), "IK kind", &reports))
        return CommandResult::Fail("The stage is no IK stage that reaches for its goal (an Aim stays an Aim), it is "
                                   "that kind already, or its chain is not one the kind takes: Limb IK three to nine "
                                   "joints, Chain IK two or more, Spline IK three to thirty-two, Rope IK three or more.");
    CommandResult result;
    result.data = StageSummary(session, *stage);
    result.data.set("fits", Misses(session, reports));
    result.text = "The stage solves as " + std::string(EnglishName(kind)) + " now; refitted in " +
                  std::to_string(reports.size()) + " animation(s) where IK is on, the worst miss " +
                  std::to_string(WorstMiss(reports)) + ".";
    return result;
}

CommandResult IkEndTurnSet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    Args args(json, session);
    const wem::PoseStage was = session.Document().models[session.ModelIndex()].poseStages[*stage];
    const bool withGoal = args.Bool("with_goal", was.orient);
    const bool alongCurve = args.Bool("along_curve", was.alongCurve);
    if (!args.Ok())
        return args.Failed();
    std::vector<IkReport> reports;
    if (!SetIkEndTurn(session, *stage, withGoal, alongCurve, "End turn", &reports))
        return CommandResult::Fail("The end's turn stays as it is: the stage is no Limb, Chain or Spline IK stage "
                                   "with its controls, or its end turns that way already; along_curve is a "
                                   "Spline's alone.");
    const wem::PoseStage& now = session.Document().models[session.ModelIndex()].poseStages[*stage];
    CommandResult result;
    result.data = StageSummary(session, *stage);
    result.data.set("fits", Misses(session, reports));
    result.text = !now.orient         ? "The goal no longer turns the end."
                  : now.alongCurve    ? "The end turns the way the curve heads, and the goal with it."
                  : reports.empty()   ? "The goal turns the end."
                                      : "The goal turns the end; its rotation is keyed in " +
                                            std::to_string(reports.size()) +
                                            " animation(s) where IK is on, so the end plays as it did, the worst "
                                            "miss " +
                                            std::to_string(WorstMiss(reports)) + ".";
    return result;
}

CommandResult AimAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "end");
    const bool fit = args.Bool("fit", true);
    const FitOptions options = FitArgs(args);
    const std::string targetName = args.String("target_name", "Aim Target");
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    session.BeginGroup("Add Aim");
    StageEdit add = AddAim(document, model, node, targetName.c_str());
    if (add.empty()) {
        session.EndGroup();
        return CommandResult::Fail("'" + std::string(session.Handles().HandleOf(HandleKind::Node, node)) +
                                   "' is no bone or helper, or an IK stage drives it already.");
    }
    session.Commit(std::move(add));
    const std::vector<u32> stages = IkStagesOf(document, model, node);
    std::vector<IkReport> reports;
    if (fit && !stages.empty()) {
        const std::vector<u32> clips = ClipsArg(args, session);
        AnimEdit fitted = FitIkGoals(document, model, std::span<const u32>(&stages.back(), 1), clips, options, &reports);
        if (!fitted.empty())
            session.Commit(std::move(fitted));
    }
    session.EndGroup();
    CommandResult result;
    if (!stages.empty()) {
        result.data = StageSummary(session, stages.back());
        const usize joints = document.models[model].poseStages[stages.back()].driven.size();
        result.text = "Added an Aim stage over " + std::to_string(joints) + " joint(s), with a target ahead of it";
    }
    result.data.set("fits", Misses(session, reports));
    result.text += fit ? "; on and fitted in " + std::to_string(reports.size()) +
                             " animation(s), the worst miss " + std::to_string(WorstMiss(reports)) + "."
                       : "; it is off until an animation turns it on.";
    return result;
}

CommandResult IkPoleAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    Args args(json, session);
    const std::string poleName = args.String("pole_name", "IK Pole");
    if (!args.Ok())
        return args.Failed();
    if (!AddIkPoleFitted(session, *stage, poleName.c_str(), "Add pole"))
        return CommandResult::Fail("The stage is no IK stage whose kind reads a pole, or it has one.");
    CommandResult result;
    result.data = StageSummary(session, *stage);
    result.text = "Added a pole off the knee, fitted wherever IK is on, so nothing moves.";
    return result;
}

CommandResult IkConvert(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> stage = StageArg(session, json, error);
    if (!stage)
        return CommandResult::Fail(error);
    if (!UseIkSwitch(session, *stage, "Use the IK/FK switch"))
        return CommandResult::Fail("The stage is no IK stage, or IK is already off where nothing keys its weight.");
    CommandResult result;
    result.data = StageSummary(session, *stage);
    result.text = "IK is off where nothing keys its weight now; each animation that keys the goal or pole has the "
                  "weight keyed on, and plays as it did.";
    return result;
}

} // namespace

void RegisterStageCommands(CommandRegistry& r) {
    const std::string stage = R"("stage":{"description":"The stage's index or name (scene_query {\"kind\":\"stages\"})."})";
    r.Add("stage_add",
          "Add a pose stage: a constraint (position, orientation, look_at, link) driving one node from sources, IK "
          "(limb_ik: driven upper, lower, end; sources goal then pole. spline_ik: driven the chain, top first; "
          "sources the goal, then the curve's other points from the top down. chain_ik: the same chain; sources "
          "the goal, then a control per joint held, if any. rope_ik: the same chain; sources the goal, then the "
          "control its middle joint goes to. aim_ik: driven the joints that turn, the end last; "
          "sources the target. ik_goal_add and aim_add make these with their controls), physics (spring, ragdoll, "
          "cloth), or, under "
          "StarCraft II and Heroes, the game's own leg IK (sc2_leg_ik: driven root then end, or the end alone) and "
          "turret (sc2_turret: driven the turret bone).",
          R"({"type":"object","properties":{
            "kind":{"type":"string","enum":["position","orientation","look_at","link","limb_ik","chain_ik","spline_ik","rope_ik","aim_ik","spring","ragdoll","cloth","sc2_leg_ik","sc2_turret"]},
            "driven":{"description":"The node(s) it moves: handles."},
            "sources":{"description":"Constraints: the nodes it follows. IK: the goal, then the pole."},
            "name":{"type":"string","minLength":1}},
            "required":["kind","driven"],"additionalProperties":false})",
          {}, StageAdd);
    r.Add("stage_remove", "Remove a pose stage, with its weight channels and their keys.",
          R"({"type":"object","properties":{)" + stage + R"(},"required":["stage"],"additionalProperties":false})",
          {.destructive = true}, StageRemove);
    r.Add("stage_source_add", "Add a source to a constraint stage: a node, or the world (no node) on a Link.",
          R"({"type":"object","properties":{)" + stage +
              R"(,"node":{"type":"string"}},"required":["stage"],"additionalProperties":false})",
          {}, StageSourceAdd);
    r.Add("stage_source_remove", "Remove a constraint stage's source, by its id or its node.",
          R"({"type":"object","properties":{)" + stage +
              R"(,"source":{"type":"integer","minimum":1},"node":{"type":"string"}},"required":["stage"],"additionalProperties":false})",
          {.destructive = true}, StageSourceRemove);
    r.Add("stage_capture_offset", "Take a position or orientation stage's offset from where its nodes stand at rest.",
          R"({"type":"object","properties":{)" + stage + R"(},"required":["stage"],"additionalProperties":false})",
          {.idempotent = true}, StageCaptureOffset);
    r.Add("stage_ik_from_rig",
          "Add a Limb IK stage for every Upper-Lower-End limb the rig names, each with a goal helper at its end and "
          "a pole off its knee. IK starts off in every animation.",
          R"({"type":"object","properties":{"goal_name":{"type":"string","minLength":1,"default":"IK Goal"},
            "pole_name":{"type":"string","minLength":1,"default":"IK Pole"}},
            "additionalProperties":false})",
          {}, StageIkFromRig);
    const std::string clips = R"("clips":{"description":"Clip handles; every animation when absent. Global loops are never fitted."})";
    const std::string keys =
        R"("keys":{"type":"string","enum":["fewest","as_animation"],"default":"fewest","description":"fewest: both ends, then a key wherever it still misses; as_animation: where the limb's joints and those above them are keyed."})";
    r.Add("ik_goal_add",
          "Put IK on one limb: a stage on the limb whose end (or other joint) is given, a goal helper at the end, "
          "both kept out of exported files. A limb the rig names gets a Limb IK stage and a pole off the knee. Any "
          "other end with a run of five joints or more above it, up to where the skeleton branches (a tail, a "
          "tentacle), gets a Spline IK stage over the run: the chain lies along a curve through a few control "
          "points, the goal the last (ik_kind makes it a Chain). A run of four gets a Chain IK stage with a second "
          "control that holds a joint, which keeps the chain's animation. Else three joints in one plane get Limb "
          "IK, and any other end with two joints above it a Chain IK stage, goal only. IK starts off; with fit it is "
          "turned on in the animations named, the controls fitted there so nothing moves, or, under a Spline, "
          "as little as its curve allows. kind, top, count or joints, pole, with_goal and along_curve set it up "
          "otherwise, as the viewer's Add IK window does (kind aim makes the joint look at a target, as aim_add); "
          "stage_edit sets the rest (how its bones give, an Aim's limit, each joint's stiffness).",
          R"({"type":"object","properties":{"end":{"type":"string","description":"A joint of the limb: its end, lower or upper."},
            "kind":{"type":"string","enum":["limb","chain","spline","rope","aim"],"description":"Set it up as this kind, as the viewer's Add IK window does; left out with any of the fields below, the window's best match (an Aim for a head)."},
            "top":{"type":"string","description":"The joint the chain runs from, up from its end, as far as its kind takes: a node handle."},
            "count":{"type":"integer","minimum":1,"maximum":8,"description":"The controls, the goal counted, spread evenly along the chain."},
            "joints":{"description":"Instead of count, on a Chain or a Rope: the joint each control beside the goal holds, node handles."},
            "pole":{"type":"boolean","description":"A pole off the knee, on a Limb."},
            "with_goal":{"type":"boolean","description":"The goal turns the end."},
            "along_curve":{"type":"boolean","description":"A Spline's, with with_goal: the end and the goal turn with the curve."},
            "fit":{"type":"boolean","default":true},)" + clips + "," + keys +
              R"(,"goal_name":{"type":"string","minLength":1},"pole_name":{"type":"string","minLength":1}},
            "required":["end"],"additionalProperties":false})",
          {}, IkGoalAdd);
    r.Add("ik_goal_fit",
          "Key a limb stage's goal (and pole) in each animation where the limb already is, so the stage plays the "
          "animation; reports the worst miss per clip.",
          R"({"type":"object","properties":{)" + stage + "," + clips + "," + keys +
              R"(},"required":["stage"],"additionalProperties":false})",
          {}, IkGoalFit);
    r.Add("ik_bake",
          "Bake a limb stage into rotation keys on its joints in each animation where IK is on, its weight keyed to "
          "0 there; with remove (every animation), the stage, its goal and its pole go too.",
          R"({"type":"object","properties":{)" + stage + "," + clips + "," + keys +
              R"(,"remove":{"type":"boolean","default":false}},"required":["stage"],"additionalProperties":false})",
          {}, IkBake);
    r.Add("ik_snap", "At one time: key the goal where the limb is (to goal), or the limb where the goal has it (to limb).",
          R"({"type":"object","properties":{)" + stage +
              R"(,"clip":{"type":"string"},"ms":{"type":"number","minimum":0},"to":{"type":"string","enum":["goal","limb"],"default":"goal"}},
            "required":["stage","clip"],"additionalProperties":false})",
          {}, IkSnap);
    r.Add("ik_switch",
          "Hand a limb to IK (on) or back to its keys (off) from a time without a jump: the snap, then the weight "
          "stepped across one millisecond.",
          R"({"type":"object","properties":{)" + stage +
              R"(,"clip":{"type":"string"},"ms":{"type":"number","minimum":0},"on":{"type":"boolean","default":true}},
            "required":["stage","clip"],"additionalProperties":false})",
          {}, IkSwitch);
    r.Add("ik_weight",
          "Key an IK stage's weight (0 its keys, 1 IK) at a time of a clip. With match (the default) the side that "
          "does not show the pose there is keyed to it, so nothing moves; with step the old value is held a "
          "millisecond before, an instant switch. Reports how far IK misses the pose where it cannot show it.",
          R"({"type":"object","properties":{)" + stage +
              R"(,"clip":{"type":"string"},"ms":{"type":"number","minimum":0},
            "value":{"type":"number","minimum":0,"maximum":1,"default":1},
            "step":{"type":"boolean","default":false},"match":{"type":"boolean","default":true}},
            "required":["stage","clip"],"additionalProperties":false})",
          {}, IkWeight);
    r.Add("ik_chain",
          "Run an IK stage's chain from another joint above its end (a clavicle above an upper arm, or back), as "
          "far up as its kind takes; an Aim's may be its end alone. Wherever IK is on the end plays as it did: the "
          "stage is baked, then refitted; reports how far the rest of the limb moved. A Chain's controls keep "
          "their joints where the new chain has them, else they are spread along it; a Spline's are fitted "
          "again.",
          R"({"type":"object","properties":{)" + stage +
              R"(,"top":{"type":"string","description":"The joint the chain runs from: a node handle."},
            "goal_name":{"type":"string","minLength":1,"default":"IK Goal"}},
            "required":["stage","top"],"additionalProperties":false})",
          {}, IkChain);
    r.Add("ik_controls",
          "Set how many controls a Spline or a Chain IK stage has along its chain, or which joints a Chain's or "
          "a Rope's hold. A Spline's are the points of the curve its chain lies along, two at least; a Chain's "
          "each hold one joint between the chain's top and its end, and one is its goal alone; a Rope has two, "
          "its goal and the one its middle joint goes to; the goal is the last. "
          "Wherever IK is on, what it plays is baked, then the controls refitted: nothing moves under a Chain, and "
          "a Spline comes as near as its new curve allows.",
          R"({"type":"object","properties":{)" + stage +
              R"(,"count":{"type":"integer","minimum":1,"maximum":8,"description":"The controls, the goal counted, spread evenly along the chain."},
            "joints":{"description":"Instead of count, on a Chain or a Rope: the joint each control beside the goal holds, node handles."},
            "goal_name":{"type":"string","minLength":1,"default":"IK Goal"}},
            "required":["stage"],"additionalProperties":false})",
          {}, IkControlsSet);
    r.Add("ik_kind",
          "Solve an IK stage another way over the same chain: limb (bends in one plane, toward a pole), chain (a "
          "goal and, past two bones, a control for every two, each holding a joint, the chain's own animation "
          "showing under them; ik_controls sets how many), spline (the chain laid along a curve through a few "
          "control points, the goal the last) or rope (the chain hung as a rope or a string from its top to the "
          "goal, a control pulling its middle joint; taut it runs straight, slack it sags). Its bones keep their "
          "length unless its give field is stretch or spring, set with stage_edit. "
          "Wherever IK is on the stage is baked, then refitted, so nothing moves, or under a spline or a rope as "
          "little as its shape allows; controls the new kind does not read go.",
          R"({"type":"object","properties":{)" + stage +
              R"(,"kind":{"type":"string","enum":["limb","chain","spline","rope"]},
            "goal_name":{"type":"string","minLength":1,"default":"IK Goal"},
            "pole_name":{"type":"string","minLength":1,"default":"IK Pole"}},
            "required":["stage","kind"],"additionalProperties":false})",
          {}, IkKindSet);
    r.Add("ik_end_turn",
          "Set what turns an IK stage's end. with_goal: the goal's own rotation, as it stood against the goal at "
          "rest (off, the end keeps what the animation or its chain gives it). along_curve, on a Spline with "
          "with_goal: the way the curve heads where the end stands, the goal turned with it and its rotation keys "
          "not read. Where the goal's own rotation comes to turn the end, it is keyed in every animation IK is on "
          "in, so the end plays as it did; nothing else is refitted.",
          R"({"type":"object","properties":{)" + stage +
              R"(,"with_goal":{"type":"boolean","description":"The goal turns the end. Left out, as the stage has it."},
            "along_curve":{"type":"boolean","description":"A Spline's alone: the end and the goal turn with the curve. Left out, as the stage has it."}},
            "required":["stage"],"additionalProperties":false})",
          {}, IkEndTurnSet);
    r.Add("aim_add",
          "Make a joint look at a target: an Aim stage ending at it, its line of sight the figure's forward, and a "
          "target helper ahead of it, kept out of exported files. A head takes its neck and the spine joint under "
          "it, each turning a share of the way; any other joint turns alone. The animation still plays under it. "
          "It starts off; with fit it is turned on in the animations named, the target keyed where the joint "
          "already looks, so nothing moves. Its limit (aimLimit, degrees) and each joint's share (jointStiffness) "
          "are the stage's fields: stage_edit set.",
          R"({"type":"object","properties":{"end":{"type":"string","description":"The joint that looks: a node handle."},
            "fit":{"type":"boolean","default":true},)" + clips + "," + keys +
              R"(,"target_name":{"type":"string","minLength":1}},
            "required":["end"],"additionalProperties":false})",
          {}, AimAdd);
    r.Add("ik_pole_add",
          "Give an IK stage without a pole one, off its knee, fitted wherever IK is on so nothing moves.",
          R"({"type":"object","properties":{)" + stage +
              R"(,"pole_name":{"type":"string","minLength":1,"default":"IK Pole"}},
            "required":["stage"],"additionalProperties":false})",
          {}, IkPoleAdd);
    r.Add("ik_convert",
          "Give an IK stage from an older file the IK/FK switch: IK off where nothing keys its weight, and the "
          "weight keyed on in each animation that keys its goal or pole, which play as before.",
          R"({"type":"object","properties":{)" + stage + R"(},"required":["stage"],"additionalProperties":false})",
          {}, IkConvert);
}

} // namespace whiteout::flakes::edit::commands
