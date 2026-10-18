// Any record read and written through its own `reflect()` (MCP_NEXT_PLAN.md
// Phase 3): `record_get` and `record_set`, one address grammar for nodes,
// materials, textures, physics records, clips and pose stages. Each kind writes
// through the edit its workspace commits, so a call is one undo step and what
// derives from the record (pivots, a material's words, a stage's channels)
// follows. Angles stored in radians read and write in degrees (§3.4).

#include "edit/commands/command_args.h"
#include "edit/commands/reflect_json.h"

#include "edit/anim_edits.h"
#include "edit/effect_edits.h"
#include "edit/effect_field_edit.h"
#include "edit/material_edits.h"
#include "edit/node_edits.h"
#include "edit/physics_edits.h"
#include "edit/physics_tune.h"
#include "edit/pose_stage_edits.h"

#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/physics/physics.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace whiteout::flakes::edit::commands {

namespace {

namespace native = ::whiteout::models::wem::native;

enum class RecordKind : u8 { Node, Material, Texture, Physics, Clip, Stage };

/// A record an address names, resolved.
struct Record {
    RecordKind kind = RecordKind::Node;
    /// The node, material slot, texture, clip or stage; a physics record's id.
    u32 index = wem::kInvalidIndex;
    /// A material: the profile whose block it is, and the block's material.
    wem::ProfileId profile = wem::ProfileId::Generic;
    u32 material = wem::kInvalidIndex;
    /// How the result names it: "node 'Bone_Head'".
    std::string label;
};

const native::MdxMaterial* BlockOf(const EditSession& session, const Record& record) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::ProfileMaterialSet* set = model.setFor(record.profile);
    return set && record.material < set->materials.size()
               ? std::get_if<native::MdxMaterial>(&set->materials[record.material].Native())
               : nullptr;
}

std::optional<Record> RecordOf(EditSession& session, const json::Value& address, std::string& error) {
    Args args(address, session);
    const std::string kind = args.String("kind");
    Record record;
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    if (kind == "node") {
        record.kind = RecordKind::Node;
        record.index = args.Handle(HandleKind::Node, "node");
        if (args.Ok())
            record.label = "node '" + session.Handles().HandleOf(HandleKind::Node, record.index) + "'";
    } else if (kind == "material") {
        record.kind = RecordKind::Material;
        record.index = args.Handle(HandleKind::Material, "material");
        record.profile = session.Profile();
        if (args.Has("profile"))
            record.profile = args.Enum("profile",
                                       {{"wc3_classic", wem::ProfileId::Wc3Classic},
                                        {"wc3_reforged", wem::ProfileId::Wc3Reforged},
                                        {"wc3_definitive", wem::ProfileId::Wc3Definitive}},
                                       record.profile);
        if (args.Ok()) {
            record.label = "material '" + session.Handles().HandleOf(HandleKind::Material, record.index) + "'";
            if (!IsMaterialProfile(record.profile))
                args.Fail("materials are read and written as a Warcraft III profile's block; pass profile "
                          "wc3_classic, wc3_reforged or wc3_definitive");
            const wem::ProfileMaterialSet* set = model.setFor(record.profile);
            if (args.Ok() && set && record.index < set->slotBindings.size() &&
                !set->slotBindings[record.index].byLook.empty())
                record.material = set->slotBindings[record.index].byLook[0];
            if (args.Ok() && !BlockOf(session, record))
                args.Fail(record.label + " has no block in " + std::string(wem::ToString(record.profile)) +
                          "; material_set add makes one");
        }
    } else if (kind == "texture") {
        record.kind = RecordKind::Texture;
        record.index = args.Handle(HandleKind::Texture, "texture");
        if (args.Ok())
            record.label = "texture '" + session.Handles().HandleOf(HandleKind::Texture, record.index) + "'";
    } else if (kind == "physics") {
        record.kind = RecordKind::Physics;
        record.index = static_cast<u32>(args.Number("id", 0.0f));
        record.label = "physics record " + std::to_string(record.index);
        if (args.Ok() && !model.physics.hasId(record.index))
            args.Fail("no physics record has id " + std::to_string(record.index) +
                      "; physics_query lists them, or scene_query");
    } else if (kind == "clip") {
        record.kind = RecordKind::Clip;
        record.index = args.Handle(HandleKind::Clip, "clip");
        if (args.Ok()) {
            record.label = "clip '" + session.Handles().HandleOf(HandleKind::Clip, record.index) + "'";
            if (document.clips[record.index].model != session.ModelIndex())
                args.Fail(record.label + " animates another model of the document");
        }
    } else if (kind == "stage") {
        record.kind = RecordKind::Stage;
        const json::Value* stage = args.Raw("stage");
        if (stage && stage->isNumber() && stage->asNumber() >= 0 && stage->asNumber() < model.poseStages.size())
            record.index = stage->asU32();
        else if (stage && stage->isString())
            for (u32 i = 0; i < model.poseStages.size(); ++i)
                if (model.poseStages[i].name == stage->asString()) {
                    record.index = i;
                    break;
                }
        if (record.index == wem::kInvalidIndex)
            args.Fail("stage names no pose stage: give its index or name (scene_query {\"kind\":\"stages\"} lists "
                      "them)");
        else
            record.label = "stage '" + model.poseStages[record.index].name + "'";
    } else {
        args.Fail("record.kind is one of node, material, texture, physics, clip, stage");
    }
    if (!args.Ok()) {
        error = args.Error();
        return std::nullopt;
    }
    return record;
}

