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
    {"add_ik", "ik_add_from_rig"}, {"copy", "node_copy"},       {"set", "record_set", R"({"record":{"kind":"node"}})"},
    {"profiles", "profile_masks"},
    {"groups", "group_list"},    {"group", "group_create"},     {"group_rename", "group_rename"},
    {"group_attach", "group_attach"}, {"group_detach", "group_detach"}, {"ungroup", "group_ungroup"},
    {"group_display", "group_display"},
};
constexpr RouterOp kMaterialOps[] = {
    {"texture_add", "texture_add"}, {"add", "material_add"},       {"assign", "material_assign"},
    {"layer", "material_layer"},    {"rename", "material_rename"}, {"remove", "material_remove"},
    {"layer_add", "material_layer_add"}, {"layer_duplicate", "material_layer_duplicate"},
    {"layer_remove", "material_layer_remove"}, {"layer_move", "material_layer_move"},
    {"shader", "material_shader"},  {"stock_slot", "material_stock_slot"},
    {"texture_animation", "material_texture_animation"}, {"fresnel", "material_fresnel"},
    {"copy", "material_copy"},
    {"texture_loop", "material_texture_loop"}, {"texture_loop_numbered", "material_texture_loop_numbered"},
    {"texture_set_clear", "material_texture_set_clear"}, {"texture_set_replace", "material_texture_set_replace"},
    {"add_to_profile", "material_add_to_profile"}, {"set", "record_set", R"({"record":{"kind":"material"}})"},
    {"texture_set", "record_set", R"({"record":{"kind":"texture"}})"}, {"texture_copy", "texture_copy"},
    {"texture_remove", "texture_remove"},
};
constexpr RouterOp kClipOps[] = {
    {"add", "clip_add"},           {"rename", "clip_rename"},       {"duration", "clip_duration"},
    {"loop", "clip_loop"},         {"duplicate", "clip_duplicate"}, {"reverse", "clip_reverse"},
    {"remove", "clip_remove"},     {"key_set", "key_set"},          {"key_erase", "key_erase"},
    {"keys_smooth", "keys_smooth"}, {"key_interpolation", "key_interpolation"},
    {"seamless", "clip_seamless"},  {"mirror_pose", "clip_mirror_pose"}, {"offset_half", "clip_offset_half"},
    {"from_pose", "clip_from_pose"}, {"copy_pose", "clip_copy_pose"}, {"mirror", "clip_mirror"},
    {"reduce", "clip_reduce"},      {"event_add", "event_add"},      {"event_move", "event_move"},
    {"event_remove", "event_remove"}, {"set", "record_set", R"({"record":{"kind":"clip"}})"},
    {"swap", "clip_swap"},          {"move", "clip_move"},          {"fit_curves", "clip_fit_curves"},
    {"bake_curves", "clip_bake_curves"},
};

