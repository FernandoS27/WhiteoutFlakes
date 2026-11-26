// Physics as commands (MCP_NEXT_PLAN.md Phase 4): the Physics workspace's
// verbs -- Create, Ragdoll, Edit, Cloth, Forces, Simulate -- over the functions
// its panels call, so an agent's edit is the user's, one undo step each.
//
// Records go by id (physics_query lists them), bones by handle. A call names
// what it acts on as bones, bodies, joints, rigs, colliders or cloths, and
// `Resolve` reads them as the workspace reads its selection: a bone gives its
// bodies and the joints above them. The user's saved Symmetric never mirrors
// an agent's edit; `symmetric` asks for it. Every call reports the records it
// made and the Problems rows it fixed or caused.

#include "edit/commands/command_args.h"
#include "edit/commands/element_offer.h"
#include "edit/commands/physics_jobs.h"
#include "edit/commands/reflect_json.h"
#include "edit/commands/selection_query.h"

#include "edit/edit_units.h"
#include "edit/node_edits.h"
#include "edit/physics_cloth.h"
#include "edit/physics_create.h"
#include "edit/physics_death.h"
#include "edit/physics_forces.h"
#include "edit/physics_problems.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_simulate.h"
#include "edit/physics_test.h"
#include "edit/physics_tune.h"
#include "localization.h"

#include <whiteout/models/wem/physics/cloth_cage.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/physics/references.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <functional>
#include <iterator>
#include <thread>

namespace whiteout::flakes::edit::commands {

namespace {

using Kind = PhysicsPick::Kind;
constexpr f32 kDegree = 0.017453293f;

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

/// An enum of @p json[@p key] by its WEM name (`ToString`), or @p fallback.
template <class E>
bool WemEnum(const json::Value& json, const char* key, E& out, std::string& error) {
    const json::Value* given = json.find(key);
    if (!given || given->isNull())
        return true;
    std::string why;
    if (!reflect_json::EnumFromJson(*given, out, why)) {
        error = std::string(key) + " " + why;
        return false;
    }
    return true;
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

/// What a verb hands back: its entry, and why it did nothing when it did.
struct Outcome {
    PhysicsEdit physics;
    AnimEdit anim;
    NodeAddEdit added;
    NodeRemoveEdit removed;
    /// A refusal; empty when an empty entry means "already so".
    std::string why;
    /// A line of its own the answer adds.
    std::string note;
    json::Value data = json::Value::object();
};

using Verb = std::function<Outcome(wem::Document& document, u32 model)>;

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

/// Points from `points` ([[x,y,z],..], model space) or from `mesh` and
/// `where` (vertices, as select reads them).
bool PointsOf(CommandContext& context, const json::Value& json, std::vector<Vector3f>& points, std::string& error) {
    EditSession& session = context.session;
    if (const json::Value* list = json.find("points"); list && list->isArray()) {
        for (usize i = 0; i < list->size(); ++i) {
            f64 p[3] = {};
            if (!reflect_json::NumbersOf(list->at(i), 3, p)) {
                error = "points[" + std::to_string(i) + "] takes [x, y, z]";
                return false;
            }
            points.push_back(Vector3f{static_cast<f32>(p[0]), static_cast<f32>(p[1]), static_cast<f32>(p[2])});
        }
        return true;
    }
    const json::Value* where = json.find("where");
    if (!where || where->isNull()) {
        error = "give points ([[x, y, z], ..], model space) or mesh and where (vertices, as select reads them)";
        return false;
    }
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    if (!args.Ok()) {
        error = args.Error();
        return false;
    }
    Offer offer(context, meshes);
    for (const u32 m : meshes) {
        const PreparedMesh* view = offer.View(m);
        if (!view)
            continue;
        const std::vector<u32> ids = QueryElements(session, *view, m, MeshLevel::Vertex, *where, error);
        if (!error.empty())
            return false;
        for (const u32 id : ids)
            if (id < view->cast.positions.size())
                points.push_back(view->cast.positions[id]);
    }
    if (points.empty())
        error = "where chose no vertex";
    return error.empty();
}

// ---- physics_body ----------------------------------------------------------------------

CommandResult BodyAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    PhysicsCreateForm form;
    if (!FormOf(session, json, form, error))
        return CommandResult::Fail(error);
    Args args(json, session);
    const std::vector<u32> bones = args.Handles(HandleKind::Node, "bones");
    const bool separate = args.Bool("separate", false);
    const std::string mode = args.String("from", "fit");
    // Fitted to the bone's own vertices, or to the skin as shared out
    // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.3); absent, the skin.
    const bool own = args.String("placing", "skin") == "bone";
    const f32 influence = std::clamp(args.Number("influence", 0.25f), 0.01f, 1.0f);
    const f32 thickness = std::max(args.Number("thickness", 0.0f), 0.0f);
    if (!args.Ok())
        return args.Failed();
    wem::PhysicsShapeKind kind = wem::PhysicsShapeKind::Capsule;
    if (!WemEnum(json, "kind", kind, error))
        return CommandResult::Fail(error);
    std::optional<wem::PhysicsShape> byHand;
    if (mode == "stated") {
        const json::Value* given = json.find("stated");
        if (!given || !given->isObject())
            return CommandResult::Fail("from stated takes stated {kind, radius, length, halfExtents, points, translate, "
                                       "rotate}, in the bone's frame.");
        wem::PhysicsShape shape;
        if (!FrameArgs(session, *given, shape.transform, error) ||
            !JsonPatch(shape, Without(*given, {"translate", "rotate"}), error))
            return CommandResult::Fail("stated: " + error);
        byHand = shape;
    }
    std::vector<Vector3f> points;
    if (mode == "mesh" && !PointsOf(context, json, points, error))
        return CommandResult::Fail(error);
    const std::string done = "Added " + std::string(wem::ToString(byHand ? byHand->kind : kind)) + " body(ies) on " +
                             std::to_string(bones.size()) + " bone(s).";
    return Run(context, json, done, [&](wem::Document& document, u32 model) {
        Outcome out;
        std::vector<u32> made;
        if (byHand) {
            if (bones.size() != 1)
                return Failed("from stated puts one shape on one bone.");
            out.physics = BodyFromShape(document, model, bones[0], *byHand, form, separate, &made);
        } else if (mode == "mesh") {
            if (bones.size() != 1)
                return Failed("from mesh fits one bone's body to the points.");
            out.physics = BodyFromMesh(document, model, bones[0], kind, points, form, separate, &made);
        } else if (own) {
            out.physics = AddBoneBodies(document, model, bones, kind, influence, thickness, form, &made);
        } else if (bones.size() == 1) {
            out.physics = AddBody(document, model, bones[0], kind, form, separate, &made);
        } else {
            out.physics = AddBodiesAs(document, model, bones, kind, form, &made);
        }
        if (out.physics.empty())
            out.why = own ? "No body was added: each bone named has one already, is not live, or moves no vertex by "
                            "as much as influence."
                          : "No body was added: each bone named has one already (separate adds another), or is not live.";
        return out;
    });
}

/// `body` and `shape`: one shape of one body.
bool ShapeArgs(EditSession& session, const json::Value& json, u32& body, u32& shape, std::string& error) {
    Args args(json, session);
    body = static_cast<u32>(args.Number("body", 0.0f));
    shape = static_cast<u32>(args.Number("shape", 0.0f));
    const wem::PhysicsBody* found = session.Document().models[session.ModelIndex()].physics.body(body);
    if (!found) {
        error = "body " + std::to_string(body) + " is no body (physics_query {\"what\":\"bodies\"} lists them)";
        return false;
    }
    if (shape >= found->shapes.size() && args.Has("shape")) {
        error = "body " + std::to_string(body) + " has " + std::to_string(found->shapes.size()) +
                " shape(s); shape counts from 0";
        return false;
    }
    return true;
}

CommandResult ShapeVerb(CommandContext& context, const json::Value& json, const char* verb) {
    EditSession& session = context.session;
    std::string error;
    u32 body = 0, shape = 0;
    if (!ShapeArgs(session, json, body, shape, error))
        return CommandResult::Fail(error);
    wem::PhysicsShapeKind kind = wem::PhysicsShapeKind::Capsule;
    if (!WemEnum(json, "kind", kind, error))
        return CommandResult::Fail(error);
    const u32 hull = static_cast<u32>(std::clamp(json.numberOf("hull_points", 8.0), 4.0, 64.0));
    const std::string what(verb);
    std::vector<Vector3f> points;
    if (what == "hull_add" && !PointsOf(context, json, points, error))
        return CommandResult::Fail(error);
    const u32 point = json.u32Of("point", 0);
    const bool on = json.boolOf("on", true);
    return Run(context, json, "Body " + std::to_string(body) + ": " + what + ".", [&](wem::Document& d, u32 m) {
        Outcome out;
        if (what == "shape_add")
            out.physics = AddShape(d, m, body, kind, hull);
        else if (what == "shape_change")
            out.physics = ChangeShape(d, m, body, shape, kind, hull);
        else if (what == "shape_remove")
            out.physics = RemoveShape(d, m, body, shape);
        else if (what == "hull_add")
            out.physics = AddMeshPoints(d, m, body, shape, points, hull);
        else if (what == "hull_remove")
            out.physics = RemoveHullPoint(d, m, body, shape, point);
        else if (what == "cloth_collider")
            out.physics = SetShapeCollider(d, m, body, shape, on);
        if (out.physics.empty() && what == "shape_remove")
            out.why = "A body keeps its last shape; physics_remove removes the body.";
        if (out.physics.empty() && what == "hull_remove")
            out.why = "A hull keeps at least four points, and the shape must be a hull.";
        if (out.physics.empty() && what == "hull_add")
            out.why = "Points go to a hull or a mesh shape.";
        return out;
    });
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

CommandResult BodyRefit(CommandContext& context, const json::Value& json) {
    if (json.find("shape")) {
        std::string error;
        u32 body = 0, shape = 0;
        if (!ShapeArgs(context.session, json, body, shape, error))
            return CommandResult::Fail(error);
        const u32 hull = static_cast<u32>(std::clamp(json.numberOf("hull_points", 8.0), 4.0, 64.0));
        return Run(context, json, "Refitted shape " + std::to_string(shape) + " of body " + std::to_string(body) + ".",
                   [&](wem::Document& d, u32 m) {
                       Outcome out;
                       out.physics = RefitShape(d, m, body, shape, hull);
                       return out;
                   });
    }
    // To the bones' own vertices, each shape in its kind, joints left alone.
    if (json.stringOf("fit") == "bone") {
        const f32 influence = static_cast<f32>(std::clamp(json.numberOf("influence", 0.25), 0.01, 1.0));
        const u32 hull = static_cast<u32>(std::clamp(json.numberOf("hull_points", 8.0), 4.0, 64.0));
        return OverPicks(context, json, PhysicsNeed::Bodies, "Refitted to the bones' own vertices, unlocked",
                         [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                             Outcome out;
                             out.physics = RefitToBones(d, m, ids, influence, hull);
                             return out;
                         });
    }
    return OverPicks(context, json, PhysicsNeed::Records, "Refitted to the skin and the rig, unlocked",
                     [](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         out.physics = FitShapes(d, m, ids);
                         return out;
                     });
}

CommandResult BodyFitPoints(CommandContext& context, const json::Value& json) {
    std::vector<Vector3f> points;
    std::string error;
    if (!PointsOf(context, json, points, error))
        return CommandResult::Fail(error);
    const u32 hull = static_cast<u32>(std::clamp(json.numberOf("hull_points", 8.0), 4.0, 64.0));
    return OverPicks(context, json, PhysicsNeed::Bodies, "Fitted to " + std::to_string(points.size()) + " point(s)",
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         out.physics = FitToPoints(d, m, ids, points, hull);
                         return out;
                     });
}

CommandResult BodyStateCommand(CommandContext& context, const json::Value& json) {
    Args args(json, context.session);
    const BodyState state =
        args.Enum("state",
                  {{"dynamic", BodyState::Dynamic}, {"follows", BodyState::Follows}, {"static", BodyState::Static},
                   {"inherit", BodyState::Inherit}},
                  BodyState::Dynamic);
    if (!args.Ok())
        return args.Failed();
    return OverPicks(context, json, PhysicsNeed::Bodies, "Set the state of the bodies",
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         out.physics = SetBodiesState(d, m, ids, state);
                         return out;
                     });
}

CommandResult BodyMaterial(CommandContext& context, const json::Value& json) {
    PhysicsCreateForm form;
    std::string error;
    if (!json.find("material"))
        return CommandResult::Fail("material is required: a StarCraft II preset's id or name (physics_query "
                                   "{\"what\":\"presets\"} lists them).");
    if (!FormOf(context.session, json, form, error))
        return CommandResult::Fail(error);
    return OverPicks(context, json, PhysicsNeed::Bodies, "Gave the bodies a material",
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         out.physics = SetBodiesMaterial(d, m, ids, form.material);
                         return out;
                     });
}

