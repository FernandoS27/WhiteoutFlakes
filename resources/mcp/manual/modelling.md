# Modelling

How to build and change meshes with `mesh_create`, `select`, `mesh_op` and `transform`.

## Making a mesh

- `mesh_create {primitive}` makes a box, plane, cylinder, cone or sphere around `at`. Box and plane `size` are half-extents; the round ones take `[radius, radius, height]`. Every primitive arrives with UVs, and a box's edges are hard.
- `mesh_create {positions, faces}` builds any shape from arrays. Faces are corner lists, counter-clockwise seen from outside; quads and n-gons are welcome. Corners at the same position are welded into one surface, so a box may be given as six separate quads.
- A new mesh is bound whole to the first bone, or to `bone`. It wears no material until `material_set {op: assign}` gives it one.
- `into` adds a primitive to an existing mesh as a separate shell rather than making a new mesh.
- `mesh_create {primitive: "lathe", profile}` turns a profile of `[radius, height]` points about `axis` (z by default): a vase, a barrel, a goblet. A point with radius 0 is a pole. A profile whose last point is its first closes into a ring, such as a torus. `angle_deg` under 360 leaves the sweep open. `caps` closes a full turn's ends that stop off the axis. It comes out wound outward whichever way the profile runs.

## Selecting elements

- Elements are vertices, edges, borders (edges with one face) and faces. Their ids belong to the mesh's current numbering, its `topology_rev`. An edit that changes topology renumbers them.
- Select by query instead of by id: `select {target: "faces", mesh, where}`. Useful predicates:
  - `normal {dir, within_deg}`: faces facing a way, for example the top `{dir: [0,0,1]}`.
  - `position {axis, above | below}`, `in_box`, `in_sphere`, and `nearest {point, count}`.
  - `loop {near}` and `ring {near}` run from the edge nearest a point.
  - `grow`, `shrink` and `connected` take a clause; `material`, `bone_weight`, `side` and `border` read data.
- Every op takes `where` itself, which selects at that op's level first. So most edits are one call: `mesh_op {op: "extrude", mesh: "Crate", where: {normal: {dir: [0,0,1]}}, amount: 10}`.

## The ops

| Level | Ops |
|---|---|
| faces | extrude, inset, hinge, delete, flip, detach, duplicate, planar |
| edges | chamfer, bevel, extrude, inset, bridge, loop_cut, connect, dissolve, hard, soft, divide |
| borders | cap, bridge, extrude, inset |
| vertices | weld, collapse, polygon |
| any level | lattice |
| whole meshes | slice, symmetrize, symmetry (Live Symmetry on or off), mirror, triangulate, retriangulate, to_quads, to_polygons, subdivide, smooth, normals |