constexpr RouterOp kMeshOps[] = {
    {"extrude", "mesh_extrude"},     {"inset", "mesh_inset"},           {"chamfer", "mesh_chamfer"},
    {"bevel", "mesh_bevel"},           {"poke", "mesh_poke"},
    {"hinge", "mesh_hinge"},         {"loop_cut", "mesh_loop_cut"},     {"connect", "mesh_connect"},
    {"weld", "mesh_weld"},           {"collapse", "mesh_collapse"},     {"dissolve", "mesh_dissolve"},
    {"delete", "mesh_delete"},       {"cap", "mesh_cap"},               {"flip", "mesh_flip"},
    {"hard", "mesh_hard"},           {"soft", "mesh_soft"},             {"divide", "mesh_divide"},
    {"slice", "mesh_slice"},         {"detach", "mesh_detach"},         {"duplicate", "mesh_duplicate"},
    {"array", "mesh_array"},
    {"polygon", "mesh_polygon"},     {"bridge", "mesh_bridge"},         {"symmetrize", "mesh_symmetrize"},
    {"symmetry", "mesh_symmetry"},
    {"mirror", "mesh_mirror"},       {"planar", "mesh_planar"},         {"triangulate", "mesh_triangulate"},
    {"retriangulate", "mesh_retriangulate"}, {"to_quads", "mesh_to_quads"}, {"to_polygons", "mesh_to_polygons"},
    {"subdivide", "mesh_subdivide"}, {"smooth", "mesh_smooth"},           {"normals", "mesh_normals"},
    {"lattice", "mesh_lattice"},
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
     "- copy {nodes}: copies where they stand; profiles {profile, nodes, on}: in a profile or left out.\n"
     "- set {record: {node}, fields}: any field as record_get reads it: an emitter's payload, a light's colour, a "
     "collision shape's size.\n"
     "- groups {}; group {nodes, name?}: named node groups, as 3ds Max's (Group001...); group_rename {group, name}; "
     "group_attach {group, nodes}; group_detach {nodes}; ungroup {group}; group_display {group, hidden?, frozen?, "
     "see_through?}: view state, as Hide is.\n"
     "Nodes are handles (scene_query lists them). Rotations are degrees, Euler XYZ, or {\"quat\":[x,y,z,w]}. "
     "Each game finds attachment points by name: use its own (\"Hand Right Ref\", \"Origin Ref\", ...; "
     "\"Ref_Hand Right\", \"Ref_Origin\", ... under StarCraft II and Heroes).",
     kNodeOps},
    {"material_set", "Edit materials and textures",
     "Materials and textures. Pick an `op`:\n"
     "- texture_add {path, replaceable?}: a game path such as Textures\\\\Footman.blp; replaceable 1 is team colour, "
     "2 team glow. Returns the texture's handle.\n"
     "- add {texture}: a material over a texture, in every Warcraft III profile the document carries.\n"
     "- assign {material, meshes}: the meshes wear it.\n"
     "- layer {material, layer?, texture?, filter_mode?, alpha?, two_sided?, unshaded?, unfogged?}\n"
     "- rename {material, name}; remove {materials, replacement?}.\n"
     "- layer_add {material, after?}; layer_duplicate / layer_remove {material, layer}; layer_move {material, layer, "
     "direction: up|down}; shader {material, layer?, shader: sd|hd|sd_on_hd|crystal}; stock_slot {material, layer?, "
     "slot}; texture_animation {material, layer?}: then track_edit keys its UVs.\n"
     "- texture_loop {material, layer?, slot?, frames: [{texture, ms?}], ms?}: frames looping on their own clock; "
     "texture_loop_numbered {material, layer?, slot?, first, count, ms?} appends Water0001, Water0002...; a keyed "
     "set is the texture keyed per clip (track_edit key, channel textureIndex, value a texture handle); "
     "texture_set_clear {material, layer?, slot?}; texture_set_replace {material, layer?, slot?, from, to}. slot is "
     "an HD layer's diffuse|normal|orm|emissive|team.\n"
     "- copy {material}; add_to_profile {material, profile}; set {record: {material}, fields}: the block as "
     "record_get reads it.\n"
     "- texture_set {record: {texture}, fields}; texture_copy {texture}; texture_remove {textures, replacement?}.\n"
     "Materials, meshes and textures are handles (scene_query lists them).",
     kMaterialOps},
    {"clip_edit", "Edit clips and keys",
     "Animations (sequences), global loops and their keys. Pick an `op`:\n"
     "- add {name, duration_ms, looping?, global?}: Warcraft III plays sequences by name: Stand, Walk, Attack, "
     "Death, Spell, Birth, Portrait...; variants add a suffix (\"Stand 2\", \"Attack Slam\").\n"
     "- rename {clip, name}; duration {clip, duration_ms, stretch?, trim?}; loop {clip, looping}; duplicate {clip, "
     "name}; reverse {clip}; remove {clip}; swap {clip, with}: what the two play, each keeping its name.\n"
     "- move {clip, to}: a clip to place `to` among its kind, animations or global loops (0 the first), the "
     "order every export writes them in.\n"
     "- key_set {clip, node, ms, translate?, rotate?, scale?}: the values are the node's animation channels, in "
     "its parent's frame about its pivot; translate is an offset from the rest pose.\n"
     "- key_erase / keys_smooth {clip, node, ms?, channels?}; key_interpolation {node, channel, interpolation, clip?}.\n"
     "- seamless {clip, blend_ms?}: the last pose made the first; mirror_pose {clip, ms, nodes?}: the pose onto "
     "the other side; offset_half {clip, side}: one side half a cycle later (a walk from one leg's step).\n"
     "- from_pose {name, from_clip, ms}; copy_pose {from_clip, from_ms, clip, ms, nodes?, mirror?}, or to: [{clip, "
     "ms}] in place of clip and ms for several places at once; mirror {clip, axis?}: the whole clip played by the "
     "other side; reduce {clips?, percent?}: the fewest keys within percent of the height.\n"
     "- fit_curves {clips?, nodes?, percent?, curve?, worth_percent?, refine?, dry_run?}: lines of keys lifted to curves "
     "within percent of the height (StarCraft II; Warcraft III, every clip at once); bake_curves {clips?, nodes?}: back to lines.\n"
     "- event_add {clip, node, ms}; event_move {clip, node, ms?, by_ms}; event_remove {clip, node, ms?}.\n"
     "- set {record: {clip}, fields}: a clip's fields as record_get reads them (moveSpeed, rarity, ...).\n"
     "For whole poses use pose_key; to plant a hand or foot, ik_reach.",
     kClipOps},
    {"mesh_op", "Model: one editing tool",
     "One modelling tool over the selected elements, as one press of it: one undo step, its output selected. "
     "Every op takes mesh (handles; all meshes when absent), level (vertices, edges, borders, faces, meshes; each "
     "op has its own default) and where (select's clause, run first at that level), then its own arguments:\n"
     "- faces: extrude {amount, type?, wall_uvs?}, inset {amount}, poke {height?, segments?, taper?, twist_deg?, bend_deg?, offset?}, hinge {angle_deg, hinge_near}, "
     "delete, flip, detach {to?}, duplicate, planar {axis?|origin+normal}, array {count?|spacing?, offset?|to "
     "(from?), angle?, scale?, trim?: {origin, normal}} (a row of copies, cut back to a slope)\n"
     "- edges: chamfer {amount}, bevel {amount, segments?, profile?} (rounded: profile 0.5 round, 0.25 flat), "
     "loop_cut {near, segments?, slide?}, connect {segments?}, dissolve, hard, soft, "
     "divide {segments?}; borders: cap; both: bridge {segments?, twist?, taper?} (level edges joins two border edges "
     "or runs of them), extrude {amount, type?, angle_deg?, segments?, curl_deg?, "
     "taper?, end?} (a strip on along the surface, stood up by angle_deg 90; end: cap or point)\n"
     "- vertices: weld {threshold?}, collapse, polygon\n"
     "- whole meshes: slice {origin, normal|axis, mode?, fill?}, symmetrize {axis?|axes?: [x, -y]|radial?: "
     "{axis?, count?, mirrored?}, from_positive?, origin?, normal?, uvs?, weld?, bones?}, symmetry {on?, and "
     "symmetrize's} (Live Symmetry: every edit after it mirrored), mirror {axis?, copy?, bones?}, "
     "triangulate, retriangulate, to_quads, to_polygons, subdivide {levels?, scheme?, creases?}, smooth "
     "{iterations?, factor?, scheme?}, normals {outside?, angle_deg?}, lattice {divisions?, moves: [{point: "
     "[i,j,k], by: [x,y,z]}]} (meshes or faces)\n"
     "Distances are model units (Warcraft III: a footman is about 100 tall). A refusal says why in the editor's "
     "words; nothing changes then. Example: {\"op\":\"extrude\",\"mesh\":\"Crate\",\"where\":{\"normal\":{\"dir\":"
     "[0,0,1]}},\"amount\":10}",
     kMeshOps},
};

// Physics (MCP_NEXT_PLAN.md 4.3): listed after every older tool, so a client's
// cached order keeps its prefix. Each `set` is record_set on a physics record.
constexpr std::string_view kPhysicsRecord = R"({"record":{"kind":"physics"}})";
constexpr RouterOp kBodyOps[] = {
    {"add", "physics_body_add"},           {"shape_add", "physics_body_shape_add"},
    {"shape_change", "physics_body_shape_change"}, {"shape_remove", "physics_body_shape_remove"},
    {"refit", "physics_body_refit"},       {"hull_add", "physics_body_hull_add"},
    {"hull_remove", "physics_body_hull_remove"}, {"scale", "physics_body_scale"},
    {"fit_bone_length", "physics_body_fit_bone_length"}, {"fit_points", "physics_body_fit_points"},
    {"state", "physics_body_state"},       {"material", "physics_body_material"},
    {"set", "record_set", kPhysicsRecord}, {"lock", "physics_lock"},
    {"mirror", "physics_mirror"},          {"remove", "physics_remove"},
    {"cloth_collider", "physics_body_cloth_collider"},
    {"anchor", "physics_body_anchor"},
};
constexpr RouterOp kJointOps[] = {
    {"connect", "physics_joint_connect"}, {"chain", "physics_joint_chain"},
    {"retype", "physics_joint_retype"},   {"range", "physics_joint_range"},
    {"from_animation", "physics_joint_from_animation"}, {"frame", "physics_joint_frame"},
    {"collide", "physics_joint_collide"}, {"set", "record_set", kPhysicsRecord},
    {"lock", "physics_lock"},             {"remove", "physics_remove"},
};
constexpr RouterOp kRigOps[] = {
    {"from_rig", "physics_rig_from_rig"},   {"build", "physics_rig_build"},
    {"plan", "physics_rig_plan"},           {"update", "physics_rig_update"},
    {"grow", "physics_rig_grow"},           {"add", "physics_rig_add"},
    {"remove", "physics_rig_remove"},       {"refit_all", "physics_rig_refit_all"},
    {"delete", "physics_rig_delete"},       {"setup", "physics_rig_setup"},
    {"from_stage", "physics_rig_from_stage"}, {"set", "record_set", kPhysicsRecord},
    {"balance_masses", "physics_rig_balance_masses"}, {"clear_overlaps", "physics_rig_clear_overlaps"},
    {"fix", "physics_rig_fix"},
    {"death_event", "physics_death_event_add"},
};
constexpr RouterOp kClothOps[] = {
    {"make", "physics_cloth_make"},     {"remake", "physics_cloth_remake"},
    {"delete", "physics_cloth_delete"}, {"pins", "physics_cloth_pins"},
    {"set", "record_set", kPhysicsRecord}, {"collider_add", "physics_cloth_collider_add"},
    {"collider_set", "record_set", kPhysicsRecord}, {"collider_remove", "physics_remove"},
    {"rename", "physics_cloth_rename"},
};
constexpr RouterOp kForceOps[] = {
    {"add", "physics_force_add"},     {"set", "physics_force_set"},     {"remove", "physics_force_remove"},
    {"spans", "physics_force_spans"}, {"world", "physics_force_world"},
};
constexpr RouterOp kSimOps[] = {
    {"switch", "physics_sim_switch"},     {"whole_clips", "physics_sim_whole_clips"},
    {"spans_remove", "physics_sim_spans_remove"}, {"settings", "physics_sim_settings"},
    {"apply_settings", "physics_sim_apply_settings"}, {"unbake", "physics_sim_unbake"},
    {"test", "physics_sim_test"},         {"bake", "physics_sim_bake"},
};

