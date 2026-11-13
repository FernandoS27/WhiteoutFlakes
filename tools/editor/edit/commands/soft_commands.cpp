// The Workshop's Soft Body as commands (EDIT_MODE_SOFTBODY_DESIGN.md §17): a
// region made a soft body, remade, renamed, removed, its small weights folded,
// its softness set -- over the functions the tool's panel calls, one undo step
// each. A call names a body by its id or its name; soft_query lists them.

#include "edit/commands/command_args.h"
#include "edit/commands/reflect_json.h"
#include "edit/commands/soft_jobs.h"

#include "edit/physics_edits.h"
#include "edit/physics_simulate.h"
#include "edit/pose_stage_edits.h"
#include "edit/scene_edits.h"
#include "edit/soft_edits.h"
#include "localization.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/physics/soft_drip.h>
#include <whiteout/models/wem/physics/soft_lumps.h>
#include <whiteout/models/wem/physics/soft_modes.h>
#include <whiteout/models/wem/physics/soft_region.h>

#include <whiteout/models/wem/physics/bake.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace whiteout::flakes::edit::commands {

namespace {

namespace geom = wem::geom;

const wem::Model& ModelOf(const EditSession& session) {
    return session.Document().models[session.ModelIndex()];
}

/// The body a call names: its id as a number, or its name. 0, with @p error,
/// when it names none.
u32 BodyArg(const EditSession& session, const json::Value& json, std::string& error) {
    const wem::Model& model = ModelOf(session);
    const json::Value* given = json.find("body");
    if (given && given->isNumber()) {
        if (model.physics.softBody(given->asU32()) != nullptr)
            return given->asU32();
    } else if (given && given->isString()) {
        for (const wem::SoftBody& body : model.physics.soft)
            if (body.name == given->asString())
                return body.id;
    } else if ((given == nullptr || given->isNull()) && model.physics.soft.size() == 1) {
        // The only one there is needs no naming. Anything else given is a
        // name gone wrong, and never the only one by default.
        return model.physics.soft.front().id;
    }
    std::string names;
    for (const wem::SoftBody& body : model.physics.soft)
        names += (names.empty() ? "" : ", ") + body.name + " (" + std::to_string(body.id) + ")";
    error = model.physics.soft.empty()
                ? std::string("The model has no soft body: soft_make makes one.")
                : "body names no soft body: give an id or a name of " + names + ".";
    return 0;
}

/// A saved selection's points, a part a mesh: its Vertex layer, else the
/// vertices of its Face layer's faces.
std::vector<wem::SoftMeshPoints> RegionOfSelection(const wem::Model& model, const std::string& set) {
    std::vector<wem::SoftMeshPoints> out;
    const std::string layer = geom::selectionLayer(set);
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        wem::SoftMeshPoints part;
        part.mesh = m;
        const std::span<const u8> vertices = mesh.attributes.get<u8>(layer, geom::Domain::Vertex);
        for (u32 v = 0; v < vertices.size(); ++v)
            if (vertices[v] != 0)
                part.vertices.push_back(v);
        if (part.vertices.empty()) {
            const std::span<const u8> faces = mesh.attributes.get<u8>(layer, geom::Domain::Face);
            std::vector<u32> chosen;
            for (u32 f = 0; f < faces.size(); ++f)
                if (faces[f] != 0)
                    chosen.push_back(f);
            if (!chosen.empty())
                part = wem::SoftPointsOfFaces(model, m, chosen);
        }
        if (!part.vertices.empty())
            out.push_back(std::move(part));
    }
    return out;
}

/// The points a call chooses (§5.1): bones, materials, meshes, a saved
/// selection, or the whole model. Empty, with @p error, when it names none.
std::vector<wem::SoftMeshPoints> RegionArg(EditSession& session, const json::Value& json, std::string& error) {
    Args args(json, session);
    const wem::Model& model = ModelOf(session);
    std::vector<wem::SoftMeshPoints> region;
    if (args.Has("bones")) {
        const std::vector<u32> bones = args.Handles(HandleKind::Node, "bones");
        region = SoftRegionOfBones(model, bones);
    } else if (args.Has("materials")) {
        const std::vector<u32> slots = args.Handles(HandleKind::Material, "materials");
        region = SoftRegionOfMaterials(model, slots);
    } else if (args.Has("meshes")) {
        const std::vector<u32> meshes = args.Handles(HandleKind::Mesh, "meshes");
        region = SoftRegionOfMeshes(model, meshes);
    } else if (args.Has("selection")) {
        region = RegionOfSelection(model, args.String("selection"));
    } else if (args.Bool("model", false)) {
        std::vector<u32> all(model.meshes.size());
        for (u32 m = 0; m < all.size(); ++m)
            all[m] = m;
        region = SoftRegionOfMeshes(model, all);
    } else {
        error = "Say which points: bones, materials or meshes (handles), selection (a saved selection's name), "
                "or model: true for all of it.";
        return {};
    }
    if (!args.Ok()) {
        error = args.Error();
        return {};
    }
    if (region.empty())
        error = "Those name no point that a face draws.";
    return region;
}

/// What a body is, for the model to read: its points and how crowded their
/// skin is, its lumps by kind.
json::Value Describe(const wem::Model& model, const wem::SoftBody& body) {
    json::Value out = json::Value::object();
    out.set("id", Num(body.id));
    out.set("name", Str(body.name));
    const std::vector<wem::SoftMeshPoints> region = SoftRegionOfBody(model, body.id);
    const wem::SoftCount count = wem::CountSoftRegion(model, region, std::max<u32>(1, body.influences));
    out.set("points", Num(count.points));
    out.set("bones", Num(static_cast<f64>(count.bones.size())));
    json::Value area = json::Value::array();
    for (const f32 share : count.byBones)
        area.push(Approx(share));
    out.set("area_by_bones", std::move(area));
    u32 own = 0, copies = 0, surface = 0, rigid = 0;
    for (const wem::SoftLump& lump : body.lumps) {
        own += lump.kind == wem::SoftLumpKind::Bone ? 1 : 0;
        copies += lump.kind == wem::SoftLumpKind::Copy ? 1 : 0;
        surface += lump.kind == wem::SoftLumpKind::Surface && lump.rider == 0 ? 1 : 0;
        rigid += lump.rider != 0 ? 1 : 0;
    }
    json::Value lumps = json::Value::object();
    lumps.set("as_they_are", Num(own));
    lumps.set("copies", Num(copies));
    lumps.set("surface", Num(surface));
    lumps.set("rigid", Num(rigid));
    out.set("lumps", std::move(lumps));
    // The parts that ride it rigidly: one lump each for every bone they ride.
    json::Value riders = json::Value::array();
    for (const SoftOwnPart& part : SoftPartsOfBody(model, body.id)) {
        if (!part.rides)
            continue;
        json::Value row = json::Value::object();
        row.set("mesh", Str(model.meshes[part.part.mesh].name));
        if (part.part.material < model.materialSlots.size())
            row.set("material", Str(model.materialSlots[part.part.material]));
        row.set("points", Num(part.points));
        riders.push(std::move(row));
    }
    out.set("rides_rigidly", std::move(riders));
    // The bones used as they are that a Jiggle leaves with the animation.
    json::Value stay = json::Value::array();
    for (const wem::SoftLump& lump : body.lumps)
        if (lump.kind == wem::SoftLumpKind::Bone && !lump.swings && lump.node < model.nodes.size() &&
            !SoftIsStrandBone(body, lump.node))
            stay.push(Str(model.nodes.nodes[lump.node].name));
    out.set("bones_that_do_not_swing", std::move(stay));
    // A Drip's strands: three bones each and one mesh, the body's own points.
    if (const wem::SoftEffect* drip = SoftDripOf(body)) {
        out.set("strands", Num(static_cast<f64>(drip->drip->strandAt.size())));
        if (body.drips < model.meshes.size())
            out.set("strands_mesh", Str(model.meshes[body.drips].name));
    }
    out.set("bones_added_in_a_file", Num(copies + surface + rigid));
    out.set("blend", Approx(body.blend));
    out.set("detail", Num(body.detail));
    out.set("copy_all", json::Value::boolean(body.copyAll));
    out.set("chains_as_they_are", json::Value::boolean(body.chainsAsTheyAre));
    out.set("weights_a_point", Num(body.influences));
    json::Value effects = json::Value::array();
    for (const wem::SoftEffect& effect : body.effects)
        effects.push(JsonRead(effect));
    out.set("effects", std::move(effects));
    return out;
}

/// The effect a call names: its id as a number, or its name. 0, with @p error,
/// when it names none of @p body's.
u32 EffectArg(const wem::SoftBody& body, const json::Value& json, std::string& error) {
    const json::Value* given = json.find("effect");
    if (given && given->isNumber()) {
        if (body.effect(given->asU32()) != nullptr)
            return given->asU32();
    } else if (given && given->isString()) {
        for (const wem::SoftEffect& effect : body.effects)
            if (effect.name == given->asString())
                return effect.id;
    } else if ((given == nullptr || given->isNull()) && body.effects.size() == 1) {
        return body.effects.front().id;
    }
    std::string names;
    for (const wem::SoftEffect& effect : body.effects)
        names += (names.empty() ? "" : ", ") + effect.name + " (" + std::to_string(effect.id) + ")";
    const bool unsaid = given == nullptr || given->isNull();
    error = body.effects.empty() ? "The body has no effect: soft_effect_add adds one."
            : unsaid             ? "The body has " + std::to_string(body.effects.size()) +
                                       " effects: say which by effect, an id or a name of " + names + "."
                                 : "effect names none of the body's: give an id or a name of " + names + ".";
    return 0;
}

/// The first number of @p now that is not one (a NaN, or past any float), as
/// a path from @p path; empty when every one is. A record reads such a number
/// as null (`JsonRead`), as it reads a setting its kind has none of: so one
/// that is null where @p was, the record before, held something.
std::string NotANumber(const json::Value& now, const json::Value* was, const std::string& path) {
    if (now.isNull())
        return was == nullptr || !was->isNull() ? path : std::string();
    const bool object = now.isObject();
    for (usize i = 0; i < now.size(); ++i) {
        const std::string under = object ? path + "." + now.memberAt(i).key : path + "[" + std::to_string(i) + "]";
        const json::Value* before = nullptr;
        if (was != nullptr && object)
            before = was->find(now.memberAt(i).key);
        else if (was != nullptr && was->isArray() && i < was->size())
            before = &was->at(i);
        if (std::string found = NotANumber(object ? now.memberAt(i).value : now.at(i), before, under); !found.empty())
            return found;
    }
    return {};
}

