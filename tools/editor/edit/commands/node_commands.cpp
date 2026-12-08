// Nodes and the rig as commands (MCP_SERVER_PLAN.md M1.5): each over the edit
// function the Nodes workspace already calls, committed through the session so
// selections, hidden sets and handles follow.

#include "edit/commands/command_args.h"
#include "edit/bone_display.h"

#include "edit/create_commit.h"
#include "edit/effect_edits.h"
#include "edit/ik_rebuild.h"
#include "edit/node_clipboard.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "edit/pose_stage_edits.h"
#include "edit/rig_edits.h"
#include "localization.h"

#include <algorithm>

namespace whiteout::flakes::edit::commands {

namespace {

constexpr std::pair<std::string_view, CreateTool> kKinds[] = {
    {"bone", CreateTool::Bone},
    {"helper", CreateTool::Helper},
    {"attachment", CreateTool::Attachment},
    {"event", CreateTool::Event},
    {"light", CreateTool::OmniLight},
    {"spot_light", CreateTool::SpotLight},
    {"directional_light", CreateTool::DirectionalLight},
    {"camera", CreateTool::Camera},
    {"collision_box", CreateTool::Box},
    {"collision_sphere", CreateTool::Sphere},
    {"collision_cylinder", CreateTool::Cylinder},
    {"particle_emitter_2", CreateTool::Particle2},
    {"ribbon_emitter", CreateTool::Ribbon},
    {"popcorn_emitter", CreateTool::Corn},
    {"particle_emitter", CreateTool::Particle},
    {"facefx", CreateTool::FaceFx},
    {"sc2_particle_emitter", CreateTool::Sc2Particle},
    {"sc2_ribbon_emitter", CreateTool::Sc2Ribbon},
    {"sc2_spline_ribbon", CreateTool::Sc2SplineRibbon},
    {"force_field", CreateTool::ForceField},
    {"vertex_warp", CreateTool::VertexWarp},
    {"hit_test", CreateTool::HitTest},
    {"projector", CreateTool::Projector},
};

constexpr std::pair<std::string_view, wem::RigRole> kRoles[] = {
    {"none", wem::RigRole::None},   {"body", wem::RigRole::Body},     {"spine", wem::RigRole::Spine},
    {"neck", wem::RigRole::Neck},   {"head", wem::RigRole::Head},     {"clavicle", wem::RigRole::Clavicle},
    {"upper", wem::RigRole::Upper}, {"lower", wem::RigRole::Lower},   {"hock", wem::RigRole::Hock},
    {"end", wem::RigRole::End},     {"toe", wem::RigRole::Toe},       {"twist", wem::RigRole::Twist},
    {"pad", wem::RigRole::Pad},     {"prop", wem::RigRole::Prop},     {"goal", wem::RigRole::Goal},
    {"pole", wem::RigRole::Pole},   {"digit", wem::RigRole::Digit},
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

/// A turn of @p node's rest by @p rotation about @p at, model space.
Matrix44f TurnAbout(const Quaternion& rotation, const Vector3f& at) {
    wem::Transform turn;
    turn.rotation = rotation;
    return Matrix44f::translation(at * -1.0f) * wem::ToMatrix(turn) * Matrix44f::translation(at);
}

/// The turn of @p node's bind frame on a pivot rig (EDIT_MODE_BIND_ORIENTATION_PLAN.md
/// BO4), as a model rotation.
Quaternion FrameTurn(const wem::NodeTree& tree, u32 node) {
    return wem::FromMatrix(tree.bindFrame(node)).rotation;
}

/// The user's Q4 over turning @p roots in @p mode: the refusal of the first
/// whose own frame the turn would turn, in English, or empty.
std::string TurnRefusal(const EditSession& session, const std::vector<u32>& roots, TurnMode mode) {
    const wem::NodeTree& tree = *session.Nodes();
    for (const u32 node : roots)
        if (TurnsOwnFrame(tree, node, mode))
            if (const char* refused = OrientRefusal(session.Document(), session.Profile(), tree, node).refused)
                return i18n::English(refused);
    return {};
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
    const CreateTool tool =
        args.Enum("kind", std::span<const std::pair<std::string_view, CreateTool>>(kKinds), CreateTool::Bone);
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
    NodeDraft draft = BeginDraft(tool, *tree, parent.value_or(wem::kInvalidNode), name, session.DrawnProfile());
    // An effect gets the sizes the Effects workspace's New gives it.
    SeedEffectMedians(draft);
    // Placed in document space: at the parent unless a position is given, and
    // turned only as asked. The draft's parent is what its local composes on.
    const wem::Transform parentWorld =
        draft.node.parent == wem::kInvalidNode ? wem::Transform{} : tree->worldBind(draft.node.parent);
    // On a pivot rig the turn is the new node's bind frame, not its local
    // (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO4).
    const bool framed = tree->rig == wem::RigConvention::PivotRelative && tree->bindFrameEntry() != wem::kInvalidIndex;
    wem::Transform world;
    world.translation = position.value_or(parentWorld.translation);
    world.rotation = framed ? Quaternion{0, 0, 0, 1} : rotation.value_or(Quaternion{0, 0, 0, 1});
    draft.node.local = wem::Compose(wem::Inverse(parentWorld), world);
    if (CreatesCompanions(tool)) {
        // With its material and a spline's end point, as one step.
        SeedSplineEnd(draft, world.translation);
        const u32 made = CommitCreated(session, std::move(draft), std::string("Add ") + NameOf(kKinds, tool));
        if (made == wem::kInvalidNode)
            return CommandResult::Fail("The node could not be added under that parent.");
        CommandResult result;
        result.data = NodeSummary(session, made);
        result.text = "Added " + std::string(NameOf(kKinds, tool)) + " '" +
                      session.Handles().HandleOf(HandleKind::Node, made) + "'.";
        return result;
    }
    NodeAddEdit add = AddNode(*tree, draft.node);
    if (add.empty())
        return CommandResult::Fail("The node could not be added under that parent.");
    const u32 index = add.node;
    if (framed && rotation) {
        if (const char* refused = OrientRefusal(session.Document(), session.Profile(), *tree, index).refused) {
            Undo(*tree, add);
            return CommandResult::Fail(i18n::English(refused));
        }
        TurnRests(*tree, {index}, TurnAbout(*rotation, tree->nodes[index].pivot), TurnMode::Orient);
        add.value = tree->nodes[index];
    }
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
    const f32 aspect = args.Number("aspect", 16.0f / 9.0f);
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
    NodeAddEdit add = AddNode(*tree, CameraAt(*tree, name, *eye, *target, fovDegrees * kRadians, nearClip, farClip,
                                              session.DrawnProfile(), aspect));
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
    const bool stay = args.String("children", "follow") == "stay";
    if (!args.Ok())
        return args.Failed();
    if (!translate && !rotate && !scale)
        return CommandResult::Fail("Give translate, rotate or scale.");
    wem::NodeTree& tree = *session.Nodes();
    // A pivot rig's rest turns are its bind frames (EDIT_MODE_BIND_ORIENTATION_PLAN.md
    // BO4): `rotate` sets the frame, against the parent's in local space and
    // the model's in world, and turns the subtree with it or, with children
    // stay, the node alone (Orient).
    const bool framed = tree.rig == wem::RigConvention::PivotRelative;
    const TurnMode mode = stay ? TurnMode::Orient : TurnMode::Rotate;
    if (framed && rotate)
        if (const std::string refused = TurnRefusal(session, {node}, mode); !refused.empty())
            return CommandResult::Fail(refused);
    std::vector<NodeRestState> before = CaptureNodeRests(tree, NodesTouchedBy(tree, {node}));
    wem::Transform local = tree.nodes[node].local;
    if (world) {
        wem::Transform w = tree.worldBind(node);
        w.translation = translate.value_or(w.translation);
        if (!framed)
            w.rotation = rotate.value_or(w.rotation);
        w.scale = scale.value_or(w.scale);
        local = LocalFor(tree, node, w);
    } else {
        local.translation = translate.value_or(local.translation);
        if (!framed)
            local.rotation = rotate.value_or(local.rotation);
        local.scale = scale.value_or(local.scale);
    }
    if (stay) {
        // Rigging (EDIT_MODE_RIGGING_DESIGN.md §1): the children keep where
        // they stand.
        const RigMove move = BeginRigMove(tree, std::span<const u32>(&node, 1));
        const Matrix44f target = wem::ToMatrix(local) * wem::ToMatrix(EffectiveParentBind(tree, node));
        ApplyRigMove(tree, move, std::span<const Matrix44f>(&target, 1));
    } else {
        SetNodeLocal(tree, node, local);
    }
    if (framed && rotate) {
        const u32 parent = tree.nodes[node].parent;
        const Quaternion above =
            world || parent >= tree.size() ? Quaternion{0, 0, 0, 1} : FrameTurn(tree, parent);
        TurnRests(tree, {node}, TurnAbout((above * *rotate) * FrameTurn(tree, node).inverse(), tree.nodes[node].pivot),
                  mode);
    }
    NodeRestEdit edit = MakeRestEdit(std::move(before), tree);
    const bool moved = !edit.empty();
    CommandResult result;
    if (moved)
        session.Commit(std::move(edit));
    result.data = NodeSummary(session, node);
    result.text = (moved ? "Moved '" : "Already there: '") + session.Handles().HandleOf(HandleKind::Node, node) +
                  "'; its world position is now given in data.world.";
    return result;
}

CommandResult NodeLink(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    const std::optional<u32> parent = args.OptionalHandle(HandleKind::Node, "parent");
    const bool keepMotion = args.Bool("keep_motion", false);
    if (!args.Ok())
        return args.Failed();
    std::sort(nodes.begin(), nodes.end());
    const u32 to = parent.value_or(wem::kInvalidNode);
    if (!CanLinkTo(*session.Nodes(), nodes, to))
        return CommandResult::Fail("That link would make a node its own ancestor.");
    // Handles before the link: a link that reorders the tree renumbers them.
    json::Value linked = HandleList(session, HandleKind::Node, nodes);
    const std::string under = parent ? "'" + session.Handles().HandleOf(HandleKind::Node, *parent) + "'" : "the root";
    CommandResult result;
    if (keepMotion) {
        // Each animation keyed so every frame stays the same
        // (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R2): one node at a time, the
        // rest renumbered after each.
        if (!parent)
            return CommandResult::Fail("keep_motion needs a parent.");
        wem::Document& document = session.Document();
        const u32 model = session.ModelIndex();
        u32 into = *parent;
        f32 drift = 0.0f;
        session.BeginGroup("Link keeping the motion");
        for (usize i = 0; i < nodes.size(); ++i) {
            const RelinkResult relink = RelinkKeepingMotion(document, model, nodes[i], into, CommitTo(session));
            if (!relink.ok) {
                session.EndGroup();
                return CommandResult::Fail("'" + linked.at(i).asString() + "' was not linked: " + relink.refusal +
                                           (i > 0 ? " (the ones before it were; undo takes them back)." : "."));
            }
            drift = std::max(drift, relink.driftBetween);
            into = relink.parent;
            for (usize j = i + 1; j < nodes.size(); ++j)
                if (!relink.remap.empty() && nodes[j] < relink.remap.size())
                    nodes[j] = relink.remap[nodes[j]];
        }
        session.EndGroup();
        result.data.set("drift", Approx(drift));
    } else if (!session.LinkNodeSet(nodes, to)) {
        return CommandResult::Fail("Nothing to relink: every node already has that parent.");
    }
    result.text = "Linked " + std::to_string(nodes.size()) + " node(s) under " + under +
                  (keepMotion ? ", every animation keyed to keep them where they were." : ".");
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

/// The named nodes onto the clipboard Paste reads, in this document or another.
CommandResult NodeClip(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    if (!args.Ok())
        return args.Failed();
    if (!CopyToClipboard(session, nodes))
        return CommandResult::Fail("Nothing was copied: none of those nodes is there. scene_query {kind: nodes} "
                                   "lists what is.");
    const NodeClipboard& clip = SharedNodeClipboard();
    const wem::Model& kept = clip.document.models.front();
    CommandResult result;
    result.text = "Copied " + std::to_string(kept.nodes.size()) + " node(s) to the clipboard, with their animation, " +
                  std::to_string(kept.materialSlots.size()) + " material(s) and " +
                  std::to_string(clip.document.textures.size()) +
                  " texture(s) they use. node_paste puts them in this document or another one.";
    result.data.set("nodes", Num(kept.nodes.size()));
    result.data.set("materials", Num(kept.materialSlots.size()));
    result.data.set("textures", Num(clip.document.textures.size()));
    return result;
}

/// The clipboard into this document's model: Paste in Nodes, the question
/// answered by `materials`.
CommandResult NodePaste(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const PasteMaterials materials =
        args.Enum("materials", {{"copy", PasteMaterials::Copy}, {"link", PasteMaterials::Link}}, PasteMaterials::Copy);
    if (!args.Ok())
        return args.Failed();
    const PasteOutcome outcome = PasteNodes(session, SharedNodeClipboard(), materials);
    if (!outcome.ok) {
        const std::string why = outcome.refusal ? outcome.refusal : "";
        if (why == "node.paste.refused.rig")
            return CommandResult::Fail("Not pasted: the clipboard's model and this one store their bones another way "
                                       "(Warcraft III's pivots, StarCraft II's binds).");
        if (why == "node.paste.refused.materials")
            return CommandResult::Fail("Not pasted: their materials cannot be copied into this document; paste with "
                                       "materials: link.");
        return CommandResult::Fail("Nothing to paste: node_clip puts nodes on the clipboard first.");
    }
    CommandResult result;
    result.text = "Pasted " + std::to_string(outcome.made.size()) + " node(s), with " +
                  std::to_string(outcome.slots) + " new material(s), " + std::to_string(outcome.textures) +
                  " new texture(s) and " + std::to_string(outcome.loops) + " new global loop(s).";
    if (outcome.keysLeft != 0)
        result.text += " " + std::to_string(outcome.keysLeft) +
                       " sub-track(s) or event(s) stayed behind: this model has no animation of that name.";
    if (outcome.unlinked != 0)
        result.text += " " + std::to_string(outcome.unlinked) +
                       " material or texture link(s) found nothing of that name here and are unset.";
    if (outcome.demoted != 0)
        result.text += " " + std::to_string(outcome.demoted) + " node(s) of a kind this game has none of are helpers.";
    json::Value list = json::Value::array();
    for (const u32 n : outcome.made)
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
    const bool stay = args.String("children", "follow") == "stay";
    if (!args.Ok())
        return args.Failed();
    if (!translate && !rotate && !scale)
        return CommandResult::Fail("Give translate, rotate or scale.");
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    wem::NodeTree& tree = *session.Nodes();
    // With the children staying every node moves alone, one under another
    // included (EDIT_MODE_RIGGING_DESIGN.md §1).
    const std::vector<u32> roots = stay ? nodes : Roots(tree, nodes);
    // A pivot rig turns its bind frames (BO4): the places move as asked, and
    // each frame turns after, the subtree with it or, children stay, alone.
    const bool framed = tree.rig == wem::RigConvention::PivotRelative && rotate.has_value();
    const TurnMode mode = stay ? TurnMode::Orient : TurnMode::Rotate;
    if (framed)
        if (const std::string refused = TurnRefusal(session, roots, mode); !refused.empty())
            return CommandResult::Fail(refused);
    std::vector<NodeRestState> before = CaptureNodeRests(tree, NodesTouchedBy(tree, roots));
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
            if (!framed)
                world.rotation = *rotate * world.rotation;
        }
        if (translate)
            world.translation = world.translation + *translate;
        locals.push_back(LocalFor(tree, n, world));
    }
    if (stay) {
        const RigMove move = BeginRigMove(tree, roots);
        std::vector<Matrix44f> targets;
        for (usize i = 0; i < roots.size(); ++i)
            targets.push_back(wem::ToMatrix(locals[i]) * wem::ToMatrix(EffectiveParentBind(tree, roots[i])));
        ApplyRigMove(tree, move, targets);
    } else {
        SetNodeLocals(tree, roots, locals);
    }
    if (framed) {
        // `rotate` is a model-space turn after each frame's own, as it is of
        // the places above; each about the place its node now stands.
        for (const u32 n : roots)
            TurnRests(tree, {n}, TurnAbout(*rotate, tree.nodes[n].pivot), mode);
    }
    NodeRestEdit edit = MakeRestEdit(std::move(before), tree);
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
    result.text = "Transformed " + std::to_string(roots.size()) +
                  (stay ? " node(s) (their children stay where they stand), " : " node(s) (their children move with them), ") +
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
                                             kRoles[13], kRoles[14], kRoles[15], kRoles[16]},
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
    if (args.Has("twist_share")) {
        const f32 share = args.Number("twist_share", 0.0f);
        if (!args.Ok())
            return args.Failed();
        entries += session.Commit(SetTwistShare(model, nodes, share)) ? 1 : 0;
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
    StageEdit edit = AddIkFromRig(session.Document(), session.ModelIndex(), "IK Goal", "IK Pole");
    if (edit.empty())
        return CommandResult::Fail("No limb without an IK stage: the rig names no Upper-Lower-End chain that "
                                   "lacks one. rig_detect or rig_set labels the limbs first.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = "Added IK stages for the rig's limbs, each with a goal and a pole; IK is off until an animation "
                  "turns it on.";
    return result;
}

constexpr std::pair<std::string_view, wem::BoneShape> kShapes[] = {
    {"fin", wem::BoneShape::Fin}, {"box", wem::BoneShape::Box}, {"stick", wem::BoneShape::Stick}};
constexpr std::pair<std::string_view, u8> kFins[] = {
    {"side", wem::kBoneFinSide}, {"front", wem::kBoneFinFront}, {"back", wem::kBoneFinBack}};

/// A display record's own colour as the commands take it, or "kind".
json::Value ColorJson(u32 rgba) {
    if (rgba == 0)
        return Str("kind");
    json::Value color = json::Value::array();
    for (const u32 shift : {0u, 8u, 16u})
        color.push(Approx(static_cast<f32>((rgba >> shift) & 0xFFu) / 255.0f));
    return color;
}

/// How @p node is drawn (EDIT_MODE_RIGGING_DESIGN.md §2), as `bone_display` takes it.
json::Value DisplaySummary(const EditSession& session, u32 node) {
    const wem::NodeDisplay& d = session.Nodes()->nodes[node].display;
    json::Value out = json::Value::object();
    out.set("handle", Str(session.Handles().HandleOf(HandleKind::Node, node)));
    out.set("shape", Str(NameOf(kShapes, d.shape)));
    out.set("color", ColorJson(d.color));
    out.set("width", Approx(d.width));
    out.set("height", Approx(d.height));
    out.set("taper", Approx(d.taper));
    json::Value fins = json::Value::array();
    for (const auto& [name, bit] : kFins)
        if (d.fins & bit)
            fins.push(Str(name));
    out.set("fins", std::move(fins));
    out.set("fin_size", Approx(d.finSize));
    out.set("length", Approx(d.tip.length()));
    out.set("linked", json::Value::boolean(d.linked));
    return out;
}

/// The `color` a display command takes: `[r, g, b]` (or with alpha) from 0 to 1,
/// or "kind" for the kind's own, which is 0.
/// `[r, g, b]` (or with alpha) from 0 to 1, packed; nothing for another value.
std::optional<u32> PackedColor(const json::Value& given) {
    if (!given.isArray() || (given.size() != 3 && given.size() != 4))
        return std::nullopt;
    const auto channel = [&](usize i) {
        return static_cast<u32>(std::clamp(given.at(i).asF32(), 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    return channel(0) | (channel(1) << 8) | (channel(2) << 16) | ((given.size() == 4 ? channel(3) : 235u) << 24);
}

std::optional<u32> ColorArg(Args& args) {
    const json::Value* given = args.Raw("color");
    if (!given || given->isNull())
        return std::nullopt;
    if (given->isString() && given->asString() == "kind")
        return 0u;
    if (const std::optional<u32> packed = PackedColor(*given))
        return packed;
    args.Fail("color must be [r, g, b] from 0 to 1, or \"kind\" for the kind's own");
    return std::nullopt;
}

CommandResult BoneDisplaySet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    std::optional<wem::BoneShape> shape;
    if (args.Has("shape"))
        shape = args.Enum("shape", {kShapes[0], kShapes[1], kShapes[2]}, wem::BoneShape::Fin);
    const std::optional<u32> color = ColorArg(args);
    std::optional<u8> fins;
    if (const json::Value* given = args.Raw("fins"); given && given->isArray()) {
        u8 bits = 0;
        for (usize i = 0; i < given->size(); ++i) {
            const std::string name = given->at(i).isString() ? given->at(i).asString() : std::string();
            const auto at = std::find_if(std::begin(kFins), std::end(kFins),
                                         [&](const auto& one) { return one.first == name; });
            if (at == std::end(kFins))
                args.Fail("fins takes side, front and back; '" + name + "' is none of them");
            else
                bits |= at->second;
        }
        fins = bits;
    }
    // Two colours down the nodes' hierarchy, as 3ds Max's Bone Tools give one.
    std::optional<std::pair<u32, u32>> gradient;
    if (const json::Value* given = args.Raw("gradient"); given && !given->isNull()) {
        std::optional<u32> from, to;
        if (given->isArray() && given->size() == 2) {
            from = PackedColor(given->at(0));
            to = PackedColor(given->at(1));
        }
        if (from && to)
            gradient = std::pair{*from, *to};
        else
            args.Fail("gradient takes two colours, each [r, g, b] from 0 to 1");
        if (color)
            args.Fail("give color or gradient, not both");
    }
    if (!args.Ok())
        return args.Failed();
    wem::NodeTree& tree = *session.Nodes();
    const DisplayRecords before = CaptureDisplays(tree, nodes);
    const std::vector<u32> graded =
        gradient ? GradientColors(tree, nodes, gradient->first, gradient->second) : std::vector<u32>();
    for (usize i = 0; i < nodes.size(); ++i) {
        const u32 node = nodes[i];
        wem::NodeDisplay& d = tree.nodes[node].display;
        if (shape)
            d.shape = *shape;
        if (gradient)
            d.color = graded[i];
        if (color)
            d.color = *color;
        if (args.Has("width"))
            d.width = (std::max)(args.Number("width", 0.0f), 0.0f);
        if (args.Has("height"))
            d.height = (std::max)(args.Number("height", 0.0f), 0.0f);
        if (args.Has("taper"))
            d.taper = std::clamp(args.Number("taper", 0.9f), 0.0f, 1.0f);
        if (fins)
            d.fins = *fins;
        if (args.Has("fin_size"))
            d.finSize = (std::max)(args.Number("fin_size", 0.0f), 0.0f);
        if (args.Has("length"))
            d.tip = TipAtLength(tree, node, (std::max)(args.Number("length", 0.0f), 0.0f));
        if (args.Has("linked"))
            d.linked = args.Bool("linked", true);
        d.source = wem::DisplaySource::You;
    }
    DisplayEdit edit = MakeDisplayEdit(tree, before);
    CommandResult result;
    const bool changed = !edit.empty();
    if (changed)
        session.Commit(std::move(edit));
    result.text = changed ? "Set how " + std::to_string(nodes.size()) + " node(s) are drawn."
                          : "They were already drawn that way.";
    json::Value list = json::Value::array();
    for (const u32 n : nodes)
        list.push(DisplaySummary(session, n));
    result.data.set("nodes", std::move(list));
    return result;
}

constexpr std::pair<std::string_view, wem::HelperShape> kHelperShapes[] = {
    {"box", wem::HelperShape::Box},       {"square", wem::HelperShape::Square}, {"circle", wem::HelperShape::Circle},
    {"sphere", wem::HelperShape::Sphere}, {"star", wem::HelperShape::Star},     {"cross", wem::HelperShape::Cross},
    {"diamond", wem::HelperShape::Diamond}};
constexpr std::pair<std::string_view, u8> kAxes[] = {{"x", 0}, {"y", 1}, {"z", 2}};

/// How @p node is drawn as a helper (EDIT_MODE_RIGGING_DESIGN.md §8), as
/// `helper_display` takes it.
json::Value HelperSummary(const EditSession& session, u32 node) {
    const wem::NodeDisplay& d = session.Nodes()->nodes[node].display;
    json::Value out = json::Value::object();
    out.set("handle", Str(session.Handles().HandleOf(HandleKind::Node, node)));
    out.set("shape", Str(NameOf(kHelperShapes, d.helper.shape)));
    out.set("color", ColorJson(d.color));
    out.set("width", Approx(d.helper.width));
    out.set("length", Approx(d.helper.length));
    out.set("height", Approx(d.helper.height));
    out.set("facing", Str(NameOf(kAxes, std::min<u8>(d.helper.facing, 2))));
    out.set("points", Num(static_cast<u32>(d.helper.points)));
    out.set("inner", Approx(d.helper.inner));
    out.set("linked", json::Value::boolean(d.linked));
    return out;
}

CommandResult HelperDisplaySet(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> nodes = args.Handles(HandleKind::Node, "nodes");
    std::optional<wem::HelperShape> shape;
    if (args.Has("shape"))
        shape = args.Enum("shape",
                          {kHelperShapes[0], kHelperShapes[1], kHelperShapes[2], kHelperShapes[3], kHelperShapes[4],
                           kHelperShapes[5], kHelperShapes[6]},
                          wem::HelperShape::Box);
    std::optional<u8> facing;
    if (args.Has("facing"))
        facing = args.Enum("facing", {kAxes[0], kAxes[1], kAxes[2]}, u8{2});
    const std::optional<u32> color = ColorArg(args);
    if (!args.Ok())
        return args.Failed();
    wem::NodeTree& tree = *session.Nodes();
    const DisplayRecords before = CaptureDisplays(tree, nodes);
    for (const u32 node : nodes) {
        wem::NodeDisplay& d = tree.nodes[node].display;
        if (shape)
            d.helper.shape = *shape;
        if (color)
            d.color = *color;
        if (args.Has("width"))
            d.helper.width = (std::max)(args.Number("width", 0.0f), 0.0f);
        if (args.Has("length"))
            d.helper.length = (std::max)(args.Number("length", 0.0f), 0.0f);
        if (args.Has("height"))
            d.helper.height = (std::max)(args.Number("height", 0.0f), 0.0f);
        if (facing)
            d.helper.facing = *facing;
        if (args.Has("points"))
            d.helper.points = static_cast<u8>(std::clamp(args.Number("points", 5.0f), 3.0f, 32.0f));
        if (args.Has("inner"))
            d.helper.inner = std::clamp(args.Number("inner", 0.5f), 0.05f, 1.0f);
        if (args.Has("linked"))
            d.linked = args.Bool("linked", true);
        d.source = wem::DisplaySource::You;
    }
    DisplayEdit edit = MakeDisplayEdit(tree, before);
    CommandResult result;
    const bool changed = !edit.empty();
    if (changed)
        session.Commit(std::move(edit));
    usize helpers = 0;
    for (const u32 node : nodes)
        helpers += tree.nodes[node].kind == wem::NodeKind::Helper ||
                   session.PresenceOf(node) == wem::NodePresence::Placement;
    result.text = changed ? "Set how " + std::to_string(nodes.size()) + " node(s) are drawn as helpers."
                          : "They were already drawn that way.";
    if (helpers < nodes.size())
        result.text += " " + std::to_string(nodes.size() - helpers) +
                       " of them are not drawn as helpers, so it shows once they are.";
    json::Value list = json::Value::array();
    for (const u32 n : nodes)
        list.push(HelperSummary(session, n));
    result.data.set("nodes", std::move(list));
    return result;
}

CommandResult BoneDisplayFit(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    std::vector<u32> nodes;
    if (args.Has("nodes"))
        nodes = args.Handles(HandleKind::Node, "nodes");
    if (!args.Ok())
        return args.Failed();
    wem::Model& model = session.Document().models[session.ModelIndex()];
    if (nodes.empty())
        for (u32 n = 0; n < model.nodes.size(); ++n)
            nodes.push_back(n);
    DisplayEdit edit = FitDisplayToSkin(model, nodes);
    CommandResult result;
    const bool changed = !edit.empty();
    json::Value list = json::Value::array();
    for (const auto& [node, display] : edit.after)
        list.push(DisplaySummary(session, node));
    const usize fitted = edit.after.size();
    if (changed)
        session.Commit(std::move(edit));
    result.text = changed ? "Fitted " + std::to_string(fitted) +
                                " bone(s) to their skin: linked where they share a vertex with their parent, sized "
                                "by the vertices they move."
                          : "The bones already fit their skin.";
    result.data.set("nodes", std::move(list));
    return result;
}

} // namespace

void RegisterNodeCommands(CommandRegistry& r) {
    r.Add("node_add", "Add a node (bone, helper, attachment, event, light, camera, collider, a FaceFX actor, or "
                      "an effect: particle emitter 2, ribbon, PopcornFX emitter, particle emitter; under StarCraft II "
                      "a spot or directional light, a particle system, ribbon, spline ribbon, force field, vertex "
                      "warp, hit test or projector) at "
                      "a document-space position under a parent. A StarCraft II particle system or ribbon comes with "
                      "a new particle material, a projector with a surface material, and a spline ribbon with its "
                      "end point, in one undo step.",
          R"({"type":"object","properties":{
            "kind":{"type":"string","enum":["bone","helper","attachment","event","light","spot_light",
                    "directional_light","camera","collision_box",
                    "collision_sphere","collision_cylinder","particle_emitter_2","ribbon_emitter",
                    "popcorn_emitter","particle_emitter","facefx","sc2_particle_emitter","sc2_ribbon_emitter",
                    "sc2_spline_ribbon","force_field","vertex_warp","hit_test","projector"]},
            "name":{"type":"string","maxLength":79},
            "parent":{"type":"string","description":"A node handle; the root when omitted."},
            "position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,
                        "description":"World (document) position; the parent's when omitted."},
            "rotate":{"description":"[x,y,z] degrees, Euler XYZ, or {\"quat\":[x,y,z,w]}; world space. On a Warcraft III rig, the new node's bind frame."}},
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
            "far":{"type":"number","minimum":0,"description":"Far clip; 0 or omitted keeps Create's."},
            "aspect":{"type":"number","minimum":0.1,
                      "description":"The view's width over its height, at which a camera that keeps a vertical angle (StarCraft II's) takes the diagonal one; omitted, 16:9."}},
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
                            "document's (world). Its subtree moves with it, or with children: stay (Rigging) its "
                            "children keep where they stand. On a Warcraft III rig, rotate sets the node's bind frame "
                            "(its axes; local is against its parent's frame), and with children: stay orients the "
                            "node alone; with Classic active, a bone's or helper's own frame turns only when the "
                            "document also carries Reforged or Definitive.",
          R"({"type":"object","properties":{"node":{"type":"string"},
            "translate":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "rotate":{"description":"[x,y,z] degrees, Euler XYZ, or {\"quat\":[x,y,z,w]}."},
            "scale":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "space":{"type":"string","enum":["local","world"],"default":"local"},
            "children":{"type":"string","enum":["follow","stay"],"default":"follow"}},
            "required":["node"],"additionalProperties":false})",
          {false, false, true, false}, NodeSetLocal);
    r.Add("node_link", "Reparent nodes under a parent, or to the root when parent is omitted. They keep their "
                       "world placement; with keep_motion, every animation is keyed so they stay where they were "
                       "in every frame (StarCraft II and Heroes rigs).",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."},
            "parent":{"type":"string"},"keep_motion":{"type":"boolean","default":false}},
            "required":["nodes"],"additionalProperties":false})",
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
                             "origin or a point; children move with their parents, or with children: stay "
                             "(Rigging) every node moves alone and the rest keep where they stand. On a Warcraft III "
                             "rig a turn turns the nodes' bind frames (their axes), and with children: stay orients "
                             "each alone; with Classic active, a bone's or helper's own frame turns only when the "
                             "document also carries Reforged or Definitive. One undo step.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."},
            "translate":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "rotate":{"description":"[x,y,z] degrees, Euler XYZ, or {\"quat\":[x,y,z,w]}."},
            "scale":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "pivot":{"type":"string","enum":["centre","each","origin","point"],"default":"centre"},
            "pivot_point":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "children":{"type":"string","enum":["follow","stay"],"default":"follow"}},
            "required":["nodes"],"additionalProperties":false})",
          {}, TransformNodes);
    r.Add("rig_detect", "Detect the rig again: every role, side and limb nobody set by hand.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {false, false, true, false}, RigDetect);
    r.Add("rig_set", "Label nodes' rig role, side and limb by hand; detection then leaves them.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."},
            "role":{"type":"string","enum":["none","body","spine","neck","head","clavicle","upper","lower","hock","end",
                    "toe","twist","pad","prop","goal","pole","digit"],"description":"goal and pole: an IK stage's controls, kept in the .wem and in no exported file. digit: a finger's or a thumb's joint."},
            "side":{"type":"string","enum":["centre","left","right"]},
            "limb":{"type":"string","enum":["other","arm","leg"]},
            "twist_share":{"type":"number","minimum":-1,"maximum":1,"description":"On Twist bones: the share of the hand's or foot's turn about the limb they take when Auto IK solves it. 0 = what the animations show, below 0 = none."}},
            "required":["nodes"],"additionalProperties":false})",
          {false, false, true, false}, RigSet);
    r.Add("bone_display", "Set how bones are drawn in the editor, as 3ds Max's bone objects: shape (fin, box, "
                          "stick), own colour or a gradient down the hierarchy, width and height across, a box's "
                          "taper, fins, the length of a body no linked child ends, and whether a link joins each to "
                          "its parent. Saved in the .wem; no export writes it.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."},
            "shape":{"type":"string","enum":["fin","box","stick"]},
            "color":{"description":"[r,g,b] from 0 to 1, or \"kind\" for the kind's own colour."},
            "gradient":{"type":"array","minItems":2,"maxItems":2,"description":"Two [r,g,b] colours from 0 to 1: the first at the top of the nodes' hierarchy, the second at its deepest, as 3ds Max's Bone Tools colour a chain. Not with color."},
            "width":{"type":"number","minimum":0,"description":"Model units across; 0 takes it from the length."},
            "height":{"type":"number","minimum":0,"description":"Model units the other way; 0 is the width."},
            "taper":{"type":"number","minimum":0,"maximum":1},
            "fins":{"type":"array","items":{"type":"string","enum":["side","front","back"]}},
            "fin_size":{"type":"number","minimum":0},
            "length":{"type":"number","minimum":0,"description":"Of a body no linked child ends; 0 has none."},
            "linked":{"type":"boolean","description":"The connection gizmo to the parent."}},
            "required":["nodes"],"additionalProperties":false})",
          {false, false, true, false}, BoneDisplaySet);
    r.Add("helper_display", "Set how helpers are drawn in the editor: the gizmo's shape (box, square, circle, sphere, "
                            "star, cross, diamond), own colour, its size end to end, the axis a flat shape faces, a "
                            "star's points, and whether a link joins each to its parent. Saved in the .wem; no export "
                            "writes it.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."},
            "shape":{"type":"string","enum":["box","square","circle","sphere","star","cross","diamond"]},
            "color":{"description":"[r,g,b] from 0 to 1, or \"kind\" for the kind's own colour."},
            "width":{"type":"number","minimum":0,"description":"Model units end to end; 0 keeps one size on screen."},
            "length":{"type":"number","minimum":0,"description":"Model units; 0 is the width."},
            "height":{"type":"number","minimum":0,"description":"Model units; 0 is the width. Not for flat shapes."},
            "facing":{"type":"string","enum":["x","y","z"],"description":"The axis a square, circle or star faces."},
            "points":{"type":"integer","minimum":3,"maximum":32},
            "inner":{"type":"number","minimum":0.05,"maximum":1,"description":"A star's inner radius, a share of its outer."},
            "linked":{"type":"boolean","description":"The link to the parent."}},
            "required":["nodes"],"additionalProperties":false})",
          {false, false, true, false}, HelperDisplaySet);
    r.Add("bone_display_fit", "Fit bones to their skin as an import does: each linked to its parent where the two "
                              "share a vertex, then sized by the vertices it moves. Every bone when nodes is omitted.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."}},
            "additionalProperties":false})",
          {false, false, true, false}, BoneDisplayFit);
    r.Add("ik_add_from_rig", "Add an IK stage for every Upper-Lower-End limb the rig names, each with a goal and a pole.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {}, IkAddFromRig);
    r.Add("node_copy", "Copy nodes where they stand, with their animation; only the named ones, not their children.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."}},
            "required":["nodes"],"additionalProperties":false})",
          {}, NodeCopy);
    r.Add("node_clip", "Copy nodes to the clipboard, with their animation and the materials and textures they use, "
                       "for node_paste in this document or another one. Only the named ones, not their children.",
          R"({"type":"object","properties":{"nodes":{"description":"A node handle or a list."}},
            "required":["nodes"],"additionalProperties":false})",
          {true, false, true, false}, NodeClip);
    r.Add("node_paste", "Paste the clipboard's nodes into this document's model, as Paste in Nodes does. A copied "
                        "root hangs from the node of its parent's name here, else from the root, where it stood; its "
                        "keys land in the animation of the same name. From another document, materials: copy brings "
                        "the materials and textures they use (one of the same file here is shared), link names this "
                        "model's of the same name. One undo step.",
          R"({"type":"object","properties":{
            "materials":{"type":"string","enum":["copy","link"],"default":"copy"}},
            "additionalProperties":false})",
          {}, NodePaste);
}

} // namespace whiteout::flakes::edit::commands