constexpr const char* kPhysicsNaming =
    "Records go by id (physics_query lists them); bones by handle. Name what an op acts on as bones, bodies, joints, "
    "rigs, colliders or cloths: a bone gives its bodies and the joints above them. Angles are degrees. symmetric: "
    "true restates the edit on the mirror side; the user's own Symmetric setting never applies to your calls. Each "
    "answer lists the records made and the Problems rows the call fixed or caused.";

constexpr Router kPhysicsRouters[] = {
    {"physics_body", "Physics bodies",
     "Rigid bodies on bones. Pick an `op`:\n"
     "- add {bones, kind?, from: fit|stated|mesh}: fit (default) fits each bone's skin; stated {kind, radius, length, "
     "halfExtents, points, translate, rotate} is one shape to the number in the bone's frame; mesh fits points or "
     "mesh+where. The form: material (a StarCraft II preset's id or name), state, join (to the body above), "
     "joint_kind, range, pivot, collide, separate.\n"
     "- shape_add / shape_change {body, shape?, kind}; shape_remove {body, shape}; refit {bones|bodies, or body+shape}; "
     "hull_add {body, shape, points|mesh+where}; hull_remove {body, shape, point}\n"
     "- scale {bodies, factor}; fit_bone_length; fit_points {points}; state {state: dynamic|follows|static|inherit}; "
     "material {material}\n"
     "- set {record: {id}, fields}: any field as physics_query reads it, through record_set.\n"
     "- lock {locked}, mirror {axis}, remove; cloth_collider {body, shape, on}.\n",
     kBodyOps},
    {"physics_joint", "Physics joints",
     "Joints between bodies. Pick an `op`:\n"
     "- connect {a, b}: each {\"bone\": h} or {\"body\": id}; a bone with no body is fitted one. The higher one holds, "
     "and the pair joins a ragdoll. chain {bones|bodies}: each joined to its nearest named one above.\n"
     "- retype {joints, kind: coneTwist|revolute|spherical|weld|prismatic|distance}; range {preset: stiff|normal|loose|"
     "free|by_role}; from_animation {clips?, margin_deg?}: the range the animation uses.\n"
     "- frame {frame_op: pivot_on_child|pivot_on_parent|pivot_at_contact|axis_along_bone|axis_across_bend|"
     "axis_of_holder|axis_of_held|turn_about_bone|turn_about_up|flip|reset_to_rig}, or {joint, in_holder}.\n"
     "- collide {collide}; set {record: {id}, fields} (cone, lower, upper in degrees; a prismatic's limits are "
     "distances); lock; remove.\n",
     kJointOps},
    {"physics_rig", "Ragdolls and setups",
     "Ragdolls: rigs of bodies that fall together. Pick an `op`:\n"
     "- from_rig {name?}: the figure the rig labels, the default recipe, on death. build {bones?, recipe?, start?, "
     "name?}: the recipe's torso, head, limbs and props' shapes, tightness, thickness, range. plan {rig?, bones?, "
     "recipe?}: what build or update would do, changing nothing. update {rig, bones?, recipe?}; grow; add / remove "
     "{rig, bones}; refit_all {rig}; delete {rig}.\n"
     "- setup {bones, kind: hinged_part|hanging_chain|swinging_prop|welded_prop|debris|static_collider}: a plume, a "
     "tail or a chain is a hanging_chain; a sword or a shield a welded_prop.\n"
     "- from_stage {stage}; set {record: {id}, fields} (name, start, recipe).\n"
     "- balance_masses / clear_overlaps {rigs|bodies}; fix {problem}: a Problems row's fix, by its index in "
     "physics_query {what: problems}.\n"
     "- death_event {}: StarCraft II and Heroes: Evt_Simulate at 67 ms in each Death clip that has none, what "
     "lets the model's own bodies go in Death.\n",
     kRigOps},
    {"physics_cloth", "Cloth",
     "Cloth simulated over a cage. Pick an `op`:\n"
     "- make {mesh, where (faces, as select reads them) | section, cage_where?, recipe?}: a cloth of those faces, "
     "pinned where they are skinned to the body. remake {cloth, recipe?, mesh+where?}; delete {cloth}.\n"
     "- pins {cloth, vertices | above (a share of the cage's height: 0.9 the top tenth) | bones+share, free?}.\n"
     "- set {record: {id}, fields}: density, damping, stretch and bend stiffness, gravity, the StarCraft II block.\n"
     "- collider_add {bones, collider?}: a capsule fitted on each bone, or one stated {kind, radius, length, "
     "translate, rotate}; offered to every cloth. collider_set {record: {id}, fields}; collider_remove {colliders}.\n",
     kClothOps},
    {"physics_force", "Force fields",
     "Force fields: nodes at the model's root, tied to no bone, that push bodies on shared channels. Pick an `op`:\n"
     "- add {kind: directional|radial|drag|vortex, volume: sphere|cylinder|box|hemisphere|cone, strength_g, bone?, "
     "translate, rotate, fields?}; set {node, fields}; remove {node}.\n"
     "- spans {node, clip, verb: on|off|pulse|clear, ms, end_ms?}: when it pushes in a clip.\n"
     "- world {clip, force: wind|blast, ms}: a wind or a blast in the clip's bake.\n",
     kForceOps},
    {"physics_sim", "Simulate, test and bake",
     "Which bodies the simulation owns in a clip, and baking it. Pick an `op`:\n"
     "- switch {clip, ms, verb: on|off|toggle, bodies|rigs|bones}: dynamic or Ragdoll now from ms; off hands back "
     "to the animation with a blend. whole_clips {switches: [{clip, on}], bodies?, rigs?, cloths?, force_fields?}.\n"
     "- spans_remove {clip, spans}; settings {clip, fields}: the clip's bake settings; apply_settings {from, to}; "
     "unbake {clip}.\n"
     "- test {start: rest|death|clip, clip?, seconds?, drop?, tilt_x_deg?, tilt_y_deg?, floor?, wind?, blast?, loop?, "
     "ragdolls?: let_go|as_animated|whole_model}: the "
     "Test, headless and measured: when it settled, how far joints opened and went past their limits, overlaps, "
     "bodies below the floor. Changes nothing. render: true adds a strip of that run (frames, view: left by "
     "default) in clay, the bodies and joints drawn over each tile.\n"
     "- bake {clips?}: the clips' physics into their keys, as a job with progress; job_status reports it.\n",
     kSimOps},
};