/// The physics record @p id, as JSON with its type beside it.
json::Value ReadPhysics(const wem::PhysicsSet& physics, u32 id, std::vector<std::string>* degrees) {
    json::Value out;
    const char* type = "";
    for (const wem::PhysicsBody& r : physics.bodies)
        if (r.id == id)
            out = JsonRead(r, degrees), type = "body";
    for (const wem::PhysicsJoint& r : physics.joints)
        if (r.id == id)
            out = JsonRead(r, degrees), type = "joint";
    for (const wem::ClothCollider& r : physics.colliders)
        if (r.id == id)
            out = JsonRead(r, degrees), type = "collider";
    for (const wem::Cloth& r : physics.cloths)
        if (r.id == id)
            out = JsonRead(r, degrees), type = "cloth";
    for (const wem::PhysicsRig& r : physics.rigs)
        if (r.id == id)
            out = JsonRead(r, degrees), type = "rig";
    json::Value wrapped = json::Value::object();
    wrapped.set("type", Str(type));
    for (usize i = 0; i < out.size(); ++i)
        wrapped.set(out.memberAt(i).key, out.memberAt(i).value);
    return wrapped;
}

json::Value ReadRecord(const EditSession& session, const Record& record, std::vector<std::string>* degrees) {
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    switch (record.kind) {
    case RecordKind::Node:
        return JsonRead(model.nodes.nodes[record.index], degrees);
    case RecordKind::Material:
        return JsonRead(*BlockOf(session, record), degrees);
    case RecordKind::Texture:
        return JsonRead(document.textures[record.index], degrees);
    case RecordKind::Physics:
        return ReadPhysics(model.physics, record.index, degrees);
    case RecordKind::Clip: {
        const wem::Clip& clip = document.clips[record.index];
        json::Value out = JsonRead(clip, degrees);
        // Its two numbers live in the clip's bag: shown as fields of their own.
        out.set("moveSpeed", Num(wem::ClipMoveSpeed(clip)));
        out.set("rarity", Num(wem::ClipRarity(clip)));
        return out;
    }
    case RecordKind::Stage:
        return JsonRead(model.poseStages[record.index], degrees);
    }
    return {};
}

/// The value at @p path ("start.color[1]") inside @p root, or null.
const json::Value* AtPath(const json::Value& root, std::string_view path) {
    const json::Value* at = &root;
    usize i = 0;
    while (at && i < path.size()) {
        if (path[i] == '.') {
            ++i;
            continue;
        }
        if (path[i] == '[') {
            const usize close = path.find(']', i);
            if (close == std::string_view::npos || !at->isArray())
                return nullptr;
            const usize index = static_cast<usize>(std::strtoul(std::string(path.substr(i + 1, close - i - 1)).c_str(),
                                                                nullptr, 10));
            at = index < at->size() ? &at->at(index) : nullptr;
            i = close + 1;
            continue;
        }
        usize end = i;
        while (end < path.size() && path[end] != '.' && path[end] != '[')
            ++end;
        at = at->find(path.substr(i, end - i));
        i = end;
    }
    return at;
}

std::vector<std::string> Keys(const json::Value& object) {
    std::vector<std::string> out;
    for (usize i = 0; i < object.size(); ++i)
        out.push_back(object.memberAt(i).key);
    return out;
}

