# Textures

How to put a picture on a mesh with `texture_import`, `asset_find` and `material_set`.

## A game texture

- `asset_find {query, kind: "texture"}` searches the names in the open game storage. Every word of the query must match; `*` and `?` glob, and a leading `-` excludes. The first search lists the storage, which takes a few seconds.
- The paths it returns go straight into `material_set {op: "texture_add", path}`. Then `material_set {op: "add", texture}` makes a material over it, and `material_set {op: "assign", material, meshes}` puts it on meshes.
- Reforged storages serve many textures as `.dds`. A Classic save writes each one as BLP1 beside the model and stores it under the `.blp` name.

## Your own picture

- `texture_import {source: "file", path}` reads a picture on disk (`.png`, `.tga`, `.jpg`, `.bmp`, `.dds` or `.blp`).
- `texture_import {source: "colour", colour}` and `{source: "gradient", colour, colour_to, direction}` make one. Colours are `[r, g, b]` or `[r, g, b, a]`, 0 to 1, and `size` is `[w, h]` (64 x 64 by default).
- Each side must be a power of two, 4096 at most. Anything else is refused, and the error names the nearest sizes that fit.
- Classic documents get BLP1. Reforged ones get DDS: BC1, or BC3 when a texel is not fully opaque.
- The file is written under the model's folder, at `name` (by default `Textures/<stem>`). The model stores that path. A new document has no folder yet: pass `folder`, one the user lets you write into, and `doc_save` the model there.
- `material` puts the texture on that material's first layer; `new_material: true` makes a material over it. Either way the call is one undo step. The file stays on disk after an undo.

## Layers and shaders

`material_set` edits the layer stack of the profile being edited:

- `layer_add {after?}`, `layer_duplicate`, `layer_remove` and `layer_move {direction}` keep each layer's keys with it.
- `shader {shader: sd | hd | sd_on_hd | crystal}`: an HD layer (Reforged only) reads six slots: diffuse, normal, ORM, emissive, team colour and environment. `stock_slot {slot}` points one at the stock texture: a flat normal, a neutral ORM.
- `texture_animation {layer}` gives a layer UV animation; key its `uvTranslate`, `uvRotate` and `uvScale` with `track_edit`.
- `copy` duplicates a material with its keys; `add_to_profile {profile}` gives it a block in a profile that lacks one; `set {record: {material}, fields}` writes any field as `record_get` reads it.
- `texture_copy`, `texture_remove {textures, replacement}` and `texture_set {record: {texture}, fields}` work on the texture table. A texture something reads is removed only with a replacement.

## Texture sets

A layer's colour map can change over time in two ways. Both are the layer's `textureIndex` track, whose keys name textures.

- **A looping set** shows frames one after another on a global loop of its own, under every animation: water, fire, a screen. `material_set {op: "texture_loop", material, layer, frames: [{texture, ms}], ms}` makes or replaces it. `ms` is each frame's time unless a frame gives its own. The layer's own texture becomes the first frame.
- `texture_loop_numbered {first, count, ms}` appends a numbered run of files to the loop (`Textures\Water0001.blp`, `Water0002.blp`, ...) and adds the textures the document lacks. It counts the last number in the file's name, so `Water_0001_Normal.tif` runs on to `Water_0002_Normal.tif`.
- **A keyed set** is several textures and a default. The layer's own texture is the default: every animation shows it until it keys another one. Key it with `track_edit {op: "key", clip, ms, target: {material, layer, channel: "textureIndex"}, value}`, where `value` is a texture's handle. The texture holds from key to key: the track's controller is `step`.
- A track is a loop's or the animations', never both: `texture_loop` on a keyed set removes its keys first.
- `texture_set_replace {from, to}` points every key that names one texture at another. `texture_set_clear` removes the keys and leaves the layer its one texture.
- `material_set {op: "layer", material}` answers with each layer's `texture_set`: its kind, a loop's frames and clip, a keyed set's textures and how many keys name each.
- **An HD or Crystal layer has a set for each of its slots**, not only its colour map. The four set ops take `slot: "diffuse" | "normal" | "orm" | "emissive" | "team"` (`diffuse`, the colour map, when omitted), and a slot is keyed on its own channel: `normalTextureIndex`, `ormTextureIndex`, `emissiveTextureIndex`, `teamColorTextureIndex`. A layer's answer lists the slots that have a set under `slot_texture_sets`. A classic layer has its colour map alone.

## Checking

- `render` shows the texture with `shading: "lit"`. `render {uv_layout}` shows where the UVs fall on it.
- `scene_query {kind: "textures"}` lists every texture's path.