// The other workspaces (MCP_NEXT_PLAN.md 5.1-5.8): listed after physics, for
// the same reason.
constexpr std::string_view kStageRecord = R"({"record":{"kind":"stage"}})";
constexpr std::string_view kCopyKeys = R"({"copy":true})";
constexpr RouterOp kTrackOps[] = {
    {"key", "track_key"},           {"erase", "track_erase"},       {"animate", "track_animate"},
    {"tangents", "key_tangents"},   {"tcb", "key_tcb"},             {"move", "keys_move"},
    {"copy", "keys_move", kCopyKeys}, {"scale", "keys_scale"},      {"flatten", "keys_flatten"},
    {"linearize", "keys_linearize"}, {"default", "track_default"},  {"clear", "track_clear"},
};
constexpr RouterOp kStageOps[] = {
    {"add", "stage_add"},           {"set", "record_set", kStageRecord}, {"remove", "stage_remove"},
    {"source_add", "stage_source_add"}, {"source_remove", "stage_source_remove"},
    {"capture_offset", "stage_capture_offset"}, {"ik_from_rig", "stage_ik_from_rig"},
};
constexpr RouterOp kProfileOps[] = {
    {"add", "profile_add"},           {"remove", "profile_remove"},   {"activate", "profile_activate"},
    {"make_main", "profile_activate"}, {"masks", "profile_masks"},   {"lod_export", "profile_lod_export"},
    {"convert", "profile_convert"},
};
constexpr RouterOp kReposeOps[] = {
    {"tpose", "tpose_solve"},  {"mirror", "tpose_mirror"}, {"straighten", "tpose_straighten"},
    {"reset", "repose_reset"}, {"lock", "repose_lock"},    {"zero", "repose_zero"},
    {"turn", "repose_turn"},
};
constexpr RouterOp kUvOps[] = {
    {"project", "uv_project"}, {"set_add", "uv_set_add"}, {"set_remove", "uv_set_remove"},
};
constexpr RouterOp kSkinOps[] = {
    {"new_part", "skin_new_part"},           {"paste", "skin_paste"},
    {"soften", "skin_soften"},               {"mirror_from", "skin_mirror_from"},
    {"mirror_override", "skin_mirror_override"}, {"test_pose", "skin_test_pose"},
    {"clear_envelope", "skin_clear_envelope"}, {"classic", "skin_classic"},
};
constexpr RouterOp kSceneOps[] = {
    {"rescale", "scene_rescale"},   {"place", "scene_place"},       {"portrait", "scene_portrait"},
    {"extents", "model_extents"},   {"mesh_merge", "mesh_merge"},   {"mesh_remove", "mesh_remove"},   {"mesh_boolean", "mesh_boolean"},
    {"merge", "scene_merge"},       {"retopo", "mesh_retopo"},     {"fracture", "scene_fracture"},
    {"unfracture", "scene_unfracture"},
};

constexpr RouterOp kSoftOps[] = {
    {"query", "soft_query"},           {"make", "soft_make"},               {"remake", "soft_remake"},
    {"set", "soft_set"},               {"remove", "soft_remove"},           {"fold_weights", "soft_fold_weights"},
    {"paint", "soft_paint"},           {"effect_add", "soft_effect_add"},   {"effect_set", "soft_effect_set"},
    {"effect_remove", "soft_effect_remove"}, {"span", "soft_span"},         {"bake", "soft_bake"},
    {"unbake", "soft_unbake"},         {"swings", "soft_swings"},           {"to_bones", "soft_to_bones"},
    {"quick_start", "soft_quick_start"}, {"drip_remake", "soft_drip_remake"}, {"link", "soft_link"},
    {"kick", "soft_kick"},             {"colliders", "soft_colliders"},     {"sites", "soft_sites"},
    {"split", "soft_split"},           {"region", "soft_region"},
};

