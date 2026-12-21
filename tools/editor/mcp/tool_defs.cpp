#include "mcp/tool_defs.h"

#include "edit/commands/command_registry.h"

namespace whiteout::flakes::mcp {

bool SetSchema(ToolDef& tool, std::string_view schema, std::vector<std::string>& errors) {
    json::ParseResult parsed = json::Parse(schema);
    if (!parsed.ok()) {
        errors.push_back(tool.name + ": schema is not JSON: " + parsed.error + " at " + std::to_string(parsed.offset));
        return false;
    }
    tool.inputSchema = std::move(*parsed.value);
    return true;
}

std::vector<ToolDef> BuildCuratedTools(std::vector<std::string>* errors) {
    std::vector<std::string> local;
    std::vector<std::string>& sink = errors ? *errors : local;
    std::vector<ToolDef> tools;
    AppendReadTools(tools, sink);
    AppendEditTools(tools, sink);
    return tools;
}

// ---- M0: read-only ------------------------------------------------------------

void AppendReadTools(std::vector<ToolDef>& out, std::vector<std::string>& errors) {
    {
        ToolDef t;
        t.name = "editor_status";
        t.title = "Editor status";
        t.description =
            "Snapshot of the WhiteoutFlakes+ Editor. Call it first, and again whenever a call says the model "
            "changed under you.\n"
            "Returns: the open documents (title, which one is active, whether it is in Edit Mode or why it "
            "cannot be, unsaved changes); the active workspace and edit profile; the undo journal (entries, "
            "cursor); the user's selection counts; whether the user is in the middle of a gesture (your edits "
            "wait for it); and the document's axes and units.\n"
            "Document space is the same for every model: +X forward (the way the model faces), +Y left, +Z up. "
            "Tools act on the ACTIVE document only.";
        t.annotations = {true, false, true, false};
        t.alwaysLoad = true;
        if (SetSchema(t, R"({"type":"object","properties":{},"additionalProperties":false})", errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "scene_query";
        t.title = "Query the scene";
        t.description =
            "Lists what the active document holds in Edit Mode: nodes (bones, helpers, attachments, lights, "
            "emitters...), meshes, materials, textures, clips (animations and global loops), stages (pose stages: "
            "constraints and IK) and tracks (the animated channels of one clip, each with its target kind and sub).\n"
            "Every item carries a `handle`: its name, or `name#k` when names repeat. Every other tool takes "
            "handles, and they survive edits that renumber. Filter with `name` (a glob: `*` and `?`, "
            "case-insensitive) and, for nodes, `node_kind` or `rig_side`. Pick columns with `fields` (default: "
            "a compact set per kind; ask for `handle` too) and page with `limit` and the `cursor` a page returns. "
            "A node's `conventions` field gives its bone length, its axis toward its child and, for a prop or an "
            "unlabelled bone, the long axis of what is skinned to it, all in its own frame. A texture's `status` "
            "(loaded, missing, pending, unused, replaceable), `resolved` (the file the viewer read, or "
            "storage:<path>) and `reason` say why one draws white.\n"
            "Positions are document space: +X forward, +Y left, +Z up, in the model's own units.\n"
            "Example: {\"kind\":\"nodes\",\"name\":\"*hand*\",\"fields\":[\"handle\",\"parent\",\"world\"]}";
        t.annotations = {true, false, true, false};
        t.alwaysLoad = true;
        t.maxResultChars = 200000;
        // The command's own schema, which is what checks the call.
        if (const edit::commands::CommandSpec* spec = edit::commands::Registry().Get("scene_query")) {
            t.inputSchema = spec->schema;
            out.push_back(std::move(t));
        } else {
            errors.push_back("scene_query names no command");
        }
    }
    {
        ToolDef t;
        t.name = "effect_forecast";
        t.title = "Forecast a StarCraft II trail";
        t.description =
            "The strip a StarCraft II ribbon without a spline would draw at a moment of a clip, had it run with the "
            "values it has now: the game's own emitter replayed over the window before that moment, on a private "
            "copy of the model (the user's view never moves).\n"
            "`effect` is the ribbon's node handle; `clip` a clip's name (none: the rest pose); `time_s` the moment "
            "in it (default 1).\n"
            "Returns: the nodes oldest first (position in document space, half width, age along the trail from 0 at "
            "the head to 1 at its end, and `extended` for the part past the true end, which the forecast runs on to "
            "show where a longer life or length would reach); the cut where a length-ended trail ends; the segment "
            "and triangle counts; the length and the reach from the emitter; the technique the game runs it with "
            "and why; and what the forecast finds, each with its fix: a wave too coarsely sampled (`fix_divisions`), "
            "a strip turning edge-on (`fix_flag`, Accurate GPU Tangents), a faceted trail, one that never reaches its "
            "Max Length (`fix_max_length`), a billboard's unread twist.";
        t.annotations = {true, false, true, false};
        if (SetSchema(t, R"({"type":"object","properties":{
                "effect":{"type":"string","description":"The ribbon's node handle."},
                "clip":{"type":"string","description":"A clip's name; none poses the rest."},
                "time_s":{"type":"number","minimum":0,"description":"Seconds into the clip."}},
                "required":["effect"],"additionalProperties":false})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "render";
        t.title = "Render a contact sheet";
        t.description =
            "Renders the active document offscreen from agent cameras -- the user's view never moves -- and "
            "returns ONE labelled contact sheet (PNG), a tile per view with an axis triad (X red, Y green, Z blue, "
            "document axes).\n"
            "views: front (from +X), back, left (from +Y), right, top, bottom, iso, or {eye, target} in document "
            "space. Default: front, left, top, iso.\n"
            "shading: lit (as the game draws it), clay (reads form), wire (topology), normals, uv_checker (stretch "
            "and seams), selection (the selection in orange), weights (bone's weights, blue none to red all), "
            "physics (bodies by state, joints' ranges, colliders, cages and fields; bodies labelled b<id> <mass>).\n"
            "bones: true draws the skeleton in cyan. pose_sheet: true renders rest, arms raised 60, elbows bent 90, "
            "hips forward 60 and knees bent 90 on the agent's own copy: how the skin deforms.\n"
            "framing: model (default) or selection. focus [nodes] closes in on those nodes and their children over "
            "every tile: a close-up of the hands.\n"
            "clip + frames (1-16, default 8) or ms [..]: a filmstrip on the agent's copy, one camera for every tile, "
            "bones posed per tile; outside Edit Mode, of the sequence of that name on the user's actor, put back "
            "after. clips [a, b] draws a row per clip. trail {node, offset?} draws the path of the "
            "node (or of a point it carries, in its frame: a blade's tip) over the clip, keys labelled in ms, "
            "where it stands ringed white.\n"
            "compare: a checkpoint id (taken with snapshot document): the checkpoint and now from the same "
            "cameras, side by side, or a strip's rows above and below.\n"
            "uv_layout: true or {mesh?, set?} draws a UV set: islands coloured, cuts white, overlaps red, 0-1 "
            "square yellow.\n"
            "size: the long edge, 512-1568 (default 1536).\n"
            "The text states the layout; structuredContent gives each tile's eye, target and up. Render after each "
            "stage, and check what numbers cannot show: silhouette, proportions, symmetry, stretched UVs.";
        t.annotations = {true, false, true, false};
        t.render = true;
        t.alwaysLoad = true;
        if (SetSchema(t, R"({
  "type":"object",
  "properties":{
    "views":{"type":"array","minItems":1,"maxItems":16,
      "items":{"oneOf":[
        {"type":"string","enum":["front","back","left","right","top","bottom","iso"]},
        {"type":"object","properties":{
          "eye":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
          "target":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
          "label":{"type":"string","maxLength":24}},
          "required":["eye","target"],"additionalProperties":false}]},
      "description":"Each item is a view name or {\"eye\":[..],\"target\":[..]}."},
    "shading":{"type":"string","enum":["lit","clay","wire","normals","uv_checker","selection","weights","physics"],"default":"lit"},
    "bone":{"type":"string","description":"shading weights: the bone whose weights are shown."},
    "bones":{"type":"boolean","default":false},
    "pose_sheet":{"oneOf":[{"type":"boolean"},{"type":"object","properties":{"joints":{"type":"string","enum":["auto"]}},"additionalProperties":false}]},
    "framing":{"type":"string","enum":["model","selection"],"default":"model"},
    "clip":{"type":"string","description":"A clip handle: render its frames as a filmstrip."},
    "frames":{"type":"integer","minimum":1,"maximum":16,"default":8},
    "ms":{"type":"array","items":{"type":"number","minimum":0},"minItems":1,"maxItems":16,
      "description":"clip: the tiles' times, ms, clamped to the clip."},
    "clips":{"type":"array","items":{"type":"string"},"minItems":1,"maxItems":4,
      "description":"In place of clip: a row of tiles per clip."},
    "focus":{"type":"array","items":{"type":"string"},"minItems":1,"maxItems":32,
      "description":"Node handles the views close in on, with their children, over every tile."},
    "trail":{"type":"object","properties":{
      "node":{"type":"string"},
      "offset":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
      "step_ms":{"type":"integer","minimum":5,"maximum":500,"default":33}},
      "required":["node"],"additionalProperties":false},
    "compare":{"type":"string","description":"A checkpoint id (history checkpoint with snapshot document)."},
    "uv_layout":{"oneOf":[{"type":"boolean"},{"type":"object","properties":{
      "mesh":{"description":"A mesh handle or a list; every mesh when absent."},
      "set":{"type":"integer","minimum":0,"maximum":7}},"additionalProperties":false}]},
    "size":{"type":"integer","minimum":512,"maximum":1568,"default":1536}
  },
  "additionalProperties":false
})",
                      errors))
            out.push_back(std::move(t));
    }
}

} // namespace whiteout::flakes::mcp
