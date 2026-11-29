// The physics commands' frame: physics_command_frame.h.

#include "edit/commands/physics_command_frame.h"

#include "edit/commands/command_args.h"
#include "edit/commands/command_registry.h"
#include "edit/commands/reflect_json.h"
#include "edit/edit_units.h"
#include "edit/handle_table.h"
#include "edit/node_edits.h"
#include "edit/physics_create.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_problems.h"
#include "edit/physics_select.h"
#include "edit/physics_simulate.h"
#include "edit/physics_tune.h"
#include "localization.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/gltf/json.h>
#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/physics/physics.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit::commands::physics_frame {

namespace {

const char* NeedWords(PhysicsNeed need) {
    switch (need) {
    case PhysicsNeed::Bones:
        return "bones";
    case PhysicsNeed::Bodies:
    case PhysicsNeed::BodiesInTreeOrder:
        return "bodies";
    case PhysicsNeed::Joints:
        return "joints";
    default:
        return "records";
    }
}

const char* PickKindName(Kind kind) {
    switch (kind) {
    case Kind::Bone:
        return "bone";
    case Kind::Body:
        return "body";
    case Kind::Joint:
        return "joint";
    case Kind::Rig:
        return "rig";
    case Kind::Collider:
        return "collider";
    case Kind::Cloth:
        return "cloth";
    default:
        return "force";
    }
}

const char* FixName(ProblemFix fix) {
    static constexpr const char* kNames[] = {
        "none",        "snap",       "pivot_on_child", "balance",      "clear_overlaps", "join",
        "limits_from_animation",     "fit",            "range_normal", "material",       "bake",
        "rebake",      "clear_clip_keys", "preheat_up", "pin_top_row", "raise_reach",    "remake_at_256",
        "remake_fewer", "full_detail", "remove_cloth_bone"};
    const usize i = static_cast<usize>(fix);
    return i < std::size(kNames) ? kNames[i] : "none";
}

bool SameProblem(const PhysicsProblem& a, const PhysicsProblem& b) {
    return a.kind == b.kind && a.key == b.key && a.subject == b.subject && a.picks == b.picks && a.clip == b.clip;
}

std::vector<u32> RecordIds(const wem::PhysicsSet& physics) {
    std::vector<u32> ids;
    for (const auto& r : physics.bodies)
        ids.push_back(r.id);
    for (const auto& r : physics.joints)
        ids.push_back(r.id);
    for (const auto& r : physics.colliders)
        ids.push_back(r.id);
    for (const auto& r : physics.cloths)
        ids.push_back(r.id);
    for (const auto& r : physics.rigs)
        ids.push_back(r.id);
    std::sort(ids.begin(), ids.end());
    return ids;
}

} // namespace

// ---- Reading a call --------------------------------------------------------------

/// One id or a list of them.
std::vector<u32> IdsOf(const json::Value* value) {
    std::vector<u32> out;
    if (!value || value->isNull())
        return out;
    if (value->isNumber())
        out.push_back(value->asU32());
    for (usize i = 0; value->isArray() && i < value->size(); ++i)
        out.push_back(value->at(i).asU32());
    return out;
}

/// The picks a call names, as the workspace's selection: bones by handle,
/// records by id. False, with @p error, for a handle or an id that names
/// nothing.
bool PicksOf(EditSession& session, const json::Value& json, PhysicsSelection& picks, std::string& error) {
    Args args(json, session);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (args.Has("bones"))
        for (const u32 node : args.Handles(HandleKind::Node, "bones"))
            picks.items.push_back({Kind::Bone, node});
    if (!args.Ok()) {
        error = args.Error();
        return false;
    }
    static constexpr std::pair<const char*, Kind> kKeys[] = {
        {"bodies", Kind::Body}, {"joints", Kind::Joint}, {"rigs", Kind::Rig},
        {"colliders", Kind::Collider}, {"cloths", Kind::Cloth}};
    for (const auto& [key, kind] : kKeys)
        for (const u32 id : IdsOf(json.find(key))) {
            const PhysicsPick pick{kind, id};
            if (!Exists(model, pick)) {
                error = std::string(key) + ": no such record has id " + std::to_string(id) +
                        " (physics_query lists them)";
                return false;
            }
            picks.items.push_back(pick);
        }
    return true;
}