constexpr Router kWorkspaceRouters[] = {
    {"soft_body", "Soft bodies",
     "The Workshop's Soft Body: points made soft, moved by lumps that effects drive. Nothing shows until a clip "
     "is baked: set, bake, render. whiteout://manual/soft has the units and a recipe. Pick an `op`:\n"
     "- query: the bodies, lumps, effects and spans.\n"
     "- make {bones | materials | meshes | selection | model, name?, blend?, detail?, copy_all?}; remake {body?, "
     "same}; region {body?, mode: add|remove|set, meshes | bones..}: its points, effects kept; set {body?, name}; "
     "remove; split; paint {body?, value, mode?}; fold_weights {body?, under?, dry_run?}.\n"
     "- make/remake take riders_meshes / riders_materials: parts that ride rigidly.\n"
     "- link {body?, dry_run?}: loose bones linked to the bone they share most skin with.\n"
     "- effect_add {body?, kind: inflate|bulge|jiggle|squash_stretch|wobble|blobify|drip|melt|ripple, fields?}; "
     "effect_set {body?, effect?, fields?, before?}; effect_remove {body?, effect?}. fields: the effect's record "
     "fields as query reads them; a choice by name, a bone by handle, place {point: [x,y,z], radius?} is the face "
     "nearest a point. A jiggle's are in jiggle {looseness, bounce, weight, holdShape, keepVolume, limit}.\n"
     "- kick {body?, add | kick, place?, direction?, strength?, clip?, at?, remove?}: a Jiggle's kick. colliders "
     "{body?, colliders | all}: what it meets.\n"
     "- A drip adds strands (bones and a mesh); drip {preset, sites, spacing, toGround, length, speed, thickness, "
     "sway, pull, pinchEvery}. drip_remake builds them again; sites {body?, sites | auto} sets where they hang.\n"
     "- swings {body?, bones, on? | reset}: which bones used as they are swing.\n"
     "- to_bones {}: the lumps made real bones, one way. It bakes first.\n"
     "- quick_start {body?, start: jelly_belly | slime | balloon | cartoon_bounce | melt_away | heartbeat | water_elemental "
     "| slime_on_skeleton}: effects and clips at once.\n"
     "- span {body?, effect?, clip | clips | every, from?, to?, ease_in?, ease_out?, add?, clear?}: where an effect "
     "acts, in seconds.\n"
     "- bake {clips?, all?, dry_run?}: into the clips' keys, as a job; with none, those needing it. unbake likewise.\n",
     kSoftOps},
    {"track_edit", "Key any animated track",
     "The keys of any animated track, not only a node's translate, rotate and scale: a node's visibility, a "
     "material layer's alpha, colour or texture, a light's intensity, a section's alpha, a physics switch. target "
     "names the track as scene_query {kind: tracks} lists it: {node, channel}, {material, layer?, profile?, "
     "channel}, {mesh, section?, channel} or {physics: id, channel}. Pick an `op`:\n"
     "- key {clip, ms, target, value, on_curve?}: value is the track's own: a number (alpha 0-1, visibility 0 or "
     "1), [r,g,b] from 0 to 1, a rotation in degrees, a texture's handle for a layer's textureIndex.\n"
     "- erase {clip, target | node+channels, ms?}; animate {clip, target, controller: step|linear|hermite|tcb|"
     "bezier}\n"
     "- tangents {clip, ms, target, in, out}; tcb {clip, ms, target, tension, continuity, bias}\n"
     "- move / copy {clip, target | node, ms?, by_ms}; scale {clip, target | node, ms?, what: time|value, factor, "
     "pivot_ms?}; flatten / linearize {clip, target | node, ms?}: a Hermite or Bezier track's tangents.\n"
     "- default {target, value, name_contains?, replace?}: one value held through every animation, or those "
     "whose name contains a word (\"Alternate\"); an animation whose keys change the value keeps them unless "
     "replace.\n"
     "- clear {target, clip? | name_contains?}: every key of the track erased, in every clip (it then plays its "
     "rest), in one clip, or in the animations whose name contains a word.\n"
     "Events (a sound, a splat) are clip_edit's event_add.",
     kTrackOps},
    {"stage_edit", "Constraints and IK stages",
     "Pose stages: constraints, IK and physics stages that pose nodes over the animation, in order. Pick an "
     "`op`:\n"
     "- add {kind: position|orientation|look_at|link|limb_ik|chain_ik|spline_ik|rope_ik|aim_ik|spring|ragdoll|"
     "cloth, "
     "driven, sources?, name?}: a constraint drives one node from its sources; limb_ik drives upper, lower and "
     "end toward a goal (sources: goal, then pole); spline_ik lays a chain along the curve through its control "
     "points (sources: goal, then the others, top first); chain_ik drives a chain to a goal, and through a control "
     "per joint held if it has any; rope_ik hangs a chain as a rope from its top to a goal, a control pulling its "
     "middle joint (sources: goal, then that control; `up` is the way it hangs away from); aim_ik turns its "
     "joints so the last looks at its source. Every IK stage's `give` {mode: rigid|stretch|spring, stretchMost, "
     "stiffness, damping, gravity} says whether its bones keep their length, lengthen to reach (an Aim's above "
     "its end toward its target) or spring after that shape, stepped as physics. command_run's "
     "ik_goal_add and "
     "aim_add make IK with its controls.\n"
     "- set {record: {stage}, fields}: any field as record_get reads a stage (enabled, axis, up, keepOffset, "
     "stiffness, ...). Its weight over time is a track: track_edit key {target: {node, channel: stageWeight}}.\n"
     "- remove {stage}; source_add {stage, node?} (none: the world, on a Link); source_remove {stage, source | "
     "node}; capture_offset {stage}; ik_from_rig {goal_name?}: Limb IK for every limb the rig names.\n"
     "A stage is named by its index or name (scene_query {kind: stages}).",
     kStageOps},
    {"profile_edit", "Profiles",
     "The profiles a document carries (wc3_reforged, wc3_definitive, wc3_classic, generic, sc2, heroes): one file "
     "each, edited one at a time. wc3_definitive is wc3_reforged with its textures read from the Definitive Edition "
     "art tier; heroes is the sc2 model written for Heroes of the Storm. "
     "Pick an `op`:\n"
     "- add {profile, from?}: derived from one it carries; remove {profile}; activate (or make_main) {profile}: "
     "edit it now, and it is the one the file opens as.\n"
     "- convert {profile}: wc3_reforged renamed wc3_definitive, or back, and sc2 renamed heroes, or back, with "
     "nothing derived.\n"
     "- masks {profile, nodes?, meshes?, on}: what a profile keeps; a node or a mesh left out of Classic is not "
     "written there.\n"
     "- lod_export {fields: {generate, ratio1, ratio2, ratio3, lockBorders}}: the levels of detail a Reforged "
     "export writes.",
     kProfileOps},
    {"repose", "T-pose and the saved pose",
     "The saved pose a rig binds from: a T-pose solved from the rig, or joints turned by hand. Pick an `op`:\n"
     "- tpose {arms?, legs?, spine_and_head?, hands_and_feet?, fingers?, symmetry?, canon: relaxed|t}: solve the "
     "limbs, the trunk and the fingers into the canon (or onto the HD twin's) and save it; joints set by hand are "
     "kept.\n"
     "- mirror / straighten {nodes}: the named limbs' saved pose.\n"
     "- reset / lock / zero {nodes}: give joints back to the solve, keep them, or take their turn off.\n"
     "- turn {node, rotate}: turn a joint by a world rotation in degrees.",
     kReposeOps},
    {"uv_edit", "UV projection and sets",
     "UVs past uv_unwrap. Pick an `op`:\n"
     "- project {mesh?, shape: plane|box|cylinder|sphere, axis: fit|x|y|z, scale?, flip_u?, flip_v?, size: "
     "density|world, world?, cap?, set?}: the projector over whole meshes.\n"
     "- set_add {from?}: a new UV set, a copy of one; set_remove {set}: refused while a layer reads it.",
     kUvOps},
    {"skin_edit", "More skin tools",
     "Skin tools past skin_op, over a vertex scope (mesh, or where over it). Pick an `op`:\n"
     "- new_part {parent, pivot?}: a bone under parent that takes the named points rigidly.\n"
     "- paste {from: {mesh, where}, nearest?}: the copied points' weights onto the named ones.\n"
     "- soften {bone, partner?}: the boundary between two bones softened.\n"
     "- mirror_from {axis?, positive?, topology?}: weights mirrored from the named side; mirror_override {bone, "
     "other?}: the bone a bone mirrors onto.\n"
     "- test_pose {action: save|rename|delete, name, pose?, clip?, ms?}; clear_envelope {bone}; classic: weights "
     "as the Classic file groups them.",
     kSkinOps},
    {"scene_edit", "The scene",
     "The whole scene. Pick an `op`:\n"
     "- merge {path, intent: everything|animations_only|parts_only, dry_run?, plan?, nodes?}: another model in as "
     "a group. dry_run returns the plan and its review; plan patches it as the dry run reads it; nodes chooses by "
     "donor node name {\"Bone_Arm\": {\"action\": \"into\", \"into\": \"Arm_R\"}}. The file must be inside the "
     "allowed folders.\n"
     "- place {group, translate?, rotate?, scale?}: a merged group moved about its helper; rescale {factor}.\n"
     "- portrait {camera?}: the portrait camera, made on the head when none is named; extents: the bounds again.\n"
     "- mesh_merge {meshes}: into the first; mesh_remove {meshes}.\n"
     "- mesh_boolean {operation: union|intersect|subtract, targets, operands, operand_faces: auto|join|own, close_cut?, "
     "keep_operands?}: the targets cut by the operands at rest, as Mesh > Boolean applies it.\n"
     "- retopo {mesh?, quads?, method: field|layout, ...}: quads over the shape, as a job; job_status reports it.\n"
     "- fracture {meshes, pieces?, pins?, method: fracture|slices, planes?, cut_skeleton?, cut_ragdoll?, push: "
     "blast|implode|none, release: all|bottom_up|top_down|outward, over?, before: auto|whole|pieces, filling?, "
     "seed?, statics?, blast?, material?, keep_whole?, bake?, dry_run?, ...}: meshes broken into pieces, along "
     "drawn cells or along planes, their bones, hulls and rig made, and a start: a push from a centre, a "
     "staggered release, or both. A plane is placed and sized ({at, normal, width, height}): it cuts what it "
     "crosses all the way through. cut_skeleton: sliced pieces keep their skin on bones of their own, and a "
     "ragdoll the model has there is cut with them, a part of it to each piece (cut_ragdoll, on). Until "
     "the start, and in every other clip, a skinned mesh is drawn whole (before). As a job; dry_run answers "
     "with the pieces and their volumes. unfracture {rig | mesh}: a fracture taken out.",
     kSceneOps},
};

