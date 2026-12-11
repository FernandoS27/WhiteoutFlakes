// Profiles, the T-pose and reposing as commands (MCP_NEXT_PLAN.md 5.7): what
// the Profiles panel, the node panel's profile boxes, the LOD export settings
// and the Repose section do, each one journal entry. Making a profile active
// moves the session's profile with it, as the panel's button does.

#include "edit/commands/command_args.h"
#include "edit/commands/reflect_json.h"

#include "edit/drawn_file.h"
#include "edit/mesh_edits.h"
#include "edit/profile_edits.h"
#include "edit/profile_mask.h"
#include "edit/repose_edits.h"
#include "edit/rig_repose.h"
#include "edit/skin_setup_edit.h"
#include "edit/tpose_edits.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"

#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/rigging/tpose.h>

namespace whiteout::flakes::edit::commands {

namespace {

/// The workspace profile @p key names.
wem::ProfileId ProfileArg(Args& args, std::string_view key) {
    return args.Enum(key,
                     {{"wc3_reforged", wem::ProfileId::Wc3Reforged},
                      {"wc3_definitive", wem::ProfileId::Wc3Definitive},
                      {"wc3_classic", wem::ProfileId::Wc3Classic},
                      {"generic", wem::ProfileId::Generic},
                      {"sc2", wem::ProfileId::Sc2},
                      {"heroes", wem::ProfileId::Heroes}},
                     wem::ProfileId::Count);
}

json::Value ProfilesNow(const EditSession& session) {
    const wem::Document& document = session.Document();
    json::Value out = json::Value::object();
    json::Value carried = json::Value::array();
    for (const wem::ProfileId profile : kWorkspaceProfiles)
        if (document.carries(profile))
            carried.push(Str(wem::ToString(profile)));
    out.set("carried", std::move(carried));
    out.set("active", Str(wem::ToString(session.Profile())));
    out.set("main", Str(wem::ToString(document.defaultProfile)));
    return out;
}

CommandResult Refusal(ProfileRefusal refusal) {
    return CommandResult::Fail(i18n::English(ProfileRefusalKey(refusal)));
}

CommandResult ProfileDone(EditSession& session, ProfileEdit edit, const wem::Diagnostics& report, std::string done) {
    if (!session.Commit(std::move(edit)))
        return CommandResult::Fail("Nothing changed.");
    CommandResult result;
    result.data = ProfilesNow(session);
    const std::vector<wem::Diagnostic> said = report.bySeverity(wem::Severity::Warning);
    const usize warnings = said.size();
    result.data.set("warnings", Num(static_cast<f64>(warnings)));
    // What each says, as the viewer's log does: a count alone tells a caller
    // nothing to act on.
    json::Value messages = json::Value::array();
    for (const wem::Diagnostic& diagnostic : said)
        messages.push(Str(diagnostic.message));
    result.data.set("warningMessages", std::move(messages));
    result.text = std::move(done) + (warnings ? " " + std::to_string(warnings) + " warning(s) in the conversion." : "");
    return result;
}

CommandResult ProfileAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const wem::ProfileId profile = ProfileArg(args, "profile");
    const wem::ProfileId from = args.Has("from") ? ProfileArg(args, "from") : session.Profile();
    CrossingChoices choices;
    choices.textures = args.Bool("textures", true);
    choices.particles = args.Bool("particles", true);
    choices.popcorn = args.Bool("popcorn", true);
    choices.childModels = args.Enum<u8>("childModels", {{"off", 0}, {"particles", 1}, {"inline", 2}, {"separate", 3}}, 1);
    choices.eventObjects = args.Enum<u8>("eventObjects", {{"off", 0}, {"particles", 1}, {"projectors", 2}}, 1);
    if (!args.Ok())
        return args.Failed();
    if (const ProfileRefusal refusal = CanAddProfile(session.Document(), profile, from); refusal != ProfileRefusal::None)
        return Refusal(refusal);
    wem::Diagnostics report;
    ProfileEdit edit = AddProfile(session.Document(), profile, from, session.Profile(), &report,
                                  &session.State<ProfileHooks>().crossing, choices);
    if (edit.empty())
        return CommandResult::Fail("The profile could not be derived from " + std::string(wem::ToString(from)) + ".");
    return ProfileDone(session, std::move(edit), report,
                       "Added " + std::string(wem::ToString(profile)) + ", derived from " + wem::ToString(from) + ".");
}

CommandResult ProfileRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const wem::ProfileId profile = ProfileArg(args, "profile");
    if (!args.Ok())
        return args.Failed();
    if (const ProfileRefusal refusal = CanRemoveProfile(session.Document(), profile, session.Profile());
        refusal != ProfileRefusal::None)
        return Refusal(refusal);
    wem::Diagnostics report;
    return ProfileDone(session, RemoveProfile(session.Document(), profile, session.Profile(), &report), report,
                       "Removed " + std::string(wem::ToString(profile)) + " with its materials and their keys.");
}