CommandResult BodyScale(CommandContext& context, const json::Value& json) {
    const f32 factor = json.f32Of("factor", 1.0f);
    if (!(factor > 0.0f))
        return CommandResult::Fail("factor takes a number above 0: 1.1 grows by a tenth.");
    return OverPicks(context, json, PhysicsNeed::Bodies, "Scaled the bodies' shapes",
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         out.physics = ScaleShapes(d, m, ids, factor);
                         return out;
                     });
}

CommandResult BodyFitBoneLength(CommandContext& context, const json::Value& json) {
    return OverPicks(context, json, PhysicsNeed::Bodies, "Fitted to the bone's length, locked",
                     [](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         out.physics = FitToBoneLength(d, m, ids);
                         return out;
                     });
}

CommandResult Lock(CommandContext& context, const json::Value& json) {
    const bool locked = json.boolOf("locked", true);
    return OverPicks(context, json, PhysicsNeed::Records, locked ? "Locked" : "Unlocked",
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         out.physics = SetLocked(d, m, ids, locked);
                         return out;
                     });
}

CommandResult BodyAnchor(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    PhysicsCreateForm form;
    if (!FormOf(session, json, form, error))
        return CommandResult::Fail(error);
    return OverPicks(context, json, PhysicsNeed::Bodies, "Anchored to the bone above",
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         // One entry: each body hung from its anchor in turn.
                         PhysicsState before = CapturePhysics(d, m);
                         bool any = false;
                         for (const u32 id : ids)
                             any = !AnchorBody(d, m, id, form, nullptr).empty() || any;
                         out.physics = FinishPhysics(d, m, std::move(before));
                         if (!any)
                             out.why = "No body needs an anchor: one does when its ragdoll starts always, nothing "
                                       "holds it, no body above it is in its ragdoll, and its bone has a parent.";
                         return out;
                     });
}

CommandResult Mirror(CommandContext& context, const json::Value& json) {
    Args args(json, context.session);
    const wem::skinning::MirrorAxis axis =
        args.Enum("axis",
                  {{"x", wem::skinning::MirrorAxis::X}, {"y", wem::skinning::MirrorAxis::Y},
                   {"z", wem::skinning::MirrorAxis::Z}},
                  wem::skinning::MirrorAxis::Y);
    if (!args.Ok())
        return args.Failed();
    return OverPicks(context, json, PhysicsNeed::Records, "Mirrored onto the other side",
                     [&](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         std::vector<u32> made;
                         out.physics = MirrorRecords(d, m, ids, axis, &made);
                         if (out.physics.empty())
                             out.why = "Nothing mirrored: no named record's bone has a partner on the other side.";
                         return out;
                     });
}

