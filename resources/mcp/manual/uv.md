# UV

How to lay out texture coordinates with `uv_unwrap`, and check them.

## The quick way

- `uv_unwrap {mesh}` runs Quick unwrap's Prop preset over whole meshes as one undo step. It answers with the Check rows: overlapping, flipped, stretched, outside the 0-1 square, and no map.
- Presets:
  - `prop` marks seams by shape and lays the islands out to fill the square.
  - `character` cuts along the skeleton and stacks mirrored halves, so both arms share texels.
  - `hard_surface` lays four-cornered islands out as rectangles.
- A preset asks first when the file already placed islands: pass `replace: true` to lay them out anew. A primitive's own map counts as placed.

## Choosing the road

- `method: "seams"` marks seams, then unwraps the islands they cut and packs everything. `seams` is one of:
  - `angle`: edges sharper than `angle_deg`;
  - `skeleton`: along the bones;
  - `shape`: by shape, with `detail` from 0 to 1;
  - `keep`: the marks already there.
- `method: "project"` projects through a `plane`, `box`, `cylinder` or `sphere` along `fit`, `x`, `y` or `z`.
- `relax` adds passes of Relax after either one.

## Sets

- Set 0 is the one the textures read. `set` picks another set, which only exists once something has made it.

## Checking

- `validate {domains: ["uv"]}` reports the same rows, with a few example islands per row.
- `render {uv_layout: {mesh}}` draws the map itself:
  - each island has its own colour;
  - cuts are white and inner edges grey;
  - texels two islands share are red;
  - the 0-1 square is yellow.
- `render {shading: "uv_checker"}` shows the checker on the model. Even squares mean even density; stretched or skewed ones mean stretch.