CommandResult RecordGet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<Record> record = RecordOf(session, json.find("record") ? *json.find("record") : json::Value{},
                                                  error);
    if (!record)
        return CommandResult::Fail("record: " + error + ".");
    std::vector<std::string> degrees;
    json::Value value = ReadRecord(session, *record, &degrees);
    CommandResult result;
    const json::Value* fields = json.find("fields");
    if (fields && fields->size()) {
        json::Value narrowed = json::Value::object();
        std::vector<std::string> kept;
        for (usize i = 0; i < fields->size(); ++i) {
            const std::string& path = fields->at(i).asString();
            const json::Value* at = AtPath(value, path);
            if (!at)
                return CommandResult::Fail("fields: " + record->label + " has nothing at '" + path +
                                           "'; its fields are " + reflect_json::Join(Keys(value)) + ".");
            narrowed.set(path, *at);
            for (const std::string& d : degrees)
                if (d.rfind(path, 0) == 0)
                    kept.push_back(d);
        }
        value = std::move(narrowed);
        degrees = std::move(kept);
    } else if (record->kind == RecordKind::Clip) {
        // The keys are the clip's bulk; key_set, pose_key and scene_query
        // {kind: tracks} are how they are read and written.
        usize tracks = 0;
        if (const json::Value* containers = value.find("containers"))
            for (usize c = 0; c < containers->size(); ++c)
                tracks += containers->at(c).arrayOf("subTracks").size();
        json::Value note = json::Value::object();
        note.set("sub_tracks", Num(static_cast<f64>(tracks)));
        note.set("omitted", Str("fields [\"containers\"] reads them"));
        value.set("containers", std::move(note));
    }
    json::Value list = json::Value::array();
    for (const std::string& d : degrees)
        list.push(Str(d));
    result.data.set("value", std::move(value));
    result.data.set("degrees", std::move(list));
    result.text = "Read " + record->label + "." +
                  (degrees.empty() ? std::string()
                                   : " Angles in degrees (stored in radians): " + reflect_json::Join(degrees) + ".");
    return result;
}

// ---- record_set -------------------------------------------------------------------

/// The fields a kind leaves to other commands, and which command.
struct Denied {
    const char* field;
    const char* why;
};

constexpr Denied kNodeDenied[] = {
    {"parent", "node_edit link moves a node under another"},
    {"kind", "a node's kind is fixed; node_edit add makes one of another kind"},
    {"payloadKind", "a node's kind is fixed; node_edit add makes one of another kind"},
    {"pivot", "the rest pose moves with node_edit set_local"},
    {"local", "the rest pose moves with node_edit set_local"},
    {"poses", "the rest pose moves with node_edit set_local"},
    {"poseMatrices", "the rest pose moves with node_edit set_local"},
    {"native", "the file's own words are the converters'"},
    {"skin", "skin_op and the Skin workspace set it"},
    {"rig", "node_edit rig_set labels the rig"},
    {"profiles", "which profiles hold a node is not set here"},
};
constexpr Denied kClipDenied[] = {
    {"model", "a clip belongs to its model"},
    {"containers", "keys are written with clip_edit key_set, pose_key and ik_reach"},
    {"trackSets", "track sets are the Animations workspace's"},
    {"native", "moveSpeed and rarity are fields of their own here"},
};

/// A denied field given a new value. The value it holds passes: a record read
/// whole, changed in one field and written back.
std::optional<CommandResult> Refused(const json::Value& fields, const json::Value& current,
                                     std::span<const Denied> denied, const char* what) {
    for (usize i = 0; i < fields.size(); ++i)
        for (const Denied& d : denied) {
            const json::Member& member = fields.memberAt(i);
            if (member.key != d.field)
                continue;
            const json::Value* now = current.find(member.key);
            if (now && json::Write(*now) == json::Write(member.value))
                continue;
            return CommandResult::Fail(std::string(what) + "." + d.field + " is not written by record_set: " + d.why +
                                       ".");
        }
    return std::nullopt;
}

/// @p fields without the members @p denied names: what is left to patch once
/// `Refused` passed them as unchanged.
json::Value Without(const json::Value& fields, std::span<const Denied> denied) {
    json::Value out = json::Value::object();
    for (usize i = 0; i < fields.size(); ++i) {
        const json::Member& member = fields.memberAt(i);
        if (std::none_of(denied.begin(), denied.end(), [&](const Denied& d) { return member.key == d.field; }))
            out.set(member.key, member.value);
    }
    return out;
}

