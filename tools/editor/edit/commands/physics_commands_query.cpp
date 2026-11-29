// Physics commands, query and validate: see physics_commands.cpp.

#include "edit/anim_sample.h"
#include "edit/commands/command_args.h"
#include "edit/commands/command_registry.h"
#include "edit/commands/physics_command_frame.h"
#include "edit/commands/reflect_json.h"
#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/handle_table.h"
#include "edit/physics_create.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "edit/physics_fit.h"
#include "edit/physics_forces.h"
#include "edit/physics_problems.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_select.h"
#include "edit/physics_simulate.h"
#include "edit/physics_tune.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/gltf/json.h>
#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/physics/physics.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/rigging/record.h>

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit::commands {

using physics_frame::kDegree;
using physics_frame::IdsOf;
using physics_frame::Resolved;
using physics_frame::WemEnum;
using physics_frame::ProblemRow;
using physics_frame::Schema;

namespace {

const char* StateName(BodyState state) {
    switch (state) {
    case BodyState::Dynamic:
        return "dynamic";
    case BodyState::Follows:
        return "follows";
    case BodyState::Static:
        return "static";
    case BodyState::Inherit:
        return "inherit";
    default:
        return "custom";
    }
}

/// The Problems rows, found once per document revision: they are costly.
struct ProblemsFound {
    u64 revision = ~0ull;
    std::vector<PhysicsProblem> rows;
};

const std::vector<PhysicsProblem>& ProblemsOf(EditSession& session) {
    ProblemsFound& found = session.State<ProblemsFound>();
    if (found.revision != session.Revision()) {
        found.rows = FindProblems(session.Document(), session.ModelIndex());
        found.revision = session.Revision();
    }
    return found.rows;
}

/// Whether @p id passes the call's `ids`, or there are none.
bool Wanted(const std::vector<u32>& ids, u32 id) {
    return ids.empty() || std::find(ids.begin(), ids.end(), id) != ids.end();
}

CommandResult PhysicsQuery(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    const wem::Document& document = session.Document();
    const u32 modelIndex = session.ModelIndex();
    const wem::Model& model = document.models[modelIndex];
    const wem::PhysicsSet& physics = model.physics;
    Args args(json, session);
    const std::string what = args.String("what", "rigs");
    std::vector<u32> ids = IdsOf(json.find("ids"));
    // Bones narrow to their records, as a selection would.
    if (args.Has("bones")) {
        std::string error;
        const std::vector<u32> named = Resolved(session, json, PhysicsNeed::Records, error);
        if (!error.empty())
            return CommandResult::Fail(error);
        ids.insert(ids.end(), named.begin(), named.end());
    }
    const std::optional<u32> clip = args.OptionalHandle(HandleKind::Clip, "clip");
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    if (!args.Ok())
        return args.Failed();
    CommandResult result;
    json::Value items = json::Value::array();
    std::vector<std::string> degrees;
    const auto handle = [&](u32 node) {
        return node < model.nodes.size() ? Str(session.Handles().HandleOf(HandleKind::Node, node)) : json::Value{};
    };
    if (what == "rigs") {
        for (const wem::PhysicsRig& rig : physics.rigs) {
            if (!Wanted(ids, rig.id))
                continue;
            json::Value item = JsonRead(rig, &degrees);
            item.set("bones", HandleList(session, HandleKind::Node, RagdollBones(model, rig.id)));
            items.push(std::move(item));
        }
    } else if (what == "bodies") {
        const fit::Figure figure(model);
        f32 total = 0.0f;
        for (const wem::PhysicsBody& body : physics.bodies)
            total += fit::MassOf(model.nodes, body);
        for (const wem::PhysicsBody& body : physics.bodies) {
            if (!Wanted(ids, body.id))
                continue;
            json::Value item = JsonRead(body, &degrees);
            item.set("bone", handle(body.node));
            item.set("role", body.node < model.nodes.size() ? Str(wem::ToString(figure.Role(body.node))) : json::Value{});
            item.set("state",
                     Str(StateName(BodyStateOf(physics, body, wem::GameOf(context.session.Document().defaultProfile)))));
            const std::optional<u32> preset = wem::MatchSc2Preset(body);
            item.set("material_preset",
                     preset && *preset < wem::Sc2PhysicsMaterials().size() ? Str(wem::Sc2PhysicsMaterials()[*preset].name)
                                                                            : json::Value{});
            f32 volume = 0.0f;
            for (const wem::PhysicsShape& shape : body.shapes)
                volume += fit::VolumeOf(model.nodes, body.node, shape);
            const f32 mass = fit::MassOf(model.nodes, body);
            item.set("volume", Num(volume));
            item.set("mass", Num(mass));
            item.set("mass_share", Num(total > 0.0f ? mass / total : 0.0f));
            u32 points = 0;
            const f32 share = SkinShare(model, body, &points);
            item.set("skin_inside", Num(share));
            item.set("skin_points", Num(points));
            items.push(std::move(item));
        }
        json::Value overlaps = json::Value::array();
        for (const PhysicsProblem& row : ProblemsOf(session))
            if (row.kind == ProblemKind::Overlap && row.picks.size() == 2) {
                json::Value pair = json::Value::array();
                pair.push(Num(row.picks[0].id));
                pair.push(Num(row.picks[1].id));
                overlaps.push(std::move(pair));
            }
        result.data.set("overlaps", std::move(overlaps));
    } else if (what == "joints") {
        // Posed at the clip's time when one is named, else at rest.
        PoseTime when;
        when.globals = clip.has_value();
        if (clip) {
            when.clip = *clip;
            when.ms = ms;
            when.globalMs = static_cast<i32>(ms);
        }
        const NodePose pose = PoseNodes(document, modelIndex, when);
        for (const wem::PhysicsJoint& joint : physics.joints) {
            if (!Wanted(ids, joint.id))
                continue;
            json::Value item = JsonRead(joint, &degrees);
            const wem::PhysicsBody* a = physics.body(joint.bodyA);
            const wem::PhysicsBody* b = physics.body(joint.bodyB);
            if (a && b && a->node < pose.frame.size() && b->node < pose.frame.size()) {
                const JointPose at = JointPoseOf(joint.frameA * pose.frame[a->node], joint.frameB * pose.frame[b->node]);
                item.set("holder_bone", handle(a->node));
                item.set("held_bone", handle(b->node));
                item.set("swing_deg", Num(at.swing / kDegree));
                item.set("twist_deg", Num(at.twist / kDegree));
                item.set("past_limit_deg", Num(LimitExcess(joint, at) / kDegree));
            }
            items.push(std::move(item));
        }
    } else if (what == "colliders") {
        for (const wem::ClothCollider& collider : physics.colliders)
            if (Wanted(ids, collider.id)) {
                json::Value item = JsonRead(collider, &degrees);
                item.set("bone", handle(collider.node));
                items.push(std::move(item));
            }
    } else if (what == "cloths") {
        for (const wem::Cloth& cloth : physics.cloths)
            if (Wanted(ids, cloth.id)) {
                json::Value item = JsonRead(cloth, &degrees);
                const std::vector<u8> cage = CageVertices(model, cloth);
                item.set("cage_vertices", Num(static_cast<f64>(std::count(cage.begin(), cage.end(), u8{1}))));
                items.push(std::move(item));
            }
    } else if (what == "fields") {
        for (const u32 node : ForceFieldsOf(model)) {
            json::Value item = json::Value::object();
            item.set("node", handle(node));
            item.set("field", JsonRead(*ForceFieldOf(model, node), &degrees));
            items.push(std::move(item));
        }
    } else if (what == "spans") {
        if (!clip)
            return CommandResult::Fail("spans needs clip.");
        const auto spans = [&](const SwitchRow& row) {
            json::Value list = json::Value::array();
            bool keyed = false;
            for (const KeyedSpan& span : KeyedSpans(document, modelIndex, *clip, row, &keyed)) {
                json::Value s = json::Value::object();
                s.set("start_ms", Num(span.startMs));
                s.set("end_ms", Num(span.endMs));
                s.set("blend_from_ms", Num(span.blendFromMs));
                list.push(std::move(s));
            }
            json::Value item = json::Value::object();
            item.set("row", Str(row.kind == SwitchRow::Kind::Rig ? "rig" : row.kind == SwitchRow::Kind::Cloth ? "cloth" : "body"));
            item.set("record", Num(row.record));
            item.set("keyed", json::Value::boolean(keyed));
            item.set("spans", std::move(list));
            return item;
        };
        for (const wem::PhysicsRig& rig : physics.rigs)
            if (Wanted(ids, rig.id))
                items.push(spans({SwitchRow::Kind::Rig, rig.id}));
        for (const wem::PhysicsBody& body : physics.bodies)
            if (Wanted(ids, body.id) && Keyable(model, {SwitchRow::Kind::Body, body.id}))
                items.push(spans({SwitchRow::Kind::Body, body.id}));
        for (const wem::Cloth& cloth : physics.cloths)
            if (Wanted(ids, cloth.id))
                items.push(spans({SwitchRow::Kind::Cloth, cloth.id}));
        for (const u32 node : ForceFieldsOf(model)) {
            json::Value list = json::Value::array();
            for (const FieldSpan& span : KeyedFieldSpans(document, modelIndex, *clip, node)) {
                json::Value s = json::Value::object();
                s.set("start_ms", Num(span.startMs));
                s.set("end_ms", Num(span.endMs));
                list.push(std::move(s));
            }
            json::Value item = json::Value::object();
            item.set("row", Str("field"));
            item.set("record", handle(node));
            item.set("spans", std::move(list));
            items.push(std::move(item));
        }
        const wem::Clip& c = document.clips[*clip];
        if (c.physics)
            for (usize w = 0; w < c.physics->world.size(); ++w) {
                json::Value item = JsonRead(c.physics->world[w]);
                item.set("row", Str("world"));
                item.set("record", Num(static_cast<f64>(w)));
                items.push(std::move(item));
            }
    } else if (what == "problems") {
        const std::vector<PhysicsProblem>& rows = ProblemsOf(session);
        for (usize i = 0; i < rows.size(); ++i)
            items.push(ProblemRow(session, rows[i], i));
    } else if (what == "presets") {
        json::Value materials = json::Value::array();
        for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials()) {
            json::Value m = json::Value::object();
            m.set("id", Num(preset.id));
            m.set("name", Str(preset.name));
            m.set("density", Num(preset.material.density));
            materials.push(std::move(m));
        }
        result.data.set("materials", std::move(materials));
        json::Value cloths = json::Value::array();
        for (const wem::ClothPreset& preset : wem::Sc2ClothPresets())
            cloths.push(Str(preset.name));
        result.data.set("cloth_presets", std::move(cloths));
        static constexpr const char* kRanges[] = {"stiff", "normal", "loose", "free", "by_role"};
        static constexpr const char* kSetups[] = {"hinged_part", "hanging_chain", "swinging_prop",
                                                  "welded_prop", "debris",        "static_collider"};
        static constexpr const char* kStates[] = {"dynamic", "follows", "static", "inherit"};
        static constexpr const char* kShapes[] = {"sphere", "capsule", "box", "cylinder", "convexHull", "triangleMesh"};
        static constexpr const char* kJoints[] = {"spherical", "revolute", "coneTwist", "weld", "prismatic", "distance"};
        json::Value words = json::Value::object();
        const auto put = [&](const char* key, std::span<const char* const> list) {
            json::Value names = json::Value::array();
            for (const char* name : list)
                names.push(Str(name));
            words.set(key, std::move(names));
        };
        put("ranges", kRanges);
        put("setups", kSetups);
        put("states", kStates);
        put("shapes", kShapes);
        put("joints", kJoints);
        result.data.set("words", std::move(words));
    } else {
        return CommandResult::Fail("what is rigs, bodies, joints, colliders, cloths, fields, spans, problems or "
                                   "presets.");
    }
    result.data.set("what", Str(what));
    if (items.size())
        result.data.set("items", std::move(items));
    json::Value list = json::Value::array();
    for (const std::string& d : degrees)
        list.push(Str(d));
    result.data.set("degrees", std::move(list));
    result.text = "Physics " + what + ": " + std::to_string(result.data.arrayOf("items").size()) + " row(s)." +
                  (degrees.empty() ? std::string() : " Angles are degrees.");
    return result;
}

// ---- validate physics (4.7) ------------------------------------------------------------------

CommandResult ValidatePhysics(CommandContext& context, const json::Value& json) {
    const EditSession& session = context.session;
    wem::ProfileId target = session.DrawnProfile();
    std::string error;
    if (!WemEnum(json, "target", target, error))
        return CommandResult::Fail(error);
    // On a copy: restating for the target writes the physics.
    wem::Document copy = session.Document();
    wem::Diagnostics found;
    wem::FitPhysicsToProfile(copy, target, found);
    wem::CheckPhysicsForProfile(copy.models[session.ModelIndex()], target, found);
    CommandResult result;
    json::Value issues = json::Value::array();
    u32 errors = 0, warnings = 0;
    for (const wem::Diagnostic& d : found.all()) {
        errors += d.severity == wem::Severity::Error ? 1u : 0u;
        warnings += d.severity == wem::Severity::Warning ? 1u : 0u;
        if (issues.size() >= 50)
            continue;
        json::Value row = json::Value::object();
        row.set("severity", Str(wem::ToString(d.severity)));
        row.set("code", Str(wem::ToString(d.code)));
        row.set("message", Str(d.message));
        issues.push(std::move(row));
    }
    // The Problems rows; a Warcraft III target's own are its bake's.
    const std::vector<PhysicsProblem> problems = FindProblems(session.Document(), session.ModelIndex());
    json::Value rows = json::Value::array();
    for (usize i = 0; i < problems.size(); ++i) {
        const PhysicsProblem& p = problems[i];
        const bool bake = p.kind == ProblemKind::NotBaked || p.kind == ProblemKind::OutOfDate;
        // The target's own rows are the issues above; a bake's are a baking target's.
        if (p.kind == ProblemKind::Target || (bake && !BakeRowsFor(target)))
            continue;
        errors += p.severity == wem::Severity::Error ? 1u : 0u;
        warnings += p.severity == wem::Severity::Warning ? 1u : 0u;
        rows.push(ProblemRow(session, p, i));
    }
    result.data.set("ok", json::Value::boolean(errors == 0));
    result.data.set("target", Str(wem::ToString(target)));
    result.data.set("errors", Num(errors));
    result.data.set("warnings", Num(warnings));
    result.data.set("issues", std::move(issues));
    result.data.set("problems", std::move(rows));
    result.text = std::string("physics for ") + wem::ToString(target) + ": " + std::to_string(errors) +
                  " error(s), " + std::to_string(warnings) + " warning(s).";
    return result;
}

} // namespace

