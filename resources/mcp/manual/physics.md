# Physics

How to give a model ragdolls, rigid props, cloth and force fields, test them, and bake them into clips.

## Reading first

- `physics_query` lists everything in numbers: rigs, bodies (volume, mass, share of the rig, role, state, material), joints (posed at a clip and ms: swing, twist and how far past the limit, in degrees), colliders, cloths, force fields, a clip's spans, and the Problems rows with their fixes.
- Records go by id, and bones by handle. Read the query before and after each physics edit: every answer also lists the records it made and the Problems rows it fixed or caused.
- `validate {domains: ["physics"]}` reports the same Problems.

## Bodies, joints and ragdolls

- `physics_rig {op: "from_rig"}` builds a ragdoll from the figure the rig labels, with the default recipe, starting on death. `build {bones}` builds one over the bones named, so a ragdoll can cover part of a figure (an arm, a cape, a tail).
- `plan` shows what `build` or `update` would do, and changes nothing.
- `physics_body {op: "add", bones}` fits each bone's skin. `from: "stated"` takes one shape exactly as given in the bone's frame, with no fitting: what "manual" means.
- `physics_joint {op: "connect", a, b}` joins two bodies. `range {preset}` sets limits, and `from_animation` sets them to the range the clips use.
- `physics_rig {op: "setup", bones, kind}` covers the common cases:
  - a plume, a tail or a chain is a `hanging_chain`;
  - a sword or a shield is a `welded_prop`;
  - a door is a `hinged_part`.
- `fix {problem}` applies a Problems row's own fix, by its index.

## Cloth

- `physics_cloth {op: "make", mesh, where}` makes a cloth of those faces, pinned where they are skinned to the body.
- `pins` moves the pins, and `collider_add {bones}` fits capsules the cloth collides with.

## Force fields

- A force field is a node at the model's root, never a bone's child. `physics_force {op: "add", kind, volume, strength_g}` makes one.
- `spans {node, clip, verb, ms}` sets when it pushes in a clip. `world {clip, force: wind|blast, ms}` adds a wind or a blast to a clip's bake.

## Testing and baking

- `physics_sim {op: "test", start: rest|death|clip, seconds}` runs the Test without a window and measures it: when it settled, how far joints opened and went past their limits, overlaps, and bodies below the floor.
  - `render: true` adds a strip of that same run (`frames`, and `view`, which is `left` by default), with the bodies and joints drawn over the figure.
  - Nothing changes.
- `switch {clip, ms, verb, bodies}` hands bodies to the simulation from a time; `whole_clips` does a whole clip.
- `bake {clips?}` writes the simulation into the clips' keys, as a job; `job_status` reports it. Every timeline starts at 0.
- Then `render {clip, frames}` the baked clip, and `pose_query` it.