constexpr Denied kIdDenied[] = {{"id", "a record keeps its id"}};

/// A StarCraft II ribbon's two words under their old names, for one release
/// (EDIT_MODE_SC2_EFFECTS_PLAN.md X0, L1): each alias names the field that
/// holds the same bytes, so `ribbonType` sets the cull method.
constexpr std::pair<const char*, const char*> kRibbonAliases[] = {{"ribbonType", "cullMethod"},
                                                                  {"emitterShape", "crossSection"}};

json::Value WithRibbonAliases(const json::Value& fields) {
    const json::Value* ribbon = fields.find("sc2Ribbon");
    if (!ribbon || !ribbon->isObject())
        return fields;
    json::Value renamed = json::Value::object();
    for (usize i = 0; i < ribbon->size(); ++i) {
        const json::Member& member = ribbon->memberAt(i);
        const char* key = member.key.c_str();
        for (const auto& [old, now] : kRibbonAliases)
            if (member.key == old && !ribbon->find(now))
                key = now;
        renamed.set(key, member.value);
    }
    json::Value out = fields;
    out.set("sc2Ribbon", std::move(renamed));
    return out;
}

bool Commits(EditSession& session, auto edit) {
    if (edit.empty())
        return false;
    session.Commit(std::move(edit));
    return true;
}

/// A link a patch wrote that points past the end of its table.
std::string LinkError(const wem::Document& document, const wem::Model& model, wem::Node& node) {
    std::string why;
    ForEachNodeLink(node.payload, [&](u32& link, wem::EmitterLink) {
        if (link != wem::kInvalidNode && link >= model.nodes.size())
            why = "a node link " + std::to_string(link) + " is past the model's " + std::to_string(model.nodes.size()) +
                  " nodes";
    });
    ForEachMaterialLink(node.payload, [&](u32& slot) {
        if (slot != wem::kInvalidIndex && slot >= model.materialSlots.size())
            why = "a material link " + std::to_string(slot) + " is past the model's " +
                  std::to_string(model.materialSlots.size()) + " materials";
    });
    ForEachTextureLink(node.payload, [&](u32& texture) {
        if (texture != wem::kInvalidIndex && texture >= document.textures.size())
            why = "a texture link " + std::to_string(texture) + " is past the document's " +
                  std::to_string(document.textures.size()) + " textures";
    });
    return why;
}

std::optional<CommandResult> SetNode(EditSession& session, u32 index, const json::Value& given) {
    wem::Document& document = session.Document();
    wem::Model& model = document.models[session.ModelIndex()];
    wem::NodeTree& tree = *session.Nodes();
    const wem::Node before = tree.nodes[index];
    if (std::optional<CommandResult> refused = Refused(given, JsonRead(before), kNodeDenied, "node"))
        return refused;
    const json::Value fields = Without(before.kind == wem::NodeKind::Sc2RibbonEmitter ? WithRibbonAliases(given) : given,
                                       kNodeDenied);
    wem::Node patched = before;
    std::string error;
    if (!JsonPatch(patched, fields, error))
        return CommandResult::Fail(error);
    // A collider that becomes another shape is reshaped as the form does, and
    // the patch's own numbers then land on the new shape.
    if (const auto* collision = std::get_if<wem::CollisionPayload>(&patched.payload)) {
        const wem::CollisionShapeKind kind = collision->shape.kind;
        if (kind != std::get<wem::CollisionPayload>(before.payload).shape.kind) {
            patched = before;
            SetCollisionKind(tree, index, std::get<wem::CollisionPayload>(patched.payload).shape, kind);
            if (!JsonPatch(patched, fields, error))
                return CommandResult::Fail(error);
        }
    }
    if (const std::string why = LinkError(document, model, patched); !why.empty())
        return CommandResult::Fail("node: " + why + ".");
    // An effect's gizmo numbers go through the edit `effect_set` makes: its
    // ranges, its refusal of a keyed field, and the entry the stage plays live.
    std::vector<std::pair<const EffectField*, f32>> effects;
    wem::Node rest = before;
    for (const EffectField& field : EffectFields()) {
        if (field.kind != before.kind)
            continue;
        f32* now = field.ref(patched);
        f32* was = field.ref(rest);
        if (std::memcmp(now, was, sizeof(f32)) == 0)
            continue;
        if (!(*now >= field.min && *now <= field.max))
            return CommandResult::Fail(std::string("node: ") + field.name + " takes " + std::to_string(field.min) +
                                       (field.max < 1e29f ? " to " + std::to_string(field.max) : " or more") + ".");
        effects.emplace_back(&field, *now);
        *now = *was;
    }
    for (const auto& [field, value] : effects) {
        EffectFieldEdit probe(session, index, *field, *field->ref(tree.nodes[index]));
        const bool keyed = probe.Keyed();
        probe.Cancel();
        if (keyed)
            return CommandResult::Fail(std::string("node: ") + field->name +
                                       " is keyed; effect_scale_track or effect_offset_track edits its whole track.");
    }
    NodeProps props;
    props.name = patched.name;
    props.flags = patched.flags;
    props.uniformScaleOnly = patched.uniformScaleOnly;
    props.payload = patched.payload;
    props.billboards = patched.sc2Billboards;
    props.shadowBox = patched.sc2ShadowBox;
    bool changed = Commits(session, SetNodeProps(tree, index, std::move(props)));
    for (const auto& [field, value] : effects) {
        EffectFieldEdit edit(session, index, *field, *field->ref(tree.nodes[index]));
        edit.Set(value);
        edit.Commit();
        changed = true;
    }
    if (!changed)
        return CommandResult{};
    return std::nullopt;
}