/// @p patch written onto a copy of @p effect of @p body, which keeps its id
/// and its kind, and stays one the model's own rules take.
bool PatchEffect(const wem::Model& model, const wem::SoftBody& body, wem::SoftEffect& effect, const json::Value& patch,
                 std::string& error) {
    wem::SoftEffect patched = effect;
    if (!JsonPatch(patched, patch, error))
        return false;
    // A preset named is its settings, as picking it in the panel is: what else
    // the call gives is written over them.
    const bool swings = patched.jiggle && effect.jiggle && patched.jiggle->preset != effect.jiggle->preset &&
                        patched.jiggle->preset != wem::SoftJigglePreset::Custom;
    const bool runs = patched.drip && effect.drip && patched.drip->preset != effect.drip->preset &&
                      patched.drip->preset != wem::SoftDripPreset::Custom;
    if (swings || runs) {
        wem::SoftEffect preset = effect;
        if (swings) {
            const wem::SoftJiggle from = wem::SoftJigglePresetOf(patched.jiggle->preset);
            preset.jiggle->looseness = from.looseness;
            preset.jiggle->bounce = from.bounce;
            preset.jiggle->weight = from.weight;
            preset.jiggle->holdShape = from.holdShape;
            preset.jiggle->keepVolume = from.keepVolume;
        }
        if (runs)
            *preset.drip = wem::SoftDripPresetOf(patched.drip->preset, *preset.drip);
        if (!JsonPatch(preset, patch, error))
            return false;
        patched = std::move(preset);
    }
    if (patched.id != effect.id || patched.kind != effect.kind || !patched.settingsMatchKind()) {
        error = "An effect keeps its id and its kind, and holds its own kind's settings alone.";
        return false;
    }
    // What is built is not a field to set (`SetSoftEffect` keeps the record's),
    // and is not judged as one.
    if (patched.drip && effect.drip) {
        patched.drip->strandNodes = effect.drip->strandNodes;
        patched.drip->strandAt = effect.drip->strandAt;
        patched.drip->strandWidth = effect.drip->strandWidth;
        patched.drip->dropNodes = effect.drip->dropNodes;
    }
    // What `validate` would refuse of the record is refused here, before it is
    // written: lists that run side by side, a place off its mesh, a missing node.
    if (const std::string fault = wem::SoftEffectFault(model, body, patched); !fault.empty()) {
        error = "fields would leave the effect one the model refuses: " + fault + ".";
        return false;
    }
    // A null where a number goes reads as no number at all, and one too large
    // as none either: neither is a setting.
    const json::Value before = JsonRead(effect);
    if (const std::string at = NotANumber(JsonRead(patched), &before, "fields"); !at.empty()) {
        error = at + " is not a number.";
        return false;
    }
    patched.amount = std::clamp(patched.amount, -1.0f, 3.0f);
    effect = std::move(patched);
    return true;
}

/// A place as a call may say it, written into @p out as the record holds one:
/// `point: [x, y, z]`, a point of the model at its bind, is the face of the
/// body nearest it, and `mesh` may be a mesh's handle. What else is given (a
/// radius) is kept.
bool PlaceArg(EditSession& session, u32 body, const json::Value& given, json::Value& out, std::string& error) {
    out = given;
    if (!given.isObject())
        return true;
    Args args(given, session);
    if (args.Has("point")) {
        const std::optional<Vector3f> point = args.Vec3("point");
        if (!args.Ok() || !point) {
            error = "place.point is [x, y, z]: a point of the model, at its bind.";
            return false;
        }
        const wem::SoftPlace near = SoftPlaceNear(session.Document(), session.ModelIndex(), body, *point);
        if (near.mesh == wem::kInvalidIndex) {
            error = "The body has no face to place it on.";
            return false;
        }
        out = json::Value::object();
        for (usize i = 0; i < given.size(); ++i) {
            const json::Member& member = given.memberAt(i);
            if (member.key != "point" && member.key != "mesh" && member.key != "face" && member.key != "weights")
                out.set(member.key, member.value);
        }
        out.set("mesh", Num(near.mesh));
        out.set("face", Num(near.face));
        json::Value weights = json::Value::array();
        for (const f32 weight : {near.weights.x, near.weights.y, near.weights.z})
            weights.push(json::Value::number(weight));
        out.set("weights", std::move(weights));
    } else if (const json::Value* mesh = given.find("mesh"); mesh != nullptr && mesh->isString()) {
        const u32 index = args.Handle(HandleKind::Mesh, "mesh");
        if (!args.Ok()) {
            error = "place.mesh: " + args.Error();
            return false;
        }
        out.set("mesh", Num(index));
    }
    return true;
}

/// @p fields with what a call may say by name said as the record holds it: a
/// place by a point (`PlaceArg`), and a bone by its handle where the record
/// holds a node's number (a Bulge's chain, an axis bone).
bool NamedFields(EditSession& session, u32 body, const json::Value& fields, json::Value& out, std::string& error) {
    out = fields;
    if (!fields.isObject())
        return true;
    if (const json::Value* place = fields.find("place"); place != nullptr && !place->isNull()) {
        json::Value made;
        if (!PlaceArg(session, body, *place, made, error))
            return false;
        out.set("place", std::move(made));
    }
    const auto bones = [&](const char* settings, const char* key, bool list) {
        const json::Value* under = fields.find(settings);
        const json::Value* given = under != nullptr && under->isObject() ? under->find(key) : nullptr;
        if (given == nullptr)
            return true;
        bool named = given->isString();
        for (usize i = 0; given->isArray() && i < given->size(); ++i)
            named = named || given->at(i).isString();
        if (!named)
            return true;
        Args args(*under, session);
        json::Value made = *under;
        if (list) {
            json::Value nodes = json::Value::array();
            for (const u32 node : args.Handles(HandleKind::Node, key))
                nodes.push(Num(node));
            made.set(key, std::move(nodes));
        } else {
            made.set(key, Num(args.Handle(HandleKind::Node, key)));
        }
        if (!args.Ok()) {
            error = std::string(settings) + "." + key + ": " + args.Error();
            return false;
        }
        out.set(settings, std::move(made));
        return true;
    };
    return bones("bulge", "chain", true) && bones("wobble", "axisBone", false) && bones("squash", "axisBone", false);
}

/// Where each of @p body's effects acts: a row a span, by its effect and clip.
json::Value SpansOf(const EditSession& session, const wem::SoftBody& body) {
    json::Value out = json::Value::array();
    const wem::Document& document = session.Document();
    for (const wem::SoftEffect& effect : body.effects) {
        for (const u32 clip : SoftClips(document, session.ModelIndex())) {
            for (const wem::SoftSpan& span : wem::SoftSpansOf(document, session.ModelIndex(), clip, body.id, effect.id)) {
                json::Value one = json::Value::object();
                one.set("effect", Str(effect.name));
                one.set("clip", Str(session.Handles().HandleOf(HandleKind::Clip, clip)));
                one.set("from", Approx(span.start));
                one.set("to", Approx(span.end));
                one.set("ease_in", Approx(span.easeIn));
                one.set("ease_out", Approx(span.easeOut));
                out.push(std::move(one));
            }
        }
    }
    return out;
}

/// What an edit that numbered the lumps again did to the clips baked with the
/// body: nothing to say when it sent none back.
std::string UnbakedWords(u32 unbaked) {
    return unbaked == 0 ? std::string()
                        : " " + std::to_string(unbaked) +
                              " baked clip(s) went back to their source, the whole of each one's bake, and want baking again.";
}

std::string LumpWords(const wem::SoftMakeReport& report) {
    std::string words = std::to_string(report.asTheyAre) + " bones as they are, " + std::to_string(report.copies) +
                        " copied, " + std::to_string(report.surface.made) + " lumps on the surface";
    if (report.riders != 0)
        words += ", " + std::to_string(report.riders) + " for the parts that ride rigidly";
    return words;
}

/// The parts a call names by @p materials and @p meshes (two argument names):
/// each material's faces of every mesh that draws with it, and whole meshes.
bool PartsArg(EditSession& session, const json::Value& json, const char* materials, const char* meshes,
              std::vector<wem::SoftPart>& parts, std::string& error) {
    Args args(json, session);
    const wem::Model& model = ModelOf(session);
    // An empty list is a list of none: what a remake is told to let every part go by.
    const auto none = [&](const char* name) {
        const json::Value* given = json.find(name);
        return given == nullptr || (given->isArray() && given->size() == 0);
    };
    if (!none(materials))
        for (const u32 slot : args.Handles(HandleKind::Material, materials))
            for (u32 m = 0; m < model.meshes.size(); ++m)
                if (std::any_of(model.meshes[m].sections.begin(), model.meshes[m].sections.end(),
                                [&](const wem::MeshSection& s) { return s.materialSlot == slot; }))
                    parts.push_back(wem::SoftPart{m, slot});
    if (!none(meshes))
        for (const u32 mesh : args.Handles(HandleKind::Mesh, meshes))
            parts.push_back(wem::SoftPart{mesh, wem::kInvalidIndex});
    if (!args.Ok()) {
        error = args.Error();
        return false;
    }
    return true;
}

/// The parts a call asks the body to keep clear of.
bool InsideArg(EditSession& session, const json::Value& json, std::vector<wem::SoftPart>& inside, std::string& error) {
    return PartsArg(session, json, "inside_materials", "inside_meshes", inside, error);
}

/// The parts a call asks to ride the body rigidly (§5.4).
bool RidersArg(EditSession& session, const json::Value& json, std::vector<wem::SoftPart>& riders, std::string& error) {
    return PartsArg(session, json, "riders_materials", "riders_meshes", riders, error);
}

/// What a call's riders came to: a part that holds no point the body could
/// take does not ride, and the answer says so.
std::string RiderWords(const wem::SoftBody& body, usize asked) {
    if (asked == 0)
        return {};
    if (body.riders.size() == asked)
        return " " + std::to_string(asked) + (asked == 1 ? " part rides" : " parts ride") + " it rigidly.";
    return " " + std::to_string(body.riders.size()) + " of the " + std::to_string(asked) +
           " parts named ride it rigidly: the rest hold no point it could take (another body's, a cloth's, or none"
           " that a bone carries).";
}

CommandResult SoftQuery(CommandContext& context, const json::Value&) {
    const wem::Model& model = ModelOf(context.session);
    CommandResult out;
    json::Value bodies = json::Value::array();
    for (const wem::SoftBody& body : model.physics.soft) {
        json::Value row = Describe(model, body);
        // Beside the effects, not in them: an effect's record is what fields takes back.
        row.set("spans", SpansOf(context.session, body));
        bodies.push(std::move(row));
    }
    out.text = std::to_string(model.physics.soft.size()) + " soft bodies.";
    out.data.set("bodies", std::move(bodies));
    return out;
}

CommandResult SoftMake(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::vector<wem::SoftMeshPoints> region = RegionArg(session, json, error);
    if (region.empty())
        return CommandResult::Fail(error);
    Args args(json, session);
    SoftMakeOptions options;
    options.name = args.String("name");
    options.blend = args.Number("blend", options.blend);
    options.detail = static_cast<u32>(std::max(args.Number("detail", 0.0f), 0.0f));
    options.copyAll = args.Bool("copy_all", SoftCopiesEveryBone(session.Profile()));
    options.chainsAsTheyAre = args.Bool("chains_as_they_are", false);
    if (!args.Ok())
        return args.Failed();
    if (!InsideArg(session, json, options.inside, error) || !RidersArg(session, json, options.riders, error))
        return CommandResult::Fail(error);
    if (const char* refusal = CanMakeSoft(session.Document(), session.ModelIndex(), region))
        return CommandResult::Fail(i18n::English(refusal));
    session.Settle();
    u32 made = 0;
    wem::SoftMakeReport report;
    PhysicsEdit step =
        MakeSoft(session.Document(), session.ModelIndex(), session.Profile(), region, options, &made, &report);
    if (step.empty())
        return CommandResult::Fail("The soft body could not be made; nothing changed.");
    session.Commit(std::move(step));
    const wem::Model& model = ModelOf(session);
    const wem::SoftBody* body = model.physics.softBody(made);
    CommandResult out;
    out.data = Describe(model, *body);
    out.data.set("all_or_none", Num(report.bind.allOrNone));
    out.text = "Made soft body " + body->name + " over " + std::to_string(out.data.u32Of("points")) + " points: " +
               LumpWords(report) + "." + RiderWords(*body, options.riders.size()) +
               " With nothing baked the model plays as it did.";
    return out;
}

