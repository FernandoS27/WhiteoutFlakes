#pragma once

// ============================================================================
// `--ui-shot <out.png> [--ui-shot-panel <name>]` — the viewer's UI rendered to
// a PNG with no visible window, the basic viewer's twin of ModelExplorer's
// `--panel-shot`. The only check that can see a UI refactor: the draw-trace
// gates never build an ImGui frame.
//
// Panels: main, menu-file, edit-menu-file (the same, in Edit Mode, where Save
// and Save As write the buffer), edit-entry (Edit Model's question: what the
// conversion optimizes, the T-pose's nodes kept), new-model (File ▸ New's prompt: the name and
// the profiles a model can be authored in), edit-new (what answering it
// leaves — a model made from nothing, on its own tab, already in Edit Mode),
// edit-new-generic (the same answered Generic, which is the one spawned through
// a derive), edit-new-sc2 (answered StarCraft II: an explicit-bind rig drawn
// through the M3 arm), edit-new-mesh (and the first thing done with one: a box made in it,
// bound to the root bone New put there and wearing no material), edit-new-sc2-mesh
// (the same box in a StarCraft II model, drawn with toM3's blank material),
// edit-unsaved (a tab closed over an unsaved
// edit: the Save / Don't Save / Cancel prompt), menu-tools, menu-language,
// menu-preferences, menu-help, storage-explorer (Tools ▸ Storage Explorer, on
// the game, view and selection the settings' `[StorageExplorer]` section holds),
// hotkeys (Preferences ▸ Hotkeys), hotkeys-conflict (the
// same with Hide moved onto Cycle Depth's key, in memory only), mouse
// (Preferences ▸ Mouse), mouse-custom (the same on a Custom table, in memory
// only), edit-mesh-switch-tools and edit-mesh-switch-levels (the bars the side
// buttons open, over the Polygon level), edit-nodes-switch-space (Back's bar in
// Nodes: the gizmo's spaces), interface (Preferences ▸ Interface), interface-reset (its Reset Interface question), themes (Preferences ▸ Themes),
// about (Help ▸ About), welcome, welcome-{look,mouse,guide,updates,start} (the
// welcome wizard on each page), welcome-mouse-custom (its Mouse page over a
// Custom table, in memory only), tab-menu (the active tab's right-click menu),
// viewport-view, viewport-shading and viewport-show (the viewport bar's three
// plates, each with its menu open), viewport-debug (Shading's Debug View
// submenu), viewport-lighting (Shading's Lighting submenu),
// viewport-sensitivity (View's Camera Sensitivity submenu),
// viewport-geosets (Show's Geosets submenu, geoset 0 hidden),
// settings-general, settings-{wc3,sc2,wow,d3}[-io], animation, export,
// face-lines (the Face group's browser on the model's own sets), face-lines-every
// (every face's, searched for "footman"),
// d2r-wardrobe, d3-wardrobe, d4-wardrobe (a Diablo player's, or IV's mount's; -weapons: at its weapons; d3-wardrobe-wings:
// at its wings), wow-wardrobe (a World of Warcraft character's; -weapons, -sets: that tab), wmo-doodads (a `.wmo`'s doodad sets),
// dialog-mdx, dialog-mdl (Export MDX to a text target:
// the dialect row; on a `.wem` both generations live), dialog-m3, dialog-gltf, dialog-saveas,
// dialog-saveas-mdl, dialog-m3save, dialog-wem, dialog-print[-colour|-parts|-check] (Export for
// 3D Printing, on a tab; -hidden: Parts with geoset 0 hidden in the view),
// dialog-commit-mdx, dialog-commit-m3
// (File > Commit on a map / an SC2Map that is never read: the model path, the
// import list line and the export's own rows), edit-view-camera (after Create
// Camera From View), edit-<workspace>-view, -shading and -show (the bar's
// plates in an edit workspace, by its settings name: edit-skin-shading) and
// -eye (the same workspace with the bar's eye off, Show open),
// edit-nodes,
// edit-nodes-selected, edit-nodes-xray, edit-nodes-inspect, edit-nodes-emitter,
// edit-nodes-collision, edit-nodes-camera, edit-nodes-list, edit-nodes-create,
// edit-nodes-list-filter (Select from List with "ref" typed in its filter),
// edit-nodes-gizmos (a PopcornFX burst and a particle emitter 1 spray made either
// side of the model), edit-nodes-kinds (every kind's body and symbol in two rows
// over the model, and a camera picked by its target), edit-nodes-facefx (the
// model's FaceFX actor selected, in the Edit tab), edit-nodes-facefx-pick (that
// with the Storage Picker browsing for its actor file), edit-nodes-event (the
// model's first event object selected, in the Edit tab), edit-nodes-event-pick
// (that with its Which list open, WDX_EVENT_SEARCH typed), edit-nodes-mask (a node
// with children left out of the drawn profile: the helper it stands in as, and
// its Edit tab's Profiles boxes), edit-nodes-mask-list (that and a leaf left
// out, listed greyed), edit-nodes-display (Rigging on and a bone selected in the
// Edit tab, its Bone display section up: WDX_NODE names it, else the first bone
// that stands on its own), edit-nodes-display-many (every bone selected, the
// section mixed where they differ, with the gradient), edit-nodes-solid (the
// display shot's bone with Solid Bones on), edit-nodes-helpers (every helper in a different gizmo,
// from WDX_HELPER_SHAPE's on and WDX_HELPER_WIDTH wide when given, and the one
// WDX_NODE names, else the first, in its Helper display section), edit-nodes-ik
// (IK added on the first leg's End, the End selected: its Edit tab's IK
// section), edit-nodes-ik-goal (that limb's goal selected instead, a sphere in
// a colour of its own, its display section first), edit-nodes-handles (the
// size handles of the node WDX_NODE names, else of the first helper drawn as
// a box a fifth of the rig tall; drag one with --ui-shot-steps), edit-nodes-orient (Rigging on, Rotate in Local space, a finger bone oriented
// 35 degrees about its own X with its hand framed: WDX_NODE names it, else the
// first leaf bone named for a finger), edit-nodes-lookat (the same over the first
// bone the game aims, its +X arrow and note up), edit-nodes-facefx-align (the
// FaceFX actor in the Edit tab, where a shipped one offers Align to actor),
// edit-mesh-mask (a mesh left out of the drawn profile, and the picked one's
// Profiles boxes), edit-mesh-mask-off (the same, for a --ui-shot-drag/--ui-shot-drop
// click on the drawn profile's box: the picked mesh greyed too, and no form),
// edit-mesh-material-profile (two profiles carried and the picked mesh wearing
// a second material in the other one alone: a Material row per profile),
// edit-nodes-wheel (the node wheel over a selection), edit-nodes-wheel-empty
// (its empty ring), edit-nodes-wheel-copy (the Copy submenu over its dimmed
// parent ring), edit-nodes-wheel-show (the Show submenu, three of its eight
// filters off, so both states of the check pip are in one picture),
// edit-nodes-wheel-show-selected (the same off the selection ring, where Show
// is a list row),
// edit-nodes-wheel-onnode (nothing selected, and --ui-shot-pointer on a node at
// the ring's centre, which the harness puts mid-view — 640 400 lands on the
// footman's torso: the ring the node under a right click earns, §11.5),
// edit-nodes-constraint (a Position constraint on the weapon's node pulling it
//   onto the farthest node: the Edit tab's Constraints section, and the mesh
//   following it at rest), edit-anim-constraint (the same, Stand playing),
//   edit-preview-constraint (the same, played in the Preview workspace),
// edit-nodes-repose (Reposing armed, nothing posed yet), edit-nodes-repose-solved
//   (the T-Pose tool solved: the mesh in the pose, the bones in their provenance
//   colours, the Still off list), edit-nodes-repose-report (what a re-bind would
//   do, before it runs), edit-nodes-repose-fit (the same report with Favour the
//   animations on, the only way the rest-mesh drift row appears),
//   edit-nodes-repose-free-move (a pad moved freely, the mesh it holds following),
//   edit-nodes-repose-apply (after Make this the rest pose: the pose empty, the
//   mesh the new rest), edit-nodes-repose-clip (Attack's middle taken as the pose,
//   ▸ From a clip open); WDX_TPOSE_TWIN names a twin file for a model opened from
//   disk, and the rest to compare with is plain edit-nodes,
// edit-nodes-frozen (a rig with some nodes hidden and some
// frozen grey, both marked in Select from List), edit-nodes-bind (an explicit
// rig's shipped bind beside its rest, in x-ray), edit-nodes-gizmo-drag (the
// Move gizmo with a 5-unit snap, for --ui-shot-drag on one of its handles),
// edit-materials,
// edit-materials-hd, edit-materials-textures, edit-materials-delete,
// edit-materials-storage-pick (the Storage Picker on the profile's game, taking
// several files; WDX_PICK_FILTER fills its search box),
// edit-materials-textures-many (New over a run of files picked at once),
// edit-materials-library, edit-materials-options, edit-materials-layer,
// edit-materials-layer-crystal, edit-materials-layer-sd-on-hd (on an `.m3`,
// edit-materials-layer takes WDX_MAT_SLOT for the material slot and WDX_M3_SLOT
// for the `MAT_` layer slot, 0-17, its form opens on; WDX_M3_FRESNEL gives
// that layer a clamped, masked fresnel first; WDX_M3_NEW=<kind> makes one of
// the Art Tools' kinds through New and shows its form; edit-materials on an
// `.m3` reads the same, the form from its top),
// edit-materials-new (a StarCraft model's New menu of kinds),
// edit-materials-texset-slot (the texture set of an HD layer's slot past its
// colour map),
// edit-materials-texset-loop and edit-materials-texset-keyed (a layer's texture
// set of each kind), edit-anim (with
// the Rotate gizmo; WDX_ANIM_CLIP names its animation by how the name starts
// and WDX_ANIM_MS its playhead, as they do edit-anim-trail's), edit-anim-move
// (the same under Move, for a --ui-shot-drag of the selected marker;
// WDX_ANIM_NODE names the node by how its name starts, for every edit-anim
// shot; every edit-anim and edit-nodes shot prints where its selection
// stands), edit-anim-new (Sequences' New, on "Start from pose
// of"), edit-anim-createkey (Create Key over the busiest node,
// Mirror on), edit-anim-multicopy (Multicopy Keys, every animation ticked at
// its start), edit-anim-auto-ik-reach, -swivel and -body (Auto IK under Move
// on the first leg's End, its knee, or the Body, for --ui-shot-drag from its
// marker and --ui-shot-pointer over it), edit-anim-ik-panel (the IK section on
// the first leg's End, IK put on and fitted in Stand), edit-anim-ik-spline and
// edit-anim-ik-aim (the same on the first tip that gets a Spline stage, and on
// the head under an Aim), edit-anim-wheel-pose (the wheel's Pose submenu, in the
// slot Copy takes in Nodes), edit-anim-trail (Attack or Walk, its busiest node and
// that node's parent selected: two motion trails), edit-anim-start, edit-anim-keys (columns selected, the
// context menu open), edit-anim-frames (every node selected, at 30 fps),
// edit-anim-fold (the timeline's More list held open, for a --ui-shot-width
// narrow enough that its controls row has folded),
// edit-anim-keyprops (Key Properties on a TCB key),
// edit-anim-dialog, edit-anim-dialog-multi (Sequences with three rows picked, on
// Repeat), edit-anim-empty (a model with no animations), edit-anim-panel
// (the right panel on the first light, or on the busiest bone of a model with
// none), edit-anim-event (the right panel on the first event object no
// animation fires, else on the first there is), edit-curves-event (its Events
// track in a track window, the Add tool armed for a --ui-shot-drag/--ui-shot-drop
// click on its lane), edit-curves-track (a track window on a rotation, beside Key
// Properties on the same key), edit-curves-rest (a rest line, and a global
// loop's note), edit-curves (the tool window, keys selected with their
// handles), edit-curves-normalized (a light's intensity and colour, Normalize
// on), edit-curves-filters (the tree on rotations alone, helpers left out),
// edit-curves-visibility (a track window on a visibility's first key: the key
// bar's box and number) and -multi (on its first two, set together),
// edit-curves-default (the first visibility's Set Default Value, for
// animations named "stand"), edit-curves-clear (Delete All Keys asked of the
// busiest bone's first keyed transform),
// edit-curves-texture (a layer's texture track: the key bar's texture by name),
// edit-mesh (one mesh selected, the next hovered), edit-mesh-hd (the same
// on a Reforged model: marks through the tonemap, other LODs' rows dimmed),
// edit-mesh-wire (the same in See-Through with Edges), edit-mesh-multi (three selected),
// edit-mesh-hidden (ghosts), edit-mesh-merge (the merge's popup), edit-mesh-lods
// (generation on, three meshes selected, the LODs section's counts),
// edit-mesh-lods-preview (the same with Preview level on a generated level),
// edit-mesh-create (the panel's Create tab: the five primitives and their shape),
// edit-mesh-create-place, -base and -mesh (a shape being stepped out: waiting to
// be placed, having its base sized, and the same at the Mesh level),
// edit-mesh-created (the mesh Create makes, wearing no material),
// edit-mesh-gizmo and -delete (the Mesh level's transform gizmo on a whole
// mesh, and the question Delete asks before it takes one away), edit-mesh-space
// (the Polygon level's gizmo in Parent space), edit-mesh-lattice and
// -lattice-mesh (the Control Gizmo round a patch of polygons and round a whole
// mesh, one corner pulled out), edit-mesh-mirror-tool and -mirrored (Mirror
// armed over a mesh with its reflection drawn, and applied as a copy),
// edit-mesh-symmetry and -symmetry-move (Live Symmetry's plane being placed, and
// a patch moved with its copy following), edit-mesh-symmetry-planes and -radial
// (the same being placed as two planes, and as wedges round the vertical),
// edit-mesh-vertex, -edge, -border and -polygon (the element levels, every drawn
// mesh offered and a loop selected), edit-mesh-move and -moved (a loop moved,
// left open and journalled), edit-mesh-weld (a point snapped onto its neighbour
// with Weld on Snap), edit-mesh-toquads and -quads (To Quads' preview, and the
// same applied), edit-mesh-retopo (Retopologize run over the first mesh, the
// result line under it), edit-mesh-extrude (a band lifted, the preview open at
// half its height), edit-mesh-extrude-edge (the Edge level's own: a strip grown from a
// run of border edges, one quad each), edit-mesh-hinge (the band swung 45
// degrees about one of its boundary edges, the caddy's Angle beside it),
// edit-mesh-hinge-fast and -fast-drop, edit-mesh-inset-fast and -fast-drop
// (the same loop under the Rotate and the Scale gizmo with nothing started,
// for --ui-shot-hold shift with a drag on a ring or on the centre cube: the
// Fast Hinge and the Fast Inset, §5.3), edit-mesh-extrude-fast and -fast-drop
// (the Polygon level's loop selected and left alone, for --ui-shot-hold shift
// with a drag on the gizmo's arrow: the clone the drag pulls out of its base
// with no caddy in sight, mid-flight and then let go), edit-mesh-chamfer (a
// loop cut into strips, the preview open) and edit-mesh-chamfer-vertex (the
// loop's vertices cut off),
// edit-skin
// (the Bone view, a bone's heaviest points selected), edit-skin-influences,
// edit-skin-problems, edit-skin-sd-group (the Count view on a classic file),
// edit-skin-mech (the Influences view over a building's rigid islands)
// (the Skin workspace: its four ribbon groups, the panel and the pose strip),
// edit-skin-ask (UX §9's question), edit-skin-radial (F's radial control at
// the pointer), edit-skin-wheel, -wheel-empty, -wheel-paint and -wheel-bones
// (the Skin wheel's three rings, and Bones Here from the point under the
// pointer; ViewerUI's list says more), icons and icons-2 (every ribbon glyph,
// over two sheets),
// edit-profiles, edit-profiles-add (the Add menu), edit-profiles-generic
// (Generic added and selected), edit-profiles-generic-only (Generic active and
// both Warcraft III sets deleted), edit-profiles-switch (the other Warcraft III
// profile made active, derived first where the model lacks it),
// edit-profiles-deleted (the inactive Warcraft III profile deleted),
// edit-profiles-definitive (the HD set converted to the other HD profile),
// edit-profiles-cross (the Add across games asking what to write: Reforged's
// from StarCraft, StarCraft II's from Warcraft III),
// edit-uv (the UV workspace as it opens: the window, the panel), edit-uv-window
// (the window framed on the biggest island, selected), edit-uv-layout (that,
// with every card of the panel unfolded), edit-uv-seams (the Cut
// brush's hover in the 3D view, at the pointer), edit-uv-pack (every island
// packed, the strip empty), edit-uv-occlusion (set 1 after the Occlusion
// button, the checker on; EDIT_MODE_UV_PLAN.md U10)
// and edit-uv-redo (set 0 cleared and made again: seams from the shape,
// Unwrap, Pack), edit-uv-window-tools (the window's strip with the Cut brush
// lit, and its status line), edit-uv-hover (the 3D view's hover, at the
// pointer, repainted in the window) and edit-uv-overlaps (the biggest island
// slid over its neighbours, Show overlaps on; EDIT_MODE_UV_REDESIGN_PLAN.md R5),
// edit-uv-mesh (the mesh with the most faces picked alone in the window's
// mesh list), edit-uv-mesh-level (the same at the UV Mesh level, its level
// row held open), edit-uv-mesh-pick (the Mesh level over every mesh, for a
// --ui-shot-drag/--ui-shot-drop click whose mesh the list then names),
// edit-uv-projector and edit-uv-projector-cylinder (the biggest island under
// the projector, left open: EDIT_MODE_UV_AUDIT.md §4.1), edit-uv-window-left
// and edit-uv-projector-left (the window dragged over the view's left, a strip
// of view past it: the Cut brush's status line, or the projector's caddy,
// beside it and over it), edit-uv-gizmo-all, -move,
// -rotate and -scale (the window framed on the biggest island under that
// gizmo, for --ui-shot-pointer over a handle or --ui-shot-drag from one),
// edit-uv-gizmo-cursor (Rotate about the 2D cursor at the island's low
// corner), edit-uv-adjust-project and -density (Adjust last after a plane
// applied over the biggest island, or Set density at twice its own),
// edit-tvanim (the TVAnim Editor on the first layer that takes a texture
// animation, one added, for --ui-shot-drag from a gizmo handle),
// edit-tvanim-turned (that under the Rotate gizmo alone),
// edit-tvanim-empty (the layer with none added: the notice and Add),
// edit-tvanim-ribbon (that with the ribbon's Animation group held open) and
// edit-tvanim-loop (the first layer animated on a global loop, on that loop's
// timeline at its last frame, or at WDX_ANIM_MS),
// edit-workshop (the Workshop as it opens, no donor), edit-workshop-self (the
// model's own file as the donor), edit-workshop-donor (the file
// WDX_WORKSHOP_DONOR names as the donor) and edit-workshop-transfer (that, with
// every animation transferred), edit-workshop-storage-pick (the Storage
// Explorer armed for a donor) and edit-workshop-storage (the archive path
// WDX_WORKSHOP_STORAGE_DONOR names, read out of the scene's storage),
// edit-workshop-tracksets (the Track Sets tool with a LowerBody set of the
// legs, played by Walk), edit-workshop-layers (Anim Layers: Attack blended in
// over Stand and a third animation mirrored, reversed and at double speed, at
// 40 %, with the layer strip under the view), edit-workshop-layers-menu (the
// third bar's menu held open) and edit-workshop-layers-baked (it all, baked),
// edit-workshop-rescale (the Scene Rescaler at x2, previewed) and
// edit-effects (the Effects workspace on the first effect, or on the one
// WDX_EFFECT_NAME names, its stage advanced WDX_EFFECT_ADVANCE seconds past the
// warm start, 1 by default), edit-effects-empty (a model with no effect),
// edit-workshop-rescaled (that applied), edit-workshop-merge (the Scene Merger
// with the model's own file, or WDX_WORKSHOP_DONOR's, merged and selected) and
// edit-workshop-merge-placed (that group beside the model, turned, halved),
// edit-workshop-merge-options (the Merge Options window on that donor, its
// first node picked), edit-workshop-merge-options-anims (its Animations tab,
// the first row), edit-workshop-merge-options-vis (its Visibility grid) and
// edit-workshop-merge-options-summary (its Summary),
// edit-workshop-merge-options-mesh (its first mesh picked, marked in the preview) and
// edit-workshop-merge-options-emitter (its first particle system picked, alone
// in the preview),
// edit-workshop-portrait (the Portrait Maker as it opens: the viewfinder
// through the model's first camera, in the portrait's lighting) and
// edit-workshop-portrait-new (a new portrait camera on the subject) and
// edit-workshop-portrait-unlit (that in the scene's own lighting),
// edit-workshop-portrait-second (a second New Camera, which goes first: the
// game's) and edit-workshop-portrait-other (looking back through the one it
// displaced, the viewfinder saying so), edit-workshop-fracture (the Fracture's
// draft of the largest breakable mesh at 16 pieces, in its colours) and
// edit-workshop-fracture-exploded (that pulled half apart),
// edit-workshop-fracture-static (*Below a height…* armed and applied, the low
// pieces grey), edit-workshop-fracture-blast (the blast's sphere, push
// arrows, gizmo and radius handle), edit-workshop-fracture-simulate (the
// recording paused at 0.6 s, its readouts), edit-workshop-fracture-made
// (created and baked, the Physics workspace showing its rig),
// edit-workshop-fracture-slices (cut into bricks along five planes, each a
// rectangle of its own in the view), edit-workshop-fracture-slice-limb (one
// plane a third as wide as the mesh, picked, with the gizmo that sizes it: it
// cuts what it holds and no more) and edit-workshop-fracture-slice-skeleton
// (one plane across everything, the pieces keeping their skin),
// edit-workshop-fracture-collapse (no push, let go from the bottom up: the
// pieces shaded by when they let go), edit-workshop-fracture-collapsed (that
// recorded and paused at 1.6 s), edit-workshop-fracture-filling (the
// filling in a new material, in one square) and
// edit-workshop-fracture-filling-cycle (that created, opened and removed: the
// draft that is left, if the material came and went with the fracture),
// edit-workshop-tools (the ribbon's Tool menu, by category, held open),
// edit-workshop-stages (Pose Stages after Add IK from rig, the first stage's
// form), edit-workshop-reduce (Reduce Keys, its first reduction done),
// edit-workshop-reduce-bones (Reduce Bones, its first finding done),
// edit-workshop-extents (the Extents tool on the second animation: the
// model's, the animation's and the geosets' boxes around it),
// edit-workshop-extents-recomputed (that after Recompute) and
// edit-workshop-extents-options (measured another way: emitters counted, padded,
// a mesh ignored and an animation left out of the model's box),
// edit-layout-wide, -floating, -minimized, -maximized and -rail (the Nodes
// panel dragged wider, torn off, minimized with Select from List into the
// tray, Select from List maximized, the rail reordered), edit-uv-window-minimized
// (the docked UV window in the tray, the status line clear above it).
// edit-physics-mode-rig, -mode-cloth and -mode-test (the ragdoll made from the
// rig, nothing picked, in each mode: its groups and its panel; Test's with a
// Report of two seconds), edit-physics-test-row (that, in Rig, the Test row
// playing the first animation as it has them; §7.3;
// EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4; every other edit-physics shot is
// taken in the mode its controls are in), edit-physics-rig-tool (that ragdoll,
// Body lit and a shin picked: its handles and its holder's; §5.2, §5.4) and
// edit-physics-rig-anchor (a thigh made alone in a new ragdoll that starts
// always: Held by nothing, its anchor offered; §5.5),
// edit-physics (the Physics workspace as it opens), edit-physics-ragdoll (a
// ragdoll made from the rig and picked), edit-physics-preview (that, falling in
// the preview), edit-physics-rest (that, five seconds on, at rest on the grid),
// edit-physics-joint (Add Body on an arm's upper and lower bones, their hinge
// picked with its handles, under the Rotate gizmo) and
// edit-physics-cloth (the first section that can be cloth, made cloth;
// WEM_PHYSICS_DESIGN.md §9), edit-physics-cloth-step-faces, -hang, -collide and
// -feel (that, in Cloth with the step open, -collide with a capsule on the bone
// it hangs from; EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6.3),
// edit-physics-cloth-file (that, its recipe taken away as a shipped cape's:
// Feel open, no recipe row; §6.2), edit-physics-wheel-cloth and
// -wheel-collider (Cloth's rings, held open over it; §9), edit-physics-cloth-choose (Choose faces armed
// over the faces of the bones WDX_CLOTH_BONE names, "loin" by default: the
// Footman's loincloth, its pins and hang line; EDIT_MODE_PHYSICS_CLOTH_DESIGN.md
// §4.2), edit-physics-cloth-made (that, made a cloth and picked; §6.1),
// edit-physics-cloth-test (that, in the Test's wind a second and a half in;
// §9.1), edit-physics-cloth-sim (that, in Simulate over a walk, recorded,
// its Active row picked; §9.4, §9.5), edit-physics-cloth-sim-clip (that, in
// the Clip tab: its Bake into and the fit predicted; §10.2) and
// edit-physics-cloth-baked (that, baked in full detail and shown as its keys:
// its drivers drawn; §10.3, §12), edit-physics-list (that ragdoll in Select from
// List; EDIT_MODE_PHYSICS_REDESIGN.md §6), edit-physics-create-armed (the
// Create tab's capsule armed, its ghost under the pointer; §7.3),
// edit-physics-ragdoll-planned (the Ragdoll tab planning a new ragdoll over
// Select figure's points, its ghosts drawn; §8.1), edit-physics-body and
// edit-physics-joint-arrows (that ragdoll's torso body, or a cone-twist and its
// three arrows, in the Edit tab; §11.2, §12.2), edit-physics-test-drop (that
// ragdoll dropped from 50 and tilted 30°, a second and a half in; §14),
// edit-physics-wheel-test (its Test ring, while it plays), edit-physics-problems
// (that ragdoll, a hinge let turn freely: the Edit tab's Problems; §15),
// edit-physics-cloth-menu (Cloth ▾ held open; §10), edit-physics-create-drawing
// (the capsule armed and a drag held: its ghost), edit-physics-hull-handles (a
// hull drawn by hand on the spine, picked, its points as handles; §24),
// edit-physics-force-field (that ragdoll and a radial field on the spine,
// picked, in the Edit tab; §25.3), edit-physics-create-force (a directional
// field armed, its hint under the pointer), edit-physics-world-menu (Test ▸
// World ▾ held open; §25.4), edit-physics-test-wind (that ragdoll falling in a
// steady wind, a second and a half in),
// edit-physics-limit-readout
// (that ragdoll's first hinge picked, the script dragging its
// Closes handle; §12.3), and
// edit-physics-wheel-empty, -bone, -body and -joint (that ragdoll, each ring
// open over its pick; §9), edit-physics-simulate and -simulate-clip (that
// ragdoll in Simulate over the first Death clip, 40 % in, its first body
// picked, the Edit or the Clip tab up; EDIT_MODE_PHYSICS_BAKE_DESIGN.md §3;
// with WDX_SIM_CLIP, the animation it names on the model as its file holds
// it, at WDX_SIM_MS),
// -simulate-keyed (that body switched there with K), -simulate-menu (its
// row menu held open; §5.3), -simulate-chooser (the ragdoll and its last body
// picked, *Choose animations…* open on its members; §5.3) and -simulate-baked
// (the clip baked, its Clip tab up; §8), edit-physics-constraint (the
// Animations shot's constraint at rest) and -constraint-test (it, and the
// ragdoll's Test a second in).
//
// The `edit-*` panels ENTER Edit Mode, so they also exercise §1.1's gate:
// a model the predicate refuses reports "not available" rather than capturing
// an empty workspace (EDIT_MODE_DESIGN.md §15, G5).
//
// The capture is deterministic only once assets and background tasks have
// settled, so the harness pauses the scene and pumps until both are quiet.
//
// `--ui-shot-lang <code>` takes the shot in that catalog, whatever the settings
// say, so a layout can be judged in its longest words. `--ui-shot-width <px>`
// takes it that wide, for what fits at 1920 as well as at 1280.
// `--ui-shot-scale <f>` takes it at that display scale; without it every shot
// is at 1, whatever the monitor.
// `--ui-shot-theme <key>` takes it in that colour theme (ui/color_theme.h), and
// without it every shot wears the default one. `--ui-shot-interface <key>`
// takes it under that interface (`carbon`, `light`: imgui_theme.h), and without
// it every shot is under Midnight.
//
// `--key-map <out.txt>` and `--workspace-tour <out.txt>` take the shot's state
// and, in place of the capture, write what every hotkey does from it
// (harness/key_map_check.h) or what each workspace switch tells the actor
// (harness/workspace_tour_check.h). Either one runs the shot harness without
// `--ui-shot`.
//
// `--ui-shot-button <left|right>` sends the drag's press through the window as
// that button of a mouse would arrive, instead of posting a left press to
// Dear ImGui: through `--ui-shot-hand left`'s trade of the two, and on to the
// camera. It reads the real keyboard as a real press does, so it is not for
// use with `--ui-shot-hold`.
//
// `--ui-shot-pointer <x> <y>` puts a pointer in the picture. A capture has no
// mouse of its own — the window is never focused, so the backend posts no
// position — which is why a hover was never shootable; this posts one.
//
// `--ui-shot-drag <x0> <y0> <x1> <y1>` holds a left drag: the pointer settles
// at the first point, the button goes down there, the pointer moves to the
// second, and the frame is taken with the button still held.
//
// `--ui-shot-key <spec>` presses one key before the capture and settles after
// it: `i`, `shift+e`, `4`, `escape`. Held for a single frame, because a shot
// ticks at dt 0 and ImGui reads a key as freshly pressed for as long as its
// down-duration is zero -- two frames would fire the tool twice.
//
// `--ui-shot-drop` releases the button at the end of that drag and settles
// again, so the picture is what the gesture LEFT rather than what it was
// showing mid-flight. With both points the same it is a click, which is the
// only way to shoot the half of the UI that happens on the button coming up:
// a click selects there, and a gizmo drag commits there.
//
// `--ui-shot-hold <mods>` holds `shift`, `ctrl` or `alt` (joined with `+`)
// down from before the drag's press until after its drop, for a gesture the
// modifier changes as it begins -- Shift as a gizmo drag begins is Fast
// Extrude (EDIT_MODE_MODELLING_DESIGN.md §5.3). Not `--ui-shot-key`, which is
// one key for one frame after everything the pointer did.
//
// Left out, the harness posts the pointer OFF the world instead of posting
// nothing. Where the operator's hand left the real mouse is not an input to a
// capture, and `ImGui::IsMousePosValid()` is what the viewer's hover paths
// test, so a shot has to state the absence rather than assume it.
//
// `--ui-shot-scene` draws the document's scene under a panel that is not an
// `edit-` one. Those get the empty scene so that a picture is the same from
// run to run; this is for a picture meant to be looked at rather than compared
// (GUIDE_DESIGN.md §5). `--ui-shot-height <px>` takes the shot that tall.
//
// `--ui-shot-rects <out.json>` writes where the frame's windows were drawn:
// the 3D view, and every ImGui window on screen from the back to the front,
// with its name, its rectangle and whether it is a popup, a tooltip or a
// child. What a script cuts a panel or a menu out of the picture by, in place
// of pixels measured on one capture.
//
// `--ui-shot-steps <file>` walks a use case before the capture
// (EDIT_MODE_PHYSICS_MODES_PLAN.md's *walked as drawn*): one step a line, each
// settled before the next, the drag, key and hold options after them all.
//
//   [K|C|T] key <spec>                 a key, as --ui-shot-key spells it
//   [K|C|T] click <at> [mods]          a press and release at <at>
//   [K|C|T] dclick <at> [mods]         two of them
//   [K|C|T] press <at> <seconds> [mods]  held down there that long
//   [K|C|T] drag <at> <at> [mods]      pressed at the first, released at the second
//   [K|C|T] mdrag <at> <at> [mods]     the same with the middle button
//   hold <at> <at>                     pressed at the first and still down at
//                                      the second, until `release`
//   [K|C|T] release                    lets it go
//   hover <at> [mods]                  the pointer stands there; the last
//                                      step's modifiers are held in the picture
//   wheel <at> <notches> [mods]        the wheel turned there, down below 0
//   type <words>                       typed into the field that has the caret
//   wait <seconds>                     the clock runs on that long: every other
//                                      frame of a walk takes no time
//   now <step>                         that step, the next one not waiting for
//                                      the work it started
//   run <seconds>                      the Physics Test plays on that long
//   [K|C|T] command <name>             the command its hotkeys name runs
//                                      (ui/hotkeys.h), bound or not
//   copy <from> <to>                   a file copied over, as a user would:
//                                      a language pack into its folder
//   pack-file <path>                   what the next Install Language Pack
//                                      or template dialog answers
//   shot <png>                         the frame as it stands, written there
//
// An <at> is `x,y` in the picture, `^name` that bone's dot in the Physics view,
// or `@name` the middle of its own skin at rest -- with none, the middle of the
// bone, from its pivot to the next bone of its limb. The letter in front is the
// step's cost in the use case's count (a key, a click in the view, a trip to a
// panel); each step prints what the Physics workspace holds after it, and the
// walk ends with the three counts. `#` starts a comment.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <filesystem>
#include <optional>
#include <string>