std::optional<CommandResult> SetPhysics(EditSession& session, u32 id, const json::Value& given) {
    json::Value current = json::Value::object();
    current.set("id", Num(id));
    if (std::optional<CommandResult> refused = Refused(given, current, kIdDenied, "physics"))
        return refused;
    const json::Value fields = Without(given, kIdDenied);
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::PhysicsSet& physics = document.models[model].physics;
    std::string error;
    PhysicsEdit edit;
    const auto patch = [&](auto record, auto set) -> bool {
        if (!JsonPatch(record, fields, error))
            return false;
        edit = set(document, model, record);
        return true;
    };
    bool ok = true;
    if (const wem::PhysicsBody* body = physics.body(id)) {
        wem::PhysicsBody record = *body;
        if (!JsonPatch(record, fields, error))
            return CommandResult::Fail(error);
        if (record.node >= document.models[model].nodes.size())
            return CommandResult::Fail("physics.node " + std::to_string(record.node) + " is not a node.");
        edit = SetBody(document, model, record);
    } else if (const wem::PhysicsJoint* joint = physics.joint(id)) {
        wem::PhysicsJoint record = *joint;
        if (!JsonPatch(record, fields, error))
            return CommandResult::Fail(error);
        if (!physics.body(record.bodyA) || !physics.body(record.bodyB))
            return CommandResult::Fail("physics.bodyA and bodyB must be body ids.");
        edit = SetJoint(document, model, record);
    } else if (const wem::ClothCollider* collider = physics.collider(id)) {
        ok = patch(*collider, SetCollider);
    } else if (const wem::Cloth* cloth = physics.cloth(id)) {
        ok = patch(*cloth, SetCloth);
    } else if (const wem::PhysicsRig* rig = physics.rig(id)) {
        ok = patch(*rig, [](wem::Document& d, u32 m, const wem::PhysicsRig& r) { return SetRig(d, m, r); });
    }
    if (!ok)
        return CommandResult::Fail(error);
    // An agent's edit is mirrored only when it asks (Phase 4's `symmetric`),
    // whatever the user left Symmetric at.
    if (const std::string why = OfferRefusal(session.Profile(), edit); !edit.empty() && !why.empty()) {
        WritePhysics(document, edit.before, model);
        return CommandResult::Fail(why);
    }
    PhysicsViewOptions& view = session.PhysicsView();
    const bool symmetric = view.symmetric;
    view.symmetric = false;
    const bool changed = Commits(session, std::move(edit));
    view.symmetric = symmetric;
    if (!changed)
        return CommandResult{};
    return std::nullopt;
}