CommandResult SoftRemake(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    Args args(json, session);
    wem::SoftBody settings = *ModelOf(session).physics.softBody(id);
    settings.name = args.String("name", settings.name);
    // As soft_set holds a name: not empty, and no other body's.
    if (settings.name.empty())
        return CommandResult::Fail("name is what the body, and the bones a file makes for it, are called: not empty.");
    for (const wem::SoftBody& other : ModelOf(session).physics.soft)
        if (other.id != id && other.name == settings.name)
            return CommandResult::Fail("Another soft body is already called " + settings.name + ".");
    settings.blend = args.Number("blend", settings.blend);
    settings.detail = static_cast<u32>(std::max(args.Number("detail", static_cast<f32>(settings.detail)), 0.0f));
    settings.copyAll = args.Bool("copy_all", settings.copyAll);
    settings.chainsAsTheyAre = args.Bool("chains_as_they_are", settings.chainsAsTheyAre);
    if (!args.Ok())
        return args.Failed();
    if (args.Has("inside_materials") || args.Has("inside_meshes")) {
        settings.inside.clear();
        if (!InsideArg(session, json, settings.inside, error))
            return CommandResult::Fail(error);
    }
    // Given, the riders are the ones named: an empty list lets every one go.
    const bool riders = args.Has("riders_materials") || args.Has("riders_meshes");
    if (riders) {
        settings.riders.clear();
        if (!RidersArg(session, json, settings.riders, error))
            return CommandResult::Fail(error);
    }
    const usize asked = riders ? settings.riders.size() : 0;
    session.Settle();
    wem::SoftMakeReport report;
    u32 unbaked = 0;
    PhysicsEdit step =
        RemakeSoft(session.Document(), session.ModelIndex(), session.Profile(), settings, &report, &unbaked);
    if (step.empty())
        return CommandResult::Fail("Nothing to remake: the body is as it was asked for.");
    session.Commit(std::move(step));
    const wem::Model& model = ModelOf(session);
    CommandResult out;
    out.data = Describe(model, *model.physics.softBody(id));
    out.data.set("clips_unbaked", Num(unbaked));
    out.text = "Remade " + settings.name + ": " + LumpWords(report) + "." +
               RiderWords(*model.physics.softBody(id), asked) + UnbakedWords(unbaked);
    return out;
}

CommandResult SoftSet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    Args args(json, session);
    wem::SoftBody value = *ModelOf(session).physics.softBody(id);
    const std::string name = args.String("name", value.name);
    if (!args.Ok())
        return args.Failed();
    if (name.empty())
        return CommandResult::Fail("name is what the body, and the bones a file makes for it, are called: not empty.");
    for (const wem::SoftBody& other : ModelOf(session).physics.soft)
        if (other.id != id && other.name == name)
            return CommandResult::Fail("Another soft body is already called " + name + ".");
    value.name = name;
    session.Settle();
    PhysicsEdit step = SetSoft(session.Document(), session.ModelIndex(), value);
    if (step.empty())
        return CommandResult::Fail("Nothing changed: the body already has that name.");
    session.Commit(std::move(step));
    CommandResult out;
    out.data = Describe(ModelOf(session), *ModelOf(session).physics.softBody(id));
    out.text = "Soft body " + std::to_string(id) + " is called " + name + ".";
    return out;
}

CommandResult SoftRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    const std::string name = ModelOf(session).physics.softBody(id)->name;
    session.Settle();
    // A Drip's strands are bones and a mesh: they go first, in the call's one step.
    if (const wem::SoftEffect* drip = SoftDripOf(*ModelOf(session).physics.softBody(id)))
        session.Commit(RemoveSoftDrip(session.Document(), session.ModelIndex(), session.Profile(), id, drip->id));
    // A body whose own mesh was deleted held its strands' alone, and went with them.
    if (ModelOf(session).physics.softBody(id) != nullptr) {
        PhysicsEdit step = RemoveSoft(session.Document(), session.ModelIndex(), id);
        if (step.empty())
            return CommandResult::Fail("The soft body could not be removed; nothing changed.");
        session.Commit(std::move(step));
    }
    CommandResult out;
    out.data.set("name", Str(name));
    out.text = "Removed soft body " + name + ": its lumps, lanes and spans are gone, and the model's skin is its own.";
    return out;
}

CommandResult SoftSplit(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    const std::string name = ModelOf(session).physics.softBody(id)->name;
    session.Settle();
    u32 made = 0;
    PhysicsEdit step = SplitSoftRegion(session.Document(), session.ModelIndex(), id, &made);
    if (step.empty())
        return CommandResult::Fail("Nothing to split: no section draws " + name +
                                   "'s points beside faces that have none of them.");
    session.Commit(std::move(step));
    CommandResult out;
    out.data.set("sections", Num(made));
    out.text = "Split " + std::to_string(made) + (made == 1 ? " section" : " sections") + " for " + name +
               ": the faces with a point of it are in a section of their own, with the material and channels of the "
               "one they left. A clip baked with the body reads out of date; a rebake writes the same keys.";
    return out;
}

CommandResult SoftRegion(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    const std::vector<wem::SoftMeshPoints> named = RegionArg(session, json, error);
    if (named.empty())
        return CommandResult::Fail(error);
    enum class Mode : u8 { Add, Remove, Set };
    Args args(json, session);
    const Mode mode = args.Enum<Mode>("mode", {{"add", Mode::Add}, {"remove", Mode::Remove}, {"set", Mode::Set}},
                                      Mode::Add);
    if (!args.Ok())
        return args.Failed();
    // Set: every point the body holds leaves but those named, which a point
    // named both ways keeps.
    std::vector<wem::SoftMeshPoints> add, remove;
    if (mode == Mode::Remove)
        remove = named;
    else
        add = named;
    if (mode == Mode::Set)
        remove = SoftRegionOfBody(ModelOf(session), id);
    const u32 model = session.ModelIndex();
    if (const char* refusal = CanChangeSoftRegion(session.Document(), model, id, add, remove))
        return CommandResult::Fail(i18n::English(refusal));
    session.Settle();
    wem::SoftMakeReport report;
    u32 unbaked = 0;
    PhysicsEdit step = ChangeSoftRegion(session.Document(), model, session.Profile(), id, add, remove, &report, &unbaked);
    if (step.empty())
        return CommandResult::Fail("Nothing changed: the body holds those points already, or none of them.");
    session.Commit(std::move(step));
    // A Drip's strands hang from the body as it was: built again, in the call's one step.
    if (const wem::SoftEffect* drip = SoftDripOf(*ModelOf(session).physics.softBody(id));
        drip != nullptr && !drip->drip->strandNodes.empty()) {
        SoftDripReport strands;
        session.Commit(RemakeSoftDrip(session.Document(), model, session.Profile(), id, &strands));
        unbaked = std::max(unbaked, strands.unbaked);
    }
    const wem::Model& owner = ModelOf(session);
    CommandResult out;
    out.data = Describe(owner, *owner.physics.softBody(id));
    out.data.set("clips_unbaked", Num(unbaked));
    out.text = owner.physics.softBody(id)->name + " now holds " + std::to_string(report.bind.points) + " points: " +
               LumpWords(report) + ". Its effects and where they act are as they were." + UnbakedWords(unbaked);
    return out;
}

CommandResult SoftFoldWeightsCommand(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    Args args(json, session);
    const f32 under = args.Number("under", 0.10f);
    const bool dryRun = args.Bool("dry_run", false);
    if (!args.Ok())
        return args.Failed();
    if (!(under > 0.0f) || under >= 0.5f)
        return CommandResult::Fail("under is the weight below which a point's bone is folded away: above 0, below 0.5.");
    const u32 model = session.ModelIndex();
    const SoftTarget target = SoftTargetOf(session.Profile());
    const wem::SoftFoldPlan plan =
        wem::PlanSoftFold(ModelOf(session), SoftRegionOfBody(ModelOf(session), id), under, target.cap);
    CommandResult out;
    json::Value before = json::Value::array(), after = json::Value::array();
    for (usize k = 0; k < 4; ++k) {
        before.push(Num(plan.before[k]));
        after.push(Num(plan.after[k]));
    }
    out.data.set("points_changed", Num(static_cast<f64>(plan.changes.size())));
    out.data.set("points_by_bones_before", std::move(before));
    out.data.set("points_by_bones_after", std::move(after));
    out.data.set("largest_shift", Approx(SoftFoldLargestShift(session.Document(), model, plan)));
    if (plan.changes.empty()) {
        out.text = "No point of the body has a weight under " + std::to_string(under) + ": nothing to fold.";
        return out;
    }
    if (dryRun) {
        out.text = "A fold would change " + std::to_string(plan.changes.size()) +
                   " points' skin. Nothing was written.";
        return out;
    }
    session.Settle();
    u32 unbaked = 0;
    PhysicsEdit step = FoldSoftWeights(session.Document(), model, session.Profile(), id, under, nullptr, &unbaked);
    if (step.empty())
        return CommandResult::Fail("The fold changed nothing.");
    session.Commit(std::move(step));
    out.data.set("clips_unbaked", Num(unbaked));
    out.text = "Folded the small weights of " + std::to_string(plan.changes.size()) +
               " points and made the body's lumps again. This changed the model's skin: removing the body does not "
               "undo it, undo does." +
               UnbakedWords(unbaked);
    return out;
}

CommandResult SoftPaint(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    Args args(json, session);
    const f32 value = args.Number("value", 1.0f);
    const f32 strength = args.Number("strength", 1.0f);
    const SoftBrushMode mode = args.Enum<SoftBrushMode>("mode",
                                                        {{"set", SoftBrushMode::Set},
                                                         {"add", SoftBrushMode::Add},
                                                         {"subtract", SoftBrushMode::Subtract},
                                                         {"smooth", SoftBrushMode::Smooth}},
                                                        SoftBrushMode::Set);
    if (!args.Ok())
        return args.Failed();
    // Every point of the body, or those the call narrows it to.
    const wem::Model& model = ModelOf(session);
    std::vector<wem::SoftMeshPoints> scope = SoftRegionOfBody(model, id);
    if (args.Has("bones") || args.Has("materials") || args.Has("meshes") || args.Has("selection")) {
        const std::vector<wem::SoftMeshPoints> narrowed = RegionArg(session, json, error);
        if (narrowed.empty())
            return CommandResult::Fail(error);
        scope = narrowed;
    }
    session.Settle();
    wem::Document& document = session.Document();
    PhysicsState before = CaptureSoftStroke(document, session.ModelIndex(), id);
    u32 changed = 0;
    for (const wem::SoftMeshPoints& part : scope) {
        const std::vector<f32> strengths(part.vertices.size(), std::clamp(strength, 0.0f, 1.0f));
        changed += PaintSoftness(document.models[session.ModelIndex()], id, part.mesh, part.vertices, strengths, mode,
                                 std::clamp(value, 0.0f, 1.0f));
    }
    u32 unbaked = 0;
    PhysicsEdit step =
        FinishSoftStroke(document, session.ModelIndex(), session.Profile(), id, std::move(before), &unbaked);
    if (step.empty())
        return CommandResult::Fail("No point of the body was among those: nothing changed.");
    session.Commit(std::move(step));
    CommandResult out;
    out.data.set("points", Num(changed));
    out.text = "Set the softness of " + std::to_string(changed) +
               " points and solved the body's lanes again. A remake keeps what was painted." +
               UnbakedWords(unbaked);
    return out;
}