- Each op is one press of the editor's own tool: one undo step, with its output selected. An extrude's new faces are selected, ready for the next extrude.
- `extrude` on edges or borders grows a strip from them. A border's carries on the surface; an interior edge's stands along the normal. `angle_deg` turns the strip about its edge (90 stands a border's up, -90 folds it under), and `curl_deg` with some `segments` rolls it into a lip or a cuff. `even_thickness` keeps its width round corners, `flat_end` brings the far side onto one plane, and `end` closes it: `cap` puts a face across a closed run, `point` narrows each run to one vertex, which with `type: "by_edge"` is a row of teeth. `taper`, `twist_deg`, `bend_deg`, `direction` and `wall_uvs` work as they do on faces.
- `inset` on edges or borders lays a rim of faces beside them, `amount` wide, and the surface and its UVs stay where they are. `side` says where an interior edge's rim goes: `inside` (into a closed loop, into the bend of an open line, away from the mesh's border), `outside`, or `both`. A border has one side, and edges that branch get a rim on every side. `segments` cuts the rim into rows and `depth` lifts or sinks its new line, which is selected afterwards at level `edges`. `even`, `relative` and `clamp` work as they do on faces.
- To smooth or align points there are commands of their own, run with `command_run` or in a batch: `mesh_relax` (`kind` smooth, keep_volume or along_surface), `mesh_set_flow`, `mesh_conform {target, toward, offset}` onto another mesh, `mesh_circularize {radius, axis, direction, move, fit}`, which turns loops, bent rows of polygons and outlines into circles and arcs seen along an axis (its own when none is given), and `mesh_solidify {thickness, side, even}`, which gives every open sheet a selected face is on a second layer and a rim.
- `bridge` joins two border loops (level `borders`), two polygons (`faces`), or at level `edges` two border edges or two runs of touching ones. Single edges get one quad, or a triangle where they share a vertex; runs of different lengths get triangles between. `segments` cuts the band into rows, `twist` slides one side along by corners, and `taper` narrows or widens the middle rows.
- A refusal is the editor's own sentence, such as "Select something first." or "That would join surfaces at a single vertex", and nothing changes.
- `subdivide` rounds with Catmull-Clark. Sharp edges hold their line unless `creases` is false; a primitive box's edges are sharp, so run `soft` on them first for a rounded box.
- `normals {outside: true}` turns every part to face out and re-shades it. Run it after building from arrays when a render looks dark or inside-out.
- `bevel {amount, segments, profile}` is a rounded chamfer. Each edge becomes `segments` strips across a curve: `profile` 0.5 is round, 0.25 flat and near 1 square. A corner where three bevelled edges meet closes with a fan of triangles. `chamfer` is the one-segment, flat form.

- `symmetrize` and `symmetry` mirror in one plane (`axis`, or `origin` and `normal`), in several (`axes: ["x", "-y"]`, "-" for the negative side as the source) or round an axis (`radial: {axis, count}`). `uvs` flips or shifts the copies' UVs. With `symmetry` on, edit the source side alone: each op mirrors to the copies when it lands, and a selection wholly on a copy is refused. `symmetry {on: false}` ends it and keeps the mesh. A `.wem` saves the mode and opens with it on; no other format carries it.
- `lattice {moves: [{point: [i, j, k], by: [x, y, z]}], divisions?}` bends whole meshes, or the selected vertices, edges, borders or faces, with a lattice boxed round them on the model's axes: `divisions` + 1 control points along each axis, `[0, 0, 0]` the lowest corner. One undo step.

## The scene

`scene_edit` works on the model as a whole:

- `mesh_merge {meshes}` merges into the first named; `mesh_remove {meshes}` removes them and their keys.
- `retopo {mesh?, quads?, method: field | layout}` rebuilds meshes as quads along the shape's flow. It runs as a job; `job_status` reports it.
- `merge {path, intent, dry_run}` brings another model in as a group: everything, only its animations onto our rig, or only its parts. Run a `dry_run` first: it returns the plan and its review, and `plan` or `nodes` (by donor node name) change it. `place {group, translate, rotate, scale}` then moves the group.
- `rescale {factor}` scales everything, keys and effects included; `extents` recomputes the bounds; `portrait {camera?}` makes the camera the game looks through for the portrait.

`uv_edit {op: "project", shape, axis, scale, size: world, world}` projects UVs as the projector does, and `set_add` and `set_remove` manage UV sets.

## Moving elements

`transform {target: "faces", mesh, where, translate | rotate | scale}` moves the selected elements about their centre, the origin, or a `pivot_point`. `space_node` reads the numbers along a bone's axes. `soft {radius, falloff?, distance?}` takes what is near along with them, less the further it is: a bump or a bend, not a step. The panel's own soft selection is never used.

## Checking

- `mesh_info` counts vertices, faces, triangles, quads, parts, open edges (holes) and non-manifold edges, measured over the welded surface.
- `validate {domains: ["mesh"]}` reports the document's rules and each mesh's holes. Before saving, `validate {domains: ["export:wc3"]}` writes a scratch `.mdx` and reports what the conversion lost.
- `render {shading: "selection", framing: "selection"}` shows exactly what a query selected.
