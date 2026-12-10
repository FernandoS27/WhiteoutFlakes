# Rig

How to build a skeleton with `rig_build` and `node_edit`, and check it.

## Templates

`rig_build {template}` adds a whole skeleton in one undo step.

| Template | Joints |
|---|---|
| `biped` | pelvis, spine, chest, neck, head; per side a clavicle, upper and lower arm, hand, thigh, shin, foot and toe |
| `quadruped` | the same trunk and a tail; per side a foreleg and a hind leg, each with a hock and a foot |
| `bird` | trunk and tail; per side a wing of three joints, and a leg |
| `chain` | `count` joints from `start` to `end` (a tail, a tentacle, a rope) |

- **Names** follow Warcraft III's HD rigs: `pelvis_bind_jnt`, `L_upr_arm_bind_jnt`, `bone_hand_left`. The editor's rig detection reads every bone from its name, so `node_edit {op: add_ik}` and the T-pose tools find the limbs at once.
- **Attachment points** are the game's own, such as `Origin Ref`, `Head Ref`, `Hand Left Ref` and `Foot Right Ref`. The game finds them by name.

## Landmarks

- Give `landmarks` as points by name, on the **left** side (+Y) or the centre line. The right side is mirrored for you.
- Every landmark you leave out is measured from the meshes' bounds, which suits a figure that stands at the origin facing +X.
- Give the ones the bounds cannot know: `shoulder`, `elbow`, `wrist`, `hip`, `knee` and `ankle`. A T-pose and an A-pose have very different elbows.
- To find them, `render {views: ["front", "left"], shading: "wire"}` shows the limbs, and `select {target: "vertices", where: {nearest: {point}}}` returns the centre of what it found.

## After building

- `rig_build` reports any bone the detection reads differently from the template; fix it with `node_edit {op: "rig_set"}`.
- `validate {domains: ["rig"]}` checks for:
  - names over 79 bytes, which an .mdx cannot hold;
  - duplicate names;
  - top bones with no role;
  - a missing Body;
  - attachment names the game does not look for.
- `render {bones: true}` draws the skeleton in cyan over the model.
- A second figure on the same model (a rider on a mount) takes a `prefix`.

## Stages: constraints and IK

`stage_edit` makes pose stages, which pose nodes over the animation, in order:

- `add {kind, driven, sources?}`: `position`, `orientation`, `look_at` and `link` drive one node from their sources (a Link's source may be the world). `limb_ik` drives upper, lower and end toward a goal, then a pole. `spline_ik` lays a chain, top first, along the curve through its goal and its other control points (the sources after the goal, top first). `chain_ik` drives a chain to a goal, and through a control for each joint held where it has any (the sources after the goal). `rope_ik` hangs a chain, top first, as a rope or a string from its top to its goal, its one other control (the source after the goal) pulling the joint it holds, by default the one nearest the middle of its length: taut it runs straight, slack it sags under its weight away from the stage's `up`. Its chain may be as long as the rig has joints. `aim_ik` turns its joints so the last looks at its source. Every IK stage's `give` field says how it takes a pull: `mode` `rigid` (the default: no bone stretches), `stretch` (where a control stands past its reach, its bones lengthen to get there, up to `stretchMost` times their length: a Limb's both by one share, a Chain's or a Rope's each span's by one share, a Spline's so its tip reaches the curve's end, an Aim's above its end by the share its target stands farther off than at rest, as Blender's Stretch To) or `spring` (stepped as physics while the animation plays, each joint swinging after the shape a stretching chain takes, a Rope as an elastic rope: `stiffness` from 0, bouncing about once a second, to 1, barely giving; `damping` from 0, never settling, to 1, settling almost at once; `gravity` in the game's gravity, pulling away from `up`; `stretchMost` its longest). A springing chain moves in the Animations workspace and in an export's bake; elsewhere, and in `ik_goal_fit` or `ik_bake`, it takes the shape a stretching chain takes.
- `ik_from_rig` adds Limb IK for every limb the rig names, each with a goal helper at its end.
- `set {record: {stage}, fields}` writes `enabled`, `axis`, `up`, `keepOffset`, `stiffness` and the rest; `capture_offset` keeps a position or orientation stage's offset from rest.
- A stage's weight over time is a track: `track_edit {op: "key", target: {node, channel: "stageWeight"}}`.

## IK on one limb

These run through `command_run`. An IK stage's weight blends its keys (0) with IK (1); where nothing keys it, IK is off.