CommandResult Remove(CommandContext& context, const json::Value& json) {
    return OverPicks(context, json, PhysicsNeed::Records, "Removed",
                     [](wem::Document& d, u32 m, const std::vector<u32>& ids) {
                         Outcome out;
                         out.physics = RemoveRecords(d, m, ids);
                         return out;
                     });
}

// ---- physics_joint -----------------------------------------------------------------------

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

// ---- physics_rig -----------------------------------------------------------------------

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

// ---- physics_cloth -----------------------------------------------------------------------

/// `mesh` and `where` (faces): the faces a cloth is made of, document numbering.
bool FacesOf(CommandContext& context, const json::Value& json, const char* key, ChosenFaces& faces,
             std::string& error) {
    EditSession& session = context.session;
    const json::Value* where = json.find(key);
    if (!where || where->isNull())
        return true;
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    if (!args.Ok()) {
        error = args.Error();
        return false;
    }
    if (meshes.size() != 1) {
        error = "a cloth is one mesh's faces: name one mesh";
        return false;
    }
    Offer offer(context, meshes);
    const PreparedMesh* view = offer.View(meshes[0]);
    if (!view) {
        error = "that mesh has no faces";
        return false;
    }
    const std::vector<u32> ids = QueryElements(session, *view, meshes[0], MeshLevel::Polygon, *where, error);
    if (!error.empty())
        return false;
    const std::vector<u32> document = DocumentFacesOf(*view);
    faces.mesh = meshes[0];
    for (const u32 id : ids)
        if (id < document.size() && document[id] != wem::kInvalidIndex)
            faces.faces.push_back(document[id]);
    std::sort(faces.faces.begin(), faces.faces.end());
    faces.faces.erase(std::unique(faces.faces.begin(), faces.faces.end()), faces.faces.end());
    if (faces.empty())
        error = std::string(key) + " chose no face";
    return error.empty();
}

/// The recipe *Make cloth* takes, as the Cloth tool builds it: the form's
/// defaults, the faces' name and bones, then the call's own fields.
bool ClothRecipeOf(const wem::Model& model, const ChosenFaces& faces, const json::Value& json,
                   const wem::ClothRecipe* base, wem::ClothRecipe& recipe, std::string& error) {
    if (base) {
        recipe = *base;
    } else {
        const wem::ClothRecipe fresh = wem::DefaultClothRecipe(model, faces.mesh, faces.faces);
        recipe.name = fresh.name;
        recipe.bones = fresh.bones;
        recipe.bakeInto = recipe.bones.empty() ? wem::ClothBakeInto::FullDetail : wem::ClothBakeInto::Bones;
    }
    const json::Value* given = json.find("recipe");
    if (given && !given->isNull() && !JsonPatch(recipe, *given, error)) {
        error = "recipe." + error;
        return false;
    }
    return true;
}

CommandResult ClothMake(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (json.find("section")) {
        Args args(json, session);
        const std::vector<u32> meshes = MeshesArg(args, session);
        const u32 section = static_cast<u32>(args.Number("section", 0.0f));
        if (!args.Ok())
            return args.Failed();
        if (meshes.size() != 1)
            return CommandResult::Fail("section names one mesh's section: give one mesh.");
        return Run(context, json, "Made a cloth of the whole section.", [&](wem::Document& d, u32 m) {
            if (const char* why = CanMakeCloth(d, m, meshes[0], section))
                return Refused(why);
            Outcome out;
            std::vector<u32> made;
            out.physics = MakeCloth(d, m, meshes[0], section, &made);
            return out;
        });
    }
    ChosenFaces faces, cage;
    if (!FacesOf(context, json, "where", faces, error) || !FacesOf(context, json, "cage_where", cage, error))
        return CommandResult::Fail(error);
    if (faces.empty())
        return CommandResult::Fail("Give mesh and where (faces, as select reads them), or mesh and section.");
    wem::ClothRecipe recipe;
    if (!ClothRecipeOf(model, faces, json, nullptr, recipe, error))
        return CommandResult::Fail(error);
    return Run(context, json, "Made a cloth of " + std::to_string(faces.faces.size()) + " face(s).",
               [&](wem::Document& d, u32 m) {
                   if (const char* why = CanMakeClothFrom(d, m, faces))
                       return Refused(why);
                   Outcome out;
                   std::vector<u32> made;
                   out.physics = MakeClothFrom(d, m, faces, recipe, &made, cage.faces);
                   return out;
               });
}

CommandResult ClothVerb(CommandContext& context, const json::Value& json, const char* verb) {
    EditSession& session = context.session;
    const std::string what(verb);
    const u32 id = json.u32Of("cloth", 0);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::Cloth* cloth = model.physics.cloth(id);
    if (!cloth)
        return CommandResult::Fail("cloth " + std::to_string(id) + " is no cloth (physics_query {\"what\":\"cloths\"} "
                                   "lists them).");
    std::string error;
    ChosenFaces faces;
    if (what == "remake" && !FacesOf(context, json, "where", faces, error))
        return CommandResult::Fail(error);
    wem::ClothRecipe recipe;
    if (what == "remake" && !ClothRecipeOf(model, faces, json, cloth->recipe ? &*cloth->recipe : nullptr, recipe, error))
        return CommandResult::Fail(error);
    return Run(context, json, "Cloth " + std::to_string(id) + ": " + what + ".", [&](wem::Document& d, u32 m) {
        Outcome out;
        if (what == "remake")
            out.physics = RemakeCloth(d, m, id, recipe, faces.empty() ? nullptr : &faces);
        else
            out.physics = DeleteCloth(d, m, id);
        return out;
    });
}

CommandResult ClothRename(CommandContext& context, const json::Value& json) {
    const u32 id = json.u32Of("cloth", 0);
    const std::string name = json.stringOf("name");
    const wem::Cloth* cloth = context.session.Document().models[context.session.ModelIndex()].physics.cloth(id);
    if (!cloth)
        return CommandResult::Fail("cloth " + std::to_string(id) + " is no cloth.");
    if (!cloth->recipe)
        return CommandResult::Fail("That cloth came with the file: its name is its cage section's, and has no recipe "
                                   "to hold another.");
    if (name.empty())
        return CommandResult::Fail("name is the cloth's new name; it is also the prefix of the bones an export makes.");
    return Run(context, json, "Renamed cloth " + std::to_string(id) + " " + name + ".", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.physics = RenameCloth(d, m, id, name);
        if (out.physics.empty())
            out.why = "The cloth has that name already.";
        return out;
    });
}