CommandResult SoftEffectAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    Args args(json, session);
    const wem::SoftEffectKind kind = args.Enum<wem::SoftEffectKind>(
        "kind",
        {{"inflate", wem::SoftEffectKind::Inflate},
         {"bulge", wem::SoftEffectKind::Bulge},
         {"jiggle", wem::SoftEffectKind::Jiggle},
         {"squash_stretch", wem::SoftEffectKind::SquashStretch},
         {"wobble", wem::SoftEffectKind::Wobble},
         {"blobify", wem::SoftEffectKind::Blobify},
         {"drip", wem::SoftEffectKind::Drip},
         {"melt", wem::SoftEffectKind::Melt},
         {"ripple", wem::SoftEffectKind::Ripple}},
        wem::SoftEffectKind::Count);
    if (!args.Ok())
        return args.Failed();
    if (kind == wem::SoftEffectKind::Count)
        return CommandResult::Fail(
            "kind is one of inflate, bulge, jiggle, squash_stretch, wobble, blobify, drip, melt, ripple.");
    if (kind == wem::SoftEffectKind::Jiggle && SoftJiggleOf(*ModelOf(session).physics.softBody(id)) != nullptr)
        return CommandResult::Fail("The body has a Jiggle: a body has one. Change it with soft_effect_set.");
    if (kind == wem::SoftEffectKind::Drip && SoftDripOf(*ModelOf(session).physics.softBody(id)) != nullptr)
        return CommandResult::Fail("The body has a Drip: a body has one. Change it with soft_effect_set.");
    const json::Value* fields = json.find("fields");
    json::Value named;
    if (fields && !fields->isNull()) {
        if (!NamedFields(session, id, *fields, named, error))
            return CommandResult::Fail(error);
        fields = &named;
    }
    // The effect as it will be, tried before anything is written.
    wem::SoftEffect tried = wem::DefaultSoftEffect(kind);
    if (fields && !fields->isNull() &&
        !PatchEffect(ModelOf(session), *ModelOf(session).physics.softBody(id), tried, *fields, error))
        return CommandResult::Fail(error);
    // One call is one step: the registry's caller groups what is committed here.
    session.Settle();
    u32 made = 0;
    if (kind == wem::SoftEffectKind::Drip) {
        // A Drip comes with its strands, built for the settings asked for.
        SoftDripReport report;
        session.Commit(
            AddSoftDrip(session.Document(), session.ModelIndex(), session.Profile(), id, &made, &report, &tried));
        const wem::SoftBody* body = ModelOf(session).physics.softBody(id);
        const wem::SoftEffect* effect = body ? body->effect(made) : nullptr;
        if (effect == nullptr)
            return CommandResult::Fail("The effect could not be added; nothing changed.");
        CommandResult out;
        out.data = JsonRead(*effect);
        out.data.set("strands", Num(report.strands));
        out.data.set("bones_added", Num(report.bones));
        out.data.set("clips_unbaked", Num(report.unbaked));
        out.text = "Added " + effect->name + " (" + std::to_string(effect->id) + ") to " + body->name + ": " +
                   std::to_string(report.strands) + " strands on " + std::to_string(report.bones) +
                   " new bones, in one mesh that is the body's too. " +
                   (report.strands == 0 ? "No place to hang one was found: try a wider overhang, then "
                                          "soft_drip_remake. "
                                        : "") +
                   "soft_span places it: played once the strands grow from the span's start, in a loop they hang.";
        return out;
    }
    session.Commit(AddSoftEffect(session.Document(), session.ModelIndex(), id, kind, &made));
    if (fields && !fields->isNull() && made != 0) {
        wem::SoftEffect value = *ModelOf(session).physics.softBody(id)->effect(made);
        // Tried above on the kind's defaults; what `AddSoftEffect` set for the
        // body (how a swell is said) can still make them one it refuses, and
        // the call then fails whole: its caller takes the added effect back.
        if (!PatchEffect(ModelOf(session), *ModelOf(session).physics.softBody(id), value, *fields, error))
            return CommandResult::Fail(error);
        session.Commit(SetSoftEffect(session.Document(), session.ModelIndex(), id, value));
    }
    const wem::SoftBody* body = ModelOf(session).physics.softBody(id);
    const wem::SoftEffect* effect = body ? body->effect(made) : nullptr;
    if (effect == nullptr)
        return CommandResult::Fail("The effect could not be added; nothing changed.");
    CommandResult out;
    out.data = JsonRead(*effect);
    out.text = "Added " + effect->name + " (" + std::to_string(effect->id) + ") to " + body->name +
               (effect->everywhere ? ". It acts in every clip; soft_span places it in one instead."
                                   : ". It acts where soft_span places it, or everywhere with fields: {everywhere: true}.");
    return out;
}

CommandResult SoftQuickStartCommand(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    Args args(json, session);
    const std::string asked = args.String("start");
    SoftQuickStart start = SoftQuickStart::Count;
    std::string names;
    for (u8 q = 0; q < static_cast<u8>(SoftQuickStart::Count); ++q) {
        const char* name = SoftQuickStartName(static_cast<SoftQuickStart>(q));
        names += (names.empty() ? "" : ", ") + std::string(name);
        if (asked == name)
            start = static_cast<SoftQuickStart>(q);
    }
    if (start == SoftQuickStart::Count)
        return CommandResult::Fail("start is one of: " + names + ".");
    session.Settle();
    SoftQuickReport report;
    SceneImageEdit step =
        SoftQuickStartEdit(session.Document(), session.ModelIndex(), session.Profile(), id, start, &report);
    if (step.empty())
        return CommandResult::Fail("The quick start added nothing; nothing changed.");
    session.Commit(std::move(step));
    const wem::SoftBody& body = *ModelOf(session).physics.softBody(id);
    CommandResult out;
    out.data.set("effects", Num(report.effects));
    out.data.set("clips_placed", Num(report.clips));
    out.data.set("clips_unbaked", Num(report.unbaked));
    json::Value list = json::Value::array();
    for (const wem::SoftEffect& effect : body.effects)
        list.push(Str(effect.name));
    out.data.set("body_effects", std::move(list));
    out.text = std::string(SoftQuickStartName(start)) + " on " + body.name + ": " + std::to_string(report.effects) +
               " effects, placed in " + std::to_string(report.clips) +
               " clips by their names. Each is a starting point: soft_effect_set and soft_span change it." +
               UnbakedWords(report.unbaked);
    return out;
}

CommandResult SoftToBonesCommand(CommandContext& context, const json::Value&) {
    EditSession& session = context.session;
    if (ModelOf(session).physics.soft.empty())
        return CommandResult::Fail("The model has no soft body.");
    session.Settle();
    // What needs the bake gets it first: a lump's motion is in a baked clip's
    // keys alone, and the bodies are gone after.
    const std::vector<u32> clips = SoftClipsToBake(session.Document(), session.ModelIndex());
    if (!clips.empty()) {
        BakeWorker worker;
        worker.Start(session.Document(), session.ModelIndex(), clips, session.Serial(), nullptr);
        while (!worker.Done())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        BakeWorker::Outcome done = worker.Poll(session.Document());
        if (!done.done || done.refused != nullptr)
            return CommandResult::Fail("The clips that need the bake could not be baked first, so nothing changed." +
                                       (done.refused != nullptr ? " " + std::string(i18n::English(done.refused)) : "") +
                                       (done.error.empty() ? "" : " " + done.error));
        session.Commit(std::move(done.edit));
    }
    SoftBonesReport report;
    SceneImageEdit step = SoftToBones(session.Document(), session.ModelIndex(), session.Profile(), &report);
    if (step.empty())
        return CommandResult::Fail("The lumps could not be made bones; nothing changed.");
    session.Commit(std::move(step));
    CommandResult out;
    out.data.set("bodies", Num(report.bodies));
    out.data.set("bones", Num(report.bones));
    out.data.set("keys", Num(report.keys));
    out.data.set("clips_baked_first", Num(static_cast<u32>(clips.size())));
    out.data.set("clips_not_baked", Num(report.unbaked));
    out.text = std::to_string(report.bodies) + " soft bodies are now " + std::to_string(report.bones) +
               " bones with " + std::to_string(report.keys) +
               " keys: the lanes are skin weights and the baked tracks node keys. The bodies, their effects and " +
               "their spans are gone" +
               (clips.empty() ? "." : "; " + std::to_string(clips.size()) + " clips that needed the bake were baked first.");
    return out;
}

CommandResult SoftLinkCommand(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    Args args(json, session);
    const bool dry = args.Bool("dry_run", false);
    if (!args.Ok())
        return args.Failed();
    const wem::Model& model = ModelOf(session);
    const std::vector<SoftLinkPlan> plan = PlanSoftLinks(session.Document(), session.ModelIndex(), id);
    CommandResult out;
    json::Value links = json::Value::array();
    json::Value alone = json::Value::array();
    u32 linkable = 0;
    for (const SoftLinkPlan& link : plan) {
        if (link.to == wem::kInvalidNode) {
            alone.push(Str(model.nodes.nodes[link.bone].name));
            continue;
        }
        ++linkable;
        json::Value row = json::Value::object();
        row.set("bone", Str(model.nodes.nodes[link.bone].name));
        row.set("to", Str(model.nodes.nodes[link.to].name));
        row.set("shared", Approx(link.shared));
        links.push(std::move(row));
    }
    out.data.set("links", std::move(links));
    out.data.set("shares_no_skin", std::move(alone));
    const std::string left = plan.size() > linkable ? " " + std::to_string(plan.size() - linkable) +
                                                           " share skin with no bone that reaches the trunk, and are left."
                                                    : "";
    if (plan.empty()) {
        out.text = "No bone the body rides hangs loose from the model: nothing to link.";
        return out;
    }
    if (dry) {
        out.text = std::to_string(linkable) + " bones with no parent would be linked, each to the bone it shares the "
                   "most skin with." + left + " Nothing was written.";
        return out;
    }
    if (linkable == 0)
        return CommandResult::Fail("None of the body's " + std::to_string(plan.size()) +
                                   " bones with no parent shares skin with a bone that reaches the trunk.");
    session.Settle();
    u32 made = 0;
    StageEdit step = LinkSoftParentless(session.Document(), session.ModelIndex(), id, "Link", &made);
    if (step.empty())
        return CommandResult::Fail("The bones could not be linked; nothing changed.");
    session.Commit(std::move(step));
    out.data.set("stages_added", Num(made));
    // A bone a link now rides is read by a stage, and one the body uses as it
    // is would hand its departure on to what rides it (§6.5).
    u32 ridden = 0;
    if (const wem::SoftBody* body = ModelOf(session).physics.softBody(id))
        for (const wem::SoftLump& lump : body->lumps)
            ridden += lump.kind == wem::SoftLumpKind::Bone && !SoftIsStrandBone(*body, lump.node) &&
                              wem::SoftBoneIsStaged(ModelOf(session), lump.node)
                          ? 1
                          : 0;
    out.data.set("ridden_and_used_as_they_are", Num(ridden));
    out.text = "Linked " + std::to_string(made) + " bones, each to the bone it shares the most skin with: a Link stage "
               "each, with its source off, so the model plays as it did. Turn a link's source on in the animations "
               "that key the trunk alone (pose_stage)." + left +
               (ridden > 0 ? " " + std::to_string(ridden) + " bones the body uses as they are are now ridden by a "
                                                             "link: remake the body (soft_remake) so they are copied, or "
                                                             "a bake would move what rides them twice."
                           : "");
    return out;
}

/// A kick as a call reads it: where, which way, how hard, and when it lands.
json::Value KickJson(EditSession& session, u32 body, const SoftKick& kick) {
    const wem::Document& document = session.Document();
    json::Value out = json::Value::object();
    out.set("kick", Num(kick.id));
    out.set("place", JsonRead(kick.place));
    json::Value way = json::Value::array();
    for (const f32 part : {kick.direction.x, kick.direction.y, kick.direction.z})
        way.push(Approx(part));
    out.set("direction", std::move(way));
    out.set("into_the_body", json::Value::boolean(kick.direction.length() <= 1e-9f));
    out.set("strength", Approx(kick.strength));
    json::Value lands = json::Value::array();
    for (const u32 clip : SoftClips(document, session.ModelIndex())) {
        const std::vector<f32> marks = SoftKickMarks(document, session.ModelIndex(), clip, body, kick.id);
        if (marks.empty())
            continue;
        json::Value row = json::Value::object();
        row.set("clip", Str(session.Handles().HandleOf(HandleKind::Clip, clip)));
        json::Value at = json::Value::array();
        for (const f32 seconds : marks)
            at.push(Approx(seconds));
        row.set("at", std::move(at));
        lands.push(std::move(row));
    }
    out.set("lands", std::move(lands));
    return out;
}

