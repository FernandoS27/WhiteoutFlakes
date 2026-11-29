// Physics commands, body: see physics_commands.cpp.

#include "edit/commands/command_args.h"
#include "edit/commands/command_registry.h"
#include "edit/commands/element_offer.h"
#include "edit/commands/physics_command_frame.h"
#include "edit/commands/reflect_json.h"
#include "edit/commands/selection_query.h"
#include "edit/edit_units.h"
#include "edit/element_selection.h"
#include "edit/handle_table.h"
#include "edit/physics_cloth.h"
#include "edit/physics_create.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "edit/physics_select.h"
#include "edit/physics_tune.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/gltf/json.h>
#include <whiteout/models/wem/physics/physics.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit::commands {

using physics_frame::WemEnum;
using physics_frame::FrameArgs;
using physics_frame::Without;
using physics_frame::FormOf;
using physics_frame::Outcome;
using physics_frame::Run;
using physics_frame::OverPicks;
using physics_frame::Failed;
using physics_frame::kPicks;
using physics_frame::kForm;
using physics_frame::Schema;

namespace {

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

} // namespace

void RegisterPhysicsBodyCommands(CommandRegistry& r) {
    const std::string picks(kPicks);
    const std::string form(kForm);
    const std::string shapeKind =
        R"("kind":{"type":"string","enum":["sphere","capsule","box","cylinder","convexHull","triangleMesh"]})";
    const std::string points =
        R"("points":{"type":"array","items":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"description":"Model-space points."},
           "mesh":{"description":"A mesh handle, with where."},
           "where":{"type":"object","description":"Vertices, as select's where reads them."})";
    const std::string one = R"("body":{"type":"integer"},"shape":{"type":"integer","minimum":0})";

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
}

} // namespace whiteout::flakes::edit::commands
