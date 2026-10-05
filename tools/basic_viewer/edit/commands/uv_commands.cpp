// `uv_unwrap` (MCP_SERVER_PLAN.md M2.6): Quick unwrap's presets, seams then
// Unwrap and Pack, or a projection, then an optional Relax -- the UV
// workspace's own commands over whole meshes, with Live off and the user's UV
// options put back (F11). It answers with the Check rows, so the agent reads
// what is wrong with the map before it looks at one.

#include "edit/commands/command_args.h"
#include "edit/commands/element_offer.h"
#include "edit/uv_edits.h"
#include "edit/uv_projector.h"
#include "edit/uv_sets.h"
#include "localization.h"

#include <string_view>

namespace whiteout::flakes::edit::commands {

namespace {

/// @p said's sentence in English, its numbers and name filled in order, as
/// the UV window fills them.
std::string UvSentence(const UvRefusal& said) {
    const std::string text = i18n::English(said.key);
    const u32 numbers[] = {said.count, said.other};
    u32 next = 0;
    std::string out;
    for (usize i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 1 < text.size()) {
            const char spec = text[i + 1];
            if (spec == 'd' || spec == 'u') {
                out += std::to_string(next < 2 ? numbers[next] : 0u);
                ++next;
                ++i;
                continue;
            }
            if (spec == 's') {
                out += said.name;
                ++i;
                continue;
            }
            if (spec == '%') {
                out += '%';
                ++i;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

bool IsRefusal(const UvRefusal& said) {
    return said.Refused() && std::string_view(said.key).starts_with("edit.uv.refused.");
}

CommandResult UvUnwrap(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    enum class Method : u8 { Preset, Seams, Project };
    enum class Seams : u8 { Angle, Skeleton, Shape, Keep };
    const Method method = args.Enum("method",
                                    {{"preset", Method::Preset}, {"seams", Method::Seams}, {"project", Method::Project}},
                                    Method::Preset);
    const UvPreset preset = args.Enum(
        "preset",
        {{"character", UvPreset::Character}, {"prop", UvPreset::Prop}, {"hard_surface", UvPreset::HardSurface}},
        UvPreset::Prop);
    const Seams seams = args.Enum(
        "seams", {{"angle", Seams::Angle}, {"skeleton", Seams::Skeleton}, {"shape", Seams::Shape}, {"keep", Seams::Keep}},
        Seams::Angle);
    const wem::geom::uv::ProjectShape shape = args.Enum("shape",
                                                        {{"plane", wem::geom::uv::ProjectShape::Planar},
                                                         {"box", wem::geom::uv::ProjectShape::Box},
                                                         {"cylinder", wem::geom::uv::ProjectShape::Cylinder},
                                                         {"sphere", wem::geom::uv::ProjectShape::Sphere}},
                                                        wem::geom::uv::ProjectShape::Box);
    const UvProjectAxis axis = args.Enum(
        "axis", {{"fit", UvProjectAxis::Fit}, {"x", UvProjectAxis::X}, {"y", UvProjectAxis::Y}, {"z", UvProjectAxis::Z}},
        UvProjectAxis::Fit);
    const f32 angle = args.Number("angle_deg", 60.0f);
    const f32 detail = args.Number("detail", 0.5f);
    const u32 relax = static_cast<u32>(std::clamp(args.Number("relax", 0.0f), 0.0f, 200.0f));
    const bool replace = args.Bool("replace", false);
    const u32 set = static_cast<u32>(args.Number("set", static_cast<f32>(session.UvView().set)));
    if (!args.Ok())
        return args.Failed();
    if (meshes.empty())
        return CommandResult::Fail("no mesh has faces to unwrap; make one with mesh_create first.");
    ToolOptionsScope options(session);
    // Whole meshes, whatever the user has selected in the UV window, and no
    // re-solve behind a mark: each step is the one asked for.
    session.UvView().set = set;
    session.UvView().meshLevel = true;
    session.UvView().live = false;
    Offer offer(context, meshes);
    std::vector<std::string> notices;
    std::string refused;
    // One step: its refusal ends the call, its notice is kept, and the views
    // are made again, since a first UV edit welds the mesh under them.
    const auto step = [&](const UvRefusal& said) {
        if (IsRefusal(said)) {
            refused = UvSentence(said);
            return false;
        }
        if (said.Refused())
            notices.push_back(UvSentence(said));
        offer.Refresh();
        return true;
    };
    bool ok = true;
    switch (method) {
    case Method::Preset:
        if (const u32 placed = PresetReplaces(offer.Scope()); placed > 0 && !replace)
            return CommandResult::Fail(std::to_string(placed) + " island(s) the file placed would be replaced. Pass "
                                       "replace:true to unwrap them anyway, or check the map with validate "
                                       "{domains:[\"uv\"]} first.");
        ok = step(PresetCmd(offer.Scope(), preset));
        break;
    case Method::Seams:
        switch (seams) {
        case Seams::Angle:
            ok = step(SeamsByAngleCmd(offer.Scope(), angle));
            break;
        case Seams::Skeleton:
            ok = step(SeamsFromSkeletonCmd(offer.Scope()));
            break;
        case Seams::Shape:
            ok = step(SeamsFromShapeCmd(offer.Scope(), detail));
            break;
        case Seams::Keep:
            break;
        }
        ok = ok && step(Unwrap(offer.Scope()));
        ok = ok && step(PackCmd(offer.Scope(), PackOptionsOf(session.UvView()), UvPackScope::Everything));
        break;
    case Method::Project: {
        const wem::geom::uv::ProjectFrame frame = ProjectFrameOf(offer.Scope(), shape, axis);
        ok = step(ProjectCmd(offer.Scope(), shape, frame));
        break;
    }
    }
    if (ok && relax > 0)
        ok = step(RelaxCmd(offer.Scope(), relax));
    if (!ok)
        return CommandResult::Fail(refused);
    const UvProblems& problems = CachedProblems(offer.Scope());
    static constexpr const char* kRows[] = {"overlapping", "flipped", "stretched", "outside", "no_map"};
    CommandResult result;
    json::Value rows = json::Value::object();
    std::string counts;
    for (u32 r = 0; r < std::size(kRows); ++r) {
        const usize n = problems.Row(static_cast<UvCheckRow>(r)).size();
        rows.set(kRows[r], Num(static_cast<f64>(n)));
        if (n)
            counts += (counts.empty() ? "" : ", ") + std::to_string(n) + " " + kRows[r];
    }
    json::Value said = json::Value::array();
    for (const std::string& notice : notices)
        said.push(Str(notice));
    result.data.set("set", Num(set));
    result.data.set("problems", Num(problems.Problems()));
    result.data.set("rows", std::move(rows));
    result.data.set("notices", std::move(said));
    json::Value list = json::Value::array();
    for (const u32 m : meshes)
        list.push(MeshSummary(session, m, MeshLevel::Mesh));
    result.data.set("meshes", std::move(list));
    result.text = "Unwrapped " + std::to_string(meshes.size()) + " mesh(es) into set " + std::to_string(set) + ": " +
                  (counts.empty() ? std::string("no problems") : counts) + ".";
    for (const std::string& notice : notices)
        result.text += " " + notice;
    return result;
}

/// The projector as one step (MCP_NEXT_PLAN.md 5.8): Unwrap's projection with
/// the projector's amounts, over whole meshes.
CommandResult UvProject(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    UvProjectorRecipe recipe;
    recipe.shape = args.Enum("shape",
                             {{"plane", wem::geom::uv::ProjectShape::Planar},
                              {"box", wem::geom::uv::ProjectShape::Box},
                              {"cylinder", wem::geom::uv::ProjectShape::Cylinder},
                              {"sphere", wem::geom::uv::ProjectShape::Sphere}},
                             wem::geom::uv::ProjectShape::Planar);
    const UvProjectAxis axis = args.Enum(
        "axis", {{"fit", UvProjectAxis::Fit}, {"x", UvProjectAxis::X}, {"y", UvProjectAxis::Y}, {"z", UvProjectAxis::Z}},
        UvProjectAxis::Fit);
    recipe.scale = args.Vec3("scale").value_or(recipe.scale);
    recipe.flipU = args.Bool("flip_u", false);
    recipe.flipV = args.Bool("flip_v", false);
    recipe.size = args.String("size", "density") == "world" ? UvProjectSize::World : UvProjectSize::ModelDensity;
    recipe.world = args.Number("world", recipe.world);
    recipe.cap = args.Bool("cap", false);
    const u32 set = static_cast<u32>(args.Number("set", static_cast<f32>(session.UvView().set)));
    if (!args.Ok())
        return args.Failed();
    if (meshes.empty())
        return CommandResult::Fail("no mesh has faces to project onto; make one with mesh_create first.");
    ToolOptionsScope options(session);
    session.UvView().set = set;
    session.UvView().meshLevel = false;
    session.UvView().level = UvLevel::Face;
    session.UvView().live = false;
    Offer offer(context, meshes);
    // The projector maps the selected faces: every face of the named meshes,
    // chosen once their views are made.
    UvSelections& picks = session.UvPicksToChange();
    picks = {};
    for (const u32 m : meshes) {
        std::vector<u32> faces(session.Document().models[session.ModelIndex()].meshes[m].faceCount());
        for (u32 f = 0; f < faces.size(); ++f)
            faces[f] = f;
        picks.Of(m).faces.SetAll(faces);
    }
    recipe.frame = ProjectFrameOf(offer.Scope(), recipe.shape, axis);
    const UvRefusal said = ProjectRecipeCmd(offer.Scope(), recipe);
    if (IsRefusal(said))
        return CommandResult::Fail(UvSentence(said));
    CommandResult result;
    result.text = "Projected " + std::to_string(meshes.size()) + " mesh(es) into set " + std::to_string(set) + "." +
                  (said.Refused() ? " " + UvSentence(said) : std::string());
    json::Value list = json::Value::array();
    for (const u32 m : meshes)
        list.push(MeshSummary(session, m, MeshLevel::Mesh));
    result.data.set("meshes", std::move(list));
    return result;
}

/// Add a UV set (a copy of @p json's from), or delete one: the UV window's set
/// buttons, over every mesh of the model.
CommandResult UvSet(CommandContext& context, const json::Value& json, bool add) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 set = static_cast<u32>(args.Number(add ? "from" : "set", static_cast<f32>(session.UvView().set)));
    if (!args.Ok())
        return args.Failed();
    std::vector<u32> meshes;
    for (u32 m = 0; m < session.Document().models[session.ModelIndex()].meshes.size(); ++m)
        meshes.push_back(m);
    Offer offer(context, meshes);
    UvSetEdit edit;
    const std::optional<UvSetRefusal> refused =
        add ? AddUvSet(offer.Scope(), set, edit) : DeleteUvSet(offer.Scope(), set, edit);
    if (refused) {
        UvRefusal said;
        said.key = refused->key;
        said.count = refused->set;
        return CommandResult::Fail(UvSentence(said));
    }
    const u32 active = edit.activeAfter;
    if (!session.Commit(EditStep(std::move(edit))))
        return CommandResult::Fail("Nothing changed.");
    session.UvView().set = add ? active : (set > 0 ? set - 1 : 0);
    session.RequestRebuild();
    CommandResult result;
    result.data.set("sets", Num(UvSetCount(session.Document().models[session.ModelIndex()])));
    result.text = add ? "Added UV set " + std::to_string(active) + ", a copy of set " + std::to_string(set) + "."
                      : "Deleted UV set " + std::to_string(set) + "; the sets above it moved down, their readers with "
                        "them.";
    return result;
}

} // namespace

void RegisterUvCommands(CommandRegistry& r) {
    r.Add("uv_unwrap", "Unwrap whole meshes: a preset (character, prop, hard_surface), or seams (angle, skeleton, "
                       "shape, keep) then Unwrap and Pack, or a projection; then relax. Returns the UV problems.",
          R"({"type":"object","properties":{
            "mesh":{"description":"A mesh handle or a list; every mesh when absent."},
            "method":{"type":"string","enum":["preset","seams","project"],"default":"preset"},
            "preset":{"type":"string","enum":["character","prop","hard_surface"],"default":"prop"},
            "replace":{"type":"boolean","default":false,"description":"Preset: replace islands the file already placed."},
            "seams":{"type":"string","enum":["angle","skeleton","shape","keep"],"default":"angle"},
            "angle_deg":{"type":"number","minimum":1,"maximum":180,"default":60},
            "detail":{"type":"number","minimum":0,"maximum":1,"default":0.5},
            "shape":{"type":"string","enum":["plane","box","cylinder","sphere"],"default":"box"},
            "axis":{"type":"string","enum":["fit","x","y","z"],"default":"fit"},
            "relax":{"type":"integer","minimum":0,"maximum":200,"default":0},
            "set":{"type":"integer","minimum":0,"maximum":7}},
            "additionalProperties":false})",
          {}, UvUnwrap);
    r.Add("uv_project",
          "Project UVs onto whole meshes through the projector: a plane, box, cylinder or sphere framed on an axis "
          "or fitted, scaled and flipped, at the model's density or so many units a tile.",
          R"({"type":"object","properties":{
            "mesh":{"description":"A mesh handle or a list; every mesh when absent."},
            "shape":{"type":"string","enum":["plane","box","cylinder","sphere"],"default":"plane"},
            "axis":{"type":"string","enum":["fit","x","y","z"],"default":"fit"},
            "scale":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "flip_u":{"type":"boolean","default":false},"flip_v":{"type":"boolean","default":false},
            "size":{"type":"string","enum":["density","world"],"default":"density"},
            "world":{"type":"number","minimum":0,"default":256,"description":"size world: model units a tile."},
            "cap":{"type":"boolean","default":false,"description":"A cylinder's caps planar."},
            "set":{"type":"integer","minimum":0,"maximum":7}},
            "additionalProperties":false})",
          {}, UvProject);
    r.Add("uv_set_add", "Add a UV set to every mesh: a copy of set from (the one being edited by default).",
          R"({"type":"object","properties":{"from":{"type":"integer","minimum":0,"maximum":7}},"additionalProperties":false})",
          {}, [](CommandContext& c, const json::Value& j) { return UvSet(c, j, true); });
    r.Add("uv_set_remove", "Delete a UV set from every mesh; refused while a material layer reads it, or for the last.",
          R"({"type":"object","properties":{"set":{"type":"integer","minimum":0,"maximum":7}},"required":["set"],"additionalProperties":false})",
          {.destructive = true}, [](CommandContext& c, const json::Value& j) { return UvSet(c, j, false); });
}

} // namespace whiteout::flakes::edit::commands
