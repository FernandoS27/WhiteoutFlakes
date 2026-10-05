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

## Checking

- `render` shows the texture with `shading: "lit"`. `render {uv_layout}` shows where the UVs fall on it.
- `scene_query {kind: "textures"}` lists every texture's path.