CommandResult SoftKickCommand(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    const auto body = [&]() -> const wem::SoftBody& { return *ModelOf(session).physics.softBody(id); };
    if (SoftJiggleOf(body()) == nullptr)
        return CommandResult::Fail("The body has no Jiggle, and a kick is its Jiggle's: soft_effect_add adds one.");
    Args args(json, session);
    const bool add = args.Bool("add", false);
    const bool remove = args.Bool("remove", false);
    const bool named = args.Has("kick");
    u32 which = named ? static_cast<u32>(std::max(args.Number("kick", 0.0f), 0.0f)) : 0;
    const std::optional<Vector3f> direction = args.Has("direction") ? args.Vec3("direction") : std::nullopt;
    const bool hasStrength = args.Has("strength");
    const f32 strength = args.Number("strength", SoftKick{}.strength);
    const std::optional<u32> clip = args.OptionalHandle(HandleKind::Clip, "clip");
    if (!args.Ok())
        return args.Failed();
    // When it lands: seconds from the clip's start, one or a list. An empty list is none.
    const json::Value* given = json.find("at");
    std::vector<f32> at;
    if (given != nullptr && given->isNumber()) {
        at.push_back(given->asF32());
    } else if (given != nullptr && given->isArray()) {
        for (usize i = 0; i < given->size(); ++i) {
            if (!given->at(i).isNumber())
                return CommandResult::Fail("at is seconds from the clip's start: a number, or a list of them.");
            at.push_back(given->at(i).asF32());
        }
    } else if (given != nullptr && !given->isNull()) {
        return CommandResult::Fail("at is seconds from the clip's start: a number, or a list of them.");
    }
    const bool marks = given != nullptr && !given->isNull();
    if (marks && !clip)
        return CommandResult::Fail("at needs clip: the animation it lands in.");
    if (clip && *clip < session.Document().clips.size() && wem::IsGlobalLoop(session.Document().clips[*clip]))
        return CommandResult::Fail("A global loop plays under every animation and takes no kick: name an animation.");
    const std::vector<SoftKick> kicks = SoftKicksOf(body());
    if (add == named) {
        std::string ids;
        for (const SoftKick& each : kicks)
            ids += (ids.empty() ? "" : ", ") + std::to_string(each.id);
        return CommandResult::Fail(std::string("Say add: true for a new kick, or kick: the id of one") +
                                   (kicks.empty() ? " (the Jiggle has none yet)." : " of " + ids + "."));
    }
    SoftKick kick;
    if (named) {
        const auto found = std::find_if(kicks.begin(), kicks.end(), [&](const SoftKick& each) { return each.id == which; });
        if (found == kicks.end())
            return CommandResult::Fail("kick names none of the Jiggle's kicks.");
        kick = *found;
    }
    if (remove) {
        if (!named)
            return CommandResult::Fail("Say which to remove: kick, its id.");
        session.Settle();
        session.Commit(RemoveSoftKick(session.Document(), session.ModelIndex(), id, which));
        CommandResult out;
        out.data.set("kicks", Num(static_cast<f64>(SoftKicksOf(body()).size())));
        out.text = "Removed the kick, with its marks in every animation.";
        return out;
    }
    if (const json::Value* place = json.find("place"); place != nullptr && !place->isNull()) {
        json::Value where;
        if (!PlaceArg(session, id, *place, where, error) || !JsonPatch(kick.place, where, error))
            return CommandResult::Fail(error);
        kick.place.radius = 0.0f;
    }
    if (direction)
        kick.direction = *direction;
    if (hasStrength)
        kick.strength = std::clamp(strength, 0.0f, 50.0f);
    session.Settle();
    bool changed = false;
    if (add) {
        changed = session.Commit(AddSoftKick(session.Document(), session.ModelIndex(), id, kick, &which));
        if (!changed)
            return CommandResult::Fail("The kick could not be added; nothing changed.");
    } else {
        kick.id = which;
        changed = session.Commit(SetSoftKick(session.Document(), session.ModelIndex(), id, kick));
    }
    if (marks)
        changed = session.Commit(SetSoftKickMarks(session.Document(), session.ModelIndex(), *clip, id, which, at)) ||
                  changed;
    if (!changed)
        return CommandResult::Fail("Nothing changed: the kick is as it was asked for.");
    kick.id = which;
    for (const SoftKick& each : SoftKicksOf(body()))
        if (each.id == which)
            kick = each;
    CommandResult out;
    out.data = KickJson(session, id, kick);
    const bool placed = kick.place.mesh != wem::kInvalidIndex;
    char strong[32];
    std::snprintf(strong, sizeof strong, "%.1f", static_cast<double>(kick.strength));
    bool lands = false;
    for (const u32 each : SoftClips(session.Document(), session.ModelIndex()))
        lands = lands || !SoftKickMarks(session.Document(), session.ModelIndex(), each, id, which).empty();
    out.text = std::string(add ? "Added kick " : "Changed kick ") + std::to_string(which) + ": " + strong + " g" +
               (placed ? "" : ", not placed yet (place {mesh, face, weights}), so it does nothing") +
               (lands ? ". It lands where at puts it in a clip, and only where the Jiggle acts."
                      : ". It lands in no animation yet: clip and at say when.");
    return out;
}

CommandResult SoftCollidersCommand(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    Args args(json, session);
    const bool all = args.Bool("all", false);
    if (!args.Ok())
        return args.Failed();
    const wem::Model& model = ModelOf(session);
    const json::Value* given = json.find("colliders");
    const bool sets = all || (given != nullptr && !given->isNull());
    if (sets) {
        std::vector<u32> wanted;
        if (all) {
            for (const wem::ClothCollider& collider : model.physics.colliders)
                wanted.push_back(collider.id);
        } else {
            if (!given->isArray())
                return CommandResult::Fail("colliders is a list of collider ids, as this call lists them; [] is none.");
            for (usize i = 0; i < given->size(); ++i) {
                if (!given->at(i).isNumber() || model.physics.collider(given->at(i).asU32()) == nullptr)
                    return CommandResult::Fail("colliders names one the model does not have: call with no colliders "
                                               "to list them.");
                wanted.push_back(given->at(i).asU32());
            }
        }
        session.Settle();
        if (!session.Commit(SetSoftColliders(session.Document(), session.ModelIndex(), id, wanted)))
            return CommandResult::Fail("Nothing changed: the body meets those already.");
    }
    const wem::SoftBody& body = *ModelOf(session).physics.softBody(id);
    CommandResult out;
    json::Value rows = json::Value::array();
    for (const wem::ClothCollider& collider : ModelOf(session).physics.colliders) {
        json::Value row = json::Value::object();
        row.set("id", Num(collider.id));
        row.set("kind", Str(collider.kind == wem::ClothColliderKind::Plane ? "plane"
                            : collider.length > 0.0f                         ? "capsule"
                                                                             : "sphere"));
        if (collider.node < ModelOf(session).nodes.size())
            row.set("bone", Str(ModelOf(session).nodes.nodes[collider.node].name));
        row.set("met", json::Value::boolean(std::find(body.colliders.begin(), body.colliders.end(), collider.id) !=
                                            body.colliders.end()));
        rows.push(std::move(row));
    }
    out.data.set("colliders", std::move(rows));
    out.text = body.name + " meets " + std::to_string(body.colliders.size()) + " of the model's " +
               std::to_string(ModelOf(session).physics.colliders.size()) +
               " colliders: its Jiggle is kept out of them, and a Bulge whose bulge.from is contact (3) is pressed "
               "in by them.";
    return out;
}

CommandResult SoftSwingsCommand(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    Args args(json, session);
    const bool reset = args.Bool("reset", false);
    std::vector<u32> bones;
    if (!reset) {
        if (!args.Has("bones"))
            return CommandResult::Fail("Name bones, or reset: true for the default.");
        bones = args.Handles(HandleKind::Node, "bones");
    }
    const bool on = args.Bool("on", true);
    if (!args.Ok())
        return args.Failed();
    const wem::SoftBody& body = *ModelOf(session).physics.softBody(id);
    // Only a bone the body uses as it is has the choice (§8.3).
    for (const u32 node : bones)
        if (std::none_of(body.lumps.begin(), body.lumps.end(), [&](const wem::SoftLump& lump) {
                return lump.kind == wem::SoftLumpKind::Bone && lump.node == node;
            }))
            return CommandResult::Fail("Bone " + ModelOf(session).nodes.nodes[node].name + " is not one " + body.name +
                                       " uses as it is: a copy and a surface lump always swing.");
    session.Settle();
    PhysicsEdit step = reset ? ResetSoftSwings(session.Document(), session.ModelIndex(), id)
                             : SetSoftSwings(session.Document(), session.ModelIndex(), id, bones, on);
    const bool changed = !step.empty();
    if (changed)
        session.Commit(std::move(step));
    u32 used = 0, swinging = 0;
    SoftSwingCount(*ModelOf(session).physics.softBody(id), used, swinging);
    CommandResult out;
    out.data.set("changed", json::Value::boolean(changed));
    out.data.set("bones_as_they_are", Num(used));
    out.data.set("swinging", Num(swinging));
    out.text = std::to_string(swinging) + " of the " + std::to_string(used) + " bones " +
               ModelOf(session).physics.softBody(id)->name + " uses as they are swing with its Jiggle" +
               (changed ? "." : "; nothing changed.");
    return out;
}

CommandResult SoftEffectSet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    const wem::SoftBody& body = *ModelOf(session).physics.softBody(id);
    const u32 effect = EffectArg(body, json, error);
    if (effect == 0)
        return CommandResult::Fail(error);
    Args args(json, session);
    const bool reorder = args.Has("before");
    const u32 before = static_cast<u32>(std::max(args.Number("before", 0.0f), 0.0f));
    if (!args.Ok())
        return args.Failed();
    wem::SoftEffect value = *body.effect(effect);
    const wem::SoftEffect was = value;
    const json::Value* fields = json.find("fields");
    json::Value named;
    if (fields && !fields->isNull()) {
        if (!NamedFields(session, id, *fields, named, error))
            return CommandResult::Fail(error);
        fields = &named;
    }
    if (fields && !fields->isNull() && !PatchEffect(ModelOf(session), body, value, *fields, error))
        return CommandResult::Fail(error);
    session.Settle();
    bool changed = false;
    u32 unbaked = 0;
    if (fields && !fields->isNull())
        changed = session.Commit(SetSoftEffect(session.Document(), session.ModelIndex(), id, value, &unbaked)) || changed;
    // Where a Drip's strands hang and how thick they are is in its bones and
    // its mesh: they are built again, in the call's one step.
    if (changed && SoftDripNeedsStrands(was, value)) {
        SoftDripReport built;
        session.Commit(RemakeSoftDrip(session.Document(), session.ModelIndex(), session.Profile(), id, &built));
        unbaked = std::max(unbaked, built.unbaked);
    }
    if (reorder)
        changed = session.Commit(MoveSoftEffect(session.Document(), session.ModelIndex(), id, effect, before)) || changed;
    if (!changed)
        return CommandResult::Fail("Nothing changed: the effect is as it was asked for.");
    CommandResult out;
    const wem::SoftBody* now = ModelOf(session).physics.softBody(id);
    if (now == nullptr || now->effect(effect) == nullptr) {
        out.data.set("body_removed", json::Value::boolean(true));
        out.text = "Changed " + value.name + ", and its strands went: the body's own mesh was deleted, so it held "
                   "no mesh but theirs and went with them.";
        return out;
    }
    out.data = JsonRead(*now->effect(effect));
    out.text = "Changed " + value.name + "." + UnbakedWords(unbaked);
    return out;
}

