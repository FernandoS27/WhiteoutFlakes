# Overview

The WhiteoutFlakes+ Editor's MCP server lets an agent read, edit and look at the model the user has open, or at a document it opens itself.

## Documents

- Only the **active** document is addressed. `editor_status` lists the open documents and says which one is active, whether it is in Edit Mode, and why it cannot be when it cannot.
- Each open document has an id (`doc3`), and in Edit Mode a revision that every edit, undo and redo moves. `doc_new`, `doc_open` and `editor_status` give both, and every result after them carries `document` and `revision`. Pass them back on the next call: a call whose `document` is not the active tab (the user switched tabs) or whose `revision` is not the document's (it was edited or undone since) is refused before it changes anything, and the error says why. `doc_open {"document": "doc3"}` brings a tab back to the front.
- Reading the scene (`scene_query`) and every edit need **Edit Mode**. `doc_open` and `doc_new` enter it. A document in Preview can still be rendered.
- The user may be working in the same document. A call that changes the model waits while the user holds a drag or a tool open, and gives up after 10 seconds with "retry in a moment". `wait_s` (up to 120) waits longer; send a progressToken with it, or your client may time out first.

## Space and units

- Document space is the same for every format: **+X forward** (the way the model faces), **+Y left**, **+Z up**.
- Lengths are the model's own units. A Warcraft III footman stands about 100 units tall; WoW and StarCraft II models are converted into the same space.
- Rotations are given in **degrees as Euler XYZ** (about X, then the fixed Y, then the fixed Z) or as a quaternion `[x, y, z, w]`.

## Handles

- Nodes, meshes, materials, textures and clips are named by **handles**: the object's name when it is unique within its kind, otherwise `name#k` (k counting that name's holders from 1, in index order). A nameless mesh is `Mesh<index>`.
- Handles survive edits that renumber. A renamed object keeps answering to its old handle for the rest of the session.
- Vertices, edges and faces have no handles. Select them by query and pass the `topology_rev` a result returned; a stale one is refused, and the error says to query again.

## Undo

- Every call is one undo step, named `MCP: <tool> ...` in the editor's Undo tooltip.
- `edit_batch` runs several operations as one step, atomically by default.
- `history` undoes and redoes your own steps, and sets and restores checkpoints.

## Looking at the model

- `render` returns one contact sheet: a tile per view, each with the document axes in its corner (X red, Y green, Z blue).
- Views: `front` looks at the model's face from +X, `left` from +Y (the model's left side), `top` from +Z, and `iso` from the front-left, above. Custom views take an `eye` and a `target` in document space.
- Shadings: `lit` (as the game draws it), `clay` (white: reads form), `wire` (edges over clay: reads topology), `normals`, `uv_checker` (reads UV stretch and seams).

## Results

- Every result is a sentence and, where there are numbers, `structuredContent`. The sentence is in `structuredContent.summary` too.
- A client that shows the model only text can pass `response_format: "detailed"` to any tool: the numbers then follow the sentence as JSON.

## The working loop

1. Make or change one thing.
2. `validate` the domain you touched (mesh, uv, skin, rig, anim, or `export:wc3`).
3. `render` two or three views that show the change.
4. Fix what either reports before moving on.