CommandResult ClothPins(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    const u32 id = json.u32Of("cloth", 0);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::Cloth* cloth = model.physics.cloth(id);
    if (!cloth)
        return CommandResult::Fail("cloth " + std::to_string(id) + " is no cloth.");
    // The recipe's rule again, the painted pins taken back
    // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6.3).
    if (json.boolOf("by_rule", false)) {
        if (!cloth->recipe)
            return CommandResult::Fail("That cloth came with the file: it has no recipe whose rule could pin it.");
        return Run(context, json, "Pinned cloth " + std::to_string(id) + " by its recipe's rule.",
                   [&](wem::Document& d, u32 m) {
                       Outcome out;
                       out.physics = PinsByRule(d, m, id);
                       return out;
                   });
    }
    const u32 mesh = cloth->cage.mesh;
    if (mesh >= model.meshes.size())
        return CommandResult::Fail("That cloth has no cage mesh.");
    const std::vector<u8> cage = CageVertices(model, *cloth);
    const auto positions =
        model.meshes[mesh].attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    std::vector<u32> vertices;
    std::string how;
    if (const json::Value* list = json.find("vertices"); list && list->isArray()) {
        vertices = IdsOf(list);
        how = "the vertices named";
    } else if (const json::Value* top = json.find("above"); top && top->isNumber()) {
        // A share of the cage's height, from its bottom: 0.9 pins the top tenth.
        f32 lo = 1e30f, hi = -1e30f;
        for (u32 v = 0; v < cage.size() && v < positions.size(); ++v)
            if (cage[v])
                lo = (std::min)(lo, positions[v].z), hi = (std::max)(hi, positions[v].z);
        const f32 cut = lo + static_cast<f32>(top->asNumber()) * (hi - lo);
        for (u32 v = 0; v < cage.size() && v < positions.size(); ++v)
            if (cage[v] && positions[v].z >= cut - 1e-4f * (hi - lo + 1.0f))
                vertices.push_back(v);
        how = "the cage above " + std::to_string(top->asNumber()) + " of its height";
    } else if (json.find("bones")) {
        Args args(json, session);
        const std::vector<u32> bones = args.Handles(HandleKind::Node, "bones");
        if (!args.Ok())
            return args.Failed();
        const f32 share = json.f32Of("share", 0.5f);
        const wem::Mesh& owner = model.meshes[mesh];
        for (u32 v = 0; v < cage.size() && v < owner.skin.vertexCount(); ++v) {
            if (!cage[v])
                continue;
            f32 weight = 0.0f;
            for (const wem::geom::Influence& influence : owner.skin.forVertex(v))
                if (std::find(bones.begin(), bones.end(), influence.bone) != bones.end())
                    weight += influence.weight;
            if (weight >= share)
                vertices.push_back(v);
        }
        how = "the cage's vertices skinned to those bones";
    } else {
        return CommandResult::Fail("Choose the pins: vertices (cage vertex ids), above (a share of the cage's "
                                   "height, 0.9 the top tenth) or bones (and share, 0.5).");
    }
    for (const u32 v : vertices)
        if (v >= cage.size() || !cage[v])
            return CommandResult::Fail("vertex " + std::to_string(v) + " is no vertex of that cloth's cage.");
    if (vertices.empty())
        return CommandResult::Fail("That chose no vertex of the cage.");
    const bool pin = !json.boolOf("free", false);
    return Run(context, json,
               std::string(pin ? "Pinned " : "Freed ") + std::to_string(vertices.size()) + " vertex(es): " + how + ".",
               [&](wem::Document& d, u32 m) {
                   Outcome out;
                   PhysicsState before = CapturePhysics(d, m, /*pins=*/true);
                   WritePins(d.models[m], mesh, vertices, !pin);
                   out.physics = FinishPhysics(d, m, std::move(before));
                   return out;
               });
}

CommandResult ColliderAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> bones = args.Handles(HandleKind::Node, "bones");
    if (!args.Ok())
        return args.Failed();
    std::optional<wem::ClothCollider> byHand;
    if (const json::Value* given = json.find("collider"); given && given->isObject()) {
        if (bones.size() != 1)
            return CommandResult::Fail("collider puts one collider on one bone.");
        wem::ClothCollider collider;
        std::string error;
        if (!FrameArgs(session, *given, collider.transform, error) ||
            !JsonPatch(collider, Without(*given, {"translate", "rotate"}), error))
            return CommandResult::Fail("collider: " + error);
        collider.node = bones[0];
        byHand = collider;
    }
    return Run(context, json, "Added cloth collider(s), offered to every cloth.", [&](wem::Document& d, u32 m) {
        Outcome out;
        std::vector<u32> made;
        out.physics = byHand ? AddCollider(d, m, *byHand, &made) : AddColliders(d, m, bones, &made);
        return out;
    });
}

// ---- physics_force -----------------------------------------------------------------------

CommandResult ForceAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const wem::ForceKind kind = args.Enum("kind",
                                          {{"directional", wem::ForceKind::Directional},
                                           {"radial", wem::ForceKind::Radial},
                                           {"drag", wem::ForceKind::Drag},
                                           {"vortex", wem::ForceKind::Vortex}},
                                          wem::ForceKind::Radial);
    const wem::ForceVolume volume = args.Enum("volume",
                                              {{"sphere", wem::ForceVolume::Sphere},
                                               {"cylinder", wem::ForceVolume::Cylinder},
                                               {"box", wem::ForceVolume::Box},
                                               {"hemisphere", wem::ForceVolume::Hemisphere},
                                               {"cone", wem::ForceVolume::Cone}},
                                              wem::ForceVolume::Sphere);
    const std::optional<u32> bone = args.OptionalHandle(HandleKind::Node, "bone");
    const f32 g = OneG(session.Document());
    const f32 strength = args.Number("strength_g", 1.0f) * g;
    if (!args.Ok())
        return args.Failed();
    wem::ForceFieldPayload field = NewForceField(kind, volume, strength, EditSize(session.Document(), 1.0f));
    std::string error;
    if (const json::Value* given = json.find("fields"); given && !given->isNull())
        if (!JsonPatch(field, *given, error))
            return CommandResult::Fail("fields." + error);
    // Its frame, stated in the bone's (the model's with none).
    Matrix44f frame = Matrix44f::identity();
    if (!FrameArgs(session, json, frame, error))
        return CommandResult::Fail(error);
    if (json.find("translate") || json.find("rotate"))
        field.transform = frame;
    return Run(context, json, "Added a force field at the model's root.", [&](wem::Document& d, u32 m) {
        Outcome out;
        u32 made = wem::kInvalidNode;
        out.added = AddForceField(d, m, bone.value_or(wem::kInvalidNode), field, &made);
        if (made != wem::kInvalidNode)
            out.data.set("node", Str(session.Handles().HandleOf(HandleKind::Node, made)));
        return out;
    });
}

std::optional<u32> FieldArg(EditSession& session, const json::Value& json, std::string& error) {
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    if (!args.Ok()) {
        error = args.Error();
        return std::nullopt;
    }
    if (!ForceFieldOf(session.Document().models[session.ModelIndex()], node)) {
        error = "node is no force field";
        return std::nullopt;
    }
    return node;
}

CommandResult ForceSet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> node = FieldArg(session, json, error);
    if (!node)
        return CommandResult::Fail(error);
    ForceState state{*node, *ForceFieldOf(session.Document().models[session.ModelIndex()], *node)};
    const json::Value* given = json.find("fields");
    if (!given || !JsonPatch(state.field, *given, error))
        return CommandResult::Fail(given ? "fields." + error : "fields is required: the field's own, as record_get "
                                                               "reads a force field node's forceField.");
    return Run(context, json, "Set the force field.", [&](wem::Document& d, u32 m) {
        Outcome out;
        const ForceState one[] = {state};
        out.physics = SetForceFields(d, m, one);
        return out;
    });
}

CommandResult ForceRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> node = FieldArg(session, json, error);
    if (!node)
        return CommandResult::Fail(error);
    return Run(context, json, "Removed the force field.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.removed = RemoveNodes(d, m, {*node});
        return out;
    });
}

u32 ClipArg(Args& args, const EditSession& session) {
    const u32 clip = args.Handle(HandleKind::Clip, "clip");
    if (args.Ok() && session.Document().clips[clip].model != session.ModelIndex())
        args.Fail("clip animates another model of the document");
    return clip;
}

CommandResult ForceSpans(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<u32> node = FieldArg(session, json, error);
    if (!node)
        return CommandResult::Fail(error);
    Args args(json, session);
    const u32 clip = ClipArg(args, session);
    const std::string verb = args.String("verb", "on");
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    if (!args.Ok())
        return args.Failed();
    const u32 end = static_cast<u32>(std::lround(session.Document().clips[clip].duration * 1000.0f));
    const u32 endMs = std::min(static_cast<u32>(std::max(0.0f, args.Number("end_ms", static_cast<f32>(end)))), end);
    if (verb != "on" && verb != "off" && verb != "pulse" && verb != "clear")
        return CommandResult::Fail("verb is on, off, pulse or clear.");
    return Run(context, json, "The field's spans in the clip: " + verb + ".", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = SpanEdit(d, m, {clip}, [&] {
            if (verb == "clear") {
                ClearFieldSpans(d, m, clip, *node);
                return;
            }
            std::vector<FieldSpan> spans = KeyedFieldSpans(d, m, clip, *node);
            spans = verb == "on"    ? FieldOnFrom(std::move(spans), ms, endMs)
                    : verb == "off" ? FieldOffFrom(std::move(spans), ms)
                                    : FieldPulse(std::move(spans), ms, endMs);
            WriteFieldSpans(d, m, clip, *node, std::move(spans));
        });
        return out;
    });
}