std::optional<CommandResult> SetClip(EditSession& session, u32 index, const json::Value& given) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Clip before = document.clips[index];
    // record_get's note in place of the keys, handed back, is no change.
    json::Value current = JsonRead(before);
    if (const json::Value* note = given.find("containers"); note && note->find("omitted"))
        current.set("containers", *note);
    if (std::optional<CommandResult> refused = Refused(given, current, kClipDenied, "clip"))
        return refused;
    const json::Value fields = Without(given, kClipDenied);
    // moveSpeed and rarity are the bag's, through their setters.
    json::Value rest = json::Value::object();
    std::optional<f32> moveSpeed;
    std::optional<f32> rarity;
    for (usize i = 0; i < fields.size(); ++i) {
        const json::Member& member = fields.memberAt(i);
        if (member.key == "moveSpeed" || member.key == "rarity") {
            if (!member.value.isNumber() || !std::isfinite(member.value.asNumber()) || member.value.asNumber() < 0)
                return CommandResult::Fail("clip." + member.key + " takes a number, 0 or more.");
            (member.key == "moveSpeed" ? moveSpeed : rarity) = member.value.asF32();
        } else {
            rest.set(member.key, member.value);
        }
    }
    wem::Clip patched = before;
    std::string error;
    if (!JsonPatch(patched, rest, error))
        return CommandResult::Fail(error);
    for (const wem::ClipEvent& event : patched.events)
        if (event.node != wem::kInvalidNode && event.node >= document.models[model].nodes.size())
            return CommandResult::Fail("clip.events: node " + std::to_string(event.node) + " is not a node.");
    if (!(patched.duration > 0.0f))
        return CommandResult::Fail("clip.duration takes seconds above 0.");
    bool changed = false;
    // Everything but the four with side effects, as one capture.
    {
        wem::Clip plain = patched;
        plain.name = before.name;
        plain.duration = before.duration;
        plain.looping = before.looping;
        if (!wem::SameReflected(plain, before)) {
            const AnimCapture capture = CaptureClips(document, model, {index});
            document.clips[index] = std::move(plain);
            changed |= Commits(session, DiffClips(document, model, capture));
        }
    }
    if (patched.name != before.name)
        changed |= Commits(session, SetClipName(document, model, index, patched.name));
    if (patched.duration != before.duration)
        changed |= Commits(session, SetClipDuration(document, model, index, patched.duration, /*stretch=*/false));
    if (patched.looping != before.looping)
        changed |= Commits(session, SetClipLooping(document, model, index, patched.looping));
    if (moveSpeed && *moveSpeed != wem::ClipMoveSpeed(document.clips[index]))
        changed |= Commits(session, SetClipMoveSpeed(document, model, index, *moveSpeed));
    if (rarity && *rarity != wem::ClipRarity(document.clips[index]))
        changed |= Commits(session, SetClipRarity(document, model, index, *rarity));
    if (!changed)
        return CommandResult{};
    return std::nullopt;
}

std::optional<CommandResult> SetStageRecord(EditSession& session, u32 index, const json::Value& given) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    wem::PoseStage stage = document.models[model].poseStages[index];
    if (std::optional<CommandResult> refused = Refused(given, JsonRead(stage), kIdDenied, "stage"))
        return refused;
    const json::Value fields = Without(given, kIdDenied);
    std::string error;
    if (!JsonPatch(stage, fields, error))
        return CommandResult::Fail(error);
    const u32 nodes = document.models[model].nodes.size();
    const auto bad = [&](u32 node) { return node != wem::kInvalidNode && node >= nodes; };
    bool past = bad(stage.upNode);
    for (const u32 node : stage.driven)
        past |= bad(node);
    for (const u32 node : stage.targets)
        past |= bad(node);
    if (past)
        return CommandResult::Fail("stage: a node index is past the model's " + std::to_string(nodes) + " nodes.");
    if (!Commits(session, SetStage(document, model, index, stage)))
        return CommandResult{};
    return std::nullopt;
}

