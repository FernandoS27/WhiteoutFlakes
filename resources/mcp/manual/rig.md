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