CommandResult ProfileActivate(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const wem::ProfileId profile = ProfileArg(args, "profile");
    if (!args.Ok())
        return args.Failed();
    if (const ProfileRefusal refusal = CanActivateProfile(session.Document(), profile, session.Profile());
        refusal != ProfileRefusal::None)
        return Refusal(refusal);
    const std::string now = "Editing " + std::string(wem::ToString(profile)) +
                            " now; it is the main profile, the one the file opens as.";
    // Straight back across games is the undo of the move, exact where a
    // conversion back is not.
    if (const usize back = CursorBeforeMove(session, profile); back != kNoMove) {
        while (session.JournalCursor() > back && session.Undo()) {
        }
        CommandResult result;
        result.data = ProfilesNow(session);
        result.text = now + " The move here was undone, so nothing converted.";
        return result;
    }
    wem::Diagnostics report;
    ProfileEdit edit = ActivateProfile(session.Document(), profile, session.Profile(), &report);
    const bool moved = edit.converts;
    const bool restated = edit.restatesRig;
    return ProfileDone(session, std::move(edit), report,
                       now + (moved ? " Every clip was converted and every length restated in its game's units."
                                    : "") +
                           (restated ? " The skeleton was restated with pivots." : ""));
}

CommandResult ProfileConvert(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const wem::ProfileId profile = ProfileArg(args, "profile");
    if (!args.Ok())
        return args.Failed();
    if (const ProfileRefusal refusal = CanConvertProfile(session.Document(), profile); refusal != ProfileRefusal::None)
        return Refusal(refusal);
    const wem::ProfileId from = ConvertSource(session.Document(), profile);
    wem::Diagnostics report;
    ProfileEdit edit = ConvertProfile(session.Document(), profile, session.Profile(), &report);
    return ProfileDone(session, std::move(edit), report,
                       "Converted " + std::string(wem::ToString(from)) + " to " + wem::ToString(profile) +
                           (wem::IsStarCraft(profile) ? ": the same model, written for the other game."
                                                      : ": the same materials, read from the other art tier."));
}

CommandResult ProfileMasks(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const wem::ProfileId profile = ProfileArg(args, "profile");
    const bool on = args.Bool("on", true);
    const std::vector<u32> nodes = args.Has("nodes") ? args.Handles(HandleKind::Node, "nodes") : std::vector<u32>{};
    const std::vector<u32> meshes = args.Has("meshes") ? args.Handles(HandleKind::Mesh, "meshes") : std::vector<u32>{};
    if (!args.Ok())
        return args.Failed();
    if (nodes.empty() && meshes.empty())
        return CommandResult::Fail("Name nodes or meshes.");
    wem::Document& document = session.Document();
    if (!document.carries(profile))
        return CommandResult::Fail("The document does not carry " + std::string(wem::ToString(profile)) +
                                   "; profile_edit add makes it.");
    const wem::ProfileMask bits = ProfileMaskBits(document, profile);
    bool changed = false;
    if (!nodes.empty())
        changed |= session.Commit(SetNodeProfiles(document, session.ModelIndex(), nodes, bits, on));
    if (!meshes.empty())
        changed |= session.Commit(SetMeshProfiles(document, session.ModelIndex(), meshes, bits, on));
    CommandResult result;
    result.text = !changed ? "Nothing changed: it already is so."
                  : on     ? "They are in " + std::string(wem::ToString(profile)) + " now."
                           : "They are left out of " + std::string(wem::ToString(profile)) + " now.";
    return result;
}

CommandResult ProfileLodExport(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    const json::Value* fields = json.find("fields");
    if (!fields || !fields->isObject())
        return CommandResult::Fail("fields is required: generate, ratio1, ratio2, ratio3, lockBorders.");
    if (!WritesLevelLadder(session.DrawnProfile()))
        return CommandResult::Fail(std::string(wem::Profile(session.DrawnProfile()).displayName) +
                                   " writes no levels of detail; this is for a Reforged profile.");
    if (io::MdxVersionForWemProfile(session.DrawnProfile()) <= 800)
        return CommandResult::Fail("A classic file carries no levels of detail; this is for a Reforged profile.");
    wem::Document& document = session.Document();
    wem::LodExport next = document.models[session.ModelIndex()].lodExport;
    std::string error;
    if (fields->find("sourceHadLevels"))
        return CommandResult::Fail("fields.sourceHadLevels says what the file was read with; it is not set.");
    if (!JsonPatch(next, *fields, error))
        return CommandResult::Fail("fields." + error);
    for (const f32 ratio : next.ratios)
        if (!(ratio > 0.0f && ratio <= 1.0f))
            return CommandResult::Fail("A ratio is a share of the triangles, above 0 and at most 1.");
    CommandResult result;
    result.text = session.Commit(SetLodExport(document, session.ModelIndex(), next))
                      ? "Set the levels of detail the export writes."
                      : "Nothing changed: it already is so.";
    result.data = JsonRead(document.models[session.ModelIndex()].lodExport);
    return result;
}

