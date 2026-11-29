// Physics commands, joint: see physics_commands.cpp.

#include "edit/commands/command_args.h"
#include "edit/commands/command_registry.h"
#include "edit/commands/physics_command_frame.h"
#include "edit/commands/reflect_json.h"
#include "edit/edit_units.h"
#include "edit/handle_table.h"
#include "edit/physics_create.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "edit/physics_select.h"
#include "edit/physics_tune.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/gltf/json.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/physics/physics.h>

#include <functional>
#include <string>
#include <vector>

namespace whiteout::flakes::edit::commands {

using physics_frame::Kind;
using physics_frame::kDegree;
using physics_frame::PicksOf;
using physics_frame::WemEnum;
using physics_frame::FrameArgs;
using physics_frame::FormOf;
using physics_frame::Outcome;
using physics_frame::Run;
using physics_frame::OverPicks;
using physics_frame::Refused;
using physics_frame::kPicks;
using physics_frame::kForm;
using physics_frame::Schema;

namespace {

/// `a` or `b`: {"bone": handle} or {"body": id}.
bool PickArg(EditSession& session, const json::Value& json, const char* key, PhysicsPick& pick, std::string& error) {
    const json::Value* given = json.find(key);
    if (!given || !given->isObject()) {
        error = std::string(key) + " takes {\"bone\": handle} or {\"body\": id}";
        return false;
    }
    if (given->find("body")) {
        pick = {Kind::Body, given->u32Of("body")};
        if (!session.Document().models[session.ModelIndex()].physics.body(pick.id)) {
            error = std::string(key) + ".body " + std::to_string(pick.id) + " is no body";
            return false;
        }
        return true;
    }
    Args args(*given, session);
    pick = {Kind::Bone, args.Handle(HandleKind::Node, "bone")};
    if (!args.Ok()) {
        error = std::string(key) + ": " + args.Error();
        return false;
    }
    return true;
}

CommandResult JointConnect(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    PhysicsCreateForm form;
    PhysicsPick a, b;
    if (!FormOf(session, json, form, error) || !PickArg(session, json, "a", a, error) ||
        !PickArg(session, json, "b", b, error))
        return CommandResult::Fail(error);
    return Run(context, json, "Joined the two.", [&](wem::Document& d, u32 m) {
        if (const char* why = CanJoin(d, m, a, b, form.fitBare))
            return Refused(why);
        Outcome out;
        std::vector<u32> made;
        out.physics = JoinBodies(d, m, a, b, form, &made);
        return out;
    });
}

CommandResult JointChain(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    PhysicsCreateForm form;
    PhysicsSelection picks;
    if (!FormOf(session, json, form, error) || !PicksOf(session, json, picks, error))
        return CommandResult::Fail(error);
    if (JoinableCount(picks.items) < 2)
        return CommandResult::Fail("join_chain takes two or more bones or bodies.");
    return Run(context, json, "Joined each to the nearest one above it.", [&](wem::Document& d, u32 m) {
        Outcome out;
        std::vector<u32> made;
        out.physics = JoinSelected(d, m, picks.items, form, &made);
        return out;
    });
}

CommandResult JointRetype(CommandContext& context, const json::Value& json) {
    std::string error;
    wem::JointKind kind = wem::JointKind::ConeTwist;
    if (!json.find("kind") || !WemEnum(json, "kind", kind, error))
        return CommandResult::Fail(error.empty() ? "kind is required: spherical, revolute, coneTwist, weld, "
                                                   "prismatic or distance."
                                                 : error);
    return OverPicks(context, json, PhysicsNeed::Joints, std::string("Made the joints ") + wem::ToString(kind),
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         out.physics = RetypeJoints(d, m, ids, kind);
                         return out;
                     });
}

CommandResult JointRange(CommandContext& context, const json::Value& json) {
    Args args(json, context.session);
    const RangePreset preset = args.Enum("preset",
                                         {{"stiff", RangePreset::Stiff}, {"normal", RangePreset::Normal},
                                          {"loose", RangePreset::Loose}, {"free", RangePreset::Free},
                                          {"by_role", RangePreset::ByRole}},
                                         RangePreset::Normal);
    if (!args.Ok())
        return args.Failed();
    return OverPicks(context, json, PhysicsNeed::Joints, "Ranged the joints, locked",
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         out.physics = ApplyRangeTo(d, m, ids, preset);
                         return out;
                     });
}

CommandResult JointFromAnimation(CommandContext& context, const json::Value& json) {
    Args args(json, context.session);
    const std::vector<u32> clips = args.Has("clips") ? args.Handles(HandleKind::Clip, "clips") : std::vector<u32>{};
    const f32 margin = args.Number("margin_deg", 10.0f) * kDegree;
    if (!args.Ok())
        return args.Failed();
    return OverPicks(context, json, PhysicsNeed::Joints, "Ranged the joints to what the animations do, locked",
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         TuneReport report;
                         out.physics = LimitsFromAnimation(d, m, ids, clips, margin, &report);
                         if (!report.left.empty())
                             out.note = std::to_string(report.left.size()) +
                                        " joint(s) left: a ball, a weld, a slider or a distance has no range here.";
                         return out;
                     });
}