/// What @p need takes of the call's picks: node indices for bones, record
/// ids otherwise. Empty, with @p error, when they give none.
std::vector<u32> Resolved(EditSession& session, const json::Value& json, PhysicsNeed need, std::string& error) {
    PhysicsSelection picks;
    if (!PicksOf(session, json, picks, error))
        return {};
    const PhysicsResolved resolved = Resolve(session.Document().models[session.ModelIndex()], picks, need);
    if (resolved.ids.empty())
        error = std::string("the call names no ") + NeedWords(need) +
                " to act on: give bones (handles), or bodies, joints, rigs, colliders or cloths (ids)";
    return resolved.ids;
}

/// A shape or a collider's own frame from `translate` and `rotate` (degrees),
/// in its bone's frame: easier to state than a matrix.
bool FrameArgs(EditSession& session, const json::Value& json, Matrix44f& frame, std::string& error) {
    Args args(json, session);
    const std::optional<Vector3f> translate = args.Vec3("translate");
    const std::optional<Quaternion> rotate = args.Rotation("rotate");
    if (!args.Ok()) {
        error = args.Error();
        return false;
    }
    if (translate || rotate) {
        wem::Transform t;
        t.translation = translate.value_or(Vector3f{0, 0, 0});
        t.rotation = rotate.value_or(Quaternion{0, 0, 0, 1});
        frame = wem::ToMatrix(t);
    }
    return true;
}

/// @p json without @p keys: what is left to patch onto a record.
json::Value Without(const json::Value& json, std::initializer_list<std::string_view> keys) {
    json::Value out = json::Value::object();
    for (usize i = 0; i < json.size(); ++i) {
        const json::Member& member = json.memberAt(i);
        if (std::find(keys.begin(), keys.end(), member.key) == keys.end())
            out.set(member.key, member.value);
    }
    return out;
}

/// The Create tab's form, from the call (§7.2): the material by preset id
/// or name, the state, and how a new body joins.
bool FormOf(EditSession& session, const json::Value& json, PhysicsCreateForm& form, std::string& error) {
    Args args(json, session);
    form.rigName = i18n::English("physics.rig.ragdoll");
    if (const json::Value* material = json.find("material"); material && !material->isNull()) {
        bool found = false;
        for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials())
            if ((material->isNumber() && material->asU32() == preset.id) ||
                (material->isString() && reflect_json::SameName(material->asString(), preset.name))) {
                form.material = preset.id;
                found = true;
            }
        if (!found) {
            std::string names;
            for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials())
                names += (names.empty() ? "" : ", ") + std::string(preset.name);
            error = "material is a preset's id or name: " + names;
            return false;
        }
    }
    form.state = args.Enum("state",
                           {{"dynamic", BodyState::Dynamic}, {"follows", BodyState::Follows},
                            {"static", BodyState::Static}, {"inherit", BodyState::Inherit}},
                           form.state);
    form.join = args.Bool("join", form.join);
    if (json.find("joint_kind")) {
        wem::JointKind kind = wem::JointKind::ConeTwist;
        if (!WemEnum(json, "joint_kind", kind, error))
            return false;
        form.jointKind = kind;
    }
    form.hullPoints = static_cast<u32>(std::clamp(args.Number("hull_points", 8.0f), 4.0f, 64.0f));
    form.range = args.Enum("range",
                           {{"stiff", RangePreset::Stiff}, {"normal", RangePreset::Normal},
                            {"loose", RangePreset::Loose}, {"free", RangePreset::Free},
                            {"by_role", RangePreset::ByRole}},
                           form.range);
    form.pivot = args.Enum("pivot", {{"child", JoinPivot::Child}, {"parent", JoinPivot::Parent},
                                     {"contact", JoinPivot::Contact}},
                           form.pivot);
    form.collide = args.Bool("collide", form.collide);
    if (args.Has("rig_name"))
        form.rigName = args.String("rig_name");
    form.fitBare = !args.Bool("by_hand", false);
    if (!args.Ok()) {
        error = args.Error();
        return false;
    }
    // Which ragdoll what is made goes in (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
    // §5.5); absent, the rule before Rig's row.
    if (const json::Value* into = json.find("into"); into && !into->isNull()) {
        const json::Value* rig = into->isObject() ? into->find("ragdoll") : nullptr;
        using K = PhysicsJoinTarget::Kind;
        if (rig != nullptr && rig->isNumber()) {
            form.target = {K::Rig, rig->asU32(), wem::RigStart::OnDeath};
            const wem::PhysicsSet& physics = session.Document().models[session.ModelIndex()].physics;
            if (physics.rig(form.target.rig) == nullptr) {
                error = "into.ragdoll " + std::to_string(form.target.rig) +
                        " is no ragdoll (physics_query {\"what\":\"rigs\"} lists them)";
                return false;
            }
        } else if (rig != nullptr && rig->isString() && (rig->asString() == "new" || rig->asString() == "none")) {
            form.target.kind = rig->asString() == "new" ? K::NewRagdoll : K::None;
        } else {
            error = R"(into is {"ragdoll": a rig id, "new" or "none", "starts": "on_death"|"always"|"animated"|"never"})";
            return false;
        }
        Args starts(*into, session);
        form.target.start = starts.Enum("starts",
                                        {{"on_death", wem::RigStart::OnDeath}, {"always", wem::RigStart::Always},
                                         {"animated", wem::RigStart::Animated}, {"never", wem::RigStart::Never}},
                                        wem::RigStart::OnDeath);
        if (!starts.Ok()) {
            error = "into: " + starts.Error();
            return false;
        }
    }
    return true;
}