// ---- The T-pose and reposing ----------------------------------------------------------

CommandResult SetupDone(EditSession& session, SkinSetupEdit edit, std::string done, std::string why) {
    if (edit.empty())
        return CommandResult::Fail(std::move(why));
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = std::move(done);
    return result;
}

const char* kNoSlot = "The model has no saved pose to change: repose tpose solves one, or repose turn starts one.";

CommandResult TPoseSolve(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    if (const char* refused = PivotRigRefusal(session.Document().models[session.ModelIndex()]))
        return CommandResult::Fail(i18n::English(refused));
    Args args(json, session);
    wem::TPoseRules rules;
    rules.arms = args.Bool("arms", rules.arms);
    rules.legs = args.Bool("legs", rules.legs);
    rules.spineAndHead = args.Bool("spine_and_head", rules.spineAndHead);
    rules.handsAndFeet = args.Bool("hands_and_feet", rules.handsAndFeet);
    rules.fingers = args.Bool("fingers", rules.fingers);
    rules.symmetry = args.Bool("symmetry", rules.symmetry);
    if (args.String("canon", "relaxed") == "t")
        rules.canon = wem::TPoseCanon::StrictT();
    if (!args.Ok())
        return args.Failed();
    wem::TPoseResult solved;
    SkinSetupEdit edit = SolveAndStoreTPose(session.Document(), session.ModelIndex(), rules, nullptr, solved);
    json::Value limbs = json::Value::array();
    for (const wem::TPoseLimb& limb : solved.limbs) {
        json::Value row = json::Value::object();
        row.set("end", Str(session.Handles().HandleOf(HandleKind::Node, limb.end)));
        row.set("turn_deg", Num(limb.turnDeg));
        row.set("landed_deg", Num(limb.landedDeg));
        row.set("landing", reflect_json::EnumToJson(limb.landing));
        row.set("refusal", reflect_json::EnumToJson(limb.refusal));
        row.set("in_canon", json::Value::boolean(limb.inCanon));
        row.set("digits", Num(static_cast<f32>(limb.digits)));
        row.set("digits_held", Num(static_cast<f32>(limb.digitsHeld)));
        limbs.push(std::move(row));
    }
    // The trunk's one row (EDIT_MODE_TPOSE_NEXT_PLAN.md N3), when the rule ran.
    json::Value trunk = json::Value::object();
    if (solved.trunk.tip != wem::kInvalidNode) {
        trunk.set("tip", Str(session.Handles().HandleOf(HandleKind::Node, solved.trunk.tip)));
        trunk.set("joints", Num(static_cast<f32>(solved.trunk.joints)));
        trunk.set("turn_deg", Num(solved.trunk.turnDeg));
        trunk.set("from_twin", json::Value::boolean(solved.trunk.fromTwin));
        trunk.set("frames", json::Value::boolean(solved.trunk.frames));
    }
    const usize joints = solved.joints.size();
    CommandResult result = SetupDone(session, std::move(edit),
                                     "Solved the T-pose: " + std::to_string(joints) + " joint(s) over " +
                                         std::to_string(solved.limbs.size()) + " limb(s), saved as the pose to bind.",
                                     "No limb to pose: the rig names none (rig_detect labels them), or every one "
                                     "already stands as the rules ask.");
    if (result.ok) {
        result.data.set("limbs", std::move(limbs));
        if (solved.trunk.tip != wem::kInvalidNode)
            result.data.set("trunk", std::move(trunk));
    }
    return result;
}

