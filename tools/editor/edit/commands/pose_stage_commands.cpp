// Pose stages as commands (MCP_NEXT_PLAN.md 5.4): added, removed, their
// sources, their offset, and IK from the rig, each one journal entry. A stage's
// own fields are record_set's.

#include "edit/commands/command_args.h"

#include "edit/anim_edits.h"
#include "edit/edit_session.h"
#include "edit/ik_goals.h"
#include "edit/node_edits.h"
#include "edit/pose_stage_edits.h"

#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/rigging/record.h>

#include <algorithm>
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
        return "Chain IK";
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
    StageEdit edit = AddIkFromRig(session.Document(), session.ModelIndex(), goal.c_str());
    if (edit.empty())
        return CommandResult::Fail("No limb without an IK stage: the rig names no Upper-Lower-End chain that "
                                   "lacks one. rig_detect or rig_set labels the limbs first.");
    return Committed(session, std::move(edit), wem::kInvalidIndex,
                     "Added a Limb IK stage for each of the rig's limbs, each with a goal helper at its end.");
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

CommandResult IkGoalAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "end");
    const bool pole = args.Bool("pole", false);
    const bool fit = args.Bool("fit", true);
    const FitOptions options = FitArgs(args);
    const std::string goalName = args.String("goal_name", "IK Goal");
    const std::string poleName = args.String("pole_name", "IK Pole");
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    session.BeginGroup("Add IK goal");
    StageEdit add = AddIkForLimb(document, model, node, pole, goalName.c_str(), poleName.c_str());
    if (add.empty()) {
        session.EndGroup();
        return CommandResult::Fail("'" + std::string(session.Handles().HandleOf(HandleKind::Node, node)) +
                                   "' is no joint of a limb the rig names, or a limb stage drives it already. "
                                   "rig_set labels the limb's upper, lower and end.");
    }
    session.Commit(std::move(add));
    // The new stage stands before the physics stages: found by its joint.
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
    if (!stages.empty())
        result.data = StageSummary(session, stages.back());
    result.data.set("fits", Misses(session, reports));
    result.text = "Added a Limb IK stage with a goal" + std::string(pole ? " and a pole" : "") +
                  (fit ? "; fitted to " + std::to_string(reports.size()) + " animation(s), the worst miss " +
                             std::to_string(WorstMiss(reports)) + "."
                       : ".");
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
    AnimEdit edit =
        FitIkGoals(session.Document(), session.ModelIndex(), std::span<const u32>(&*stage, 1), clips, options, &reports);
    if (edit.empty() && reports.empty())
        return CommandResult::Fail("Nothing to fit: the stage is no limb stage with a goal, or the clips are global "
                                   "loops, which a stage may not drive.");
    if (!edit.empty())
        session.Commit(std::move(edit));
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
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> controls = document.models[model].poseStages[*stage].targets;
    session.BeginGroup("Bake IK to keys");
    std::vector<IkReport> reports;
    AnimEdit edit = BakeIkToBones(document, model, std::span<const u32>(&*stage, 1), clips, options, &reports);
    if (!edit.empty())
        session.Commit(std::move(edit));
    if (remove) {
        session.Commit(RemoveStage(document, model, *stage));
        std::vector<u32> nodes;
        for (const u32 node : controls)
            if (node < document.models[model].nodes.size() && wem::IsAuthoringRole(document.models[model].nodes.nodes[node].rig.role))
                nodes.push_back(node);
        if (!nodes.empty())
            session.Commit(RemoveNodes(document, model, nodes));
    }
    session.EndGroup();
    CommandResult result;
    result.data.set("bakes", Misses(session, reports));
    result.text = "Baked the stage into rotation keys in " + std::to_string(reports.size()) +
                  " animation(s), within " + std::to_string(WorstMiss(reports)) + " of what it played" +
                  (remove ? "; the stage and its goal are gone." : "; its weight is keyed off there.");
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

} // namespace

void RegisterStageCommands(CommandRegistry& r) {
    const std::string stage = R"("stage":{"description":"The stage's index or name (scene_query {\"kind\":\"stages\"})."})";
    r.Add("stage_add",
          "Add a pose stage: a constraint (position, orientation, look_at, link) driving one node from sources, IK "
          "(limb_ik: driven upper, lower, end; sources goal then pole), physics (spring, ragdoll, cloth), or, under "
          "StarCraft II and Heroes, the game's own leg IK (sc2_leg_ik: driven root then end, or the end alone) and "
          "turret (sc2_turret: driven the turret bone).",
          R"({"type":"object","properties":{
            "kind":{"type":"string","enum":["position","orientation","look_at","link","limb_ik","chain_ik","spring","ragdoll","cloth","sc2_leg_ik","sc2_turret"]},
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
          "Add a Limb IK stage for every Upper-Lower-End limb the rig names, each with a goal helper at its end.",
          R"({"type":"object","properties":{"goal_name":{"type":"string","minLength":1,"default":"IK Goal"}},
            "additionalProperties":false})",
          {}, StageIkFromRig);
    const std::string clips = R"("clips":{"description":"Clip handles; every animation when absent. Global loops are never fitted."})";
    const std::string keys =
        R"("keys":{"type":"string","enum":["fewest","as_animation"],"default":"fewest","description":"fewest: both ends, then a key wherever it still misses; as_animation: where the limb's joints and those above them are keyed."})";
    r.Add("ik_goal_add",
          "Put IK on one limb: a Limb IK stage on the limb whose end (or other joint) is given, a goal helper at the "
          "end and optionally a pole by the knee, both kept out of exported files, the goal fitted to the animations "
          "so nothing moves.",
          R"({"type":"object","properties":{"end":{"type":"string","description":"A joint of the limb: its end, lower or upper."},
            "pole":{"type":"boolean","default":false},"fit":{"type":"boolean","default":true},)" + clips + "," + keys +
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
          "Bake a limb stage into rotation keys on its joints in each animation, its weight keyed to 0 there; with "
          "remove (every animation), the stage and its goal go too.",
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
}

} // namespace whiteout::flakes::edit::commands