CommandResult RecordSet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    std::string error;
    const std::optional<Record> record = RecordOf(session, json.find("record") ? *json.find("record") : json::Value{},
                                                  error);
    if (!record)
        return CommandResult::Fail("record: " + error + ".");
    const json::Value* fields = json.find("fields");
    if (!fields || !fields->isObject() || fields->size() == 0)
        return CommandResult::Fail("fields is required: an object of the record's fields to write, as record_get "
                                   "shows them.");
    wem::Document& document = session.Document();
    // Set to a result when nothing was written, or the write was refused.
    std::optional<CommandResult> stopped;
    switch (record->kind) {
    case RecordKind::Node:
        stopped = SetNode(session, record->index, *fields);
        break;
    case RecordKind::Material: {
        native::MdxMaterial block = *BlockOf(session, *record);
        if (!JsonPatch(block, *fields, error))
            return CommandResult::Fail(error);
        std::string why;
        if (!Commits(session, SetMaterialBlock(document, session.ModelIndex(), record->profile, record->material,
                                               block, {}, &why)))
            stopped = why.empty() ? CommandResult{} : CommandResult::Fail("The block was refused: " + why + ".");
        break;
    }
    case RecordKind::Texture: {
        wem::TextureRef texture = document.textures[record->index];
        if (!JsonPatch(texture, *fields, error))
            return CommandResult::Fail(error);
        if (!Commits(session, SetTexture(document, record->index, texture)))
            stopped = CommandResult{};
        break;
    }
    case RecordKind::Physics:
        stopped = SetPhysics(session, record->index, *fields);
        break;
    case RecordKind::Clip:
        stopped = SetClip(session, record->index, *fields);
        break;
    case RecordKind::Stage:
        stopped = SetStageRecord(session, record->index, *fields);
        break;
    }
    if (stopped && !stopped->ok)
        return *stopped;
    // What the written fields read now.
    std::vector<std::string> degrees;
    const json::Value after = ReadRecord(session, *record, &degrees);
    json::Value value = json::Value::object();
    std::string names;
    for (usize i = 0; i < fields->size(); ++i) {
        const std::string& key = fields->memberAt(i).key;
        names += (names.empty() ? "" : ", ") + key;
        if (const json::Value* now = after.find(key))
            value.set(key, *now);
    }
    CommandResult result;
    result.data.set("value", std::move(value));
    json::Value list = json::Value::array();
    for (const std::string& d : degrees)
        list.push(Str(d));
    result.data.set("degrees", std::move(list));
    result.text = stopped ? "Nothing changed: " + record->label + " already holds those values."
                          : "Set " + names + " of " + record->label + ".";
    return result;
}

constexpr const char* kAddress =
    R"("record":{"type":"object","properties":{
        "kind":{"type":"string","enum":["node","material","texture","physics","clip","stage"]},
        "node":{"type":"string","description":"kind node: its handle."},
        "material":{"type":"string","description":"kind material: its handle."},
        "profile":{"type":"string","enum":["wc3_classic","wc3_reforged","wc3_definitive"],"description":"kind material: whose block; the edited profile when absent."},
        "texture":{"type":"string","description":"kind texture: its handle."},
        "id":{"type":"integer","minimum":1,"description":"kind physics: the record's id (a body, joint, collider, cloth or rig)."},
        "clip":{"type":"string","description":"kind clip: its handle."},
        "stage":{"description":"kind stage: its index or name."}},
        "required":["kind"],"additionalProperties":false})";

} // namespace

void RegisterRecordCommands(CommandRegistry& r) {
    r.Add("record_get",
          "Read any record whole, as its reflection names its fields: a node (and its emitter, light, camera or "
          "collider), a material's Warcraft III block, a texture, a physics body, joint, collider, cloth or rig, a "
          "clip, a pose stage. fields narrows to dotted paths (\"wc3Particle2.speed\", \"layers[0].alpha\"). "
          "Angles stored in radians read in degrees, listed in degrees.",
          std::string(R"({"type":"object","properties":{)") + kAddress + R"(,
            "fields":{"type":"array","items":{"type":"string"},"maxItems":64,"description":"Dotted paths to read; the whole record when absent."}},
            "required":["record"],"additionalProperties":false})",
          {true, false, true, false}, RecordGet);
    r.Add("record_set",
          "Write fields of any record record_get reads, as one undo step through the edit its workspace makes: only "
          "the fields named change, nested objects patch member by member, a list of records patches in place "
          "(null leaves an entry). Enums take their names; angles are degrees. Refused, with the command to use, "
          "for what another verb owns (a node's rest pose, parent or kind; a clip's keys; ids). A StarCraft II "
          "ribbon's old field names still write, for one release: ribbonType is cullMethod and emitterShape "
          "crossSection, the words they always held.",
          std::string(R"({"type":"object","properties":{)") + kAddress + R"(,
            "fields":{"type":"object","description":"The fields to write, shaped as record_get shows them."}},
            "required":["record","fields"],"additionalProperties":false})",
          {}, RecordSet);
}

} // namespace whiteout::flakes::edit::commands
