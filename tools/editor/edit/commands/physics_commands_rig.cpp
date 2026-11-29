// Physics commands, rig (and StarCraft II's Death event): see physics_commands.cpp.

#include "edit/commands/command_args.h"
#include "edit/commands/command_registry.h"
#include "edit/commands/physics_command_frame.h"
#include "edit/commands/reflect_json.h"
#include "edit/edit_units.h"
#include "edit/handle_table.h"
#include "edit/physics_create.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "edit/physics_problems.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_select.h"
#include "edit/physics_tune.h"
#include "localization.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/gltf/json.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/physics/physics.h>
#include <whiteout/models/wem/profile.h>

#include <functional>
#include <string>
#include <vector>

namespace whiteout::flakes::edit::commands {

using physics_frame::FormOf;
using physics_frame::Sentence;
using physics_frame::Outcome;
using physics_frame::Run;
using physics_frame::OverPicks;
using physics_frame::Refused;
using physics_frame::kPicks;
using physics_frame::kForm;
using physics_frame::Schema;

namespace {

bool RecipeOf(const json::Value& json, const wem::PhysicsRig* rig, wem::RagdollRecipe& recipe, std::string& error) {
    if (rig && rig->recipe)
        recipe = *rig->recipe;
    const json::Value* given = json.find("recipe");
    if (given && !given->isNull() && !JsonPatch(recipe, *given, error)) {
        error = "recipe." + error;
        return false;
    }
    return true;
}

u32 RigArg(EditSession& session, const json::Value& json, std::string& error) {
    const u32 rig = json.u32Of("rig", 0);
    if (!session.Document().models[session.ModelIndex()].physics.rig(rig)) {
        error = "rig " + std::to_string(rig) + " is no rig (physics_query {\"what\":\"rigs\"} lists them)";
        return 0;
    }
    return rig;
}

CommandResult RigBuild(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    wem::RagdollRecipe recipe;
    if (!RecipeOf(json, nullptr, recipe, error))
        return CommandResult::Fail(error);
    Args args(json, session);
    std::vector<u32> bones = args.Has("bones") ? args.Handles(HandleKind::Node, "bones") : std::vector<u32>{};
    const wem::RigStart start = args.Enum("start",
                                          {{"animated", wem::RigStart::Animated}, {"on_death", wem::RigStart::OnDeath},
                                           {"always", wem::RigStart::Always}, {"never", wem::RigStart::Never}},
                                          wem::RigStart::OnDeath);
    const std::string name = args.String("name", i18n::English("physics.rig.ragdoll"));
    if (!args.Ok())
        return args.Failed();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (bones.empty())
        bones = SelectFigure(model, recipe);
    if (bones.empty())
        return CommandResult::Fail("The rig names no figure to build over: label it (node_edit rig_detect), or name "
                                   "the bones.");
    return Run(context, json, "Built a ragdoll over " + std::to_string(bones.size()) + " bone(s).",
               [&](wem::Document& d, u32 m) {
                   Outcome out;
                   std::vector<u32> made;
                   RagdollPlan plan;
                   out.physics = BuildRagdoll(d, m, bones, recipe, start, name.c_str(), &made, &plan);
                   out.data.set("added", Num(plan.added));
                   out.data.set("props_left_out", Num(plan.propsLeftOut));
                   return out;
               });
}

CommandResult RigPlan(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 rig = json.find("rig") ? RigArg(session, json, error) : 0;
    if (!error.empty())
        return CommandResult::Fail(error);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    wem::RagdollRecipe recipe;
    if (!RecipeOf(json, rig ? model.physics.rig(rig) : nullptr, recipe, error))
        return CommandResult::Fail(error);
    Args args(json, session);
    std::vector<u32> bones = args.Has("bones") ? args.Handles(HandleKind::Node, "bones") : std::vector<u32>{};
    if (!args.Ok())
        return args.Failed();
    if (bones.empty())
        bones = rig ? RagdollBones(model, rig) : SelectFigure(model, recipe);
    const RagdollPlan plan = PlanRagdoll(session.Document(), session.ModelIndex(), rig, bones, recipe);
    CommandResult result;
    result.data.set("added", Num(plan.added));
    result.data.set("removed", Num(plan.removed));
    result.data.set("refitted", Num(plan.refitted));
    result.data.set("rejoined", Num(plan.rejoined));
    result.data.set("locked_kept", Num(plan.lockedKept));
    result.data.set("props_left_out", Num(plan.propsLeftOut));
    result.data.set("bones", HandleList(session, HandleKind::Node, bones));
    result.text = std::string(rig ? "Update" : "Build") + " would add " + std::to_string(plan.added) + ", remove " +
                  std::to_string(plan.removed) + ", refit " + std::to_string(plan.refitted) + " and rejoin " +
                  std::to_string(plan.rejoined) + "; nothing was changed.";
    return result;
}

CommandResult RigVerb(CommandContext& context, const json::Value& json, const char* verb) {
    EditSession& session = context.session;
    const std::string what(verb);
    std::string error;
    const bool needsRig = what != "from_rig" && what != "grow" && what != "from_stage";
    const u32 rig = needsRig || json.find("rig") ? RigArg(session, json, error) : 0;
    if (!error.empty())
        return CommandResult::Fail(error);
    Args args(json, session);
    const std::vector<u32> bones = args.Has("bones") ? args.Handles(HandleKind::Node, "bones") : std::vector<u32>{};
    const std::string name = args.String("name", i18n::English("physics.rig.ragdoll"));
    const u32 stage = static_cast<u32>(args.Number("stage", 0.0f));
    if (!args.Ok())
        return args.Failed();
    wem::RagdollRecipe recipe;
    if (what == "update" &&
        !RecipeOf(json, session.Document().models[session.ModelIndex()].physics.rig(rig), recipe, error))
        return CommandResult::Fail(error);
    return Run(context, json, "Ragdoll: " + what + ".", [&](wem::Document& d, u32 m) {
        Outcome out;
        std::vector<u32> made;
        if (what == "from_rig") {
            if (const char* why = CanRagdollFromRig(d, m))
                return Refused(why);
            out.physics = RagdollFromRig(d, m, name.c_str(), &made);
        } else if (what == "update") {
            const std::vector<u32> points = bones.empty() ? RagdollBones(d.models[m], rig) : bones;
            out.physics = UpdateRagdoll(d, m, rig, points, recipe);
        } else if (what == "grow") {
            out.physics = GrowRagdoll(d, m, rig, bones, name.c_str(), &made);
        } else if (what == "add") {
            out.physics = AddToRagdoll(d, m, rig, bones);
        } else if (what == "remove") {
            out.physics = RemoveFromRagdoll(d, m, rig, bones);
        } else if (what == "refit_all") {
            out.physics = RefitAll(d, m, rig);
        } else if (what == "delete") {
            out.physics = DeleteRagdoll(d, m, rig);
        } else if (what == "from_stage") {
            if (const char* why = CanRigFromStage(d, m, stage))
                return Refused(why);
            out.physics = RigFromStage(d, m, stage, &made);
        }
        return out;
    });
}

CommandResult RigSetup(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    PhysicsCreateForm form;
    if (!FormOf(session, json, form, error))
        return CommandResult::Fail(error);
    Args args(json, session);
    const std::vector<u32> bones = args.Handles(HandleKind::Node, "bones");
    const SetupKind kind = args.Enum("kind",
                                     {{"hinged_part", SetupKind::HingedPart},
                                      {"hanging_chain", SetupKind::HangingChain},
                                      {"swinging_prop", SetupKind::SwingingProp},
                                      {"welded_prop", SetupKind::WeldedProp},
                                      {"debris", SetupKind::Debris},
                                      {"static_collider", SetupKind::StaticCollider}},
                                     SetupKind::Count);
    if (!args.Ok())
        return args.Failed();
    if (kind == SetupKind::Count)
        return CommandResult::Fail("kind is required: hinged_part, hanging_chain, swinging_prop, welded_prop, debris "
                                   "or static_collider.");
    const std::string rigName = args.String("rig_name", i18n::English(SetupKindKey(kind)));
    return Run(context, json, std::string("Made a ") + i18n::English(SetupKindKey(kind)) + ".",
               [&](wem::Document& d, u32 m) {
                   Outcome out;
                   std::vector<u32> made;
                   out.physics = MakeSetup(d, m, bones, kind, form, rigName.c_str(), &made);
                   return out;
               });
}

CommandResult RigTune(CommandContext& context, const json::Value& json, bool balance) {
    return OverPicks(context, json, PhysicsNeed::Bodies,
                     balance ? "Balanced the masses down the tree" : "Parted the overlapping pairs",
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         if (balance) {
                             out.physics = BalanceMasses(d, m, ids);
                             return out;
                         }
                         TuneReport report;
                         out.physics = ClearOverlaps(d, m, ids, &report);
                         if (!report.left.empty())
                             out.note = std::to_string(report.left.size()) +
                                        " body(ies) a radius cannot part (a box, a hull): refit or move them.";
                         return out;
                     });
}

CommandResult RigFix(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    const std::vector<PhysicsProblem> problems = FindProblems(session.Document(), session.ModelIndex());
    const u32 index = json.u32Of("problem", ~0u);
    if (index >= problems.size())
        return CommandResult::Fail("problem is a row's index, 0 to " + std::to_string(problems.size()) +
                                   " exclusive (physics_query {\"what\":\"problems\"} lists them).");
    const PhysicsProblem problem = problems[index];
    if (problem.fix == ProblemFix::Bake || problem.fix == ProblemFix::Rebake)
        return CommandResult::Fail("That row is fixed by baking its clip: run physics_sim bake.");
    if (StageFix(problem.fix))
        return CommandResult::Fail("That row is fixed by linking the body's loose bones: run soft_link.");
    if (problem.fix == ProblemFix::None)
        return CommandResult::Fail("That row has no fix of its own: " + Sentence(problem));
    return Run(context, json, "Fixed: " + Sentence(problem), [&](wem::Document& d, u32 m) {
        Outcome out;
        if (ClipFix(problem.fix))
            out.anim = FixClipProblem(d, m, problem);
        else
            out.physics = FixProblem(d, m, problem);
        return out;
    });
}

// ---- physics_death_event_add: StarCraft II's own way to let go in Death ------------------

CommandResult DeathEventAdd(CommandContext& context, const json::Value&) {
    EditSession& session = context.session;
    if (!wem::IsStarCraft(session.Profile()))
        return CommandResult::Fail("Evt_Simulate is StarCraft II's and Heroes': Warcraft III lets go by its ragdolls.");
    const DeathSimulate now = DeathSimulateOf(session.Document(), session.ModelIndex());
    if (now.deathModel)
        return CommandResult::Fail("A death model simulates throughout: it needs no event.");
    CommandResult result;
    if (now.keyed.empty() && now.missing.empty()) {
        result.text = "The model has no Death clip to key.";
        return result;
    }
    const u32 added = AddDeathSimulate(session);
    result.data.set("added", Num(added));
    result.text = added == 0 ? "Every Death clip has its Evt_Simulate key already."
                             : "Keyed Evt_Simulate at 67 ms in " + std::to_string(added) + " Death clip(s).";
    return result;
}

} // namespace

