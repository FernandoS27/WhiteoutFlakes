// `rig_build` and the rig half of `validate` (MCP_SERVER_PLAN.md M3.3, M3.5):
// a template's joints added as nodes in one group, the rig detected again, and
// every bone the detection reads otherwise than the template meant named; and
// the checks a Warcraft III rig has to pass. `rig_rebuild_ik`: the limbs 3ds
// Max held by IK on a StarCraft II model (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R6).

#include "edit/anim_entries.h"
#include "edit/commands/command_args.h"
#include "edit/commands/element_offer.h"
#include "edit/curve_fit_tool.h"
#include "edit/ik_rebuild.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "edit/rig_edits.h"
#include "edit/rig_templates.h"
#include "edit/sc2_units.h"

#include <whiteout/models/wem/rigging/ik_joints.h>
#include <whiteout/models/wem/rigging/record.h>

#include <algorithm>
#include <map>

namespace whiteout::flakes::edit::commands {

namespace {

constexpr usize kIssueRows = 50;

json::Value RigOf(wem::RigRole role, wem::RigSide side, wem::RigLimb limb) {
    json::Value out = json::Value::object();
    out.set("role", Str(wem::ToString(role)));
    out.set("side", Str(wem::ToString(side)));
    out.set("limb", Str(wem::ToString(limb)));
    return out;
}

CommandResult RigBuild(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const RigTemplate kind = args.Enum("template",
                                       {{"biped", RigTemplate::Biped},
                                        {"quadruped", RigTemplate::Quadruped},
                                        {"bird", RigTemplate::Bird},
                                        {"chain", RigTemplate::Chain}},
                                       RigTemplate::Biped);
    const std::optional<u32> parent = args.OptionalHandle(HandleKind::Node, "parent");
    const std::vector<u32> meshes = MeshesArg(args, session);
    RigPlanOptions options;
    options.attachments = args.Bool("attachments", true);
    options.prefix = args.String("prefix");
    options.count = static_cast<u32>(std::clamp(args.Number("count", 4.0f), 2.0f, 64.0f));
    // The points `validate_rig` holds the rig to, and the unit: the drawn game's.
    const bool starcraft = wem::IsStarCraft(session.DrawnProfile());
    options.starcraftNames = starcraft;
    options.unit = starcraft ? kArtToolsUnit : 1.0f;
    std::unordered_map<std::string, Vector3f> landmarks;
    if (const json::Value* given = args.Raw("landmarks"); given && given->isObject())
        for (usize i = 0; i < given->size(); ++i) {
            const json::Member& m = given->memberAt(i);
            if (!m.value.isArray() || m.value.size() != 3) {
                args.Fail("landmarks." + m.key + " must be [x, y, z]");
                break;
            }
            landmarks[m.key] = Vector3f{m.value.at(0).asF32(), m.value.at(1).asF32(), m.value.at(2).asF32()};
        }
    if (!args.Ok())
        return args.Failed();
    wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return CommandResult::Fail("The document holds no model to rig.");
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    bool bounded = false;
    for (const u32 m : meshes) {
        const wem::Extent& b = model.meshes[m].bounds;
        options.lo = bounded ? Vector3f{(std::min)(options.lo.x, b.minimum.x), (std::min)(options.lo.y, b.minimum.y),
                                        (std::min)(options.lo.z, b.minimum.z)}
                             : b.minimum;
        options.hi = bounded ? Vector3f{(std::max)(options.hi.x, b.maximum.x), (std::max)(options.hi.y, b.maximum.y),
                                        (std::max)(options.hi.z, b.maximum.z)}
                             : b.maximum;
        bounded = true;
        const std::span<const Vector3f> at =
            model.meshes[m].attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        // Every vertex for a game model; a stride past that, which keeps the shape.
        const usize stride = (std::max<usize>)(1, at.size() / 20000);
        for (usize v = 0; v < at.size(); v += stride)
            options.points.push_back(at[v]);
    }
    // With no mesh, the template's figure in the file's unit.
    if (!bounded) {
        options.lo = options.lo * options.unit;
        options.hi = options.hi * options.unit;
    }
    const RigPlan plan = PlanRig(kind, landmarks, options);
    if (!plan.unknown.empty()) {
        std::string names;
        for (const char* n : TemplateLandmarks(kind))
            names += (names.empty() ? "" : ", ") + std::string(n);
        return CommandResult::Fail("landmark '" + plan.unknown.front() + "' is not one this template reads: " + names +
                                   ".");
    }
    // A second rig of the same names is two rigs nothing can tell apart.
    for (const TemplateJoint& joint : plan.joints)
        if (joint.kind != wem::NodeKind::Attachment && NodeNameTaken(*tree, joint.name))
            return CommandResult::Fail("'" + joint.name + "' is already a node. Pass a prefix for a second figure, "
                                       "or remove the old rig first.");
    std::vector<u32> made(plan.joints.size(), wem::kInvalidNode);
    std::vector<std::string> skipped;
    for (usize i = 0; i < plan.joints.size(); ++i) {
        const TemplateJoint& joint = plan.joints[i];
        // An attachment point the model already has stays the one it has.
        if (joint.kind == wem::NodeKind::Attachment && NodeNameTaken(*tree, joint.name)) {
            skipped.push_back(joint.name);
            continue;
        }
        const u32 under = joint.parent != wem::kInvalidIndex ? made[joint.parent] : parent.value_or(wem::kInvalidNode);
        const CreateTool tool = joint.kind == wem::NodeKind::Attachment ? CreateTool::Attachment : CreateTool::Bone;
        NodeDraft draft = BeginDraft(tool, *tree, under, joint.name);
        const wem::Transform parentWorld = draft.node.parent == wem::kInvalidNode ? wem::Transform{}
                                                                                  : tree->worldBind(draft.node.parent);
        wem::Transform world;
        world.translation = joint.at;
        draft.node.local = wem::Compose(wem::Inverse(parentWorld), world);
        NodeAddEdit add = AddNode(*tree, draft.node);
        if (add.empty())
            return CommandResult::Fail("'" + joint.name + "' could not be added.");
        made[i] = add.node;
        session.Commit(std::move(add));
    }
    RigEdit detected = DetectAgain(session.Document(), session.ModelIndex());
    if (!detected.empty())
        session.Commit(std::move(detected));
    // What the detection read, against what the template meant.
    CommandResult result;
    json::Value joints = json::Value::array();
    json::Value differ = json::Value::array();
    u32 bones = 0;
    u32 attachments = 0;
    for (usize i = 0; i < plan.joints.size(); ++i) {
        if (made[i] == wem::kInvalidNode)
            continue;
        const TemplateJoint& joint = plan.joints[i];
        const wem::Node& node = session.Nodes()->nodes[made[i]];
        const std::string handle(session.Handles().HandleOf(HandleKind::Node, made[i]));
        joints.push(Str(handle));
        if (joint.kind == wem::NodeKind::Attachment) {
            ++attachments;
            continue;
        }
        ++bones;
        const bool agrees = node.rig.role == joint.role &&
                            (joint.role == wem::RigRole::None ||
                             (node.rig.side == joint.side && node.rig.limb == joint.limb));
        if (!agrees) {
            json::Value row = json::Value::object();
            row.set("node", Str(handle));
            row.set("intended", RigOf(joint.role, joint.side, joint.limb));
            row.set("detected", RigOf(node.rig.role, node.rig.side, node.rig.limb));
            differ.push(std::move(row));
        }
    }
    json::Value measured = json::Value::array();
    for (const std::string& m : plan.measured)
        measured.push(Str(m));
    result.data.set("nodes", std::move(joints));
    result.data.set("differ", differ);
    result.data.set("measured", std::move(measured));
    result.text = "Built " + std::to_string(bones) + " bones and " + std::to_string(attachments) +
                  " attachment points" +
                  (plan.measured.empty() ? "" : " (" + std::to_string(plan.measured.size()) +
                                                    " landmarks measured from the bounds, not given)") +
                  ". " +
                  (differ.size() == 0 ? std::string("The rig detection reads every bone as the template means it.")
                                      : std::to_string(differ.size()) +
                                            " bone(s) read otherwise; see differ, and label them with node_edit "
                                            "rig_set if the template is right.");
    if (!skipped.empty())
        result.text += " Kept the model's own " + std::to_string(skipped.size()) + " attachment point(s).";
    return result;
}

CommandResult ValidateRig(CommandContext& context, const json::Value&) {
    const EditSession& session = context.session;
    const wem::NodeTree* tree = session.Nodes();
    CommandResult result;
    json::Value issues = json::Value::array();
    u32 errors = 0;
    u32 warnings = 0;
    const auto add = [&](bool error, const std::string& code, const std::string& message, const std::string& where) {
        (error ? errors : warnings) += 1;
        if (issues.size() >= kIssueRows)
            return;
        json::Value row = json::Value::object();
        row.set("severity", Str(error ? "error" : "warning"));
        row.set("code", Str(code));
        row.set("message", Str(message));
        if (!where.empty())
            row.set("where", Str(where));
        issues.push(std::move(row));
    };
    std::map<std::string, u32> roles;
    u32 bodies = 0;
    std::map<std::string, u32> names;
    if (tree) {
        const wem::ProfileId profile = session.DrawnProfile();
        const bool starcraft = wem::IsStarCraft(profile);
        const std::span<const char* const> points = AttachmentPointNames(profile);
        for (u32 n = 0; n < tree->size(); ++n) {
            const wem::Node& node = tree->nodes[n];
            if (node.removed)
                continue;
            const std::string handle(session.Handles().HandleOf(HandleKind::Node, n));
            if (node.name.size() > kMaxNodeNameBytes)
                add(true, "NameTooLong",
                    "'" + node.name.substr(0, 24) + "...' is " + std::to_string(node.name.size()) +
                        " bytes; an .mdx keeps 79.",
                    handle);
            ++names[node.name];
            if (node.kind == wem::NodeKind::Bone) {
                ++roles[wem::ToString(node.rig.role)];
                bodies += node.rig.role == wem::RigRole::Body ? 1u : 0u;
                if (node.rig.role == wem::RigRole::None && node.parent == wem::kInvalidNode)
                    add(false, "UnlabelledTop",
                        "a top bone with no role: the rig's tools and IK ignore it. Name it as the template does, "
                        "or label it with node_edit rig_set.",
                        handle);
            }
            if (node.kind == wem::NodeKind::Attachment &&
                std::find_if(points.begin(), points.end(), [&](const char* p) { return node.name == p; }) ==
                    points.end() &&
                !(starcraft ? std::string_view(node.name).starts_with("Ref_")
                            : std::string_view(node.name).ends_with(" Ref")))
                add(false, "AttachmentName",
                    starcraft ? "StarCraft II finds attachment points by name, and '" + node.name +
                                    "' is not one it looks for (Ref_Origin, Ref_Center, Ref_Overhead, ...)."
                              : "Warcraft III finds attachment points by name, and '" + node.name +
                                    "' is not one it looks for (Origin Ref, Overhead Ref, Head Ref, Chest Ref, "
                                    "Hand Left Ref, ...).",
                    handle);
        }
    }
    for (const auto& [name, count] : names)
        if (count > 1)
            add(false, "DuplicateName",
                std::to_string(count) + " nodes are called '" + name + "'; attachments and exports find the first.",
                name);
    if (bodies == 0 && !roles.empty())
        add(false, "NoBody", "no bone is the Body (the root that moves the figure); IK and posing need one.", "");
    json::Value counts = json::Value::object();
    for (const auto& [role, count] : roles)
        counts.set(role, Num(count));
    result.data.set("ok", json::Value::boolean(errors == 0));
    result.data.set("errors", Num(errors));
    result.data.set("warnings", Num(warnings));
    result.data.set("issues", std::move(issues));
    result.data.set("roles", std::move(counts));
    result.text = "rig: " + std::to_string(errors) + " error(s), " + std::to_string(warnings) + " warning(s).";
    return result;
}

CommandResult RigRebuildIk(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const bool list = args.Bool("list", false);
    const bool fit = args.Bool("fit", true);
    const bool fitCurves = args.Bool("fit_curves", false);
    std::vector<u32> picked;
    if (args.Has("nodes"))
        picked = args.Handles(HandleKind::Node, "nodes");
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree& tree = document.models[model].nodes;
    const std::vector<wem::IkJoint> found = OfferedIkJoints(document, model);
    CommandResult result;
    json::Value rows = json::Value::array();
    std::vector<wem::IkJoint> chosen;
    for (const wem::IkJoint& joint : found) {
        json::Value row = json::Value::object();
        row.set("node", Str(session.Handles().HandleOf(HandleKind::Node, joint.node)));
        row.set("host", Str(session.Handles().HandleOf(HandleKind::Node, joint.host)));
        row.set("held", Approx(joint.held));
        row.set("clips_held", Num(static_cast<f64>(joint.clips.size())));
        row.set("limb", json::Value::boolean(joint.chain));
        rows.push(std::move(row));
        const bool wanted = picked.empty() ? joint.chain
                                           : std::find(picked.begin(), picked.end(), joint.node) != picked.end();
        if (wanted)
            chosen.push_back(joint);
    }
    result.data.set("found", std::move(rows));
    if (list) {
        result.text = std::to_string(found.size()) + " joint(s) found; those with limb true are what a rebuild takes.";
        return result;
    }
    if (chosen.empty())
        return CommandResult::Fail("nothing to rebuild: no joint reads as a limb, and nodes names none of the found.");
    IkRebuildOptions options;
    options.fitGoals = fit;
    session.BeginGroup("Rebuild IK limbs");
    const IkRebuildReport report = RebuildIkLimbs(document, model, chosen, options, CommitTo(session));
    const bool lifted =
        fitCurves && session.Commit(FitRebuiltLimbs(document, model, report, session.State<CurveFitSettings>()));
    session.EndGroup();
    json::Value limbs = json::Value::array();
    for (const IkRebuiltLimb& limb : report.limbs) {
        json::Value row = json::Value::object();
        row.set("name", Str(limb.name));
        if (!limb.skipped.empty()) {
            row.set("left", Str(limb.skipped));
        } else {
            row.set("end", Str(session.Handles().HandleOf(HandleKind::Node, limb.end)));
            if (limb.goal < tree.size())
                row.set("goal", Str(session.Handles().HandleOf(HandleKind::Node, limb.goal)));
            row.set("drift", Approx(limb.drift));
            row.set("clips_held", Num(limb.heldClips));
            row.set("clips_let_go", Num(limb.letGoClips));
            row.set("end_miss", Approx(limb.endMiss));
        }
        limbs.push(std::move(row));
    }
    result.data.set("limbs", std::move(limbs));
    result.text = "Rebuilt " + std::to_string(report.rebuilt) + " of " + std::to_string(chosen.size()) +
                  " limb(s)" + (fit ? ", each with a fitted goal" : "") +
                  (lifted ? ", their tracks lifted to curves." : ".");
    return result;
}

} // namespace

void RegisterRigCommands(CommandRegistry& r) {
    r.Add("rig_build", "Build a skeleton from a template (biped, quadruped, bird, chain), fitted to landmarks and the "
                       "meshes' bounds, with the attachment points of the game being edited (Origin Ref, ...; "
                       "Ref_Origin, ... under StarCraft II and Heroes); reports any bone the rig detection reads "
                       "otherwise.",
          R"({"type":"object","properties":{
            "template":{"type":"string","enum":["biped","quadruped","bird","chain"],"default":"biped"},
            "landmarks":{"type":"object","description":"Points by name, document space, on the LEFT side (+Y) or the centre line: biped pelvis, chest, neck, head, head_top, shoulder, elbow, wrist, hip, knee, ankle, toe; quadruped adds tail_base, tail_tip, front_hip, front_knee, front_hock, front_foot, hock, foot; bird wing_root, wing_mid, wing_tip, tail; chain start, end. The rest are measured from the bounds."},
            "mesh":{"description":"The meshes whose bounds the measured landmarks come from; every mesh when absent."},
            "parent":{"type":"string","description":"A node to hang the rig's top under."},
            "prefix":{"type":"string","maxLength":24,"description":"Put in front of every joint name: a second figure."},
            "attachments":{"type":"boolean","default":true},
            "count":{"type":"integer","minimum":2,"maximum":64,"default":4,"description":"A chain's joints."}},
            "additionalProperties":false})",
          {}, RigBuild);
    r.Add("validate_rig", "Rig checks: names over 79 bytes, duplicate names, unlabelled top bones, no Body, attachment "
                          "names the game does not look for; and a count of every role.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {true, false, true, false},
          ValidateRig);
    r.Add("rig_rebuild_ik",
          "StarCraft II and Heroes models: find the limbs 3ds Max held by IK from the animations (a foot or hand hung "
          "from the root or its goal's dummy, meeting its shin's or forearm's tip), and rebuild them: each put under "
          "the bone it meets with every frame kept, its limb named, and with fit a Limb IK stage whose goal plays the "
          "animations. One undo step.",
          R"({"type":"object","properties":{
            "list":{"type":"boolean","default":false,"description":"Only list what is found."},
            "nodes":{"description":"The found nodes to rebuild; those that read as limbs when absent."},
            "fit":{"type":"boolean","default":true},
            "fit_curves":{"type":"boolean","default":false,"description":"Lift the rebuilt limbs' tracks and their controls' to curves at Fit Curves' settings."}},
            "additionalProperties":false})",
          {}, RigRebuildIk);
}

} // namespace whiteout::flakes::edit::commands