void RegisterPhysicsQueryCommands(CommandRegistry& r) {
    r.Add("validate_physics",
          "Physics checks for a target (the drawn profile when none): what the target's format carries and drops, "
          "and the Problems rows -- for Warcraft III, its bake rows (not baked, out of date).",
          Schema(R"("target":{"type":"string","enum":["wc3_classic","wc3_reforged","wc3_definitive","wow","sc2","heroes","diablo3","generic"]})"),
          {.readOnly = true, .idempotent = true}, ValidatePhysics);
    r.Add("physics_query",
          "Read the model's physics: rigs, bodies (with volume, mass, share, role, state, material, how much of the "
          "skin they hold), joints (posed at clip and ms: swing, twist, how far past the limit), colliders, cloths, "
          "fields, spans in a clip, the Problems rows with their fixes, and the presets. Angles are degrees.",
          Schema(R"("what":{"type":"string","enum":["rigs","bodies","joints","colliders","cloths","fields","spans","problems","presets"]},
                 "ids":{"description":"Record ids to narrow to."},"bones":{"description":"Bone handles: their records."},
                 "clip":{"type":"string"},"ms":{"type":"number","minimum":0})",
                 R"("what")"),
          {.readOnly = true, .idempotent = true}, PhysicsQuery);
}

} // namespace whiteout::flakes::edit::commands
