// Physics commands, cloth and cloth collider: see physics_commands.cpp.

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
#include "whiteout/flakes/types.h"

#include <whiteout/models/gltf/json.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/skin.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/physics/cloth_cage.h>
#include <whiteout/models/wem/physics/physics.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit::commands {

using physics_frame::IdsOf;
using physics_frame::FrameArgs;
using physics_frame::Without;
using physics_frame::Outcome;
using physics_frame::Run;
using physics_frame::Refused;
using physics_frame::Schema;

namespace {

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

} // namespace

void RegisterPhysicsClothCommands(CommandRegistry& r) {
    const std::string one = R"("body":{"type":"integer"},"shape":{"type":"integer","minimum":0})";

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
}

} // namespace whiteout::flakes::edit::commands