CommandResult SoftEffectRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    const wem::SoftBody& body = *ModelOf(session).physics.softBody(id);
    const u32 effect = EffectArg(body, json, error);
    if (effect == 0)
        return CommandResult::Fail(error);
    const std::string name = body.effect(effect)->name;
    const bool drip = body.effect(effect)->kind == wem::SoftEffectKind::Drip;
    session.Settle();
    // A Drip goes with its strands: their bones and their mesh.
    u32 unbaked = 0;
    const bool removed =
        drip ? session.Commit(
                   RemoveSoftDrip(session.Document(), session.ModelIndex(), session.Profile(), id, effect, &unbaked))
             : session.Commit(RemoveSoftEffect(session.Document(), session.ModelIndex(), id, effect, &unbaked));
    if (!removed)
        return CommandResult::Fail("The effect could not be removed; nothing changed.");
    CommandResult out;
    out.data.set("name", Str(name));
    out.data.set("clips_unbaked", Num(unbaked));
    out.text = "Removed " + name + " and its spans in every clip" +
               (drip ? ", with its strands' bones and their mesh." : ".") + UnbakedWords(unbaked);
    return out;
}

CommandResult SoftDripRemake(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    if (SoftDripOf(*ModelOf(session).physics.softBody(id)) == nullptr)
        return CommandResult::Fail("The body has no Drip: soft_effect_add {kind: drip} adds one.");
    session.Settle();
    SoftDripReport report;
    SceneImageEdit step = RemakeSoftDrip(session.Document(), session.ModelIndex(), session.Profile(), id, &report);
    if (step.empty())
        return CommandResult::Fail("Nothing changed: the strands are as the Drip's settings and the body would "
                                   "build them.");
    session.Commit(std::move(step));
    CommandResult out;
    if (ModelOf(session).physics.softBody(id) == nullptr) {
        out.data.set("body_removed", json::Value::boolean(true));
        out.text = "The strands went and none could be built: the body's own mesh was deleted, so it held no mesh "
                   "but theirs and went with them.";
        return out;
    }
    out.data.set("strands", Num(report.strands));
    out.data.set("bones", Num(report.bones));
    out.data.set("clips_unbaked", Num(report.unbaked));
    out.text = "Built the Drip's strands again: " + std::to_string(report.strands) + " strands on " +
               std::to_string(report.bones) + " bones" +
               (report.unbaked > 0 ? "; " + std::to_string(report.unbaked) +
                                         " baked clips went back to their source, and want baking again."
                                   : ".");
    return out;
}

/// A Drip's sites as a call reads them.
json::Value SitesJson(EditSession& session, u32 body) {
    json::Value out = json::Value::object();
    const wem::SoftBody* owner = ModelOf(session).physics.softBody(body);
    const wem::SoftEffect* drip = owner != nullptr ? SoftDripOf(*owner) : nullptr;
    out.set("by_hand", json::Value::boolean(drip != nullptr && drip->drip->sitesByHand));
    json::Value rows = json::Value::array();
    for (const SoftSite& site : SoftSitesOf(session.Document(), session.ModelIndex(), body)) {
        json::Value row = json::Value::object();
        row.set("place", JsonRead(site.place));
        row.set("thickness", Approx(site.thickness));
        rows.push(std::move(row));
    }
    out.set("sites", std::move(rows));
    out.set("strands", Num(static_cast<f64>(drip != nullptr ? drip->drip->strandAt.size() : 0)));
    return out;
}

CommandResult SoftSitesCommand(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    if (SoftDripOf(*ModelOf(session).physics.softBody(id)) == nullptr)
        return CommandResult::Fail("The body has no Drip: soft_effect_add {kind: drip} adds one.");
    Args args(json, session);
    const bool finds = args.Bool("auto", false);
    if (!args.Ok())
        return args.Failed();
    const json::Value* given = json.find("sites");
    const bool sets = given != nullptr && !given->isNull();
    if (sets && finds)
        return CommandResult::Fail("Say sites, or auto: true; not both.");
    CommandResult out;
    if (sets || finds) {
        const char* shape = "sites is a list of {place: {mesh, face, weights}, thickness?}, one a strand; auto: true "
                            "puts the Drip back to finding its own.";
        std::vector<SoftSite> sites;
        if (sets) {
            if (!given->isArray() || given->size() == 0)
                return CommandResult::Fail(shape);
            for (usize i = 0; i < given->size(); ++i) {
                const json::Value& row = given->at(i);
                const json::Value* place = row.isObject() ? row.find("place") : nullptr;
                if (place == nullptr || place->isNull())
                    return CommandResult::Fail(shape);
                SoftSite site;
                json::Value where;
                if (!PlaceArg(session, id, *place, where, error) || !JsonPatch(site.place, where, error))
                    return CommandResult::Fail(error);
                site.place.radius = 0.0f;
                if (const json::Value* own = row.find("thickness"); own != nullptr && own->isNumber())
                    site.thickness = std::clamp(own->asF32(), 0.0f, 0.5f);
                sites.push_back(site);
            }
        }
        const wem::SoftDrip& was = *SoftDripOf(*ModelOf(session).physics.softBody(id))->drip;
        if (finds && !was.sitesByHand)
            return CommandResult::Fail("Nothing changed: the Drip finds its own sites already.");
        session.Settle();
        SoftDripReport report;
        SceneImageEdit step =
            SetSoftSites(session.Document(), session.ModelIndex(), session.Profile(), id, sites, &report);
        if (step.empty())
            return CommandResult::Fail("Nothing changed: the strands hang from those sites already.");
        session.Commit(std::move(step));
        out.data = SitesJson(session, id);
        if (ModelOf(session).physics.softBody(id) == nullptr) {
            out.data.set("body_removed", json::Value::boolean(true));
            out.text = "The strands went and none could be built: the body's own mesh was deleted, so it held no "
                       "mesh but theirs and went with them.";
            return out;
        }
        out.data.set("bones", Num(report.bones));
        out.data.set("clips_unbaked", Num(report.unbaked));
        out.text = finds ? "The Drip finds its own sites again: " + std::to_string(report.strands) + " strands on " +
                               std::to_string(report.bones) + " bones."
                         : "Placed " + std::to_string(sites.size()) + " sites by hand: " +
                               std::to_string(report.strands) + " strands on " + std::to_string(report.bones) +
                               " bones." +
                               (report.strands < sites.size() ? " A site whose face is not the body's hangs no strand."
                                                              : "");
        if (report.unbaked > 0)
            out.text += " " + std::to_string(report.unbaked) + " baked clips went back to their source.";
        return out;
    }
    out.data = SitesJson(session, id);
    const bool byHand = SoftDripOf(*ModelOf(session).physics.softBody(id))->drip->sitesByHand;
    out.text = std::string(byHand ? "The Drip's sites are placed by hand."
                                  : "The Drip finds its own sites: these are where its strands were built.") +
               " Pass them back, changed, as sites to place them by hand.";
    return out;
}

CommandResult SoftSpanCommand(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const u32 id = BodyArg(session, json, error);
    if (id == 0)
        return CommandResult::Fail(error);
    const wem::SoftBody& body = *ModelOf(session).physics.softBody(id);
    const u32 effect = EffectArg(body, json, error);
    if (effect == 0)
        return CommandResult::Fail(error);
    Args args(json, session);
    const wem::Document& document = session.Document();
    std::vector<u32> clips;
    if (args.Bool("every", false))
        clips = SoftClips(document, session.ModelIndex());
    else if (args.Has("clips"))
        clips = args.Handles(HandleKind::Clip, "clips");
    else if (args.Has("clip"))
        clips.push_back(args.Handle(HandleKind::Clip, "clip"));
    const bool clear = args.Bool("clear", false);
    const bool add = args.Bool("add", false);
    const bool hasTo = args.Has("to");
    const f32 from = args.Number("from", 0.0f);
    const f32 to = args.Number("to", 0.0f);
    const f32 easeIn = args.Number("ease_in", 0.0f);
    const f32 easeOut = args.Number("ease_out", 0.0f);
    if (!args.Ok())
        return args.Failed();
    if (clips.empty())
        return CommandResult::Fail("Say where: clip or clips (handles), or every: true for every animation.");
    for (const u32 clip : clips)
        if (clip < document.clips.size() && wem::IsGlobalLoop(document.clips[clip]))
            return CommandResult::Fail("A global loop plays under every animation and holds no span: name an animation.");
    if (!clear && hasTo && !(to > from))
        return CommandResult::Fail("to is after from, in seconds from the clip's start.");
    session.Settle();
    u32 written = 0, past = 0;
    for (const u32 clip : clips) {
        if (clip >= document.clips.size())
            continue;
        // A span that starts past a clip's end is none there: the clip keeps
        // what it has, and is not counted as placed.
        if (!clear && !(from < document.clips[clip].duration)) {
            ++past;
            continue;
        }
        std::vector<wem::SoftSpan> spans;
        if (!clear) {
            if (add)
                spans = wem::SoftSpansOf(document, session.ModelIndex(), clip, id, effect);
            // The whole clip when no end is given.
            spans.push_back(wem::SoftSpan{from, hasTo ? to : document.clips[clip].duration, easeIn, easeOut});
        }
        written += session.Commit(SetSoftSpansIn(session.Document(), session.ModelIndex(), {clip}, id, effect, spans))
                       ? 1
                       : 0;
    }
    if (written == 0)
        return CommandResult::Fail(past != 0 ? "from is at or past the end of every clip named: nothing was placed."
                                             : "Nothing changed: the clips already hold those spans.");
    CommandResult out;
    json::Value spans = json::Value::array();
    for (const u32 clip : clips) {
        if (clip >= document.clips.size())
            continue;
        for (const wem::SoftSpan& span : wem::SoftSpansOf(document, session.ModelIndex(), clip, id, effect)) {
            json::Value one = json::Value::object();
            one.set("clip", Str(session.Handles().HandleOf(HandleKind::Clip, clip)));
            one.set("from", Approx(span.start));
            one.set("to", Approx(span.end));
            one.set("ease_in", Approx(span.easeIn));
            one.set("ease_out", Approx(span.easeOut));
            spans.push(std::move(one));
        }
    }
    out.data.set("spans", std::move(spans));
    out.data.set("clips_changed", Num(written));
    out.text = std::string(clear ? "Cleared " : "Placed ") + body.effect(effect)->name + " in " +
               std::to_string(written) + " clip(s). A clip that holds a span is set up for the bake.";
    return out;
}

/// The clips a bake command names: `clips`, or with `all` every animation
/// @p pick says yes to, else those @p fallback gives.
template <class Pick, class Fallback>
std::vector<u32> BakeClipsArg(EditSession& session, Args& args, Pick pick, Fallback fallback) {
    if (args.Has("clips"))
        return args.Handles(HandleKind::Clip, "clips");
    if (!args.Bool("all", false))
        return fallback();
    std::vector<u32> clips;
    for (const u32 clip : SoftClips(session.Document(), session.ModelIndex()))
        if (pick(clip))
            clips.push_back(clip);
    return clips;
}

json::Value ClipHandles(const EditSession& session, const std::vector<u32>& clips) {
    json::Value out = json::Value::array();
    for (const u32 clip : clips)
        out.push(Str(session.Handles().HandleOf(HandleKind::Clip, clip)));
    return out;
}

