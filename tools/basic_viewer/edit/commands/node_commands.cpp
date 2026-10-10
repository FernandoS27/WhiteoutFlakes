// Nodes and the rig as commands (MCP_SERVER_PLAN.md M1.5): each over the edit
// function the Nodes workspace already calls, committed through the session so
// selections, hidden sets and handles follow.

#include "edit/commands/command_args.h"

#include "edit/effect_edits.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "edit/pose_stage_edits.h"
#include "edit/rig_edits.h"

#include <algorithm>

namespace whiteout::flakes::edit::commands {

namespace {

constexpr std::pair<std::string_view, CreateTool> kKinds[] = {
    {"bone", CreateTool::Bone},
    {"helper", CreateTool::Helper},
    {"attachment", CreateTool::Attachment},
    {"event", CreateTool::Event},
    {"light", CreateTool::OmniLight},
    {"camera", CreateTool::Camera},
    {"collision_box", CreateTool::Box},
    {"collision_sphere", CreateTool::Sphere},
    {"collision_cylinder", CreateTool::Cylinder},
    {"particle_emitter_2", CreateTool::Particle2},
    {"ribbon_emitter", CreateTool::Ribbon},
    {"popcorn_emitter", CreateTool::Corn},
    {"particle_emitter", CreateTool::Particle},
    {"facefx", CreateTool::FaceFx},
};

constexpr std::pair<std::string_view, wem::RigRole> kRoles[] = {
    {"none", wem::RigRole::None},   {"body", wem::RigRole::Body},     {"spine", wem::RigRole::Spine},
    {"neck", wem::RigRole::Neck},   {"head", wem::RigRole::Head},     {"clavicle", wem::RigRole::Clavicle},
    {"upper", wem::RigRole::Upper}, {"lower", wem::RigRole::Lower},   {"hock", wem::RigRole::Hock},
    {"end", wem::RigRole::End},     {"toe", wem::RigRole::Toe},       {"twist", wem::RigRole::Twist},
    {"pad", wem::RigRole::Pad},     {"prop", wem::RigRole::Prop},
};

template <class E, usize N>
const char* NameOf(const std::pair<std::string_view, E> (&table)[N], E value) {
    for (const auto& [name, v] : table)
        if (v == value)
            return name.data();
    return "?";
}

const char* SideName(wem::RigSide side) {
    return side == wem::RigSide::Left ? "left" : side == wem::RigSide::Right ? "right" : "centre";
}
const char* LimbName(wem::RigLimb limb) {
    return limb == wem::RigLimb::Arm ? "arm" : limb == wem::RigLimb::Leg ? "leg" : "other";
}

/// The node, its world position and its rig labels: what most node results say.
json::Value NodeSummary(const EditSession& session, u32 node) {
    const wem::NodeTree& tree = *session.Nodes();
    json::Value out = json::Value::object();
    out.set("handle", Str(session.Handles().HandleOf(HandleKind::Node, node)));
    out.set("world", Vec(tree.worldBind(node).translation));
    const wem::Node& n = tree.nodes[node];
    out.set("parent", n.parent == wem::kInvalidNode ? json::Value{}
                                                     : Str(session.Handles().HandleOf(HandleKind::Node, n.parent)));
    if (!n.rig.empty()) {
        json::Value rig = json::Value::object();
        rig.set("role", Str(NameOf(kRoles, n.rig.role)));
        rig.set("side", Str(SideName(n.rig.side)));
        rig.set("limb", Str(LimbName(n.rig.limb)));
        out.set("rig", std::move(rig));
    }
    return out;
}

/// The local that puts @p node at @p world under its parent as it stands.
wem::Transform LocalFor(const wem::NodeTree& tree, u32 node, const wem::Transform& world) {
    return wem::Compose(wem::Inverse(EffectiveParentBind(tree, node)), world);
}

bool NameTooLong(const std::string& name, Args& args) {
    if (name.size() <= kMaxNodeNameBytes)
        return false;
    args.Fail("name is " + std::to_string(name.size()) + " bytes; Warcraft III keeps at most " +
              std::to_string(kMaxNodeNameBytes));
    return true;
}

CommandResult NodeAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const CreateTool tool = args.Enum("kind", {kKinds[0], kKinds[1], kKinds[2], kKinds[3], kKinds[4], kKinds[5],
                                               kKinds[6], kKinds[7], kKinds[8], kKinds[9], kKinds[10], kKinds[11],
                                               kKinds[12]},
                                      CreateTool::Bone);
    const std::optional<u32> parent = args.OptionalHandle(HandleKind::Node, "parent");
    const std::optional<Vector3f> position = args.Vec3("position");
    const std::optional<Quaternion> rotation = args.Rotation("rotate");
    const std::string name = args.String("name");
    if (!args.Ok() || NameTooLong(name, args))
        return args.Failed();
    wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return CommandResult::Fail("The document holds no model to add a node to.");
    if (!ToolOffered(session.DrawnProfile(), tool))
        return CommandResult::Fail(std::string("A ") + NameOf(kKinds, tool) + " is not a node " +
                                   wem::ToString(session.DrawnProfile()) + " can hold.");
    NodeDraft draft = BeginDraft(tool, *tree, parent.value_or(wem::kInvalidNode), name);
    // An effect gets the sizes the Effects workspace's New gives it.
    SeedEffectMedians(draft);
    // Placed in document space: at the parent unless a position is given, and
    // turned only as asked. The draft's parent is what its local composes on.
    const wem::Transform parentWorld =
        draft.node.parent == wem::kInvalidNode ? wem::Transform{} : tree->worldBind(draft.node.parent);
    wem::Transform world;
    world.translation = position.value_or(parentWorld.translation);
    world.rotation = rotation.value_or(Quaternion{0, 0, 0, 1});
    draft.node.local = wem::Compose(wem::Inverse(parentWorld), world);
    NodeAddEdit add = AddNode(*tree, draft.node);
    if (add.empty())
        return CommandResult::Fail("The node could not be added under that parent.");
    const u32 index = add.node;
    session.Commit(std::move(add));
    CommandResult result;
    result.data = NodeSummary(session, index);
    result.text = "Added " + std::string(NameOf(kKinds, tool)) + " '" +
                  session.Handles().HandleOf(HandleKind::Node, index) + "'.";
    return result;
}

/// A camera by where it stands and what it looks at, which `node_add` cannot
/// say: it places a node by a position and a turn. What Create Camera From
/// View runs, with the view the host read for it.
CommandResult NodeCamera(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<Vector3f> eye = args.Vec3("eye");
    const std::optional<Vector3f> target = args.Vec3("target");
    const f32 fovDegrees = args.Number("fov_deg", 0.0f);
    const f32 nearClip = args.Number("near", 0.0f);
    const f32 farClip = args.Number("far", 0.0f);
    const std::string name = args.String("name");
    if (!args.Ok() || NameTooLong(name, args))
        return args.Failed();
    if (!eye || !target)
        return CommandResult::Fail("eye and target are both needed: where the camera stands and what it looks at.");
    if ((*target - *eye).length() < 1e-6f)
        return CommandResult::Fail("eye and target are the same point; a camera looks from one at the other.");
    if (fovDegrees < 0.0f || fovDegrees > 179.0f || nearClip < 0.0f || farClip < 0.0f ||
        (farClip > 0.0f && nearClip >= farClip))
        return CommandResult::Fail("fov_deg is 0 to 179 (0 keeps the default), and near is under far.");
    wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return CommandResult::Fail("The document holds no model to add a camera to.");
    if (!ToolOffered(session.DrawnProfile(), CreateTool::Camera))
        return CommandResult::Fail(std::string("A camera is not a node ") + wem::ToString(session.DrawnProfile()) +
                                   " can hold.");
    constexpr f32 kRadians = 3.14159265358979f / 180.0f;
    NodeAddEdit add = AddNode(*tree, CameraAt(*tree, name, *eye, *target, fovDegrees * kRadians, nearClip, farClip));
    if (add.empty())
        return CommandResult::Fail("The camera could not be added.");
    const u32 index = add.node;
    session.Commit(std::move(add));
    CommandResult result;
    result.data = NodeSummary(session, index);
    result.text = "Added camera '" + session.Handles().HandleOf(HandleKind::Node, index) + "'.";
    return result;
}

CommandResult NodeRename(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const std::string name = args.String("name");
    if (!args.Ok() || NameTooLong(name, args))
        return args.Failed();
    if (name.empty())
        return CommandResult::Fail("name is empty; a node needs one.");
    wem::NodeTree& tree = *session.Nodes();
    const std::string old = session.Handles().HandleOf(HandleKind::Node, node);
    NodeProps props = CaptureNodeProps(tree, node);
    const bool taken = props.name != name && NodeNameTaken(tree, name);
    props.name = name;
    NodePropsEdit edit = SetNodeProps(tree, node, std::move(props));
    if (edit.empty())
        return CommandResult::Fail("'" + old + "' is already called '" + name + "'.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.data = NodeSummary(session, node);
    result.text = "Renamed '" + old + "' to '" + session.Handles().HandleOf(HandleKind::Node, node) + "'.";
    if (taken)
        result.text += " Another node already has that name; Warcraft III attachments are found by name.";
    return result;
}

CommandResult NodeFlags(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    if (!args.Ok())
        return args.Failed();
    wem::NodeTree& tree = *session.Nodes();
    NodeProps props = CaptureNodeProps(tree, node);
    const auto set = [&](std::string_view key, wem::NodeFlags bit) {
        if (!args.Has(key))
            return;
        const u32 flags = static_cast<u32>(props.flags);
        props.flags = static_cast<wem::NodeFlags>(args.Bool(key, false) ? flags | static_cast<u32>(bit)
                                                                        : flags & ~static_cast<u32>(bit));
    };
    set("hidden", wem::NodeFlags::Hidden);
    set("billboard", wem::NodeFlags::Billboarded);
    set("billboard_lock_x", wem::NodeFlags::BillboardLockX);
    set("billboard_lock_y", wem::NodeFlags::BillboardLockY);
    set("billboard_lock_z", wem::NodeFlags::BillboardLockZ);
    set("dont_inherit_translation", wem::NodeFlags::DontInheritTranslation);
    set("dont_inherit_rotation", wem::NodeFlags::DontInheritRotation);
    set("dont_inherit_scale", wem::NodeFlags::DontInheritScale);
    NodePropsEdit edit = SetNodeProps(tree, node, std::move(props));
    CommandResult result;
    result.data = NodeSummary(session, node);
    result.data.set("flags", Num(static_cast<u32>(tree.nodes[node].flags)));
    if (edit.empty()) {
        result.text = "No flag changed.";
        return result;
    }
    session.Commit(std::move(edit));
    result.text = "Set the flags of '" + session.Handles().HandleOf(HandleKind::Node, node) + "'.";
    return result;
}

CommandResult NodeSetLocal(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 node = args.Handle(HandleKind::Node, "node");
    const std::optional<Vector3f> translate = args.Vec3("translate");
    const std::optional<Quaternion> rotate = args.Rotation("rotate");
    const std::optional<Vector3f> scale = args.Vec3("scale");
    const bool world = args.String("space", "local") == "world";
    if (!args.Ok())
        return args.Failed();
    if (!translate && !rotate && !scale)
        return CommandResult::Fail("Give translate, rotate or scale.");
    wem::NodeTree& tree = *session.Nodes();
    wem::Transform local = tree.nodes[node].local;
    if (world) {
        wem::Transform w = tree.worldBind(node);
        w.translation = translate.value_or(w.translation);
        w.rotation = rotate.value_or(w.rotation);
        w.scale = scale.value_or(w.scale);
        local = LocalFor(tree, node, w);
    } else {
        local.translation = translate.value_or(local.translation);
        local.rotation = rotate.value_or(local.rotation);
        local.scale = scale.value_or(local.scale);
    }
    NodeRestEdit edit = SetNodeLocal(tree, node, local);
    CommandResult result;
    if (!edit.empty())
        session.Commit(std::move(edit));
    result.data = NodeSummary(session, node);
    result.text = (edit.empty() ? "Already there: '" : "Moved '") + session.Handles().HandleOf(HandleKind::Node, node) +
                  "'; its world position is now given in data.world.";
    return result;
}

CommandResult NodeLink(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    const std::optional<u32> parent = args.OptionalHandle(HandleKind::Node, "parent");
    if (!args.Ok())
        return args.Failed();
    std::sort(nodes.begin(), nodes.end());
    const u32 to = parent.value_or(wem::kInvalidNode);
    if (!CanLinkTo(*session.Nodes(), nodes, to))
        return CommandResult::Fail("That link would make a node its own ancestor.");
    // Handles before the link: a link that reorders the tree renumbers them.
    json::Value linked = HandleList(session, HandleKind::Node, nodes);
    const std::string under = parent ? "'" + session.Handles().HandleOf(HandleKind::Node, *parent) + "'" : "the root";
    if (!session.LinkNodeSet(nodes, to))
        return CommandResult::Fail("Nothing to relink: every node already has that parent.");
    CommandResult result;
    result.text = "Linked " + std::to_string(nodes.size()) + " node(s) under " + under + ".";
    result.data.set("nodes", std::move(linked));
    return result;
}

CommandResult NodeRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    if (!args.Ok())
        return args.Failed();
    std::sort(nodes.begin(), nodes.end());
    json::Value removed = HandleList(session, HandleKind::Node, nodes);
    const u32 before = session.Nodes()->size();
    if (!session.RemoveNodeSet(nodes))
        return CommandResult::Fail("Nothing was removed: those nodes are the model's last root, or already gone. "
                                   "scene_query {kind: nodes} lists what is there.");
    CommandResult result;
    result.text = "Removed " + std::to_string(before - session.Nodes()->size()) +
                  " node(s); skin weights on a removed bone moved to its nearest surviving ancestor.";
    result.data.set("removed", std::move(removed));
    return result;
}

CommandResult NodeMirror(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    const MirrorAxis axis = args.Enum("axis", {{"x", MirrorAxis::X}, {"y", MirrorAxis::Y}, {"z", MirrorAxis::Z}},
                                      MirrorAxis::Y);
    if (!args.Ok())
        return args.Failed();
    std::sort(nodes.begin(), nodes.end());
    std::vector<u32> made;
    if (!session.CopyNodeSet(nodes, axis, &made))
        return CommandResult::Fail("Nothing was copied: none of those nodes is there. scene_query {kind: nodes} "
                                   "lists what is.");
    CommandResult result;
    result.text = "Mirrored " + std::to_string(made.size()) + " node(s) across the plane normal to " +
                  std::string(axis == MirrorAxis::X ? "X" : axis == MirrorAxis::Y ? "Y" : "Z") +
                  ", with their animation. Rename the copies if their names do not follow.";
    json::Value list = json::Value::array();
    for (const u32 n : made)
        list.push(NodeSummary(session, n));
    result.data.set("made", std::move(list));
    return result;
}

/// A plain copy of each node beside it, with its animation (MCP_NEXT_PLAN.md 5.1).
CommandResult NodeCopy(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    if (!args.Ok())
        return args.Failed();
    std::sort(nodes.begin(), nodes.end());
    std::vector<u32> made;
    if (!session.CopyNodeSet(nodes, std::nullopt, &made))
        return CommandResult::Fail("Nothing was copied: none of those nodes is there. scene_query {kind: nodes} "
                                   "lists what is.");
    CommandResult result;
    result.text = "Copied " + std::to_string(made.size()) + " node(s) where they stand, with their animation; each "
                  "copy has the original's parent. Rename them.";
    json::Value list = json::Value::array();
    for (const u32 n : made)
        list.push(NodeSummary(session, n));
    result.data.set("made", std::move(list));
    return result;
}

/// The nodes of @p nodes with no ancestor among them: a moved parent already
/// carries its children.
std::vector<u32> Roots(const wem::NodeTree& tree, const std::vector<u32>& nodes) {
    std::vector<u32> roots;
    for (const u32 n : nodes) {
        bool carried = false;
        for (u32 up = tree.nodes[n].parent; up != wem::kInvalidNode && !carried; up = tree.nodes[up].parent)
            carried = std::find(nodes.begin(), nodes.end(), up) != nodes.end();
        if (!carried)
            roots.push_back(n);
    }
    return roots;
}

CommandResult TransformNodes(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    const std::optional<Vector3f> translate = args.Vec3("translate");
    const std::optional<Quaternion> rotate = args.Rotation("rotate");
    const std::optional<Vector3f> scale = args.Vec3("scale");
    std::optional<Vector3f> point = args.Vec3("pivot_point");
    const std::string pivot = args.String("pivot", point ? "point" : "centre");
    if (!args.Ok())
        return args.Failed();
    if (!translate && !rotate && !scale)
        return CommandResult::Fail("Give translate, rotate or scale.");
    std::sort(nodes.begin(), nodes.end());
    wem::NodeTree& tree = *session.Nodes();
    const std::vector<u32> roots = Roots(tree, nodes);
    Vector3f centre{0, 0, 0};
    for (const u32 n : roots)
        centre = centre + tree.worldBind(n).translation;
    centre = centre * (1.0f / static_cast<f32>(roots.size()));
    if (pivot == "origin")
        point = Vector3f{0, 0, 0};
    else if (pivot == "centre")
        point = centre;
    std::vector<wem::Transform> locals;
    for (const u32 n : roots) {
        wem::Transform world = tree.worldBind(n);
        const Vector3f about = pivot == "each" ? world.translation : *point;
        if (scale) {
            const Vector3f d = world.translation - about;
            world.translation = about + Vector3f{d.x * scale->x, d.y * scale->y, d.z * scale->z};
            world.scale = Vector3f{world.scale.x * scale->x, world.scale.y * scale->y, world.scale.z * scale->z};
        }
        if (rotate) {
            world.translation = about + rotate->rotate_vector(world.translation - about);
            world.rotation = *rotate * world.rotation;
        }
        if (translate)
            world.translation = world.translation + *translate;
        locals.push_back(LocalFor(tree, n, world));
    }
    NodeRestEdit edit = SetNodeLocals(tree, roots, locals);
    CommandResult result;
    if (edit.empty()) {
        result.text = "Nothing moved.";
        return result;
    }
    session.Commit(std::move(edit));
    json::Value list = json::Value::array();
    for (const u32 n : nodes)
        list.push(NodeSummary(session, n));
    result.data.set("nodes", std::move(list));
    result.text = "Transformed " + std::to_string(roots.size()) + " node(s) (their children move with them), "
                  "about " + (pivot == "each" ? std::string("each one's own position") : pivot) + ".";
    return result;
}

CommandResult RigDetect(CommandContext& context, const json::Value&) {
    EditSession& session = context.session;
    RigEdit edit = DetectAgain(session.Document(), session.ModelIndex());
    const bool changed = !edit.empty();
    if (changed)
        session.Commit(std::move(edit));
    const wem::NodeTree& tree = *session.Nodes();
    json::Value list = json::Value::array();
    u32 labelled = 0;
    for (u32 n = 0; n < tree.size(); ++n) {
        if (tree.nodes[n].rig.empty() || tree.nodes[n].rig.role == wem::RigRole::None)
            continue;
        ++labelled;
        list.push(NodeSummary(session, n));
    }
    CommandResult result;
    result.text = std::string(changed ? "Detected the rig again: " : "Detection agrees with the rig: ") +
                  std::to_string(labelled) + " node(s) have a role.";
    result.data.set("nodes", std::move(list));
    return result;
}

CommandResult RigSet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    if (!args.Ok())
        return args.Failed();
    wem::Model& model = session.Document().models[session.ModelIndex()];
    u32 entries = 0;
    if (args.Has("role")) {
        const wem::RigRole role = args.Enum("role",
                                            {kRoles[0], kRoles[1], kRoles[2], kRoles[3], kRoles[4], kRoles[5], kRoles[6],
                                             kRoles[7], kRoles[8], kRoles[9], kRoles[10], kRoles[11], kRoles[12],
                                             kRoles[13]},
                                            wem::RigRole::None);
        if (!args.Ok())
            return args.Failed();
        entries += session.Commit(SetRig(model, nodes, RigField::Role, static_cast<u32>(role))) ? 1 : 0;
    }
    if (args.Has("side")) {
        const wem::RigSide side = args.Enum(
            "side", {{"centre", wem::RigSide::Centre}, {"left", wem::RigSide::Left}, {"right", wem::RigSide::Right}},
            wem::RigSide::Centre);
        if (!args.Ok())
            return args.Failed();
        entries += session.Commit(SetRig(model, nodes, RigField::Side, static_cast<u32>(side))) ? 1 : 0;
    }
    if (args.Has("limb")) {
        const wem::RigLimb limb = args.Enum(
            "limb", {{"other", wem::RigLimb::Other}, {"arm", wem::RigLimb::Arm}, {"leg", wem::RigLimb::Leg}},
            wem::RigLimb::Other);
        if (!args.Ok())
            return args.Failed();
        entries += session.Commit(SetRig(model, nodes, RigField::Limb, static_cast<u32>(limb))) ? 1 : 0;
    }
    CommandResult result;
    result.text = entries ? "Set the rig labels of " + std::to_string(nodes.size()) + " node(s); they are yours now, "
                                                                                       "and Detect leaves them."
                          : "The labels already said that.";
    json::Value list = json::Value::array();
    for (const u32 n : nodes)
        list.push(NodeSummary(session, n));
    result.data.set("nodes", std::move(list));
    return result;
}