constexpr DirectTool kPhysicsDirect[] = {
    {"physics_query", "physics_query", "Read the physics",
     "The model's physics in numbers: rigs, bodies (volume, mass, its share of the rig, role, state, material, how "
     "much of its bone's skin it holds), joints (posed at clip and ms: swing, twist and how far past the limit, in "
     "degrees), colliders, cloths, force fields, a clip's spans, the Problems rows with their fixes (by index), and "
     "the presets (materials, cloth presets, words). Read it before and after each physics edit."},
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
     "origin or point; space_node reads the numbers along that node's axes. scale may be one number. soft "
     "{radius, falloff?, distance?} takes what is near along with them, less the further it is."},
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
     "are the edited game's (Origin Ref, Head Ref, Hand Left Ref, ...; Ref_Origin, Ref_Head, Ref_Hand Left, ... "
     "under StarCraft II and Heroes). Then skin with skin_auto and check with validate "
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
     "a foot planted through a step. pole is a world point the knee or elbow swings toward; orientation the End's "
     "world rotation. Reports the joints keyed, reached, the miss per time and the End's rotation; a miss means "
     "the point is out of reach. For two hands on one prop, prop_hold (command_run)."},
    {"pose_query", "pose_query", "Read poses",
     "World positions and rotations (degrees) of nodes at times of a clip (ms, or frames evenly over it). "
     "foot_slide {node, from_ms, to_ms, height} measures how far a planted foot travels on the ground; "
     "loop_seam compares the last frame with the first. metrics [bend, twist, reach, inside] add each node's "
     "swing and twist from rest (degrees), a limb End's reach (1 = straight) and its signed distance to the body "
     "(negative = inside); pairs [[a, b],..] report distances. Read it after keying instead of guessing from a render."},
    {"mesh_create", "mesh_create", "Make a mesh",
     "Make a new mesh, bound whole to a bone (the first one unless bone names another).\n"
     "- primitive: box | plane | cylinder | cone | sphere, with size (box and plane: half-extents; round ones: "
     "[radius, radius, height]), sides, segments, at. Already UV'd, quads, hard-edged boxes. into: add it to a mesh "
     "as a shell instead.\n"
     "- primitive lathe: profile [[radius, height],..] turned about axis (z), with sides, angle_deg, caps, at: a "
     "vase, a barrel, a goblet, a torus (last point = first). Radius 0 makes a pole; wound outward either way.\n"
     "- arrays: positions [[x,y,z],..] and faces [[i,j,k,l],..] (counter-clockwise seen from outside; quads and "
     "n-gons welcome), uvs (per position or per corner), normals (per corner, else shaded by crease_angle_deg). "
     "Duplicated corners are welded into one surface; an index past the positions is refused and named. "
     "shells (one number per face) welds only within each shell: separate pieces in one mesh (tiles, posts, "
     "trim) stay closed surfaces at their exact sizes where they touch.\n"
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
            if (const json::Value* held = properties.find(member.key)) {
                // Two ops that read one name two ways (an ms that is a time
                // here and a list of times there): the union says neither,
                // and each command checks its own.
                const json::Value* type = member.value.find("type");
                const json::Value* was = held->find("type");
                const json::Value* values = member.value.find("enum");
                const json::Value* listed = held->find("enum");
                if (was && (!type || json::Write(*type) != json::Write(*was))) {
                    json::Value loose = json::Value::object();
                    if (const json::Value* about = held->find("description"))
                        loose.set("description", *about);
                    properties.set(member.key, std::move(loose));
                } else if (listed && (!values || json::Write(*values) != json::Write(*listed))) {
                    // One name, one type, other values (a retopology's method
                    // and a fracture's): the first op's list would refuse the
                    // second's. The union lists none.
                    json::Value loose = json::Value::object();
                    for (const char* kept : {"type", "items", "description"})
                        if (const json::Value* value = held->find(kept))
                            loose.set(kept, *value);
                    properties.set(member.key, std::move(loose));
                }
                continue;
            }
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
    static const std::vector<Router> all = [] {
        std::vector<Router> out(std::begin(kRouters), std::end(kRouters));
        out.insert(out.end(), std::begin(kPhysicsRouters), std::end(kPhysicsRouters));
        out.insert(out.end(), std::begin(kWorkspaceRouters), std::end(kWorkspaceRouters));
        return out;
    }();
    return all;
}

const Router* FindRouter(std::string_view tool) {
    for (const Router& r : Routers())
        if (r.tool == tool)
            return &r;
    return nullptr;
}

std::span<const DirectTool> DirectTools() {
    static const std::vector<DirectTool> all = [] {
        std::vector<DirectTool> out(std::begin(kDirect), std::end(kDirect));
        out.insert(out.end(), std::begin(kPhysicsDirect), std::end(kPhysicsDirect));
        return out;
    }();
    return all;
}

const DirectTool* FindDirectTool(std::string_view tool) {
    for (const DirectTool& d : DirectTools())
        if (d.tool == tool)
            return &d;
    return nullptr;
}

namespace {

ToolDef DirectToolDef(const DirectTool& direct, const commands::CommandSpec& spec) {
    ToolDef t;
    t.name = std::string(direct.tool);
    t.title = std::string(direct.title);
    t.description = std::string(direct.description);
    t.inputSchema = spec.schema;
    t.annotations = {spec.hints.readOnly, spec.hints.destructive, spec.hints.idempotent, false};
    t.mutates = !spec.hints.readOnly;
    return t;
}

ToolDef RouterToolDef(const Router& router, std::vector<std::string>& errors) {
    ToolDef t;
    t.name = std::string(router.tool);
    t.title = std::string(router.title);
    t.description = std::string(router.description);
    t.inputSchema = RouterSchema(router, errors);
    t.annotations = {false, true, false, false};
    t.mutates = true;
    return t;
}

} // namespace

