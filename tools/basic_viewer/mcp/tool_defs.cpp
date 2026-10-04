#include "mcp/tool_defs.h"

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
            "Snapshot of the WhiteoutFlakes Editor. Call it first, and again whenever a call says the model "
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
            "emitters...), meshes, materials, textures, clips (animations and global loops) and tracks (the "
            "animated channels of one clip).\n"
            "Every item carries a `handle`: its name, or `name#k` when names repeat. Every other tool takes "
            "handles, and they survive edits that renumber. Filter with `name` (a glob: `*` and `?`, "
            "case-insensitive) and, for nodes, `node_kind` or `rig_side`. Pick columns with `fields` (default: "
            "a compact set per kind) and page with `limit` and the `cursor` a page returns.\n"
            "Positions are document space: +X forward, +Y left, +Z up, in the model's own units.\n"
            "Example: {\"kind\":\"nodes\",\"name\":\"*hand*\",\"fields\":[\"handle\",\"parent\",\"world\"]}";
        t.annotations = {true, false, true, false};
        t.alwaysLoad = true;
        t.maxResultChars = 200000;
        if (SetSchema(t, R"({
  "type":"object",
  "properties":{
    "kind":{"type":"string","enum":["nodes","meshes","materials","textures","clips","tracks"],
            "description":"What to list."},
    "name":{"type":"string","description":"Glob over names: * any run, ? one character. Case-insensitive."},
    "node_kind":{"type":"string",
                 "enum":["bone","helper","attachment","light","camera","emitter","event","collision","other"],
                 "description":"nodes only."},
    "rig_side":{"type":"string","enum":["left","right","centre"],"description":"nodes only: the detected side."},
    "clip":{"type":"string","description":"tracks only: the clip's handle."},
    "fields":{"type":"array","items":{"type":"string"},"maxItems":24,
              "description":"Columns to return; unknown names are reported. Omit for the defaults."},
    "limit":{"type":"integer","minimum":1,"maximum":1000,"default":200},
    "cursor":{"type":"string","description":"From the previous page's next_cursor."}
  },
  "required":["kind"],
  "additionalProperties":false
})",
                      errors))
            out.push_back(std::move(t));
    }
    {
        ToolDef t;
        t.name = "render";
        t.title = "Render a contact sheet";
        t.description =
            "Renders the active document offscreen from agent cameras -- the user's view never moves -- and "
            "returns ONE labelled contact sheet (PNG): a tile per view, each with an axis triad in its corner "
            "(X red, Y green, Z blue, document axes).\n"
            "views: front (facing the model's front, from +X), back, left (from +Y, the model's left side), "
            "right, top, bottom, iso (front-left, from above), or {\"eye\":[x,y,z],\"target\":[x,y,z]} in "
            "document space. Default: front, left, top, iso.\n"
            "shading: lit (as the game draws it), clay (white, lit: reads form), wire (edges over clay: reads "
            "topology), normals, uv_checker (reads UV stretch and seams), selection (clay with the selected "
            "faces, edges, vertices or nodes in orange; turned-away ones left out), weights (clay tinted by "
            "bone's weights, blue none to red all).\n"
            "bones: true draws the skeleton in cyan, joints and links.\n"
            "pose_sheet: true renders one tile per pose -- rest, arms raised 60, elbows bent 90, hips forward 60, "
            "knees bent 90 -- from the first view, on the agent's own copy: how the skin deforms where it matters.\n"
            "framing: model (default) or selection (the views close in on what is selected).\n"
            "clip + frames (up to 16, default 8): a filmstrip of the clip from the first view, evenly over its "
            "length, on the agent's own copy; with bones the skeleton is drawn posed in each tile.\n"
            "uv_layout: true or {mesh?, set?} draws a UV set instead of the model: islands coloured, cuts white, "
            "overlapping texels red, the 0-1 square yellow.\n"
            "size: the sheet's long edge in pixels, 512-1568 (default 1536); tiles are square.\n"
            "The text block states the sheet's layout; structuredContent gives each tile's eye, target and "
            "up in document space. Render after each stage, and check what numbers cannot show: silhouette, "
            "proportions, symmetry, stretched UVs.";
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
    "shading":{"type":"string","enum":["lit","clay","wire","normals","uv_checker","selection","weights"],"default":"lit"},
    "bone":{"type":"string","description":"shading weights: the bone whose weights are shown."},
    "bones":{"type":"boolean","default":false},
    "pose_sheet":{"oneOf":[{"type":"boolean"},{"type":"object","properties":{"joints":{"type":"string","enum":["auto"]}},"additionalProperties":false}]},
    "framing":{"type":"string","enum":["model","selection"],"default":"model"},
    "clip":{"type":"string","description":"A clip handle: render its frames as a filmstrip."},
    "frames":{"type":"integer","minimum":1,"maximum":16,"default":8},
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