CommandResult JointFrameCommand(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    if (const json::Value* matrix = json.find("in_holder"); matrix && !matrix->isNull()) {
        const u32 joint = json.u32Of("joint", 0);
        Matrix44f frame = Matrix44f::identity();
        std::string error;
        if (matrix->isObject() ? !FrameArgs(session, *matrix, frame, error)
                               : !reflect_json::RawFromJson(*matrix, frame, error))
            return CommandResult::Fail("in_holder " + error);
        return Run(context, json, "Set joint " + std::to_string(joint) + "'s frame, locked.",
                   [&](wem::Document& d, u32 m) {
                       Outcome out;
                       out.physics = SetJointFrame(d, m, joint, frame);
                       if (out.physics.empty())
                           out.why = "joint " + std::to_string(joint) + " is no joint.";
                       return out;
                   });
    }
    Args args(json, session);
    const JointFrameOp op = args.Enum(
        "frame_op",
        {{"pivot_on_child", JointFrameOp::PivotOnChild},     {"pivot_on_parent", JointFrameOp::PivotOnParent},
         {"pivot_at_contact", JointFrameOp::PivotAtContact}, {"axis_along_bone", JointFrameOp::AxisAlongBone},
         {"axis_across_bend", JointFrameOp::AxisAcrossBend}, {"axis_of_holder", JointFrameOp::AxisOfHolder},
         {"axis_of_held", JointFrameOp::AxisOfHeld},         {"turn_about_bone", JointFrameOp::TurnAboutBone},
         {"turn_about_up", JointFrameOp::TurnAboutUp},       {"flip", JointFrameOp::Flip},
         {"reset_to_rig", JointFrameOp::ResetToRig}},
        JointFrameOp::Count);
    if (!args.Ok())
        return args.Failed();
    if (op == JointFrameOp::Count)
        return CommandResult::Fail("give frame_op (pivot_on_child, axis_across_bend, flip, reset_to_rig, ...) or "
                                   "in_holder (the joint's frame in its holder's node frame).");
    return OverPicks(context, json, PhysicsNeed::Joints, "Reframed the joints",
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         const wem::Model& owner = d.models[m];
                         for (const u32 id : ids)
                             if (const wem::PhysicsJoint* joint = owner.physics.joint(id))
                                 if (const char* why = CanReframe(owner, *joint, op))
                                     return Refused(why);
                         Outcome out;
                         out.physics = ReframeJoints(d, m, ids, op);
                         return out;
                     });
}

CommandResult JointCollide(CommandContext& context, const json::Value& json) {
    const bool collide = json.boolOf("collide", true);
    return OverPicks(context, json, PhysicsNeed::Joints, collide ? "The joined pairs collide" : "The joined pairs pass",
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         out.physics = SetCollide(d, m, ids, collide);
                         return out;
                     });
}

} // namespace

void RegisterPhysicsJointCommands(CommandRegistry& r) {
    const std::string picks(kPicks);
    const std::string form(kForm);
    const std::string one = R"("body":{"type":"integer"},"shape":{"type":"integer","minimum":0})";

    const std::string end = R"({"type":"object","description":"{\"bone\": handle} or {\"body\": id}."})";
    r.Add("physics_joint_connect",
          "Join two bones or bodies; a bone with no body is fitted one. The higher one holds; the pair joins a ragdoll.",
          Schema(R"("a":)" + end + R"(,"b":)" + end + "," + form + R"(,"symmetric":{"type":"boolean"})",
                 R"("a","b")"),
          {}, JointConnect);
    r.Add("physics_joint_chain", "Join each named bone or body to its nearest named one above, in tree order.",
          Schema(picks + "," + form), {}, JointChain);
    r.Add("physics_joint_retype", "Make joints another kind where they stand, with that kind's range.",
          Schema(picks + R"(,"kind":{"type":"string","enum":["spherical","revolute","coneTwist","weld","prismatic","distance"]})",
                 R"("kind")"),
          {}, JointRetype);
    r.Add("physics_joint_range", "Set joints' range from a preset: stiff, normal, loose, free, by_role. Locks them.",
          Schema(picks + R"(,"preset":{"type":"string","enum":["stiff","normal","loose","free","by_role"]})",
                 R"("preset")"),
          {}, JointRange);
    r.Add("physics_joint_from_animation",
          "Range joints to what their bones do in the clips (every clip when none), widened by a margin. Locks them.",
          Schema(picks + R"(,"clips":{"description":"Clip handles."},"margin_deg":{"type":"number","minimum":0,"default":10})"),
          {}, JointFromAnimation);
    r.Add("physics_joint_frame",
          "Move joints' pivot or turn their axes (frame_op), or set one joint's frame in its holder's node frame "
          "(joint and in_holder {translate, rotate} or a 4x4 matrix).",
          Schema(picks + R"(,"frame_op":{"type":"string","enum":["pivot_on_child","pivot_on_parent","pivot_at_contact","axis_along_bone","axis_across_bend","axis_of_holder","axis_of_held","turn_about_bone","turn_about_up","flip","reset_to_rig"]},
                 "joint":{"type":"integer"},"in_holder":{"description":"{\"translate\": [..], \"rotate\": [..]} or 4 rows of 4."})"),
          {}, JointFrameCommand);
    r.Add("physics_joint_collide", "Let joints' two bodies collide, or not.",
          Schema(picks + R"(,"collide":{"type":"boolean","default":true})"), {}, JointCollide);
}

} // namespace whiteout::flakes::edit::commands