CommandResult ForceWorld(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ClipArg(args, session);
    const wem::BakeWorldForce::Kind kind = args.Enum(
        "force", {{"wind", wem::BakeWorldForce::Kind::Wind}, {"blast", wem::BakeWorldForce::Kind::Blast}},
        wem::BakeWorldForce::Kind::Wind);
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    if (!args.Ok())
        return args.Failed();
    return Run(context, json, "Added a world force to the clip's bake.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = SpanEdit(d, m, {clip}, [&] { AddWorldForce(d, clip, kind, ms); }, /*detach=*/false);
        return out;
    });
}

// ---- physics_sim -------------------------------------------------------------------------

CommandResult SimSwitch(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ClipArg(args, session);
    const u32 ms = static_cast<u32>(std::max(0.0f, args.Number("ms", 0.0f)));
    const SwitchVerb verb =
        args.Enum("verb", {{"on", SwitchVerb::On}, {"off", SwitchVerb::Off}, {"toggle", SwitchVerb::Toggle}},
                  SwitchVerb::On);
    if (!args.Ok())
        return args.Failed();
    PhysicsSelection picks;
    std::string error;
    if (!PicksOf(session, json, picks, error))
        return CommandResult::Fail(error);
    return Run(context, json, "Switched from " + std::to_string(ms) + " ms.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = SwitchPicks(d, m, clip, picks, ms, verb);
        // Empty is "already so" when something named can switch.
        const wem::Model& owner = d.models[m];
        const bool switchable = std::any_of(picks.items.begin(), picks.items.end(), [&](const PhysicsPick& pick) {
            if (pick.kind == Kind::Rig)
                return true;
            const wem::PhysicsBody* body = pick.kind == Kind::Body   ? owner.physics.body(pick.id)
                                           : pick.kind == Kind::Bone ? owner.physics.firstBodyOn(pick.id)
                                                                     : nullptr;
            return body && Keyable(owner, {SwitchRow::Kind::Body, body->id});
        });
        if (out.anim.empty() && !switchable)
            out.why = "Nothing named can switch: a Static or Inherit body takes its ancestor's state; name rigs, "
                      "or bodies that move on their own.";
        return out;
    });
}

CommandResult SimWholeClips(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::vector<ClipSwitch> switches;
    const json::Value& list = json.arrayOf("switches");
    for (usize i = 0; i < list.size(); ++i) {
        Args one(list.at(i), session);
        ClipSwitch s;
        s.clip = ClipArg(one, session);
        s.on = one.Bool("on", true);
        if (!one.Ok())
            return CommandResult::Fail("switches[" + std::to_string(i) + "]: " + one.Error());
        switches.push_back(s);
    }
    if (switches.empty())
        return CommandResult::Fail("switches is required: [{\"clip\": handle, \"on\": true}, ..].");
    std::vector<SwitchRow> rows;
    for (const u32 id : IdsOf(json.find("bodies")))
        rows.push_back({SwitchRow::Kind::Body, id});
    for (const u32 id : IdsOf(json.find("rigs")))
        rows.push_back({SwitchRow::Kind::Rig, id});
    for (const u32 id : IdsOf(json.find("cloths")))
        rows.push_back({SwitchRow::Kind::Cloth, id});
    Args args(json, session);
    const std::vector<u32> fields =
        args.Has("force_fields") ? args.Handles(HandleKind::Node, "force_fields") : std::vector<u32>{};
    if (!args.Ok())
        return args.Failed();
    return Run(context, json, "Switched over whole clips.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = SwitchWholeClips(d, m, switches, rows, fields);
        return out;
    });
}

CommandResult SimSpansRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ClipArg(args, session);
    if (!args.Ok())
        return args.Failed();
    std::vector<SpanPick> spans;
    const json::Value& list = json.arrayOf("spans");
    for (usize i = 0; i < list.size(); ++i) {
        const json::Value& s = list.at(i);
        const std::string row = s.stringOf("row");
        SpanPick pick;
        pick.row = row == "rig" ? SpanPick::Row::Rig
                   : row == "field" ? SpanPick::Row::Field
                   : row == "world" ? SpanPick::Row::World
                   : row == "cloth" ? SpanPick::Row::Cloth
                                    : SpanPick::Row::Body;
        if (pick.row == SpanPick::Row::Field) {
            Args field(s, session);
            pick.record = field.Handle(HandleKind::Node, "record");
            if (!field.Ok())
                return CommandResult::Fail("spans[" + std::to_string(i) + "]: " + field.Error());
        } else {
            pick.record = s.u32Of("record");
        }
        pick.startMs = s.u32Of("start_ms");
        spans.push_back(pick);
    }
    if (spans.empty())
        return CommandResult::Fail("spans is required: [{\"row\": body|rig|field|world|cloth, \"record\", "
                                   "\"start_ms\"}], as physics_query {\"what\":\"spans\"} lists them.");
    return Run(context, json, "Removed the spans.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = DeleteSpans(d, m, clip, spans);
        return out;
    });
}

CommandResult SimSettings(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ClipArg(args, session);
    if (!args.Ok())
        return args.Failed();
    wem::ClipPhysics settings = session.Document().clips[clip].physics.value_or(wem::ClipPhysics{});
    std::string error;
    if (const json::Value* given = json.find("fields"); given && !JsonPatch(settings, *given, error))
        return CommandResult::Fail("fields." + error);
    return Run(context, json, "Set the clip's physics settings.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = SetClipPhysics(d, m, clip, settings);
        return out;
    });
}

CommandResult SimApplySettings(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 from = args.Handle(HandleKind::Clip, "from");
    const std::vector<u32> to = args.Handles(HandleKind::Clip, "to");
    if (!args.Ok())
        return args.Failed();
    if (!session.Document().clips[from].physics)
        return CommandResult::Fail("from has no physics settings to give.");
    return Run(context, json, "Applied the settings to " + std::to_string(to.size()) + " clip(s).",
               [&](wem::Document& d, u32 m) {
                   Outcome out;
                   out.anim = ApplyClipPhysics(d, m, from, to);
                   return out;
               });
}

CommandResult SimUnbake(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 clip = ClipArg(args, session);
    if (!args.Ok())
        return args.Failed();
    return Run(context, json, "Unbaked the clip: its source is back.", [&](wem::Document& d, u32 m) {
        Outcome out;
        out.anim = UnbakeEdit(d, m, clip);
        if (out.anim.empty())
            out.why = "That clip is not baked.";
        return out;
    });
}

} // namespace

