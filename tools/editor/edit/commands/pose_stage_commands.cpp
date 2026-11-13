// Pose stages as commands (MCP_NEXT_PLAN.md 5.4): added, removed, their
// sources, their offset, and IK from the rig, each one journal entry. A stage's
// own fields are record_set's.

#include "edit/commands/command_args.h"

#include "edit/pose_stage_edits.h"

#include <whiteout/models/wem/anim/pose_stage.h>

#include <algorithm>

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
}

} // namespace whiteout::flakes::edit::commands