namespace whiteout::flakes {

namespace renderer {
class Camera;
}
class ViewerApp;

/// Fixed so a capture does not depend on the display it was taken on.
inline constexpr i32 kUiShotWidth = 1280;
inline constexpr i32 kUiShotHeight = 800;

/// Where the pointer stands for the shot, in ImGui screen pixels — the top
/// left of the 1280x800 capture is the origin. Its own type rather than an
/// `ImVec2`, so this header stays clear of ImGui and so does the CLI's.
struct UiShotPointer {
    f32 x = 0.0f;
    f32 y = 0.0f;
};

/// A left drag held in the picture: pressed at the first point once the scene
/// has settled, moved to the second with the button still down, and captured
/// there — the only moment a drag's own feedback is on screen.
struct UiShotDrag {
    UiShotPointer from;
    UiShotPointer to;
};

struct UiShotOptions {
    std::filesystem::path out;
    /// Release @ref drag at its destination instead of holding it. A drag with
    /// both ends in the same place is then a plain click.
    bool drop = false;
    /// One key pressed before the capture: a letter, a digit, or a name
    /// (`escape`, `enter`, `backspace`, `delete`, `tab`), optionally behind
    /// `shift+`, `ctrl+` or `alt+`. Empty presses nothing.
    std::string key;
    /// Modifiers held through @ref drag -- `shift`, `ctrl`, `alt`, joined with
    /// `+` -- from before its press until after its drop. Empty holds nothing.
    std::string hold;
    std::string panel = "main";
    std::optional<UiShotPointer> pointer;
    /// Takes the place of @ref pointer when both are given.
    std::optional<UiShotDrag> drag;
    /// A catalog code (`de`, `ja`) the shot is taken in, so a layout can be
    /// judged in its longest words; empty keeps the settings' language.
    std::string language;
    /// A colour theme's key (`traditional`, `coral`) the shot wears; empty is
    /// the default theme, whatever the settings say.
    std::string theme;
    /// An interface's key (`carbon`, `light`); anything else is Midnight,
    /// whatever the settings say.
    std::string interfaceTheme;
    /// `left` for a mouse held in the left hand; anything else is the right.
    std::string hand;
    /// `left` or `right`: the drag's press goes through the window as that
    /// button of a mouse. Empty posts a left press to Dear ImGui.
    std::string button;
    /// Draw the document's scene under a panel that is not an `edit-` one.
    bool scene = false;
    /// Where the frame's windows are written, as JSON; empty writes nothing.
    std::filesystem::path rects;
    /// A use case walked before the capture, one step a line; empty walks none.
    std::filesystem::path steps;
    /// The window's size.
    i32 width = kUiShotWidth;
    i32 height = kUiShotHeight;
    /// The display scale the shot is taken at, whatever the monitor's: a size
    /// in pixels the UI forgets to scale only shows away from 1.
    f32 scale = 1.0f;
    /// `--ui-shot-list`: every shot listed, printed, and nothing taken
    /// (harness/shots/shot_table.h).
    bool list = false;
    /// `--key-map <file>`: in place of the capture, every hotkey run from the
    /// shot's state, a line each (harness/key_map_check.h).
    std::filesystem::path keyMap;
    /// `--key-map-from <n>`: the key a resumed run starts at.
    i32 keyMapFrom = 0;
    /// `--key-map-workspace <key>`: the workspace the map is taken in, entered
    /// once the shot's state is set; empty keeps the shot's.
    std::string keyMapWorkspace;
    /// `--workspace-tour <file>`: in place of the capture, the workspace tour
    /// (harness/workspace_tour_check.h).
    std::filesystem::path tour;
};

/// Opens the panel, settles, captures one frame and writes it. Returns 0 on
/// success, 2 for an unusable panel, 3 when the capture or the write fails.
i32 RunUiShot(ViewerApp& app, const UiShotOptions& options);

/// For the gates beside the shot (harness/key_map_check.h,
/// settings_round_trip.h), so that they need not include the UI: the camera
/// the view is drawn with, which is the one the mouse steers when there is
/// one (`OrbitCameraInput`), and the settings saved at the next frame's end,
/// as a changed setting has them saved.
renderer::Camera& ViewCameraForShot(ViewerApp& app);
void MarkSettingsDirtyForShot(ViewerApp& app);

} // namespace whiteout::flakes