CommandResult RunPhysicsTest(EditSession& session, const json::Value& json, u32 frames, std::vector<NodePose>* poses,
                             std::vector<u32>* times) {
    Args args(json, session);
    PhysicsTestOptions test;
    test.start = args.Enum("start",
                           {{"rest", PhysicsTestOptions::Start::Rest},
                            {"death", PhysicsTestOptions::Start::DeathClip},
                            {"clip", PhysicsTestOptions::Start::Clip}},
                           PhysicsTestOptions::Start::Rest);
    if (args.Has("clip"))
        test.clip = ClipArg(args, session);
    test.startTime = args.Number("start_ms", 0.0f) / 1000.0f;
    // The call states it in the document's units; the Test, in Warcraft III's.
    test.drop = args.Number("drop", 0.0f) / EditSize(session.Document(), 1.0f);
    test.tiltX = args.Number("tilt_x_deg", 0.0f);
    test.tiltY = args.Number("tilt_y_deg", 0.0f);
    test.floor = args.Bool("floor", true);
    test.wind = args.Bool("wind", false);
    test.windStrength = args.Number("wind_g", test.windStrength);
    test.blastAtStart = args.Bool("blast", false);
    // What is let go, and whether a looping clip loops
    // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §7.2).
    test.loop = args.Bool("loop", true);
    test.ragdolls = args.Enum("ragdolls",
                              {{"let_go", PhysicsTestOptions::Ragdolls::LetGo},
                               {"as_animated", PhysicsTestOptions::Ragdolls::AsAnimated},
                               {"whole_model", PhysicsTestOptions::Ragdolls::WholeModel}},
                              PhysicsTestOptions::Ragdolls::LetGo);
    const f32 seconds = std::clamp(args.Number("seconds", 10.0f), 0.5f, 30.0f);
    if (!args.Ok())
        return args.Failed();
    if (test.start == PhysicsTestOptions::Start::Clip && test.clip == wem::kInvalidIndex)
        return CommandResult::Fail("start clip takes clip.");
    // The drawn times: evenly over the run, its first and last included.
    std::vector<f32> at;
    for (u32 i = 0; poses && i < frames; ++i)
        at.push_back(frames == 1 ? 0.0f : seconds * static_cast<f32>(i) / static_cast<f32>(frames - 1));
    if (times)
        for (const f32 t : at)
            times->push_back(static_cast<u32>(std::lround(t * 1000.0f)));
    const TestMeasure m = MeasureTest(session.Document(), session.ModelIndex(), test, seconds, at, poses);
    CommandResult result;
    json::Value& d = result.data;
    d.set("solver", json::Value::boolean(m.solver));
    d.set("moved", json::Value::boolean(m.moved));
    d.set("seconds", Num(m.seconds));
    d.set("height", Num(m.height));
    d.set("settled_at", m.settledAt ? Num(*m.settledAt) : json::Value{});
    d.set("worst_gap", Num(m.worstGap));
    d.set("worst_gap_joint", Num(m.worstGapJoint));
    d.set("end_gap", Num(m.restGap));
    d.set("worst_past_limit_deg", Num(m.worstExcess / kDegree));
    d.set("worst_past_limit_joint", Num(m.worstExcessJoint));
    json::Value overlaps = json::Value::array();
    for (const auto& [a, b] : m.overlaps) {
        json::Value pair = json::Value::array();
        pair.push(Num(a));
        pair.push(Num(b));
        overlaps.push(std::move(pair));
    }
    d.set("overlaps", std::move(overlaps));
    json::Value below = json::Value::array();
    for (const u32 id : m.belowFloor)
        below.push(Num(id));
    d.set("below_floor", std::move(below));
    d.set("finite", json::Value::boolean(m.finite));
    d.set("cloth_stretch", Num(m.clothStretch));
    if (!m.solver && !m.moved) {
        result.text = "Nothing moved: this build has no rigid-body solver.";
        return result;
    }
    if (!m.moved) {
        result.text = "Nothing moved: no rig starts (each is Never) and no cloth hangs.";
        return result;
    }
    char text[512];
    std::snprintf(text, sizeof text,
                  "Ran %.1f s. %s Joints opened at most %.1f%% of the height (%.1f%% at the end); the worst went "
                  "%.0f deg past its limit. %zu unjoined pair(s) overlap, %zu body(ies) below the floor%s.",
                  m.seconds, m.settledAt ? ("Settled by " + std::to_string(*m.settledAt).substr(0, 4) + " s.").c_str()
                                         : "Never settled.",
                  m.worstGap * 100.0f, m.restGap * 100.0f, m.worstExcess / kDegree, m.overlaps.size(),
                  m.belowFloor.size(), m.finite ? "" : "; a position went non-finite");
    result.text = text;
    return result;
}

namespace {

CommandResult SimTest(CommandContext& context, const json::Value& json) {
    return RunPhysicsTest(context.session, json);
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

// ---- physics_sim_bake: a job, inline only for its own tool ---------------------------------

/// The clips a bake runs: those named, else every clip set up for one.
bool BakeClips(EditSession& session, const json::Value& json, std::vector<u32>& clips, std::string& error) {
    Args args(json, session);
    clips = args.Has("clips") ? args.Handles(HandleKind::Clip, "clips")
                              : SetUpClips(session.Document(), session.ModelIndex());
    if (!args.Ok()) {
        error = args.Error();
        return false;
    }
    if (clips.empty())
        error = "No clip is set up for the bake: physics_sim settings sets one up, or name clips.";
    return error.empty();
}

/// The bake's reports as the panel sums them (`EditService::PollBake`).
void BakeAnswer(const std::vector<wem::BakeReport>& reports, json::Value& data, std::string& note) {
    u32 nodes = 0, keys = 0, loops = 0;
    f32 worst = 0.0f;
    for (const wem::BakeReport& report : reports) {
        nodes += report.nodes;
        keys += report.keys;
        worst = (std::max)(worst, report.maxError);
        loops += static_cast<u32>(report.globalLoops.size());
    }
    data.set("clips", Num(static_cast<f64>(reports.size())));
    data.set("nodes", Num(nodes));
    data.set("keys", Num(keys));
    data.set("max_error", Num(worst));
    data.set("global_loop_nodes_left", Num(loops));
    note = std::to_string(reports.size()) + " clip(s) baked: " + std::to_string(nodes) + " node(s), " +
           std::to_string(keys) + " key(s), the fit within " + std::to_string(worst) + ".";
}

CommandResult SimBake(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::vector<u32> clips;
    std::string error;
    if (!BakeClips(session, json, clips, error))
        return CommandResult::Fail(error);
    return Run(context, json, "Baked the clips' physics into their keys.", [&](wem::Document& d, u32 m) {
        BakeWorker worker;
        worker.Start(d, m, clips, session.Serial(), nullptr);
        while (!worker.Done())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        BakeWorker::Outcome done = worker.Poll(d);
        if (done.refused)
            return Refused(done.refused);
        if (!done.error.empty())
            return Failed("The bake failed: " + done.error);
        Outcome out;
        out.anim = std::move(done.edit);
        BakeAnswer(done.reports, out.data, out.note);
        return out;
    });
}

// ---- physics_query ---------------------------------------------------------------------------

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
const std::vector<PhysicsProblem>& ProblemsOf(const EditSession& session) {
    static u64 serial = ~0ull;
    static u64 revision = ~0ull;
    static std::vector<PhysicsProblem> rows;
    if (serial != session.Serial() || revision != session.Revision()) {
        rows = FindProblems(session.Document(), session.ModelIndex());
        serial = session.Serial();
        revision = session.Revision();
    }
    return rows;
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

// ---- Schemas -----------------------------------------------------------------------------

constexpr const char* kPicks =
    R"("bones":{"description":"Bone handles; a bone gives its bodies and the joints above them."},
       "bodies":{"description":"Body ids (physics_query lists them)."},
       "joints":{"description":"Joint ids."},
       "rigs":{"description":"Rig ids: a rig gives its members."},
       "colliders":{"description":"Cloth collider ids."},
       "cloths":{"description":"Cloth ids."},
       "symmetric":{"type":"boolean","default":false,"description":"Restate the edit on the mirror side too."})";

constexpr const char* kForm =
    R"("material":{"description":"A StarCraft II preset's id or name (Flesh, Metal Light, ...)."},
       "state":{"type":"string","enum":["dynamic","follows","static","inherit"]},
       "join":{"type":"boolean","default":true,"description":"Join a new body to the body above it."},
       "joint_kind":{"type":"string","enum":["spherical","revolute","coneTwist","weld","prismatic","distance"]},
       "range":{"type":"string","enum":["stiff","normal","loose","free","by_role"]},
       "pivot":{"type":"string","enum":["child","parent","contact"]},
       "collide":{"type":"boolean"},
       "hull_points":{"type":"integer","minimum":4,"maximum":64},
       "rig_name":{"type":"string"},
       "by_hand":{"type":"boolean","description":"Refuse a bone with no body instead of fitting it one."},
       "into":{"type":"object","description":"Which ragdoll what is made goes in: {\"ragdoll\": a rig id, \"new\" or \"none\", \"starts\": on_death|always|animated|never (for new)}. Absent: the ragdoll either end is in, else the On-death one, else a new one."})";

std::string Schema(std::string properties, const char* required = "") {
    return std::string(R"({"type":"object","properties":{)") + properties + "}" +
           (*required ? std::string(R"(,"required":[)") + required + "]" : std::string()) +
           R"(,"additionalProperties":false})";
}

} // namespace