// ---- The answer ----------------------------------------------------------------------

std::string Sentence(const PhysicsProblem& problem) {
    std::string sentence = problem.subject;
    if (!problem.key.empty()) {
        char text[320];
        std::snprintf(text, sizeof text, i18n::English(problem.key.c_str()), problem.subject.c_str());
        sentence = text;
    }
    if (problem.profile != wem::ProfileId::Count)
        sentence = std::string(wem::ToString(problem.profile)) + ": " + sentence;
    return sentence;
}

json::Value ProblemRow(const EditSession& session, const PhysicsProblem& problem, usize index) {
    json::Value row = json::Value::object();
    row.set("index", Num(static_cast<f64>(index)));
    row.set("severity", Str(wem::ToString(problem.severity)));
    row.set("text", Str(Sentence(problem)));
    json::Value records = json::Value::array();
    for (const PhysicsPick& pick : problem.picks) {
        json::Value r = json::Value::object();
        r.set("kind", Str(PickKindName(pick.kind)));
        if (pick.kind == Kind::Bone || pick.kind == Kind::Force)
            r.set("node", Str(session.Handles().HandleOf(HandleKind::Node, pick.id)));
        else
            r.set("id", Num(pick.id));
        records.push(std::move(r));
    }
    row.set("records", std::move(records));
    row.set("fix", Str(FixName(problem.fix)));
    if (problem.clip < session.Document().clips.size())
        row.set("clip", Str(session.Handles().HandleOf(HandleKind::Clip, problem.clip)));
    return row;
}