CommandResult SoftBake(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<SoftBakeJob> job = PrepareSoftBake(context, json, error);
    if (!job)
        return CommandResult::Fail(error);
    session.Settle();
    BakeWorker worker;
    worker.Start(session.Document(), session.ModelIndex(), job->clips, session.Serial(), nullptr);
    while (!worker.Done())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return FinishSoftBake(session, *job, worker);
}

CommandResult SoftUnbake(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    const u32 model = session.ModelIndex();
    const wem::Document& document = session.Document();
    Args args(json, session);
    const bool dry = args.Bool("dry_run", false);
    // With no clip named: every one whose bake carried a soft body.
    const auto carried = [&](u32 clip) {
        const wem::Clip& target = document.clips[clip];
        return target.physics.has_value() && target.physics->baked.has_value() && !target.physics->baked->softIds.empty();
    };
    const auto every = [&] {
        std::vector<u32> clips;
        for (const u32 clip : SoftClips(document, model))
            if (carried(clip))
                clips.push_back(clip);
        return clips;
    };
    std::vector<u32> clips = BakeClipsArg(session, args, carried, every);
    if (!args.Ok())
        return args.Failed();
    std::erase_if(clips, [&](u32 clip) {
        return clip >= document.clips.size() || !document.clips[clip].physics || !document.clips[clip].physics->baked;
    });
    if (clips.empty())
        return CommandResult::Fail(args.Has("clips") ? "No clip named is baked."
                                                     : "No clip is baked with a soft body: there is nothing to unbake.");
    CommandResult out;
    out.data.set("clips", ClipHandles(session, clips));
    out.data.set("dry_run", json::Value::boolean(dry));
    if (dry) {
        out.text = "Would unbake " + std::to_string(clips.size()) + " clip(s). Nothing was written.";
        return out;
    }
    session.Settle();
    u32 undone = 0;
    for (const u32 clip : clips)
        undone += session.Commit(UnbakeEdit(session.Document(), model, clip)) ? 1 : 0;
    if (undone == 0)
        return CommandResult::Fail("Nothing changed.");
    out.text = "Unbaked " + std::to_string(undone) + " clip(s): each one's keys are as they were before its bake.";
    return out;
}

} // namespace

std::optional<SoftBakeJob> PrepareSoftBake(CommandContext& context, const json::Value& json, std::string& error) {
    EditSession& session = context.session;
    const u32 model = session.ModelIndex();
    if (ModelOf(session).physics.soft.empty()) {
        error = "The model has no soft body: soft_make makes one.";
        return std::nullopt;
    }
    Args args(json, session);
    SoftBakeJob job;
    job.dry = args.Bool("dry_run", false);
    job.clips = BakeClipsArg(
        session, args, [&](u32 clip) { return SoftActsIn(session.Document(), model, clip); },
        [&] { return SoftClipsToBake(session.Document(), model); });
    if (!args.Ok()) {
        error = args.Error();
        return std::nullopt;
    }
    if (job.clips.empty()) {
        error = "No animation needs the bake: every one a soft body acts in is baked and in date. Name clips, or "
                "all: true, to bake them again.";
        return std::nullopt;
    }
    return job;
}

CommandResult FinishSoftBake(EditSession& session, const SoftBakeJob& prepared, BakeWorker& worker) {
    const u32 model = session.ModelIndex();
    const bool dry = prepared.dry;
    const std::vector<u32>& clips = prepared.clips;
    // A dry run's keys go into a copy, so its numbers are the bake's own.
    wem::Document scratch;
    if (dry)
        scratch = session.Document();
    BakeWorker::Outcome done = worker.Poll(dry ? scratch : session.Document());
    if (!done.done)
        return CommandResult::Fail("Stopped before the bake finished; nothing was written.");
    if (done.refused)
        return CommandResult::Fail(std::string(i18n::English(done.refused)) + (done.error.empty() ? "" : " " + done.error));
    // A bake of a clip already baked as it stands writes the same keys: no step.
    const bool wrote = !dry && session.Commit(std::move(done.edit));
    CommandResult out;
    const wem::Model& owner = ModelOf(session);
    json::Value bodies = json::Value::array();
    u32 keys = 0;
    for (const wem::SoftBody& body : owner.physics.soft) {
        json::Value one = json::Value::object();
        one.set("body", Num(body.id));
        one.set("name", Str(body.name));
        u32 lumps = 0, bodyKeys = 0;
        f32 within = 0.0f, follows = 0.0f, worst = 0.0f;
        for (const wem::BakeReport& report : done.reports)
            for (const wem::BakeReport::SoftLine& line : report.soft)
                if (line.body == body.id) {
                    lumps = std::max(lumps, line.lumps);
                    bodyKeys += line.keys;
                    within = std::max(within, line.within);
                    follows = std::max(follows, line.follows);
                    worst = std::max(worst, line.worst);
                }
        keys += bodyKeys;
        u32 kinds[3] = {0, 0, 0};
        for (const wem::SoftLump& lump : body.lumps)
            ++kinds[std::min<usize>(static_cast<usize>(lump.kind), 2)];
        one.set("lumps_keyed", Num(lumps));
        one.set("keys", Num(bodyKeys));
        one.set("within", Approx(within));
        // The mean miss over the largest move, and the one point that misses by the most.
        one.set("follows_within", Approx(follows));
        one.set("worst_point", Approx(worst));
        one.set("bones_as_they_are", Num(kinds[0]));
        one.set("copies", Num(kinds[1]));
        one.set("surface", Num(kinds[2]));
        // The bones whose own keys a bake rewrites; Unbake gives them back.
        json::Value inPlace = json::Value::array();
        for (const u32 bone : SoftBonesKeyedInPlace(session.Document(), model, body.id))
            inPlace.push(Str(session.Handles().HandleOf(HandleKind::Node, bone)));
        one.set("keyed_in_place", std::move(inPlace));
        const SoftReadout read = ReadSoftBody(session.Document(), model, session.Profile(), body.id);
        json::Value byBones = json::Value::array();
        for (const f32 share : read.count.byBones)
            byBones.push(Approx(share));
        one.set("area_by_bones", std::move(byBones));
        bodies.push(std::move(one));
    }
    // What each Jiggle did, a clip: nothing else says a swing no eye would
    // find. The reports are in the order the clips were baked in.
    json::Value swings = json::Value::array();
    const std::vector<u32> order = wem::BakeOrder(session.Document(), clips);
    std::string quiet;
    for (usize c = 0; c < order.size() && c < done.reports.size(); ++c)
        for (const wem::BakeReport::SoftLine& line : done.reports[c].soft) {
            const wem::SoftBody* body = owner.physics.softBody(line.body);
            const wem::SoftEffect* jiggle = body != nullptr ? SoftJiggleOf(*body) : nullptr;
            if (jiggle == nullptr || !jiggle->enabled)
                continue;
            const f32 reach = SoftSwingReach(*jiggle, line.push);
            json::Value row = json::Value::object();
            row.set("clip", Str(session.Handles().HandleOf(HandleKind::Clip, order[c])));
            row.set("body", Num(line.body));
            row.set("reach", Approx(reach));
            row.set("push_over_limit", Approx(line.push));
            row.set("at_end", Approx(line.atEnd));
            swings.push(std::move(row));
            if (reach < kSoftSwingSeen)
                quiet += (quiet.empty() ? "" : ", ") + session.Document().clips[order[c]].name;
        }
    out.data.set("clips", ClipHandles(session, clips));
    out.data.set("bodies", std::move(bodies));
    out.data.set("jiggle", std::move(swings));
    out.data.set("dry_run", json::Value::boolean(dry));
    out.data.set("changed", json::Value::boolean(wrote));
    out.text = std::string(dry ? "A bake would write " : "Baked ") + std::to_string(keys) + " key(s) of the soft bodies in " +
               std::to_string(clips.size()) + " clip(s)" +
               (dry ? ". Nothing was written." : wrote ? ", as one undo step." : ": the keys it already held, so nothing changed.");
    if (!quiet.empty())
        out.text += " The Jiggle moves the body under a hundredth of its size in " + quiet +
                    ": little there throws it (jiggle[].reach). A kick, a lower looseness or a larger amount shows it.";
    return out;
}