void RegisterPhysicsCommands(CommandRegistry& r) {
    const std::string picks(kPicks);
    const std::string form(kForm);
    const std::string shapeKind =
        R"("kind":{"type":"string","enum":["sphere","capsule","box","cylinder","convexHull","triangleMesh"]})";
    const std::string points =
        R"("points":{"type":"array","items":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"description":"Model-space points."},
           "mesh":{"description":"A mesh handle, with where."},
           "where":{"type":"object","description":"Vertices, as select's where reads them."})";
    const std::string one = R"("body":{"type":"integer"},"shape":{"type":"integer","minimum":0})";

    // ---- physics_body ----
    r.Add("physics_body_add",
          "Add a body on each bone: fitted to its skin (from fit), a shape stated to the number in the bone's frame "
          "(from stated), or fitted to points (from mesh). Joined to the body above as the form says.",
          Schema(R"("bones":{"description":"Bone handles."},"from":{"type":"string","enum":["fit","stated","mesh"],"default":"fit"},
                 "separate":{"type":"boolean","default":false,"description":"A body of its own even where the bone has one."},
                 "placing":{"type":"string","enum":["bone","skin"],"default":"skin","description":"from fit: to the vertices the bone itself moves (bone), or to the skin as shared out among bodied bones (skin)."},
                 "influence":{"type":"number","minimum":0,"maximum":1,"default":0.25,"description":"placing bone: the least share of a vertex's weight that counts."},
                 "thickness":{"type":"number","minimum":0,"description":"placing bone: a capsule's, cylinder's or sphere's radius, a box's half-width; the fit's when absent."},
                 "stated":{"type":"object","description":"from stated: {kind, radius, length, halfExtents, points, translate, rotate}, in the bone's frame."},)" +
                     shapeKind + "," + points + "," + form +
                     R"(,"symmetric":{"type":"boolean","default":false})",
                 R"("bones")"),
          {}, BodyAdd);
    r.Add("physics_body_shape_add", "Add a fitted shape of a kind to a body.",
          Schema(one + "," + shapeKind + R"(,"hull_points":{"type":"integer","minimum":4,"maximum":64},"symmetric":{"type":"boolean"})",
                 R"("body","kind")"),
          {}, [](CommandContext& c, const json::Value& j) { return ShapeVerb(c, j, "shape_add"); });
    r.Add("physics_body_shape_change", "Make a body's shape another kind where it stands, roughly its size.",
          Schema(one + "," + shapeKind + R"(,"hull_points":{"type":"integer","minimum":4,"maximum":64},"symmetric":{"type":"boolean"})",
                 R"("body","kind")"),
          {}, [](CommandContext& c, const json::Value& j) { return ShapeVerb(c, j, "shape_change"); });
    r.Add("physics_body_shape_remove", "Take a shape off a body; a body keeps its last one.",
          Schema(one + R"(,"symmetric":{"type":"boolean"})", R"("body","shape")"), {.destructive = true},
          [](CommandContext& c, const json::Value& j) { return ShapeVerb(c, j, "shape_remove"); });
    r.Add("physics_body_refit",
          "Refit bodies to the skin and joints to the rig, unlocking them; with body and shape, that one shape.",
          Schema(picks + "," + one + R"(,"hull_points":{"type":"integer","minimum":4,"maximum":64},
                 "fit":{"type":"string","enum":["skin","bone"],"default":"skin","description":"bone: each shape to its bone's own vertices, joints left alone."},
                 "influence":{"type":"number","minimum":0,"maximum":1,"default":0.25})"), {},
          BodyRefit);
    r.Add("physics_body_hull_add", "Add points to a body's hull or mesh shape, the hull taken again.",
          Schema(one + "," + points + R"(,"hull_points":{"type":"integer","minimum":4,"maximum":64},"symmetric":{"type":"boolean"})",
                 R"("body","shape")"),
          {}, [](CommandContext& c, const json::Value& j) { return ShapeVerb(c, j, "hull_add"); });
    r.Add("physics_body_hull_remove", "Take one point out of a body's hull; a hull keeps four.",
          Schema(one + R"(,"point":{"type":"integer","minimum":0},"symmetric":{"type":"boolean"})",
                 R"("body","shape","point")"),
          {}, [](CommandContext& c, const json::Value& j) { return ShapeVerb(c, j, "hull_remove"); });
    r.Add("physics_body_scale", "Scale the named bodies' shapes across by a factor; a capsule keeps its length.",
          Schema(picks + R"(,"factor":{"type":"number","minimum":0})", R"("factor")"), {}, BodyScale);
    r.Add("physics_body_fit_bone_length", "A capsule from each body's bone to its child's pivot, locked.",
          Schema(picks), {}, BodyFitBoneLength);
    r.Add("physics_body_fit_points", "Each body's first shape fitted to points in its own kind, locked.",
          Schema(picks + "," + points + R"(,"hull_points":{"type":"integer","minimum":4,"maximum":64})"), {},
          BodyFitPoints);
    r.Add("physics_body_state", "Set bodies to dynamic, follows (the animation), static or inherit.",
          Schema(picks + R"(,"state":{"type":"string","enum":["dynamic","follows","static","inherit"]})",
                 R"("state")"),
          {}, BodyStateCommand);
    r.Add("physics_body_material", "Give bodies a StarCraft II material preset: its density, friction, bounce, damping.",
          Schema(picks + R"(,"material":{"description":"A preset's id or name."})", R"("material")"), {},
          BodyMaterial);
    r.Add("physics_body_cloth_collider", "Make a body's shape a cloth collider (on), or stop (off).",
          Schema(one + R"(,"on":{"type":"boolean","default":true})", R"("body","shape")"), {},
          [](CommandContext& c, const json::Value& j) { return ShapeVerb(c, j, "cloth_collider"); });
    r.Add("physics_body_anchor",
          "Hang each named body that needs one from an anchor: a small sphere on its parent bone that follows the "
          "animation, as the hanging chain setup makes, and a cone-twist to it. Needed where its ragdoll starts "
          "always, nothing holds it and no body above it is in its ragdoll.",
          Schema(picks + "," + form), {}, BodyAnchor);
    r.Add("physics_lock", "Lock records (a hand edit the whole-ragdoll tools then leave) or unlock them.",
          Schema(picks + R"(,"locked":{"type":"boolean","default":true})"), {}, Lock);
    r.Add("physics_mirror", "Restate bodies, joints and colliders on the other side's bones.",
          Schema(picks + R"(,"axis":{"type":"string","enum":["x","y","z"],"default":"y"})"), {}, Mirror);
    r.Add("physics_remove", "Remove records: a body with its joints, a rig with its stage references.",
          Schema(picks), {.destructive = true}, Remove);

    // ---- physics_joint ----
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

    // ---- physics_rig ----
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

    // ---- physics_cloth ----
    const std::string clothRecipe =
        R"("recipe":{"type":"object","description":"A cloth recipe's fields (name, bones, particles, reach, bakeInto, ...)."})";
    r.Add("physics_cloth_make",
          "Make a cloth of a mesh's faces (where, as select reads faces) or a whole section; cage_where makes the "
          "cage of other faces.",
          Schema(R"("mesh":{"description":"A mesh handle."},"where":{"type":"object"},"cage_where":{"type":"object"},
                 "section":{"type":"integer","minimum":0},)" +
                 clothRecipe),
          {}, ClothMake);
    r.Add("physics_cloth_remake", "Make a cloth again with a recipe, or onto other faces (mesh and where).",
          Schema(R"("cloth":{"type":"integer"},"mesh":{"description":"A mesh handle."},"where":{"type":"object"},)" +
                     clothRecipe,
                 R"("cloth")"),
          {}, [](CommandContext& c, const json::Value& j) { return ClothVerb(c, j, "remake"); });
    r.Add("physics_cloth_delete", "Delete a cloth: its faces back where they came from, its cage gone.",
          Schema(R"("cloth":{"type":"integer"})", R"("cloth")"), {.destructive = true},
          [](CommandContext& c, const json::Value& j) { return ClothVerb(c, j, "delete"); });
    r.Add("physics_cloth_pins",
          "Pin (or free) cage vertices: by id, above a share of the cage's height (0.9: the top tenth), or skinned "
          "to bones.",
          Schema(R"("cloth":{"type":"integer"},"vertices":{"description":"Cage vertex ids."},
                 "above":{"type":"number","minimum":0,"maximum":1},"bones":{"description":"Bone handles."},
                 "share":{"type":"number","minimum":0,"maximum":1,"default":0.5},"free":{"type":"boolean","default":false},
                 "by_rule":{"type":"boolean","default":false,"description":"The recipe's rule again: the painted pins taken back."})",
                 R"("cloth")"),
          {}, ClothPins);
    r.Add("physics_cloth_rename",
          "Rename a cloth made in the editor: its name is also the prefix of the bones an export makes. A cloth that "
          "came with the file has none to change.",
          Schema(R"("cloth":{"type":"integer"},"name":{"type":"string","minLength":1})", R"("cloth","name")"), {},
          ClothRename);
    r.Add("physics_cloth_collider_add",
          "Cloth colliders: a capsule fitted on each bone, or one stated by collider {kind, radius, length, "
          "translate, rotate} on one bone. Offered to every cloth.",
          Schema(R"("bones":{"description":"Bone handles."},"collider":{"type":"object"})", R"("bones")"), {},
          ColliderAdd);

    // ---- physics_force ----
    r.Add("physics_force_add",
          "A force field node at the model's root, tied to no bone: kind and volume, strength in g, placed by "
          "translate and rotate (in bone's frame, the model's with none); fields patches the rest.",
          Schema(R"("kind":{"type":"string","enum":["directional","radial","drag","vortex"]},
                 "volume":{"type":"string","enum":["sphere","cylinder","box","hemisphere","cone"]},
                 "strength_g":{"type":"number"},"bone":{"type":"string"},
                 "translate":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
                 "rotate":{"description":"Degrees, Euler XYZ, or {\"quat\": [..]}."},
                 "fields":{"type":"object","description":"The field's own fields, as record_get reads forceField."})"),
          {}, ForceAdd);
    r.Add("physics_force_set", "Set a force field's own fields.",
          Schema(R"("node":{"type":"string"},"fields":{"type":"object"})", R"("node","fields")"), {}, ForceSet);
    r.Add("physics_force_remove", "Remove a force field node.",
          Schema(R"("node":{"type":"string"})", R"("node")"), {.destructive = true}, ForceRemove);
    r.Add("physics_force_spans",
          "When a field pushes in a clip: on from ms (to end_ms), off from ms, a pulse, or clear (its rest plays).",
          Schema(R"("node":{"type":"string"},"clip":{"type":"string"},"verb":{"type":"string","enum":["on","off","pulse","clear"]},
                 "ms":{"type":"number","minimum":0},"end_ms":{"type":"number","minimum":0})",
                 R"("node","clip","verb")"),
          {}, ForceSpans);
    r.Add("physics_force_world", "Add a wind (a second of it) or a blast to a clip's bake at ms.",
          Schema(R"("clip":{"type":"string"},"force":{"type":"string","enum":["wind","blast"]},"ms":{"type":"number","minimum":0})",
                 R"("clip","force")"),
          {}, ForceWorld);

    // ---- physics_sim ----
    r.Add("physics_sim_switch",
          "From ms in a clip: bodies dynamic or rigs Ragdoll now (on), back to the animation with a blend (off), or "
          "whichever they are not (toggle).",
          Schema(picks + R"(,"clip":{"type":"string"},"ms":{"type":"number","minimum":0},"verb":{"type":"string","enum":["on","off","toggle"]})",
                 R"("clip")"),
          {}, SimSwitch);
    r.Add("physics_sim_whole_clips", "Bodies, rigs, cloths or fields on or off for whole clips.",
          Schema(R"("switches":{"type":"array","items":{"type":"object"},"description":"[{\"clip\": handle, \"on\": true}]"},
                 "bodies":{"description":"Body ids."},"rigs":{"description":"Rig ids."},"cloths":{"description":"Cloth ids."},
                 "force_fields":{"description":"Force field node handles."})",
                 R"("switches")"),
          {}, SimWholeClips);
    r.Add("physics_sim_spans_remove", "Remove spans and world forces from a clip, as physics_query lists them.",
          Schema(R"("clip":{"type":"string"},"spans":{"type":"array","items":{"type":"object"}})", R"("clip","spans")"),
          {.destructive = true}, SimSpansRemove);
    r.Add("physics_sim_settings", "Set a clip's physics bake settings (fields, as record_get reads a clip's physics).",
          Schema(R"("clip":{"type":"string"},"fields":{"type":"object"})", R"("clip")"), {}, SimSettings);
    r.Add("physics_sim_apply_settings", "Give one clip's bake settings to others, which keep their own plays.",
          Schema(R"("from":{"type":"string"},"to":{"description":"Clip handles."})", R"("from","to")"), {},
          SimApplySettings);
    r.Add("physics_sim_unbake", "Put a baked clip's source back.", Schema(R"("clip":{"type":"string"})", R"("clip")"),
          {}, SimUnbake);
    r.Add("physics_sim_bake",
          "Bake clips' physics into their keys (the named ones, else every clip set up). A job: only the physics_sim "
          "tool's bake op runs it, on a worker, with progress.",
          Schema(R"("clips":{"description":"Clip handles; every clip set up for the bake when absent."})"),
          {.job = true}, SimBake);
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
    r.Add("physics_sim_test",
          "Run the Test without a window: from rest, the Death clip, or a clip, dropped and tilted, for seconds (at "
          "most 30). Reports when it settled, how far joints opened and went past their limits, unjoined overlaps, "
          "bodies below the floor and cloth stretch. Changes nothing.",
          Schema(R"("start":{"type":"string","enum":["rest","death","clip"],"default":"rest"},"clip":{"type":"string"},
                 "start_ms":{"type":"number","minimum":0},"seconds":{"type":"number","minimum":0.5,"maximum":30,"default":10},
                 "drop":{"type":"number"},"tilt_x_deg":{"type":"number"},"tilt_y_deg":{"type":"number"},
                 "floor":{"type":"boolean","default":true},"wind":{"type":"boolean"},"wind_g":{"type":"number"},"blast":{"type":"boolean"},
                 "loop":{"type":"boolean","default":true,"description":"A clip that loops plays on round; off, once and held."},
                 "ragdolls":{"type":"string","enum":["let_go","as_animated","whole_model"],"default":"let_go","description":"What is let go: every ragdoll but a Never one; each as the clip has it; or, under StarCraft II, the whole model as the game drops it."},
                 "render":{"type":"boolean","description":"Through the physics_sim tool: a strip of the run, as render draws one."},
                 "frames":{"type":"integer","minimum":1,"maximum":16,"default":8,"description":"render: the strip's tiles, evenly over the run."},
                 "view":{"type":"string","enum":["front","back","left","right","top","bottom","iso"],"default":"left","description":"render: the strip's camera."})"),
          {.readOnly = true, .idempotent = true}, SimTest);
}

} // namespace whiteout::flakes::edit::commands