- `ik_goal_add {end, fit?, kind?, top?, count? | joints?, pole?, with_goal?, along_curve?}` puts IK on the limb of `end`. A limb the rig names gets Limb IK, a goal at the end and a pole off the knee. Any other end with a run of five joints or more above it, up to where the skeleton branches or a named limb begins (a tail, a tentacle), gets Spline IK over the run: the chain lies along a curve through a few control points, the goal the last (two on three bones or fewer, then one more for every three bones). A run of four joints gets Chain IK with a second control that holds a joint, which keeps the chain's animation. On a classic rig, which hangs a mesh bone (a joint that carries none) off every joint of a tail, those are no branch: where the end carries one, and off joints the rig gives no role. Else three joints in one plane get Limb IK, and any other end with two joints above it Chain IK, with a goal only. With `fit` (the default), IK is turned on and fitted in every animation, so nothing moves; under a Spline the chain moves onto its curve, and the result says by how much. `kind` (`limb`, `chain`, `spline`, `rope` or `aim`), `top`, `count` or `joints`, `pole`, `with_goal` and `along_curve` set it up otherwise before it is made, as the viewer's Add IK window does; with any of them, a `kind` left out is the window's best match, which on a head is an Aim. `stage_edit set` changes the rest after (`jointStiffness`, `give`, `aimLimit`).
- `ik_weight {stage, clip, ms, value, step?, match?}` keys the weight. With `match` (the default), the side that does not show the pose there is keyed to it, so nothing moves. `step` holds the old value a millisecond before: an instant switch. `ik_switch {stage, clip, ms, on}` is that step.
- `ik_chain {stage, top}` runs the chain from a higher joint, such as a clavicle above an upper arm, as far up as its kind takes. The end plays as it did. On a failure, the result lists the joints the chain may run from.
- `ik_controls {stage, count | joints}` sets how many controls a Spline or a Chain IK stage has (up to eight, the goal counted: a Spline two at least, a Chain its goal alone), or the joint each of a Chain's or a Rope's beside the goal holds (a Rope has two, the goal counted). `ik_kind {stage, kind: limb | chain | spline | rope}` solves a stage another way over the same chain: `chain` reaches its goal and, past two bones, holds a joint with a control for every two, the chain's own animation playing under them; `spline` lays the chain along the curve through its controls; `rope` hangs it as a rope or a string from its top to its goal, a second control pulling its middle joint (a bow string, a cable, a guitar string). Each bakes and refits wherever IK is on, so nothing moves, or under a Spline or a Rope as little as its shape allows.
- `ik_end_turn {stage, with_goal?, along_curve?}` sets what turns the stage's end. With `with_goal`, the goal's own rotation does, and turning it on keys that rotation wherever IK is on, so the end plays as it did; off, the end keeps what the animation or its chain gives it. With `along_curve` too, on a Spline, the end turns the way the curve heads where it stands, the goal turns with it, and the goal's rotation keys are not read.
- `aim_add {end, fit?}` makes a joint look at a target helper ahead of it. A head takes its neck and the spine joint under it, each turning a share of the way; any other joint turns alone. The animation still plays under it. The limit (`aimLimit`, degrees) and each joint's share (`jointStiffness`, 1 less the share) are the stage's fields, set with `stage_edit set`.
- `ik_pole_add {stage}` gives a stage without a pole one, fitted so nothing moves. `ik_convert {stage}` gives a stage from an older file the IK/FK switch.
- `ik_goal_fit {stage}` keys the controls where the limb already is. `ik_bake {stage, remove?}` bakes IK into the joints' keys, and with `remove` deletes the stage and its controls.

## The T-pose

`repose` keeps the pose a rig binds from:

- `tpose {canon: relaxed | t}` solves the limbs into Reforged's relaxed A or a strict T and saves it. Joints set by hand stay as they are.
- `mirror` and `straighten {nodes}` fix limbs; `turn {node, rotate}` turns one joint by a world rotation; `reset`, `lock` and `zero` give joints back to the solve, keep them, or take their turn off.

## Profiles

A document carries profiles (`wc3_reforged`, `wc3_definitive`, `wc3_classic`, `generic`), one file each. `profile_edit add {profile, from?}` derives one, `activate` edits it, `make_main` makes it the one the file opens as, and `masks {profile, nodes | meshes, on}` says what it keeps: a high-detail part left out of Classic is not written there.

`wc3_definitive` is `wc3_reforged` with its textures read from the Definitive Edition art tier, and nothing else differs. A model opened from the Definitive tier enters as it; `convert {profile}` renames one to the other, with nothing derived.