void RegisterSoftCommands(CommandRegistry& r) {
    r.Add("soft_query",
          "List the model's soft bodies: their points, how crowded their skin is, their lumps by kind, their effects "
          "and, in spans, where each effect acts.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {.readOnly = true, .idempotent = true},
          SoftQuery);
    r.Add("soft_make",
          "Make points of the model a soft body (the Workshop's Soft Body): a lump for every bone they ride (the bone "
          "itself where it is an end of the skeleton and theirs alone, else a copy that hangs from it), and detail "
          "more spread over the surface of the largest bones. Softness rises from 0 on the region's border over "
          "blend of its size. With nothing baked the model plays exactly as before. Say the points by bones, "
          "materials, meshes, a saved selection, or model.",
          R"({"type":"object","properties":{"name":{"type":"string"},
            "bones":{"description":"Node handles: the points that take at least half their weight from them."},
            "materials":{"description":"Material handles: the faces that draw with them."},
            "meshes":{"description":"Mesh handles: every point of them."},
            "selection":{"type":"string","description":"A saved selection's name."},
            "model":{"type":"boolean","description":"Every point of the model."},
            "blend":{"type":"number","minimum":0,"maximum":0.5,"default":0.15},
            "detail":{"type":"integer","minimum":0,"maximum":96,"default":0},
            "copy_all":{"type":"boolean","description":"Copy every bone, so no key of the animation ever changes. Default: on for StarCraft II and Heroes, whose export plays a clip's physics from its source, off elsewhere."},
            "chains_as_they_are":{"type":"boolean","default":false,"description":"Use bones with bones below them as they are: they only turn."},
            "inside_materials":{"description":"Material handles the body keeps clear of: a skeleton inside a slime."},
            "inside_meshes":{"description":"Mesh handles the body keeps clear of."},
            "riders_materials":{"description":"Material handles that ride the body rigidly: a bracelet, a saddle. Each moves and turns with the body as one piece and never stretches. A part the points do not hold joins the body."},
            "riders_meshes":{"description":"Mesh handles that ride the body rigidly."}},
            "additionalProperties":false})",
          {}, SoftMake);
    r.Add("soft_remake",
          "Make a soft body's lumps and lanes again, with a new blend, detail, copies or name. Painted softness is "
          "kept; the lumps are numbered again.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "name":{"type":"string"},"blend":{"type":"number","minimum":0,"maximum":0.5},
            "detail":{"type":"integer","minimum":0,"maximum":96},"copy_all":{"type":"boolean"},
            "chains_as_they_are":{"type":"boolean"},"inside_materials":{},"inside_meshes":{},
            "riders_materials":{"description":"Given, the parts that ride rigidly are these and no other: one not named is let go, and an empty list lets every one go."},
            "riders_meshes":{}},
            "additionalProperties":false})",
          {}, SoftRemake);
    r.Add("soft_set", "Rename a soft body: the name is also the prefix of the bones a file makes for it.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name."},"name":{"type":"string"}},
            "required":["name"],"additionalProperties":false})",
          {}, SoftSet);
    r.Add("soft_remove",
          "Remove a soft body: its lumps, lanes and spans go, and the model's skin is its own again. What "
          "soft_fold_weights changed in the skin stays.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."}},
            "additionalProperties":false})",
          {.destructive = true}, SoftRemove);
    r.Add("soft_split",
          "Split a soft body's region into sections of its own: in each section that draws its points beside faces "
          "that have none, the faces with a point of the body move to a new section with the same material and "
          "channels. A geoset then names the region's bones and lumps, and the one it left only its own bones: the "
          "fix for a geoset over 256. It costs a geoset a section split, and removing the body leaves them split.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."}},
            "additionalProperties":false})",
          {}, SoftSplit);
    r.Add("soft_region",
          "Change the points a soft body holds, keeping its name, settings, effects and where they act: add points "
          "to it (a mesh that lies under the one it was made of), remove some, or set them. Its lumps and lanes are "
          "made again. Say the points by bones, materials, meshes, a saved selection, or model.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "mode":{"type":"string","enum":["add","remove","set"],"default":"add",
                    "description":"add: the points join the body. remove: they leave it. set: the body holds these and no other."},
            "bones":{},"materials":{},"meshes":{},"selection":{"type":"string"},"model":{"type":"boolean"}},
            "additionalProperties":false})",
          {}, SoftRegion);
    r.Add("soft_fold_weights",
          "Fold a soft body's points' small weights away, which frees weight slots for surface lumps. It changes the "
          "model's skin. dry_run answers with the points that change and the farthest any moves in any clip, "
          "without writing.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "under":{"type":"number","minimum":0.001,"maximum":0.499,"default":0.1},
            "dry_run":{"type":"boolean","default":false}},"additionalProperties":false})",
          {}, SoftFoldWeightsCommand);
    r.Add("soft_paint",
          "Set the softness of a soft body's points, 0 (their own skin) to 1 (the lumps'): all of them, or those of "
          "bones, materials, meshes or a saved selection. The lanes are solved again. A bone with a point painted "
          "down is copied, and one painted up again is used as it is: a clip baked with the body then goes back "
          "to its source.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "value":{"type":"number","minimum":0,"maximum":1,"default":1},
            "mode":{"type":"string","enum":["set","add","subtract","smooth"],"default":"set"},
            "strength":{"type":"number","minimum":0,"maximum":1,"default":1},
            "bones":{},"materials":{},"meshes":{},"selection":{"type":"string"}},"additionalProperties":false})",
          {}, SoftPaint);
    r.Add("soft_effect_add",
          "Add an effect to a soft body: inflate (a swell, by a share of the volume), bulge (a bump or a dent at a "
          "place), jiggle (the body swings after its own motion and settles; one a body, on in every clip), "
          "squash_stretch (longer at speed, shorter on a stop, the volume kept), wobble (a slow jelly, sway or "
          "roll), blobify (the body rounded onto a blob of balls at its lumps), drip (strands that grow from where "
          "the surface would shed a liquid; one a body, and it adds three bones a strand and one mesh to the model, "
          "four with pinchEvery set, which lets each strand's tip go as a droplet), "
          "melt (down into a puddle of its own volume over its span, which it reads as a progress) or ripple (a "
          "swell that travels from a place). It acts in the clips soft_span places it in. fields sets its record's "
          "fields by name, as soft_query reads them.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "kind":{"type":"string","enum":["inflate","bulge","jiggle","squash_stretch","wobble","blobify","drip","melt","ripple"]},
            "fields":{"type":"object","description":"The effect's fields by name: amount, everywhere, name, seed, place, and its kind's own settings object. place is {point: [x, y, z], radius?}, the face of the body nearest a point of the model, or {mesh, face, weights, radius?}. A setting that is a choice takes its name (pattern: roll), a bone its handle."}},
            "required":["kind"],"additionalProperties":false})",
          {}, SoftEffectAdd);
    r.Add("soft_effect_set",
          "Change an effect of a soft body: fields sets its record's fields by name; before moves it in the list, "
          "which is the order the shape effects run in. A Drip's strands are built again when a field that shapes "
          "them changes (sites, overhang, spacing, thickness, material, name, or pinchEvery to or from 0).",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "effect":{"description":"An effect's id or name; the only one when absent."},
            "fields":{"type":"object"},
            "before":{"type":"integer","minimum":0,"description":"Its new place in the body's list of effects, counted from 0: it moves to stand before the effect now there. Past the end is last."}},"additionalProperties":false})",
          {}, SoftEffectSet);
    r.Add("soft_drip_remake",
          "Build a soft body's Drip's strands again, for its settings and the body as they stand: after the body was "
          "remade, repainted or reshaped under them. Their bones and their mesh are made again; a clip baked with "
          "the body goes back to its source.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."}},
            "additionalProperties":false})",
          {}, SoftDripRemake);
    r.Add("soft_sites",
          "Where a soft body's Drip's strands hang. With no sites and no auto it lists them: each a place on the "
          "body ({mesh, face, weights}, as an effect's place) and its own thickness, a share of the body's size "
          "(0 is the Drip's). sites places them by hand and builds the strands again, one a site; auto: true puts "
          "the Drip back to finding where a liquid would run.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "sites":{"type":"array","items":{"type":"object"},"description":"Each {place: {point: [x, y, z]} | {mesh, face, weights}, thickness?}."},
            "auto":{"type":"boolean","default":false,"description":"Back to the sites the Drip finds."}},
            "additionalProperties":false})",
          {}, SoftSitesCommand);
    r.Add("soft_effect_remove",
          "Remove an effect of a soft body, with its spans in every clip. A Drip goes with its strands' bones and mesh.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "effect":{"description":"An effect's id or name; the only one when absent."}},"additionalProperties":false})",
          {.destructive = true}, SoftEffectRemove);
    r.Add("soft_span",
          "Place an effect in clips: where it acts, in seconds from the clip's start, with an ease in and out. One "
          "span replaces the effect's spans in each clip named, or joins them with add; clear takes them away. With "
          "no to, the span is the whole clip.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "effect":{"description":"An effect's id or name; the only one when absent."},
            "clip":{"description":"A clip handle."},"clips":{"description":"Clip handles."},
            "every":{"type":"boolean","description":"Every animation of the model."},
            "from":{"type":"number","minimum":0,"default":0},"to":{"type":"number","minimum":0},
            "ease_in":{"type":"number","minimum":0,"default":0},"ease_out":{"type":"number","minimum":0,"default":0},
            "add":{"type":"boolean","default":false},"clear":{"type":"boolean","default":false}},
            "additionalProperties":false})",
          {}, SoftSpanCommand);
    r.Add("soft_quick_start",
          "One call that sets a soft body's effects and where they act, as a starting point: jelly_belly (a Jiggle "
          "in every clip), slime (a Jiggle, a Wobble, and a Drip in the Stands), balloon (an Inflate over the first "
          "Spell or Birth, and a rubbery Jiggle), cartoon_bounce (Squash & stretch and a Jiggle in the Walks and "
          "Attacks), melt_away (a Melt held in Decay and a waxy Drip, over the first Death), heartbeat (a pulsing "
          "Inflate in the Stands), water_elemental "
          "(a watery Jiggle held to a creature's shape, a slow Wobble and rings that climb from the base in the "
          "Stands, a Melt over Death and backward over Birth) or slime_on_skeleton (the body remade with a copy of every bone and 16 lumps on its surface, then "
          "slime). Clips are found by what they are called.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "start":{"type":"string","enum":["jelly_belly","slime","balloon","cartoon_bounce","melt_away","heartbeat","water_elemental","slime_on_skeleton"]}},
            "required":["start"],"additionalProperties":false})",
          {}, SoftQuickStartCommand);
    r.Add("soft_to_bones",
          "Make every soft body's lumps real bones, one way: the copies and the surface lumps join the model's "
          "nodes, the lanes become skin weights, and the baked clips' tracks become node keys. A clip that needs "
          "the bake is baked first, so what the effects do stays. The bodies, their effects and their spans go.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {.destructive = true},
          SoftToBonesCommand);
    r.Add("soft_link",
          "Link a soft body's bones that have no parent, each to the bone it shares the most skin with: a Link stage "
          "each, added with its source off, so nothing plays differently until an animation turns one on. A flat rig's "
          "loose bones follow the trunk only where they are keyed to; linked, they follow it in a clip that keys the "
          "trunk alone. dry_run lists the pairs without writing.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "dry_run":{"type":"boolean","default":false,"description":"Each bone and the bone it would be linked to, without writing."}},
            "additionalProperties":false})",
          {}, SoftLinkCommand);
    r.Add("soft_kick",
          "A kick of a soft body's Jiggle: an instant change of speed round a place on the body, in g, which throws "
          "the body's swing. add: true makes one; kick: its id changes it; remove: true takes it away with its "
          "marks. place is {mesh, face, weights} as an effect's is, or {point}; a new one given none lands on the "
          "body's front. A body swings as a whole by the share of it a kick reaches: under about 5 g one is hard to "
          "see. "
          "direction is [x, y, z] in the model's space; [0, 0, 0], or none, is into the body where it lands. at, "
          "with clip, replaces when it lands in that animation: seconds from its start.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "add":{"type":"boolean","default":false},"kick":{"type":"integer","description":"A kick's id."},
            "remove":{"type":"boolean","default":false},
            "place":{"type":"object","description":"{point: [x, y, z]}, the face of the body nearest a point of the model, or {mesh, face, weights}: a face and weights on its first triangle."},
            "direction":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "strength":{"type":"number","minimum":0,"maximum":50,"default":10,"description":"In g. Under about 5 a kick is hard to see."},
            "clip":{"description":"A clip handle: where at lands."},
            "at":{"description":"Seconds from the clip's start: a number or a list. [] clears its marks there."}},
            "additionalProperties":false})",
          {}, SoftKickCommand);
    r.Add("soft_colliders",
          "What a soft body meets: the model's cloth colliders (a capsule or sphere on a bone, a plane) it lists. "
          "Its Jiggle is kept out of them, and a Bulge that comes from contact is pressed in by them. With no "
          "colliders and no all it lists them and writes nothing. A body is made meeting every one the model has.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "colliders":{"type":"array","items":{"type":"integer"},"description":"Collider ids; [] is none."},
            "all":{"type":"boolean","default":false,"description":"Every collider the model has."}},
            "additionalProperties":false})",
          {}, SoftCollidersCommand);
    r.Add("soft_swings",
          "Which of the bones a soft body uses as they are swing with its Jiggle, and which stay with the animation. "
          "By default the trunk, the limbs and the hands stay. A copy and a surface lump always swing.",
          R"({"type":"object","properties":{"body":{"description":"A soft body's id or name; the only one when absent."},
            "bones":{"description":"Node handles: bones the body uses as they are."},
            "on":{"type":"boolean","description":"Whether they swing. Default true."},
            "reset":{"type":"boolean","description":"The default for every bone, by the rig's roles."}},
            "additionalProperties":false})",
          {}, SoftSwingsCommand);
    r.Add("soft_bake",
          "Bake the soft bodies into clips' keys: each lump's motion on its own tracks, and a bone used as it is "
          "keyed in place, scale included. With no clip named, the clips that need it: those an effect acts in that "
          "are not baked or are out of date. It is the clip's one bake, so its bodies and cloths bake with it. A job: "
          "only the soft_body tool's bake op runs it. dry_run answers with what it would write, without writing.",
          R"({"type":"object","properties":{"clips":{"description":"Clip handles."},
            "all":{"type":"boolean","default":false,"description":"Every animation a soft body acts in."},
            "dry_run":{"type":"boolean","default":false}},"additionalProperties":false})",
          {.job = true}, SoftBake);
    r.Add("soft_unbake",
          "Put baked clips' keys back as they were before their bake. With no clip named, every clip whose bake "
          "carried a soft body.",
          R"({"type":"object","properties":{"clips":{"description":"Clip handles."},
            "all":{"type":"boolean","default":false,"description":"Every clip whose bake carried a soft body."},
            "dry_run":{"type":"boolean","default":false}},"additionalProperties":false})",
          {}, SoftUnbake);
}

} // namespace whiteout::flakes::edit::commands