/// Runs @p verb as one call: the Problems before and after, the entry
/// committed with Symmetric as the call asks, and what it made.
CommandResult Run(CommandContext& context, const json::Value& json, const std::string& done, const Verb& verb) {
    EditSession& session = context.session;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<PhysicsProblem> before = FindProblems(document, model);
    const std::vector<u32> had = RecordIds(document.models[model].physics);
    Outcome out = verb(document, model);
    const bool changed = !out.physics.empty() || !out.anim.empty() || !out.added.empty() || !out.removed.empty();
    if (!changed && !out.why.empty())
        return CommandResult::Fail(out.why);
    // What the profile's format drops is not made (EDIT_MODE_SC2_PHYSICS_PLAN.md K7).
    if (!out.physics.empty())
        if (const std::string why = OfferRefusal(session.Profile(), out.physics); !why.empty()) {
            WritePhysics(document, out.physics.before, model);
            return CommandResult::Fail(why);
        }
    PhysicsViewOptions& view = session.PhysicsView();
    const bool users = view.symmetric;
    view.symmetric = json.boolOf("symmetric", false);
    if (!out.physics.empty())
        session.Commit(std::move(out.physics));
    view.symmetric = users;
    if (!out.anim.empty())
        session.Commit(std::move(out.anim));
    if (!out.added.empty())
        session.Commit(std::move(out.added));
    if (!out.removed.empty())
        session.Commit(std::move(out.removed));
    CommandResult result;
    result.data = std::move(out.data);
    std::vector<u32> made;
    const std::vector<u32> now = RecordIds(document.models[model].physics);
    std::set_difference(now.begin(), now.end(), had.begin(), had.end(), std::back_inserter(made));
    json::Value list = json::Value::array();
    for (const u32 id : made)
        list.push(Num(id));
    result.data.set("made", std::move(list));
    const std::vector<PhysicsProblem> after = changed ? FindProblems(document, model) : before;
    json::Value fixed = json::Value::array();
    json::Value caused = json::Value::array();
    for (const PhysicsProblem& p : before)
        if (std::none_of(after.begin(), after.end(), [&](const PhysicsProblem& q) { return SameProblem(p, q); }))
            fixed.push(ProblemRow(session, p, 0));
    for (usize i = 0; i < after.size(); ++i)
        if (std::none_of(before.begin(), before.end(), [&](const PhysicsProblem& q) { return SameProblem(after[i], q); }))
            caused.push(ProblemRow(session, after[i], i));
    json::Value problems = json::Value::object();
    problems.set("count", Num(static_cast<f64>(after.size())));
    const std::string summary = std::to_string(after.size()) + " Problems row(s)" +
                                (fixed.size() ? ", " + std::to_string(fixed.size()) + " gone" : std::string()) +
                                (caused.size() ? ", " + std::to_string(caused.size()) + " new" : std::string());
    problems.set("fixed", std::move(fixed));
    problems.set("new", std::move(caused));
    result.data.set("problems", std::move(problems));
    result.text = (changed ? done : "Nothing changed: it already is so.") +
                  (made.empty() ? std::string() : " Made " + std::to_string(made.size()) + " record(s).") +
                  (out.note.empty() ? std::string() : " " + out.note) + " " + summary + ".";
    return result;
}

/// A verb whose empty entry is a refusal, worded by the workspace's key.
Outcome Refused(const char* key) {
    Outcome out;
    out.why = key ? i18n::English(key) : "The verb was refused.";
    return out;
}

Outcome Failed(std::string why) {
    Outcome out;
    out.why = std::move(why);
    return out;
}

/// A verb over the records the call resolves to by @p need.
CommandResult OverPicks(CommandContext& context, const json::Value& json, PhysicsNeed need, const std::string& done,
                        const std::function<Outcome(wem::Document&, u32, const std::vector<u32>&)>& verb) {
    std::string error;
    const std::vector<u32> ids = Resolved(context.session, json, need, error);
    if (ids.empty())
        return CommandResult::Fail(error);
    return Run(context, json, done + " (" + std::to_string(ids.size()) + ")",
               [&](wem::Document& d, u32 m) { return verb(d, m, ids); });
}

u32 ClipArg(Args& args, const EditSession& session) {
    const u32 clip = args.Handle(HandleKind::Clip, "clip");
    if (args.Ok() && session.Document().clips[clip].model != session.ModelIndex())
        args.Fail("clip animates another model of the document");
    return clip;
}

std::string Schema(std::string properties, const char* required) {
    return std::string(R"({"type":"object","properties":{)") + properties + "}" +
           (*required ? std::string(R"(,"required":[)") + required + "]" : std::string()) +
           R"(,"additionalProperties":false})";
}

} // namespace whiteout::flakes::edit::commands::physics_frame
