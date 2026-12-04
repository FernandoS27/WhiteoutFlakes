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

- `add {kind, driven, sources?}`: `position`, `orientation`, `look_at` and `link` drive one node from their sources (a Link's source may be the world). `limb_ik` drives upper, lower and end toward a goal, then a pole. `spline_ik` drives a chain, top first, through a goal and a control for each joint held. `aim_ik` turns its joints so the last looks at its source.
- `ik_from_rig` adds Limb IK for every limb the rig names, each with a goal helper at its end.
- `set {record: {stage}, fields}` writes `enabled`, `axis`, `up`, `keepOffset`, `stiffness` and the rest; `capture_offset` keeps a position or orientation stage's offset from rest.
- A stage's weight over time is a track: `track_edit {op: "key", target: {node, channel: "stageWeight"}}`.

## IK on one limb

These run through `command_run`. An IK stage's weight blends its keys (0) with IK (1); where nothing keys it, IK is off.

- `ik_goal_add {end, fit?}` puts IK on the limb of `end`. A limb the rig names gets Limb IK, a goal at the end and a pole off the knee. Any other end with a run of four joints or more above it, up to where the skeleton branches or a named limb begins (a tail, a tentacle), gets Spline IK over the run: a goal, and a control for every two bones, each holding a joint. Else three joints in one plane get Limb IK, and any other end with two joints above it Chain IK, with a goal only. With `fit` (the default), IK is turned on and fitted in every animation, so nothing moves.
- `ik_weight {stage, clip, ms, value, step?, match?}` keys the weight. With `match` (the default), the side that does not show the pose there is keyed to it, so nothing moves. `step` holds the old value a millisecond before: an instant switch. `ik_switch {stage, clip, ms, on}` is that step.
- `ik_chain {stage, top}` runs the chain from a higher joint, such as a clavicle above an upper arm, as far up as its kind takes. The end plays as it did. On a failure, the result lists the joints the chain may run from.
- `ik_controls {stage, count | joints}` sets how many controls a Spline IK stage has (two to eight, the goal counted), or the joint each one beside the goal holds. `ik_kind {stage, kind: limb | chain | spline}` solves a stage another way over the same chain. Both bake and refit wherever IK is on, so nothing moves.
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