CommandResult IkAddFromRig(CommandContext& context, const json::Value&) {
    EditSession& session = context.session;
    StageEdit edit = AddIkFromRig(session.Document(), session.ModelIndex(), "IK Goal");
    if (edit.empty())
        return CommandResult::Fail("No limb without an IK stage: the rig names no Upper-Lower-End chain that "
                                   "lacks one. rig_detect or rig_set labels the limbs first.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = "Added IK stages for the rig's limbs, each with a goal helper at its end.";
    return result;
}

} // namespace

void RegisterNodeCommands(CommandRegistry& r) {
    r.Add("node_add", "Add a node (bone, helper, attachment, event, light, camera, collider, a FaceFX actor, or "
                      "an effect: particle emitter 2, ribbon, PopcornFX emitter, particle emitter) at a "
                      "document-space position under a parent.",
          R"({"type":"object","properties":{
            "kind":{"type":"string","enum":["bone","helper","attachment","event","light","camera","collision_box",
                    "collision_sphere","collision_cylinder","particle_emitter_2","ribbon_emitter",
                    "popcorn_emitter","particle_emitter","facefx"]},
            "name":{"type":"string","maxLength":79},
            "parent":{"type":"string","description":"A node handle; the root when omitted."},
            "position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,
                        "description":"World (document) position; the parent's when omitted."},
            "rotate":{"description":"[x,y,z] degrees, Euler XYZ, or {\"quat\":[x,y,z,w]}; world space."}},
            "required":["kind"],"additionalProperties":false})",
          {}, NodeAdd);
    r.Add("node_camera", "Add a camera by where it stands and what it looks at, with its lens and clip planes: "
                         "a root node in document space. What Create Camera From View makes of the view.",
          R"({"type":"object","properties":{
            "name":{"type":"string","maxLength":79},
            "eye":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,
                   "description":"Where the camera stands, in document space."},
            "target":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,
                      "description":"The point it looks at."},
            "fov_deg":{"type":"number","minimum":0,"maximum":179,
                       "description":"Diagonal field of view; 0 or omitted keeps Create's."},
            "near":{"type":"number","minimum":0,"description":"Near clip; 0 or omitted keeps Create's."},
            "far":{"type":"number","minimum":0,"description":"Far clip; 0 or omitted keeps Create's."}},
            "required":["eye","target"],"additionalProperties":false})",
          {}, NodeCamera);
    r.Add("node_rename", "Rename a node. The old handle keeps resolving for this session.",
          R"({"type":"object","properties":{"node":{"type":"string"},"name":{"type":"string","maxLength":79}},
            "required":["node","name"],"additionalProperties":false})",
          {false, false, true, false}, NodeRename);
    r.Add("node_flags", "Set a node's hidden, billboard and don't-inherit flags.",
          R"({"type":"object","properties":{"node":{"type":"string"},"hidden":{"type":"boolean"},
            "billboard":{"type":"boolean"},"billboard_lock_x":{"type":"boolean"},"billboard_lock_y":{"type":"boolean"},
            "billboard_lock_z":{"type":"boolean"},"dont_inherit_translation":{"type":"boolean"},
            "dont_inherit_rotation":{"type":"boolean"},"dont_inherit_scale":{"type":"boolean"}},
            "required":["node"],"additionalProperties":false})",
          {false, false, true, false}, NodeFlags);
    r.Add("node_set_local", "Set a node's rest translate, rotate or scale, in its parent's space (local) or the "
                            "document's (world). Its subtree moves with it.",
          R"({"type":"object","properties":{"node":{"type":"string"},
            "translate":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "rotate":{"description":"[x,y,z] degrees, Euler XYZ, or {\"quat\":[x,y,z,w]}."},
            "scale":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "space":{"type":"string","enum":["local","world"],"default":"local"}},
            "required":["node"],"additionalProperties":false})",
          {false, false, true, false}, NodeSetLocal);
    r.Add("node_link", "Reparent nodes under a parent, or to the root when parent is omitted. They keep their "
                       "world placement.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."},
            "parent":{"type":"string"}},"required":["nodes"],"additionalProperties":false})",
          {}, NodeLink);
    r.Add("node_remove", "Remove nodes; skin weights on a removed bone move to its nearest surviving ancestor.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."}},
            "required":["nodes"],"additionalProperties":false})",
          {false, true, false, false}, NodeRemove);
    r.Add("node_mirror", "Copy nodes mirrored across a document plane (Y: left to right), with their animation; "
                         "a copied child hangs under its copied parent.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."},
            "axis":{"type":"string","enum":["x","y","z"],"default":"y"}},
            "required":["nodes"],"additionalProperties":false})",
          {}, NodeMirror);
    r.Add("transform_nodes", "Move, turn or scale nodes in document space, about their centre, each one, the "
                             "origin or a point; children move with their parents. One undo step.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."},
            "translate":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "rotate":{"description":"[x,y,z] degrees, Euler XYZ, or {\"quat\":[x,y,z,w]}."},
            "scale":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "pivot":{"type":"string","enum":["centre","each","origin","point"],"default":"centre"},
            "pivot_point":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3}},
            "required":["nodes"],"additionalProperties":false})",
          {}, TransformNodes);
    r.Add("rig_detect", "Detect the rig again: every role, side and limb nobody set by hand.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {false, false, true, false}, RigDetect);
    r.Add("rig_set", "Label nodes' rig role, side and limb by hand; detection then leaves them.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."},
            "role":{"type":"string","enum":["none","body","spine","neck","head","clavicle","upper","lower","hock","end",
                    "toe","twist","pad","prop"]},
            "side":{"type":"string","enum":["centre","left","right"]},
            "limb":{"type":"string","enum":["other","arm","leg"]}},
            "required":["nodes"],"additionalProperties":false})",
          {false, false, true, false}, RigSet);
    r.Add("ik_add_from_rig", "Add an IK stage for every Upper-Lower-End limb the rig names, each with a goal helper.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {}, IkAddFromRig);
    r.Add("node_copy", "Copy nodes where they stand, with their animation; only the named ones, not their children.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."}},
            "required":["nodes"],"additionalProperties":false})",
          {}, NodeCopy);
}

} // namespace whiteout::flakes::edit::commands
