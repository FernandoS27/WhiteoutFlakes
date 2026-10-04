// M1's curated tools (MCP_SERVER_PLAN.md M1.2-M1.7): the routers and direct
// tools over the command registry, whose schemas are built from the commands'
// own, and the tools that are the MCP layer's: history, edit_batch, the
// router, docs and documents. Metadata only.

#include "mcp/routers.h"
#include "mcp/tool_defs.h"

#include "edit/commands/command_registry.h"

#include <algorithm>

namespace whiteout::flakes::mcp {

namespace commands = ::whiteout::flakes::edit::commands;

namespace {

constexpr RouterOp kNodeOps[] = {
    {"add", "node_add"},         {"rename", "node_rename"},     {"flags", "node_flags"},
    {"set_local", "node_set_local"}, {"link", "node_link"},     {"remove", "node_remove"},
    {"mirror", "node_mirror"},   {"rig_detect", "rig_detect"},  {"rig_set", "rig_set"},
    {"add_ik", "ik_add_from_rig"},
};
constexpr RouterOp kMaterialOps[] = {
    {"texture_add", "texture_add"}, {"add", "material_add"},       {"assign", "material_assign"},
    {"layer", "material_layer"},    {"rename", "material_rename"}, {"remove", "material_remove"},
};
constexpr RouterOp kClipOps[] = {
    {"add", "clip_add"},           {"rename", "clip_rename"},       {"duration", "clip_duration"},
    {"loop", "clip_loop"},         {"duplicate", "clip_duplicate"}, {"reverse", "clip_reverse"},
    {"remove", "clip_remove"},     {"key_set", "key_set"},          {"key_erase", "key_erase"},
    {"keys_smooth", "keys_smooth"}, {"key_interpolation", "key_interpolation"},
    {"seamless", "clip_seamless"},  {"mirror_pose", "clip_mirror_pose"}, {"offset_half", "clip_offset_half"},
};

constexpr RouterOp kMeshOps[] = {
    {"extrude", "mesh_extrude"},     {"inset", "mesh_inset"},           {"chamfer", "mesh_chamfer"},
    {"bevel", "mesh_bevel"},
    {"hinge", "mesh_hinge"},         {"loop_cut", "mesh_loop_cut"},     {"connect", "mesh_connect"},
    {"weld", "mesh_weld"},           {"collapse", "mesh_collapse"},     {"dissolve", "mesh_dissolve"},
    {"delete", "mesh_delete"},       {"cap", "mesh_cap"},               {"flip", "mesh_flip"},
    {"hard", "mesh_hard"},           {"soft", "mesh_soft"},             {"divide", "mesh_divide"},
    {"slice", "mesh_slice"},         {"detach", "mesh_detach"},         {"duplicate", "mesh_duplicate"},
    {"polygon", "mesh_polygon"},     {"bridge", "mesh_bridge"},         {"symmetrize", "mesh_symmetrize"},
    {"mirror", "mesh_mirror"},       {"planar", "mesh_planar"},         {"triangulate", "mesh_triangulate"},
    {"retriangulate", "mesh_retriangulate"}, {"to_quads", "mesh_to_quads"}, {"to_polygons", "mesh_to_polygons"},
    {"subdivide", "mesh_subdivide"}, {"smooth", "mesh_smooth"},           {"normals", "mesh_normals"},
};

constexpr Router kRouters[] = {
    {"node_edit", "Edit nodes and the rig",
     "Nodes (bones, helpers, attachments, lights, cameras, colliders) and their rig labels. Pick an `op`; each takes "
     "only its own arguments:\n"
     "- add {kind, name?, parent?, position?, rotate?}: position is document space (+X forward, +Y left, +Z up).\n"
     "- rename {node, name}; flags {node, hidden?, billboard?, dont_inherit_*?}\n"
     "- set_local {node, translate?, rotate?, scale?, space: local|world}: the REST pose; children follow.\n"
     "- link {nodes, parent?} (no parent: the root); remove {nodes}; mirror {nodes, axis: y} copies across a plane.\n"
     "- rig_detect {}; rig_set {nodes, role?, side?, limb?}; add_ik {}: IK stages for the rig's limbs.\n"
     "Nodes are handles (scene_query lists them). Rotations are degrees, Euler XYZ, or {\"quat\":[x,y,z,w]}. "
     "Warcraft III finds attachment points by name: use the game's (\"Hand Right Ref\", \"Origin Ref\", ...).",
     kNodeOps},
    {"material_set", "Edit materials and textures",
     "Materials and textures. Pick an `op`:\n"
     "- texture_add {path, replaceable?}: a game path such as Textures\\\\Footman.blp; replaceable 1 is team colour, "
     "2 team glow. Returns the texture's handle.\n"
     "- add {texture}: a material over a texture, in every Warcraft III profile the document carries.\n"
     "- assign {material, meshes}: the meshes wear it.\n"
     "- layer {material, layer?, texture?, filter_mode?, alpha?, two_sided?, unshaded?, unfogged?}\n"
     "- rename {material, name}; remove {materials, replacement?}.\n"
     "Materials, meshes and textures are handles (scene_query lists them).",
     kMaterialOps},
    {"clip_edit", "Edit clips and keys",
     "Animations (sequences), global loops and their keys. Pick an `op`:\n"
     "- add {name, duration_ms, looping?, global?}: Warcraft III plays sequences by name: Stand, Walk, Attack, "
     "Death, Spell, Birth, Portrait...; variants add a suffix (\"Stand 2\", \"Attack Slam\").\n"
     "- rename {clip, name}; duration {clip, duration_ms, stretch?}; loop {clip, looping}; duplicate {clip, name}; "
     "reverse {clip}; remove {clip}\n"
     "- key_set {clip, node, ms, translate?, rotate?, scale?}: the values are the node's animation channels, in "
     "its parent's frame about its pivot; translate is an offset from the rest pose.\n"
     "- key_erase / keys_smooth {clip, node, ms?, channels?}; key_interpolation {node, channel, interpolation}.\n"
     "- seamless {clip, blend_ms?}: the last pose made the first; mirror_pose {clip, ms, nodes?}: the pose onto "
     "the other side; offset_half {clip, side}: one side half a cycle later (a walk from one leg's step).\n"
     "For whole poses use pose_key; to plant a hand or foot, ik_reach.",
     kClipOps},
    {"mesh_op", "Model: one editing tool",
     "One modelling tool over the selected elements, as one press of it: one undo step, its output selected. "
     "Every op takes mesh (handles; all meshes when absent), level (vertices, edges, borders, faces, meshes; each "
     "op has its own default) and where (select's clause, run first at that level), then its own arguments:\n"
     "- faces: extrude {amount, type?}, inset {amount}, hinge {angle_deg, hinge_near}, delete, flip, detach {to?}, "
     "duplicate, planar {axis?|origin+normal}\n"
     "- edges: chamfer {amount}, bevel {amount, segments?, profile?} (rounded: profile 0.5 round, 0.25 flat), "
     "loop_cut {near, segments?, slide?}, connect {segments?}, dissolve, hard, soft, "
     "divide {segments?}; borders: cap, bridge, extrude {amount}\n"
     "- vertices: weld {threshold?}, collapse, polygon\n"
     "- whole meshes: slice {origin, normal|axis, mode?}, symmetrize {axis?}, mirror {axis?, copy?, bones?}, "
     "triangulate, retriangulate, to_quads, to_polygons, subdivide {levels?, scheme?, creases?}, smooth "
     "{iterations?, factor?, scheme?}, normals {outside?, angle_deg?}\n"
     "Distances are model units (Warcraft III: a footman is about 100 tall). A refusal says why in the editor's "
     "words; nothing changes then. Example: {\"op\":\"extrude\",\"mesh\":\"Crate\",\"where\":{\"normal\":{\"dir\":"
     "[0,0,1]}},\"amount\":10}",
     kMeshOps},
};

constexpr DirectTool kDirect[] = {
    {"select", "select", "Select by query",
     "Set, add to or remove from the user's selection by a `where` clause instead of by number. One Undo restores "
     "the selection before it. where holds predicates that must all hold, and {\"all\":[..]}, {\"any\":[..]}, "
     "{\"not\":{..}} combine clauses.\n"
     "- target nodes / meshes: name (a glob), handles, kind (bone, helper, attachment, ...), role, side "
     "(left/right/centre), limb (arm/leg), material.\n"
     "- target vertices / edges / borders / faces (with mesh): normal {dir, within_deg=20}, position {axis, above|"
     "below}, in_box {min, max}, in_sphere {center, radius}, nearest {point, count}, loop|ring {near} (the edge "
     "nearest a point), grow|shrink {by, of:{clause}}, connected {clause}, material, section, bone_weight {bone, "
     "min}, side (left is +Y), border, selected, ids.\n"
     "Element ids belong to a topology_rev: any edit that changes a mesh's topology renumbers it, so prefer queries; "
     "pass topology_rev with ids and a stale one is refused.\n"
     "Example: {\"target\":\"faces\",\"mesh\":\"Crate\",\"where\":{\"all\":[{\"normal\":{\"dir\":[0,0,1]}},"
     "{\"position\":{\"axis\":\"z\",\"above\":20}}]}}"},
    {"selection_get", "selection_get", "Read the selection",
     "The user's current selection: node handles and their world bounds, meshes, element and skin-vertex counts, "
     "keys. Read it before acting on \"what the user selected\"."},
    {"transform", "transform", "Move, turn or scale",
     "Move, turn or scale in document space (+X forward, +Y left, +Z up): translate [x,y,z], rotate in degrees "
     "(Euler XYZ) or {\"quat\":[..]}, scale factors. One undo step.\n"
     "- target nodes, with nodes: their rest pose; children move with them. pivot: centre (default), each, origin, "
     "or point with pivot_point.\n"
     "- target vertices / edges / borders / faces: the selected elements (or where's, with mesh). pivot: centre, "
     "origin or point; space_node reads the numbers along that node's axes. scale may be one number."},
    {"mesh_info", "mesh_info", "Read meshes in numbers",
     "Per mesh: vertices, faces (triangles, quads, n-gons), bounds, parts, open edges (holes) and non-manifold "
     "edges counted over the welded surface, sections and their materials, UV sets, tangents, the bones its skin "
     "uses, the most influences a vertex has, unweighted vertices, and topology_rev. Read it before and after an "
     "edit to know what changed without a render."},
    {"uv_unwrap", "uv_unwrap", "Unwrap UVs",
     "Lay out a UV set (0 unless set names another) for whole meshes, then report the Check rows (overlapping, "
     "flipped, stretched, outside, no_map). One undo step.\n"
     "- method preset (default): character (seams from the skeleton, mirrored halves stacked), prop, or "
     "hard_surface (islands laid as rectangles). Refused when it would replace islands the file already placed, "
     "unless replace is true.\n"
     "- method seams: angle (angle_deg), skeleton or shape (detail 0..1) marks seams, or keep uses the marks there "
     "are; then Unwrap and Pack.\n"
     "- method project: shape plane | box | cylinder | sphere along axis fit | x | y | z.\n"
     "relax: passes of Relax after. Then validate {domains:[\"uv\"]} and render {shading:\"uv_checker\"}."},
    {"rig_build", "rig_build", "Build a skeleton",
     "Adds a skeleton from a template, in one undo step, then runs the rig detection and lists any bone it reads "
     "otherwise than the template means.\n"
     "- template: biped (pelvis, spine, chest, neck, head; arms with clavicle, upper, lower, hand; legs with "
     "thigh, shin, foot, toe), quadruped (fore- and hind legs with hocks, a tail), bird (wings, legs, tail), or chain "
     "(count joints from start to end).\n"
     "- landmarks: points by name on the LEFT side (+Y) or the centre line, e.g. {\"shoulder\":[0,18,95], "
     "\"wrist\":[0,40,95]}; the right side is mirrored. Every landmark left out is measured from the meshes' "
     "bounds, so give the ones the bounds cannot know: shoulder, elbow, wrist, hip, knee, ankle.\n"
     "Names follow Warcraft III's HD rigs (pelvis_bind_jnt, L_upr_arm_bind_jnt, bone_hand_left), and attachments "
     "are the game's (Origin Ref, Head Ref, Hand Left Ref, ...). Then skin with skin_auto and check with validate "
     "{domains:[\"rig\"]}."},
    {"skin_auto", "skin_auto", "Skin meshes to the bones",
     "Binds the meshes' vertices to the bones, as one undo step (the whole binding before and after).\n"
     "- heat (default): Pinocchio's bone heat over the surface, the usual choice for organic shapes. Runs as a job "
     "on a worker thread; with a progressToken you get progress, and job_status reports it if you stop waiting.\n"
     "- geodesic: distance through the volume, better where limbs touch the body.\n"
     "- envelope {preset: organic | mechanical | hybrid}: each bone's capsule measured and applied.\n"
     "- rigid_islands: each separate part wholly to its nearest bone (armour plates, props).\n"
     "Scope: mesh (handles) and where (vertices, as select reads them); every mesh when both are absent. Then "
     "validate {domains:[\"skin\"]}."},
    {"skin_op", "skin_op", "Edit skin weights",
     "One weight command over a vertex scope (mesh and/or where; every vertex of the meshes when where is absent):\n"
     "- rigid {bone}: those vertices wholly to the bone; set / add / scale {bone, value}; remove {bone};\n"
     "- normalize; prune {value}; limit {width: 4}; replace {bone, target}; smooth {value}; lock / unlock;\n"
     "- mirror {axis: y, positive: true}: one side written from the other (the whole model with no scope);\n"
     "- transfer {sources, max_distance}: weights taken from the nearest surface of other meshes.\n"
     "Locked vertices and bones are left as they are, and the result says how many."},
    {"pose_key", "pose_key", "Key a pose",
     "Keys several bones at one time of a clip, as one undo step: {\"clip\":\"Walk\",\"ms\":250,\"bones\":{"
     "\"L_leg_01_bind_jnt\":{\"rotate\":[0,-30,0]},\"bone_hand_left\":{\"translate\":[..]}}}.\n"
     "- space local (default): each value is the bone's channel in its parent's frame, about its pivot "
     "(rotate in degrees, Euler XYZ, or {quat}); translate is an offset from rest.\n"
     "- space world: rotate is the bone's world orientation and translate the world point its joint goes to.\n"
     "- mirror: the other side's bones get the mirrored values too.\n"
     "Document space: +X forward, +Y left, +Z up, so a leg swings forward by a negative turn about Y. Returns "
     "where each bone stands afterwards, in world space."},
    {"ik_reach", "ik_reach", "Reach with IK",
     "Puts a limb's End (a hand, a foot) at a world point by turning the limb, as Auto IK does, and keys it. "
     "plant {from_ms, to_ms} holds it at that point (or where it stood at from_ms) for every frame of the range: "
     "a foot planted through a step. Reports how far it still misses; a miss means the point is out of reach."},
    {"pose_query", "pose_query", "Read poses",
     "World positions and rotations (degrees) of nodes at times of a clip (ms, or frames evenly over it). "
     "foot_slide {node, from_ms, to_ms, height} measures how far a planted foot travels on the ground; "
     "loop_seam compares the last frame with the first. Read it after keying instead of guessing from a render."},
    {"mesh_create", "mesh_create", "Make a mesh",
     "Make a new mesh, bound whole to a bone (the first one unless bone names another).\n"
     "- primitive: box | plane | cylinder | cone | sphere, with size (box and plane: half-extents; round ones: "
     "[radius, radius, height]), sides, segments, at. Already UV'd, quads, hard-edged boxes. into: add it to a mesh "
     "as a shell instead.\n"
     "- primitive lathe: profile [[radius, height],..] turned about axis (z), with sides, angle_deg, caps, at: a "
     "vase, a barrel, a goblet, a torus (last point = first). Radius 0 makes a pole; wound outward either way.\n"
     "- arrays: positions [[x,y,z],..] and faces [[i,j,k,l],..] (counter-clockwise seen from outside; quads and "
     "n-gons welcome), uvs (per position or per corner), normals (per corner, else shaded by crease_angle_deg). "
     "Duplicated corners are welded into one surface; an index past the positions is refused and named.\n"
     "name and material are optional. Returns the mesh's handle. Then validate {domains:[\"mesh\"]} and render."},
};

/// A router's schema: `op`, and every property its commands take, the first
/// command's description of each winning. The command's own schema checks the
/// call again once `op` picks it.
json::Value RouterSchema(const Router& router, std::vector<std::string>& errors) {
    json::Value ops = json::Value::array();
    json::Value properties = json::Value::object();
    for (const RouterOp& op : router.ops)
        ops.push(json::Value::string(std::string(op.op)));
    json::Value opSchema = json::Value::object();
    opSchema.set("type", json::Value::string("string"));
    opSchema.set("enum", std::move(ops));
    properties.set("op", std::move(opSchema));
    for (const RouterOp& op : router.ops) {
        const commands::CommandSpec* spec = commands::Registry().Get(op.command);
        if (!spec) {
            errors.push_back(std::string(router.tool) + ": op " + std::string(op.op) + " names no command " +
                             std::string(op.command));
            continue;
        }
        const json::Value* props = spec->schema.find("properties");
        for (usize i = 0; props && i < props->size(); ++i) {
            const json::Member& member = props->memberAt(i);
            if (properties.find(member.key))
                continue;
            // The union drops a member's `required`-ness and range: the command
            // re-checks both, and a merged range would describe neither.
            json::Value loose = json::Value::object();
            if (const json::Value* type = member.value.find("type"))
                loose.set("type", *type);
            if (const json::Value* items = member.value.find("items"))
                loose.set("items", *items);
            if (const json::Value* values = member.value.find("enum"))
                loose.set("enum", *values);
            if (const json::Value* about = member.value.find("description"))
                loose.set("description", *about);
            properties.set(member.key, std::move(loose));
        }
    }
    json::Value schema = json::Value::object();
    schema.set("type", json::Value::string("object"));
    schema.set("properties", std::move(properties));
    json::Value required = json::Value::array();
    required.push(json::Value::string("op"));
    schema.set("required", std::move(required));
    schema.set("additionalProperties", json::Value::boolean(false));
    return schema;
}

} // namespace

std::span<const Router> Routers() {
    return kRouters;
}

const Router* FindRouter(std::string_view tool) {
    for (const Router& r : kRouters)
        if (r.tool == tool)
            return &r;
    return nullptr;
}

std::span<const DirectTool> DirectTools() {
    return kDirect;
}

const DirectTool* FindDirectTool(std::string_view tool) {
    for (const DirectTool& d : kDirect)
        if (d.tool == tool)
            return &d;
    return nullptr;
}

std::vector<ToolDef> BuildExtendedTools() {
    std::vector<ToolDef> out;
    for (const commands::CommandSpec& spec : commands::Registry().All()) {
        ToolDef t;
        t.name = "cmd_" + spec.name;
        t.description = spec.summary + " (The registry command " + spec.name + "; one undo step.)";
        t.inputSchema = spec.schema;
        t.annotations = {spec.hints.readOnly, spec.hints.destructive, spec.hints.idempotent, false};
        t.mutates = !spec.hints.readOnly;
        out.push_back(std::move(t));
    }
    return out;
}

void AppendEditTools(std::vector<ToolDef>& out, std::vector<std::string>& errors) {
    for (const std::string& e : commands::Registry().Errors())
        errors.push_back("registry: " + e);

    for (const DirectTool& direct : kDirect) {
        const commands::CommandSpec* spec = commands::Registry().Get(direct.command);
        if (!spec) {
            errors.push_back(std::string(direct.tool) + " names no command");
            continue;
        }
        ToolDef t;
        t.name = std::string(direct.tool);
        t.title = std::string(direct.title);
        t.description = std::string(direct.description);
        t.inputSchema = spec->schema;
        t.annotations = {spec->hints.readOnly, spec->hints.destructive, spec->hints.idempotent, false};
        t.mutates = !spec->hints.readOnly;
        t.alwaysLoad = direct.tool == "select" || direct.tool == "selection_get";
        // Per-mesh and per-frame rows, which a large model runs past the default cap.
        if (direct.tool == "mesh_info" || direct.tool == "pose_query")
            t.maxResultChars = 200000;
        out.push_back(std::move(t));
    }
    for (const Router& router : kRouters) {
        ToolDef t;
        t.name = std::string(router.tool);
        t.title = std::string(router.title);
        t.description = std::string(router.description);
        t.inputSchema = RouterSchema(router, errors);
        t.annotations = {false, true, false, false};
        t.mutates = true;
        out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "history";
        t.title = "Undo, redo and checkpoints";
        t.description =
            "The undo journal, as your calls see it. Every call you make is ONE step labelled \"MCP: <tool>\".\n"
            "- undo / redo {steps?}: step back or forward through your own calls. A step the user made is not "
            "touched unless include_user is true.\n"
            "- checkpoint: returns an id for where the journal is now.\n"
            "- restore {checkpoint}: undo back to it; refused when the user has edited since.\n"
            "- list {count?}: the last steps, yours and the user's, newest first.";
        t.annotations = {false, true, false, false};
        t.mutates = true;
        t.alwaysLoad = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "action":{"type":"string","enum":["undo","redo","checkpoint","restore","list"]},
            "steps":{"type":"integer","minimum":1,"maximum":100,"default":1},
            "include_user":{"type":"boolean","default":false},
            "checkpoint":{"type":"string"},
            "count":{"type":"integer","minimum":1,"maximum":100,"default":10}},
            "required":["action"],"additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "edit_batch";
        t.title = "Run several edits as one step";
        t.description =
            "Runs up to 256 operations as ONE undo step, with no rebuild between them. Each op is "
            "{\"tool\": \"node_edit\", \"args\": {\"op\": \"add\", ...}} for a curated editing tool, or "
            "{\"command\": \"node_add\", \"args\": {...}} for any registry command (command_find lists them). "
            "Give an op an \"id\" and a later op's argument string \"$id.path\" is replaced by that op's result "
            "at path, e.g. \"$hip.handle\".\n"
            "atomic (default true): the first failure undoes every op. dry_run: runs them, reports what changed, "
            "and undoes all of it.\n"
            "Example: {\"ops\":[{\"id\":\"hip\",\"tool\":\"node_edit\",\"args\":{\"op\":\"add\",\"kind\":\"bone\","
            "\"name\":\"Hip\",\"position\":[0,0,40]}},{\"tool\":\"node_edit\",\"args\":{\"op\":\"add\",\"kind\":"
            "\"bone\",\"name\":\"Spine\",\"parent\":\"$hip.handle\",\"position\":[0,0,60]}}]}";
        t.annotations = {false, true, false, false};
        t.mutates = true;
        t.alwaysLoad = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "ops":{"type":"array","minItems":1,"maxItems":256,"items":{"type":"object","properties":{
              "id":{"type":"string"},"tool":{"type":"string"},"command":{"type":"string"},
              "args":{"type":"object"}},"additionalProperties":false}},
            "atomic":{"type":"boolean","default":true},
            "dry_run":{"type":"boolean","default":false}},
            "required":["ops"],"additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "doc_new";
        t.title = "New document";
        t.description =
            "Opens a new, empty model in its own tab, in Edit Mode, and makes it the active document. profile: "
            "wc3_classic (default: an .mdx every Warcraft III build reads), wc3_reforged (HD materials), or generic. "
            "Add meshes with mesh_create and nodes with node_edit; doc_save writes it.";
        t.annotations = {false, false, false, false};
        t.mutates = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "name":{"type":"string","maxLength":79},
            "profile":{"type":"string","enum":["wc3_classic","wc3_reforged","generic"],"default":"wc3_classic"}},
            "additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "doc_open";
        t.title = "Open a document";
        t.description =
            "Opens a model file (.mdx, .mdl, .wem, .m3, .m2, .gltf/.glb, .fbx, .obj) or a path inside an opened "
            "game storage in a new tab, makes it active, and enters Edit Mode. Converting to the editor's document "
            "keeps every mesh and node as the file has them unless optimize is true. Only Warcraft III Classic, "
            "Reforged and Generic documents are editable; others open for rendering.";
        t.annotations = {false, false, false, true};
        t.mutates = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "path":{"type":"string","minLength":1},
            "optimize":{"type":"boolean","default":false}},
            "required":["path"],"additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "doc_save";
        t.title = "Save or export the document";
        t.description =
            "Writes the active document. The format follows the extension: .wem (the editor's own, lossless; "
            "Save goes there afterwards), .mdx / .mdl (Warcraft III, as the profile being edited), .m3, .gltf/.glb, "
            ".fbx, .obj. Writes only inside allowed folders: the document's own, and those the user allowed. "
            "Returns the exporter's report; run validate {domains:[\"export:wc3\"]} first.";
        t.annotations = {false, true, false, false};
        t.mutates = true;
        t.requiresUserInteraction = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "path":{"type":"string","minLength":1},
            "textures":{"type":"boolean","default":true,"description":"Write the textures beside the model."}},
            "required":["path"],"additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "validate";
        t.title = "Check the document";
        t.description =
            "Checks the active document and says what is wrong, in numbers and sentences, without changing it. Run "
            "it after each stage, then render.\n"
            "- mesh: the document's validator to its profile's limits, and per mesh the welded surface: holes (open "
            "edges), non-manifold edges, unweighted vertices.\n"
            "- uv: the UV Check rows: overlapping, flipped, stretched, outside the square, no map (set: which UV "
            "set).\n"
            "- rig: names over 79 bytes, duplicate names, unlabelled top bones, no Body, attachment names the game "
            "does not look for.\n"
            "- skin: unskinned, unnormalised and over-limit points, non-bone influences, seam twins that disagree, "
            "and cross-side leaks (a left vertex weighted to a right bone).\n"
            "- anim: empty clips, keys past the end, loop seams, sequence names the game plays, the 255 cap.\n"
            "- export:wc3 (or export:wc3_classic, export:wc3_reforged): writes the .mdx to a scratch file, without "
            "textures, reports the exporter's diagnostics, and deletes it.\n"
            "ok is true when no domain found an error.";
        t.annotations = {true, false, true, false};
        t.alwaysLoad = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "domains":{"type":"array","items":{"type":"string"},"minItems":1,"description":"mesh, uv, rig, skin, anim, export:wc3, export:wc3_classic, export:wc3_reforged."},
            "mesh":{"description":"A mesh handle or a list; every mesh when absent."},
            "set":{"type":"integer","minimum":0,"maximum":7}},
            "required":["domains"],"additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "texture_import";
        t.title = "Bring in a texture";
        t.description =
            "Writes a texture file the model can read and adds it to the document, in one undo step.\n"
            "- source file {path}: a picture on disk (.png, .tga, .jpg, .bmp, .dds, .blp).\n"
            "- source colour {colour} or gradient {colour, colour_to, direction?}: a flat or graded picture of size "
            "[w, h] (default 64x64). Colours are [r, g, b] or [r, g, b, a], 0 to 1.\n"
            "Each side must be a power of two, 4096 at most; anything else is refused with the nearest sizes named. "
            "Classic documents get BLP1, Reforged ones DDS (BC1, or BC3 with alpha), unless name ends in the other. "
            "name is the path the model stores (default Textures/<stem>), under the document's folder; a new "
            "document needs folder (one the agent may write into), and doc_save the model there. material puts it "
            "on that material's first layer; new_material makes one over it.";
        t.annotations = {false, false, false, false};
        t.mutates = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "source":{"type":"string","enum":["file","colour","gradient"]},
            "path":{"type":"string","description":"source file: the picture on disk."},
            "colour":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":4},
            "colour_to":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":4},
            "direction":{"type":"string","enum":["vertical","horizontal"],"default":"vertical"},
            "size":{"type":"array","items":{"type":"integer","minimum":1,"maximum":4096},"minItems":2,"maxItems":2},
            "name":{"type":"string","description":"The path the model stores, e.g. Textures/Crate.blp."},
            "folder":{"type":"string","description":"A new document's folder: where name is written under."},
            "material":{"type":"string","description":"A material handle: its first layer wears the texture."},
            "new_material":{"type":"boolean","default":false}},
            "additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "asset_find";
        t.title = "Find game files";
        t.description =
            "Searches the names in the open game storage (the game of the model last opened; Warcraft III by "
            "default): every word of query must match, case-insensitive; * and ? glob; a leading - excludes. kind "
            "narrows to textures or models. The first search lists the storage, which takes a few seconds. The "
            "paths go straight into material_set texture_add {path} or doc_open {path}.\n"
            "Example: {\"query\":\"footman\",\"kind\":\"texture\"}";
        t.annotations = {true, false, true, true};
        if (SetSchema(t, R"({"type":"object","properties":{
            "query":{"type":"string","minLength":1},
            "kind":{"type":"string","enum":["texture","model","any"],"default":"any"},
            "game":{"type":"string","enum":["wc3","wow","sc2","d3"]},
            "limit":{"type":"integer","minimum":1,"maximum":500,"default":50}},
            "required":["query"],"additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "job_status";
        t.title = "Long jobs";
        t.description =
            "The long calls of this session (a heat skin, a geodesic skin, the first asset_find): each one's state (running, done, "
            "failed), progress and result. A job's call answers when it ends; use this if you stopped waiting.";
        t.annotations = {true, false, true, false};
        if (SetSchema(t, R"({"type":"object","properties":{"job":{"type":"string"}},"additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "command_find";
        t.title = "Find editor commands";
        t.description =
            "Searches the editor's command registry: every editing verb, including those no curated tool fronts. "
            "query matches words in names and summaries; name returns one command with its full argument schema. "
            "Run one with command_run, or inside edit_batch.";
        t.annotations = {true, false, true, false};
        t.alwaysLoad = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "query":{"type":"string"},"name":{"type":"string"},
            "limit":{"type":"integer","minimum":1,"maximum":100,"default":20}},
            "additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "command_run";
        t.title = "Run an editor command";
        t.description =
            "Runs one registry command by name with its arguments (command_find {name} shows its schema). One undo "
            "step, as every call.";
        t.annotations = {false, true, false, false};
        t.mutates = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "name":{"type":"string","minLength":1},"args":{"type":"object"}},
            "required":["name"],"additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "docs_search";
        t.title = "Search the manual";
        t.description =
            "Searches the editor's manual (the whiteout://manual/* resources): conventions, workflows and Warcraft "
            "III rules. Returns the matching sections. Read whiteout://manual/overview first.";
        t.annotations = {true, false, true, false};
        if (SetSchema(t, R"({"type":"object","properties":{"query":{"type":"string","minLength":1}},
            "required":["query"],"additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
}

} // namespace whiteout::flakes::mcp
