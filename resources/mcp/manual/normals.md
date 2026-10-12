# Normals

How to set up a model's smoothing, edit single normals and rebuild tangents. Every command here is run with `command_run {name, args}`.

## What is stored

- Smoothing is **hard and soft edges**. Faces joined by soft edges are one smooth group; nothing else stores a group.
- A normal is **automatic** (recomputed from the faces round it) or **custom** (set by hand, and kept).
- A mesh keeps the normals its file had until a command here first writes it. That first write is part of the command's undo step.
- A border two meshes share is one edge: soft across it shades the two as one surface.

## Smoothing

- `normals_auto_smooth {angle_deg}` sets every edge hard where its faces meet at more than the angle (60 by default) and soft elsewhere. It is a start, not an answer: on shipped Warcraft III models 60 matches about 73 % of the artists' edges (Classic) and 87 % (Reforged), and 80 a few points more.
  - `keep_hard: true` only adds hard edges.
  - `hard_at_uv_seams: true` also hardens UV seams.
- `mesh_op {op: "hard"}` and `{op: "soft"}` set edges directly. With faces selected, Hard is every edge of them and Soft every edge between them.
- `normals_group` makes the selected faces one group: soft between them, hard round them.
- `normals_weighting {weighting}` picks how faces are weighted into a normal: `even`, `angle`, `area` or `area_angle`. A mesh takes the one that fits its file when it is first written.
- `normals_reshade_all {angle_deg}` starts a model over. It discards custom normals.

## Single normals

- `normals_aim {point}` aims the selection's normals away from a point. `toward: true` aims at it; `parallel: true` gives them all one direction; `blend` (0 to 1) goes part of the way.
- `normals_rotate {rotate}` turns them.
- `normals_paste {normal}` writes one normal to the selection.
- `normals_favor` makes the selected faces shade flat and bends the faces round them to meet. Use it on the large faces beside a bevel.
- `normals_keep` marks normals custom as they stand. `normals_reset` makes them automatic again.
- A custom normal turns with its face when the mesh is moved or reshaped.

## Tangents

- `tangents_rebuild` gives tangents to every mesh that has UVs and none: a Classic model given a normal map needs it. That call rebuilds nothing.
- Where no mesh is without, it rebuilds the selection's tangents from its normals and UVs, or every mesh's with nothing selected.
- `build_missing: true` only builds, and is refused where no mesh is without.
- Commands that change normals rebuild the tangents they move. A UV change does it too.

## Selecting

- Each command takes `mesh`, `level` (`vertices`, `edges`, `faces` or `meshes`) and `where`, as `mesh_op` does. With no selection it acts on whole meshes.

## Checking

- `validate {domains: ["normals"]}` reports hard edges, groups, custom normals and the Check rows:
  - problems: `broken`, `seams` (a soft edge whose sides disagree), `inside_out`, `tangents_missing`, `tangents_broken`, `tangents_mirrored`;
  - notes, which shipped models show too: `faint_hard_edges`, `facing_backwards`, `custom`.
- `render {shading: "clay"}` shows shading without textures; `render {shading: "normals"}` colours by direction.
- A normal map is baked against the normals its mesh had. After changing them, look at the lit render too.
