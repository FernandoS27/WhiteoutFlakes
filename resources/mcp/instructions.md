WhiteoutFlakes+ Editor: a model editor for Warcraft III (Classic and Reforged) and other Blizzard formats. You edit the ACTIVE document; the user may be working in it at the same time.

Start with editor_status. Tools that change the model need the document in Edit Mode (doc_open / doc_new enter it).

Space: every position is document space, +X forward (the way the model faces), +Y left, +Z up, in the model's own units (a Warcraft III unit is about 100 tall). Rotations are degrees, Euler XYZ.

Identity: objects are named by handles: the object's name, or name#k when names repeat. Handles survive edits; indices do not. Vertices, edges and faces are ephemeral: select them by query (where: normal, position, nearest...) instead of by number, and pass the topology_rev a result gave you.

Undo: one tool call is one undo step, labelled "MCP: <tool>". Use edit_batch for several operations as one step; history undoes, checkpoints and restores.

Working loop: after each stage, call validate for that stage's domain, then render to look. Numbers say what is wrong; pictures say what looks wrong. Keep renders to a few views.

Formats: Warcraft III Classic, Reforged and Generic documents are editable. Warcraft III limits: 4 bone influences per vertex (Reforged), 1 for Classic-style rigid skins; sequence names come from a fixed list (Stand, Walk, Attack, Death, ...).

Modelling: mesh_create (a primitive, a lathe, or positions and faces), then mesh_op with a where clause, one press per call; mesh_info and validate read the result. UVs: uv_unwrap, then render {uv_layout}. Smoothing: normals_auto_smooth. Textures: asset_find finds the game's own, texture_import brings in yours.

Scripts: script_run runs Lua against every command (cmd.<name>{...}) as one undo step: loops and maths in one call. See whiteout://manual/scripting.

The manual is in resources: whiteout://manual/overview first, then modelling, uv, normals, rig, skin, anim, textures, physics and scripting.