CommandResult TPoseLimbs(CommandContext& context, const json::Value& json, bool mirror) {
    EditSession& session = context.session;
    if (const char* refused = PivotRigRefusal(session.Document().models[session.ModelIndex()]))
        return CommandResult::Fail(i18n::English(refused));
    Args args(json, session);
    const std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const wem::Model& owner = document.models[session.ModelIndex()];
    if (ReposeSlotOf(owner) == wem::kInvalidIndex)
        return CommandResult::Fail(kNoSlot);
    if (TPoseLimbJoints(owner, nodes).empty())
        return CommandResult::Fail("None of those nodes is on a limb the rig names.");
    SkinSetupEdit edit = mirror ? MirrorTPoseLimbs(document, session.ModelIndex(), nodes)
                                : StraightenTPoseLimbs(document, session.ModelIndex(), nodes);
    return SetupDone(session, std::move(edit),
                     mirror ? "Mirrored the limbs onto the other side." : "Straightened the limbs.",
                     mirror ? "No joint of those limbs has a mirror partner." : "Those limbs are straight already.");
}

CommandResult ReposeJoints(CommandContext& context, const json::Value& json, int verb) {
    EditSession& session = context.session;
    if (const char* refused = PivotRigRefusal(session.Document().models[session.ModelIndex()]))
        return CommandResult::Fail(i18n::English(refused));
    Args args(json, session);
    const std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    if (!args.Ok())
        return args.Failed();
    wem::Model& owner = session.Document().models[session.ModelIndex()];
    if (ReposeSlotOf(owner) == wem::kInvalidIndex)
        return CommandResult::Fail(kNoSlot);
    if (verb == 2)
        return SetupDone(session, ZeroReposeJoints(owner, nodes), "Those joints take no turn now.",
                         "Those joints take no turn already.");
    bool changed = false;
    for (const u32 node : nodes) {
        SkinSetupEdit edit = verb == 0 ? ResetReposeJoint(owner, node) : LockReposeJoint(owner, node);
        if (!edit.empty())
            changed |= session.Commit(std::move(edit));
    }
    if (!changed)
        return CommandResult::Fail("Nothing changed: it already is so.");
    CommandResult result;
    result.text = verb == 0 ? "Reset: the solve sets those joints again." : "Locked: a solve leaves those joints.";
    return result;
}

CommandResult ReposeTurn(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    if (const char* refused = PivotRigRefusal(session.Document().models[session.ModelIndex()]))
        return CommandResult::Fail(i18n::English(refused));
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const std::optional<Quaternion> turn = args.Rotation("rotate");
    if (!args.Ok())
        return args.Failed();
    if (!turn)
        return CommandResult::Fail("rotate is required: degrees, Euler XYZ, in the world.");
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    wem::Model& owner = document.models[model];
    SkinSetupCapture capture;
    if (ReposeSlotOf(owner) == wem::kInvalidIndex) {
        CaptureSkinPoses(capture, owner);
        CaptureSkinAllNodes(capture, owner);
        AddReposeSlot(owner);
    } else {
        CaptureSkinNodes(capture, owner, std::span<const u32>(&node, 1));
    }
    const NodePose posed = PoseRepose(document, model);
    TurnReposeJoint(owner, node, posed, *turn);
    return SetupDone(session, MakeSkinSetupEdit(owner, std::move(capture)),
                     "Turned '" + session.Handles().HandleOf(HandleKind::Node, node) +
                         "' in the saved pose; a solve now leaves it.",
                     "That node did not turn.");
}

} // namespace