void RegisterPhysicsRigCommands(CommandRegistry& r) {
    const std::string picks(kPicks);
    const std::string form(kForm);
    const std::string one = R"("body":{"type":"integer"},"shape":{"type":"integer","minimum":0})";

    const std::string recipe = R"("recipe":{"type":"object","description":"A ragdoll recipe's fields, as record_get reads a rig's recipe."})";
    r.Add("physics_death_event_add",
          "StarCraft II and Heroes: key Evt_Simulate at 67 ms in each Death clip that has none, the model's event "
          "node made when it has none: what lets every body but a Static or exempt one go in Death. One undo step.",
          Schema(""), {}, DeathEventAdd);
    r.Add("physics_rig_from_rig", "A ragdoll over the figure the rig describes, on death, with the default recipe.",
          Schema(R"("name":{"type":"string"},"symmetric":{"type":"boolean"})"), {},
          [](CommandContext& c, const json::Value& j) { return RigVerb(c, j, "from_rig"); });
    r.Add("physics_rig_build",
          "Build a ragdoll over the bones (the figure when none) as a recipe says: torso, head, limbs and props' "
          "shapes, tightness, thickness, range.",
          Schema(R"("bones":{"description":"Bone handles; the figure when absent."},"name":{"type":"string"},
                 "start":{"type":"string","enum":["animated","on_death","always","never"],"default":"on_death"},)" +
                 recipe + R"(,"symmetric":{"type":"boolean"})"),
          {}, RigBuild);
    r.Add("physics_rig_plan", "What a build (no rig) or an update of a rig would do, changing nothing.",
          Schema(R"("rig":{"type":"integer"},"bones":{"description":"Bone handles."},)" + recipe),
          {.readOnly = true, .idempotent = true}, RigPlan);
    r.Add("physics_rig_update", "Make a rig match its bones (or the ones named) and recipe, leaving locked records.",
          Schema(R"("rig":{"type":"integer"},"bones":{"description":"Bone handles."},)" + recipe +
                     R"(,"symmetric":{"type":"boolean"})",
                 R"("rig")"),
          {}, [](CommandContext& c, const json::Value& j) { return RigVerb(c, j, "update"); });
    r.Add("physics_rig_grow", "Only ever add: build from the bones or the figure, or add the bones to the rig.",
          Schema(R"("rig":{"type":"integer"},"bones":{"description":"Bone handles."},"name":{"type":"string"},"symmetric":{"type":"boolean"})"),
          {}, [](CommandContext& c, const json::Value& j) { return RigVerb(c, j, "grow"); });
    r.Add("physics_rig_add", "Add bones to a ragdoll.",
          Schema(R"("rig":{"type":"integer"},"bones":{"description":"Bone handles."},"symmetric":{"type":"boolean"})",
                 R"("rig","bones")"),
          {}, [](CommandContext& c, const json::Value& j) { return RigVerb(c, j, "add"); });
    r.Add("physics_rig_remove", "Take bones out of a ragdoll.",
          Schema(R"("rig":{"type":"integer"},"bones":{"description":"Bone handles."})", R"("rig","bones")"),
          {.destructive = true}, [](CommandContext& c, const json::Value& j) { return RigVerb(c, j, "remove"); });
    r.Add("physics_rig_refit_all", "Refit every unlocked member of a ragdoll in its own kind.",
          Schema(R"("rig":{"type":"integer"})", R"("rig")"), {},
          [](CommandContext& c, const json::Value& j) { return RigVerb(c, j, "refit_all"); });
    r.Add("physics_rig_delete", "Delete a ragdoll: the rig, its bodies and their joints.",
          Schema(R"("rig":{"type":"integer"})", R"("rig")"), {.destructive = true},
          [](CommandContext& c, const json::Value& j) { return RigVerb(c, j, "delete"); });
    r.Add("physics_rig_setup",
          "Make a setup over bones: hinged_part, hanging_chain (a plume, a tail), swinging_prop, welded_prop, debris, "
          "static_collider.",
          Schema(R"("bones":{"description":"Bone handles."},"kind":{"type":"string","enum":["hinged_part","hanging_chain","swinging_prop","welded_prop","debris","static_collider"]},)" +
                     form + R"(,"symmetric":{"type":"boolean"})",
                 R"("bones","kind")"),
          {}, RigSetup);
    r.Add("physics_rig_from_stage", "A rig from a Ragdoll pose stage's capsule chain.",
          Schema(R"("stage":{"type":"integer","minimum":0})", R"("stage")"), {},
          [](CommandContext& c, const json::Value& j) { return RigVerb(c, j, "from_stage"); });
    r.Add("physics_rig_balance_masses",
          "From the root down, raise a body lighter than a tenth of its holder and lower one heavier than it.",
          Schema(picks), {}, [](CommandContext& c, const json::Value& j) { return RigTune(c, j, true); });
    r.Add("physics_rig_clear_overlaps", "Part overlapping unjoined bodies by shrinking the smaller one's radius.",
          Schema(picks), {}, [](CommandContext& c, const json::Value& j) { return RigTune(c, j, false); });
    r.Add("physics_rig_fix", "Run a Problems row's fix, by its index in physics_query {\"what\":\"problems\"}.",
          Schema(R"("problem":{"type":"integer","minimum":0},"symmetric":{"type":"boolean"})", R"("problem")"), {},
          RigFix);
}

} // namespace whiteout::flakes::edit::commands