std::vector<ToolDef> BuildExtendedTools() {
    std::vector<ToolDef> out;
    for (const commands::CommandSpec& spec : commands::Registry().All()) {
        ToolDef t;
        t.name = "cmd_" + spec.name;
        t.description = spec.summary + " (The registry command " + spec.name + "; one undo step.)";
        t.inputSchema = spec.schema;
        t.annotations = {spec.hints.readOnly, spec.hints.destructive, spec.hints.idempotent, false};
        t.mutates = !spec.hints.readOnly;
        t.area = spec.area;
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
        ToolDef t = DirectToolDef(direct, *spec);
        t.alwaysLoad = direct.tool == "select" || direct.tool == "selection_get";
        // Per-mesh and per-frame rows, which a large model runs past the default cap.
        if (direct.tool == "mesh_info" || direct.tool == "pose_query")
            t.maxResultChars = 200000;
        out.push_back(std::move(t));
    }
    for (const Router& router : kRouters)
        out.push_back(RouterToolDef(router, errors));
    {
        ToolDef t;
        t.name = "history";
        t.title = "Undo, redo and checkpoints";
        t.description =
            "The undo journal, as your calls see it. Every call you make is ONE step labelled \"MCP: <tool>\".\n"
            "- undo / redo {steps?}: step back or forward through your own calls. A step the user made is not "
            "touched unless include_user is true.\n"
            "- checkpoint {snapshot?}: returns an id for where the journal is now, and keeps the clips and nodes "
            "as they are (snapshot: document keeps everything).\n"
            "- diff {since}: the steps since a checkpoint, yours and the user's, with the clips, nodes, meshes and "
            "keys each touched.\n"
            "- restore {checkpoint}: undo back to it; refused when the user has edited since. restore {checkpoint, "
            "clips?, nodes?}: put back only those as they were, as a new step, leaving every other edit.\n"
            "- list {count?}: the last steps, yours and the user's, newest first.";
        t.annotations = {false, true, false, false};
        t.mutates = true;
        t.readOnlyActions = {"list", "checkpoint", "diff"};
        t.alwaysLoad = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "action":{"type":"string","enum":["undo","redo","checkpoint","restore","list","diff"]},
            "steps":{"type":"integer","minimum":1,"maximum":100,"default":1},
            "include_user":{"type":"boolean","default":false},
            "checkpoint":{"type":"string"},
            "since":{"type":"string","description":"diff: the checkpoint to read from."},
            "snapshot":{"type":"string","enum":["model","document"],"default":"model"},
            "clips":{"description":"restore: clip handles to put back."},
            "nodes":{"description":"restore: node handles to put back."},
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
            "wc3_classic (default: an .mdx every Warcraft III build reads), wc3_reforged (HD materials), "
            "wc3_definitive (the same, with Definitive Edition art), generic, sc2 (a StarCraft II .m3 on its own "
            "explicit-bind rig) or heroes (the same as a Heroes of the Storm .m3). "
            "Add meshes with mesh_create and nodes with node_edit; doc_save writes it.";
        t.annotations = {false, false, false, false};
        t.mutates = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "name":{"type":"string","maxLength":79},
            "profile":{"type":"string","enum":["wc3_classic","wc3_reforged","wc3_definitive","generic","sc2","heroes"],"default":"wc3_classic"}},
            "additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "doc_open";
        t.title = "Open a document";
        t.description =
            "Opens a model file (.mdx, .mdl, .wem, .m3, .m2, .gltf/.glb, .fbx, .obj, a Diablo II Resurrected .model) or a path inside an opened "
            "game storage in a new tab, makes it active, and enters Edit Mode. A Diablo II Resurrected unit file "
            "(data/hd/character/enemy/fallen1.json) opens the whole character, and so does a monster's name "
            "(fallen2) while that game's storage is open. A Diablo IV actor, appearance or particle system opens "
            "by its storage path (base:meta\\Actor\\barbarianM.acr, .app, .prt), and so does a Diablo III appearance "
            "(Base/Appearance/Barbarian_Male.app); outfit dresses a Diablo player as "
            "it opens, in the words the wardrobe tool reads and changes it by. Converting to the "
            "editor's document keeps every mesh and node as the file has them unless optimize is true. Only "
            "Warcraft III Classic, Reforged and Generic documents are editable; others open for rendering. "
            "Answers with the document's id and revision, which every later call can pass. document in place of "
            "path brings that open tab back to the front.";
        t.annotations = {false, false, false, true};
        t.mutates = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "path":{"type":"string","minLength":1},
            "document":{"type":"string","minLength":1,"description":"An open document's id (editor_status lists them): made the active tab."},
            "outfit":{"type":"string","minLength":1},
            "optimize":{"type":"boolean","default":false}},
            "additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "wardrobe";
        t.title = "Dress a character";
        t.description =
            "Reads and changes what the active document's Diablo II Resurrected, III or IV player, World of Warcraft character, or Diablo IV "
            "mount or NPC, wears, "
            "and lists what it could. class and gender turn a player into another one in the same tab. outfit is "
            "comma-separated words over what it wears now: bare (everything off), a slot's name with an item or none, "
            "<slot>_dye:<dye>, dye:<dye> (everything worn that takes one), sheathed, unsheathed. The answer names the "
            "slots. Diablo IV has also tier:<n> (one of the class's plain outfits, from 0), face:, skin:<n>, hair:, "
            "hair_color:, eyes:, beard:, marking:, marking_color:, makeup:, jewelry:, "
            "form:<human|werebear|werewolf>, draw:<weapon slot>, hide_helm, show_helm, look:<n> (an NPC's); Diablo III "
            "set:<name>, stance:<name or weapons>, hair:<mesh or helm>; Diablo II Resurrected set:<name>, "
            "stance:<weapon class or weapons>, travel, in_place, and a dye by its code (lgld, cred). World of Warcraft: race:<name>, body:<1|2>, class:<name>, "
            "form:<word>, an option of the body by name with a choice's name or place (Hair Style:5), a slot with an "
            "item's name, its look's number, or i<item number>, leftshoulder:, mainhand_enchant:, offhand_enchant:, "
            "set:<number or name>, sheathe:<default|back|side|hidden>, or the game's own text, /customset v1 and "
            "17 numbers; it has the lists race, form, enchants, sets and each option's. list names a slot, a part of the body, dye, "
            "sets, stance or hair, and returns the words to choose from with the game's names; search filters them by "
            "name, set or file. The outfit shows in render and goes into every export.";
        t.annotations = {false, false, true, true};
        t.mutates = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "class":{"type":"string","minLength":1,"description":"Barbarian, Sorcerer...: the whole character changes."},
            "gender":{"type":"string","enum":["male","female"]},
            "outfit":{"type":"string","minLength":1},
            "list":{"type":"string","minLength":1,"description":"A slot of the answer's, dye, sets, hair..."},
            "search":{"type":"string"},
            "limit":{"type":"integer","minimum":1,"maximum":500,"default":30},
            "offset":{"type":"integer","minimum":0,"default":0}},
            "additionalProperties":false})",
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
            ".fbx, .obj, and .3mf / .stl (for a 3D printer: the pose on screen as one closed solid in millimetres; "
            "these two also outside Edit Mode). "
            "Writes only inside allowed folders: the document's own, and those the user allowed. "
            "Returns the exporter's report; run validate {domains:[\"export:wc3\"]} first. options sets the "
            "format's export options as its dialog does: .mdx {profile, generateLods, reduceKeysPercent, "
            "bakePhysics, clothDetail (0 Low, 1 Medium, 2 High, 3 Ultra, 4 a bone per particle), reduceBones (0 Low "
            "to 3 Ultra; absent: every bone), maxTextureSize (of the maps made from PBR ones), particles, ...}, "
            ".fbx {axes, units, splitClips, frameRate, ...}, .obj, .gltf, .m3 {maxTextureSize, reflections, ...}, "
            ".3mf / .stl {preset (0 any printer, 1 filament, 2 resin, 3 powder, 4 full-colour service), heightMm, "
            "wallMm, unite, base, colour, atlasSize, files {threeMf, stl, glb, obj}, pose {clip, seconds} (absent: "
            "the pose on screen), parts [{model, mesh, section, prints}] ...}.";
        t.annotations = {false, true, false, false};
        t.mutates = true;
        t.requiresUserInteraction = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "path":{"type":"string","minLength":1},
            "textures":{"type":"boolean","default":true,"description":"Write the textures beside the model."},
            "options":{"type":"object","description":"The format's export options, as their names read; patched over the defaults."}},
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
            "edges), non-manifold edges, unweighted vertices; open_at and non_manifold_at give where (from, to) "
            "and the faces on each, the first 32.\n"
            "- uv: the UV Check rows: overlapping, flipped, stretched, outside the square, no map (set: which UV "
            "set).\n"
            "- normals: broken normals, seams, inside-out parts, and missing, broken or mis-mirrored tangents.\n"
            "- rig: names over 79 bytes, duplicate names, unlabelled top bones, no Body, attachment names the game "
            "does not look for.\n"
            "- skin: unskinned, unnormalised and over-limit points, non-bone influences, seam twins that disagree, "
            "and cross-side leaks (a left vertex weighted to a right bone).\n"
            "- anim: empty clips, keys past the end, loop seams, sequence names the game plays, the 255 cap.\n"
            "- physics (or physics:<target>, e.g. physics:sc2): what the target carries of the physics, and the "
            "Problems rows; for Warcraft III, whether each clip is baked.\n"
            "- export:wc3 (or export:wc3_classic, export:wc3_reforged, export:wc3_definitive): writes the .mdx to a "
            "scratch file, without "
            "textures, reports the exporter's diagnostics, and deletes it.\n"
            "ok is true when no domain found an error.";
        t.annotations = {true, false, true, false};
        t.alwaysLoad = true;
        if (SetSchema(t, R"({"type":"object","properties":{
            "domains":{"type":"array","items":{"type":"string"},"minItems":1,"description":"mesh, uv, normals, rig, skin, anim, physics, physics:<target>, export:wc3, export:wc3_classic, export:wc3_reforged, export:wc3_definitive."},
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
            "narrows to textures or models. Overwatch keeps no names: its files are found by number and kind, a hero "
            "being a .stu, and by the names a listfile gives them, which come back in names. The first search lists the storage, which takes a few seconds. The "
            "paths go straight into material_set texture_add {path} or doc_open {path}.\n"
            "Example: {\"query\":\"footman\",\"kind\":\"texture\"}";
        t.annotations = {true, false, true, true};
        if (SetSchema(t, R"({"type":"object","properties":{
            "query":{"type":"string","minLength":1},
            "kind":{"type":"string","enum":["texture","model","any"],"default":"any"},
            "game":{"type":"string","enum":["wc3","wow","sc2","d3","d2r","d4","ow"]},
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
    // The physics tools, last (4.3).
    for (const DirectTool& direct : kPhysicsDirect) {
        if (const commands::CommandSpec* spec = commands::Registry().Get(direct.command)) {
            ToolDef t = DirectToolDef(direct, *spec);
            t.maxResultChars = 200000;
            out.push_back(std::move(t));
        } else {
            errors.push_back(std::string(direct.tool) + " names no command");
        }
    }
    for (const Router& router : kPhysicsRouters) {
        ToolDef t = RouterToolDef(router, errors);
        t.description += kPhysicsNaming;
        out.push_back(std::move(t));
    }
    // The other workspaces, last (5.1-5.8).
    for (const Router& router : kWorkspaceRouters)
        out.push_back(RouterToolDef(router, errors));
#if defined(WDX_HAVE_LUA)
    {
        ToolDef t;
        t.name = "script_run";
        t.title = "Run a Lua script";
        t.description =
            "Runs a Lua 5.4 script against the editor's commands, as one undo step: loops, maths and reads between "
            "writes in one call. cmd.<name>{...} runs a registry command and returns its result as a table (raises "
            "its error at your line; cmd.try.<name> returns ok, result instead); tool.<name>{op=...} runs a router or "
            "direct tool. Also args (this call's args), print(...), progress(done, total, text), wf.null, wf.array{}, "
            "wf.object{} (an empty table's shape when the schema does not say), wf.clock(), and wf.math (vec3, quat, "
            "mat4, Euler XYZ degrees: +X forward, +Y left, +Z up). Not inside: io, os, files, history, doc_*, render, "
            "edit_batch, jobs. return a value to get it back as JSON. dry_run reports and keeps nothing; atomic "
            "(default) rolls back on an error; check_only compiles. The budget is 2 s by default (4 s at most with "
            "the editor open). whiteout://manual/scripting explains it; whiteout://manual/lua-api lists every command.";
        t.annotations = {false, true, false, false};
        t.mutates = true;
        t.maxResultChars = 200000;
        if (SetSchema(t, R"({"type":"object","properties":{
            "code":{"type":"string","minLength":1,"maxLength":262144,"description":"The Lua chunk."},
            "args":{"description":"Any JSON: the script's global args."},
            "label":{"type":"string","maxLength":60,"description":"The undo step's name: MCP: script <label>."},
            "atomic":{"type":"boolean","default":true},"dry_run":{"type":"boolean","default":false},
            "check_only":{"type":"boolean","default":false},
            "timeout_ms":{"type":"integer","minimum":1,"maximum":120000,"default":2000},
            "memory_mb":{"type":"integer","minimum":1,"maximum":512,"default":64},
            "seed":{"type":"integer","default":1,"description":"math.random's seed."}},
            "required":["code"],"additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
#endif
}

} // namespace whiteout::flakes::mcp
