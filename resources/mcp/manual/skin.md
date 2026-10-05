# Skin

How to bind meshes to bones with `skin_auto` and `skin_op`, and check the result.

## Binding

`skin_auto` writes every vertex in scope, as one undo step.

| Mode | Use it for |
|---|---|
| `heat` (default) | Pinocchio's bone heat over the surface. The usual first choice for an organic figure. It runs as a job: pass a progressToken to get progress, and use `job_status` if you stop waiting. |
| `geodesic` | Distance through the volume. Better where an arm touches the body or the legs touch each other. |
| `envelope {preset}` | Each bone's capsule, measured by the preset and applied. `organic` blends joints, `mechanical` gives hard regions, `hybrid` sits between them. |
| `rigid_islands` | Each separate part wholly to its nearest bone: armour plates, weapons, props. |

The scope is `mesh` and/or `where`, as `select` reads vertices; with neither, every mesh.

## Fixing

`skin_op` runs one weight command over a scope:

| Ops | What they do |
|---|---|
| `rigid {bone}` | the scope wholly to one bone |
| `set`, `add`, `scale {bone, value}` | one bone's share |
| `remove {bone}` | that bone off the scope |
| `normalize`, `prune {value}`, `limit {width}` | clean-up |
| `replace {bone, target}` | one bone's weight moved to another |
| `smooth` | blends with neighbours |
| `lock`, `unlock` | protects vertices from later ops |
| `mirror {axis: "y", positive: true}` | writes one side from the other (the whole model with no scope) |
| `transfer {sources}` | copies from another mesh's surface |

## More tools

`skin_edit` holds the Skin workspace's other tools, over the same scope:

- `new_part {parent, pivot?}`: a bone under `parent` that takes the scope rigidly, for a part that moves on its own.
- `paste {from: {mesh, where}, nearest?}`: the weights of the points `from` names onto the scope.
- `soften {bone, partner?}`: the boundary between two bones blended over the scope.
- `mirror_from`: weights mirrored from the side the scope is on; `mirror_override {bone, other}` pairs bones whose names do not.
- `test_pose {action: save | rename | delete, name}`, `clear_envelope {bone}`, and `classic`: the scope's weights as the Classic file groups them.

## Checking

- `validate {domains: ["skin"]}` reports:
  - unskinned points, unnormalised ones, and ones over the profile's influence limit;
  - influences on non-bones;
  - what the file will write differently;
  - seam twins that disagree;
  - **cross-side leaks**: a vertex clearly on the left weighted to a right bone, or the reverse. `skin_op mirror` from the good side fixes most of them.
- `render {shading: "weights", bone}` tints the model by one bone's weights.
- `render {pose_sheet: true, bones: true}` bends the shoulders, elbows, hips and knees one at a time, on the agent's own copy. It shows how the skin folds where it matters, and your keys never touch the user's model.
- Warcraft III Reforged writes 4 influences per vertex. Classic writes matrix groups: a vertex's bones, equally weighted.