void RegisterProfileCommands(CommandRegistry& r) {
    const std::string profile =
        R"("profile":{"type":"string","enum":["wc3_reforged","wc3_definitive","wc3_classic","generic","sc2","heroes"]})";
    r.Add("profile_add",
          "Add a profile to the document, derived from another it carries (the edited one by default). StarCraft II "
          "or Heroes added from a Warcraft III profile is made as a StarCraft II export makes it, its baked maps "
          "written beside the model (`textures` false bakes none), and each material gets the .m3 block "
          "material_m3 edits. A Warcraft III "
          "profile added from StarCraft II or Heroes is made as an .mdx export makes it the same way: into Reforged "
          "or Definitive, `textures` bakes its maps and `particles` builds each particle system and ribbon as a "
          "PopcornFX effect with CornSyrup, a CORN child of the system that profile alone holds (both default "
          "true). StarCraft II or Heroes added from Warcraft III takes the .m3 export's effect choices, each made "
          "that profile's alone: `particles` crosses the emitters and ribbons, `popcorn` fits the PopcornFX effects "
          "too (slow), `childModels` off|particles|inline|separate and `eventObjects` off|particles|projectors "
          "(default particles each).",
          R"({"type":"object","properties":{)" + profile +
              R"(,"from":{"type":"string","enum":["wc3_reforged","wc3_definitive","wc3_classic","generic","sc2","heroes"]},"textures":{"type":"boolean"},"particles":{"type":"boolean"},"popcorn":{"type":"boolean"},"childModels":{"type":"string","enum":["off","particles","inline","separate"]},"eventObjects":{"type":"string","enum":["off","particles","projectors"]}},"required":["profile"],"additionalProperties":false})",
          {}, ProfileAdd);
    r.Add("profile_remove", "Remove a profile, its materials and their keys; not the one being edited.",
          R"({"type":"object","properties":{)" + profile + R"(},"required":["profile"],"additionalProperties":false})",
          {.destructive = true}, ProfileRemove);
    r.Add("profile_activate",
          "Edit another profile the document carries; it becomes the main one, the profile the file opens as. When "
          "the game changes, every clip converts to its rules and every length to its units, and a StarCraft "
          "skeleton moving to Warcraft III is restated with pivots (a bone that shears gains a `_stretch` helper); "
          "straight back with nothing edited between undoes the move instead.",
          R"({"type":"object","properties":{)" + profile + R"(},"required":["profile"],"additionalProperties":false})",
          {.idempotent = true}, ProfileActivate);
    r.Add("profile_convert",
          "Convert the Reforged profile to Definitive Edition (wc3_definitive), or back (wc3_reforged): the same "
          "materials, nodes and keys under the other name, which says the art tier the model's textures are read "
          "from. StarCraft II (sc2) and Heroes (heroes) convert into each other the same way. Nothing is derived.",
          R"({"type":"object","properties":{)" + profile + R"(},"required":["profile"],"additionalProperties":false})",
          {}, ProfileConvert);
    r.Add("profile_masks", "Put nodes and meshes in a profile (on) or leave them out of it (off).",
          R"({"type":"object","properties":{)" + profile +
              R"(,"nodes":{"description":"Node handles."},"meshes":{"description":"Mesh handles."},
              "on":{"type":"boolean","default":true}},"required":["profile"],"additionalProperties":false})",
          {.idempotent = true}, ProfileMasks);
    r.Add("profile_lod_export",
          "The levels of detail a Reforged export writes: generate, ratio1-3 (shares of the triangles), lockBorders.",
          R"({"type":"object","properties":{"fields":{"type":"object"}},"required":["fields"],"additionalProperties":false})",
          {.idempotent = true}, ProfileLodExport);
}

void RegisterReposeCommands(CommandRegistry& r) {
    const std::string nodes = R"({"type":"object","properties":{"nodes":{"description":"Node handles."}},"required":["nodes"],"additionalProperties":false})";
    r.Add("tpose_solve",
          "Solve the rig's limbs into the T-pose canon (relaxed A, or t) and save it as the pose to bind; joints set "
          "by hand are kept.",
          R"({"type":"object","properties":{"arms":{"type":"boolean","default":true},"legs":{"type":"boolean","default":true},
            "spine_and_head":{"type":"boolean","default":true},"hands_and_feet":{"type":"boolean","default":true},
            "fingers":{"type":"boolean","default":true},
            "symmetry":{"type":"boolean","default":true},"canon":{"type":"string","enum":["relaxed","t"],"default":"relaxed"}},
            "additionalProperties":false})",
          {}, TPoseSolve);
    r.Add("tpose_mirror", "Mirror the named limbs' saved pose onto their other side.", nodes, {},
          [](CommandContext& c, const json::Value& j) { return TPoseLimbs(c, j, true); });
    r.Add("tpose_straighten", "Straighten the named limbs in the saved pose.", nodes, {},
          [](CommandContext& c, const json::Value& j) { return TPoseLimbs(c, j, false); });
    r.Add("repose_reset", "Give joints of the saved pose back to the solve.", nodes, {.idempotent = true},
          [](CommandContext& c, const json::Value& j) { return ReposeJoints(c, j, 0); });
    r.Add("repose_lock", "Keep joints of the saved pose as they are: a solve leaves them.", nodes, {.idempotent = true},
          [](CommandContext& c, const json::Value& j) { return ReposeJoints(c, j, 1); });
    r.Add("repose_zero", "Take every turn off joints of the saved pose.", nodes, {.idempotent = true},
          [](CommandContext& c, const json::Value& j) { return ReposeJoints(c, j, 2); });
    r.Add("repose_turn", "Turn a joint of the saved pose by a world rotation (degrees); the solve then leaves it.",
          R"({"type":"object","properties":{"node":{"type":"string"},
            "rotate":{"description":"[x,y,z] degrees, Euler XYZ, in the world, or {\"quat\":[x,y,z,w]}."}},
            "required":["node","rotate"],"additionalProperties":false})",
          {}, ReposeTurn);
}

} // namespace whiteout::flakes::edit::commands
