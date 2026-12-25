// The Normals workspace's verbs as commands (EDIT_MODE_NORMALS_DESIGN.md §7-§10):
// smoothing by angle and by group, the normals set by hand, the tangents, and
// the Check rows. Each runs the editor's own command (normal_edits.h) over the
// session's views, so one call is what one press is: one journal entry. Hard
// and Soft are `mesh_hard` and `mesh_soft` (mesh_commands.cpp), which take
// every level.

#include "edit/commands/command_args.h"
#include "edit/commands/element_offer.h"
#include "edit/commands/normals_text.h"
#include "edit/commands/selection_query.h"
#include "edit/mesh_stats.h"
#include "edit/normal_edits.h"
#include "localization.h"

#include <algorithm>
#include <functional>
#include <string>

namespace whiteout::flakes::edit::commands {

std::string NormalsText(const NormalsSaid& said) {
    if (!said.key)
        return {};
    // The catalog's sentence with its numbers in, in order. A translation is
    // data, never a format string.
    const std::string text = i18n::English(said.key);
    std::string out;
    u32 next = 0;
    for (usize i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 1 < text.size() && (text[i + 1] == 'd' || text[i + 1] == 'u')) {
            out += std::to_string(next < 3 ? said.numbers[next] : 0u);
            ++next;
            ++i;
        } else if (text[i] == '%' && i + 1 < text.size() && text[i + 1] == '%') {
            out += '%';
            ++i;
        } else {
            out += text[i];
        }
    }
    return out;
}

namespace {

namespace shading = ::whiteout::models::wem::geom::shading;

constexpr u8 Bit(MeshLevel level) {
    return static_cast<u8>(1u << static_cast<u8>(level));
}
constexpr u8 kVertices = Bit(MeshLevel::Vertex);
constexpr u8 kEdges = Bit(MeshLevel::Edge);
constexpr u8 kFaces = Bit(MeshLevel::Polygon);
constexpr u8 kMeshes = Bit(MeshLevel::Mesh);
constexpr u8 kAny = kVertices | kEdges | kFaces | kMeshes;

using Body = std::function<NormalsSaid(Args& args, const ElementScope& scope, MeshLevel level)>;

/// Every command's frame, as a mesh op's: its meshes and level, `where`
/// selecting first, the tool options at their defaults, then the body.
CommandResult Run(CommandContext& context, const json::Value& json, std::string_view name, MeshLevel natural,
                  u8 allowed, const Body& body) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    MeshLevel level = natural;
    if (args.Has("level")) {
        const std::string named = args.String("level");
        const std::optional<MeshLevel> wanted = LevelNamed(named);
        if (!wanted || !(allowed & Bit(*wanted)))
            return CommandResult::Fail(std::string(name) + " does not run on '" + named + "'.");
        level = *wanted;
    }
    if (!args.Ok())
        return args.Failed();
    if (meshes.empty())
        return CommandResult::Fail("no mesh has faces; make one with mesh_create first.");
    ToolOptionsScope options(session);
    Offer offer(context, meshes);
    if (const json::Value* where = args.Raw("where"); where && !where->isNull()) {
        if (level == MeshLevel::Mesh)
            return CommandResult::Fail(std::string(name) + " at the meshes level takes mesh, not where.");
        std::string error;
        std::vector<std::pair<u32, std::vector<u32>>> found;
        usize count = 0;
        for (const u32 m : offer.Meshes()) {
            const PreparedMesh* view = offer.View(m);
            if (!view)
                continue;
            found.emplace_back(m, QueryElements(session, *view, m, level, *where, error));
            if (!error.empty())
                return CommandResult::Fail(error);
            count += found.back().second.size();
        }
        if (count == 0)
            return CommandResult::Fail("where matched no " + std::string(LevelName(level)) + "; " + std::string(name) +
                                       " did not run.");
        session.SetSelectionAsStep([&] {
            ElementSelections& picks = session.ElementPicksToChange();
            picks.ClearAt(level);
            for (const auto& [m, ids] : found)
                picks.Of(m).At(level).SetAll(ids);
        });
    } else if (level == MeshLevel::Mesh) {
        // The meshes named are the ones it runs on, whatever the Mesh level's
        // selection holds: an agent names meshes, it does not select them.
        session.MeshPicks().Clear();
    }
    const NormalsSaid said = body(args, offer.Scope(), level);
    if (!args.Ok())
        return args.Failed();
    if (said.Refused())
        return CommandResult::Fail(NormalsText(said) + " (" + std::string(name) + " on " + LevelName(level) + ".)");
    if (level != MeshLevel::Mesh)
        session.SetLevel(level);
    offer.Refresh();
    const NormalsStatus& status = StatusOf(offer.Scope());
    CommandResult result;
    json::Value numbers = json::Value::array();
    for (const u32 n : said.numbers)
        numbers.push(Num(n));
    result.data.set("numbers", std::move(numbers));
    result.data.set("hard_edges", Num(status.hardEdges));
    result.data.set("groups", Num(status.groups));
    result.data.set("custom_normals", Num(status.custom));
    result.data.set("file_vertices", Num(WrittenVertices(session.Document(), session.ModelIndex(),
                                                    NormalsMeshes(offer.Scope()), session.DrawnProfile())));
    result.text = NormalsText(said);
    return result;
}

const char* kFrame = R"("mesh":{"description":"A mesh handle or a list; every mesh when absent."},)"
                     R"("level":{"type":"string","enum":["vertices","edges","faces","meshes"]},)"
                     R"("where":{"type":"object","description":"Selects at the level first, as select's where does."})";

std::string Schema(const char* own) {
    std::string schema = std::string(R"({"type":"object","properties":{)") + kFrame;
    if (own && *own)
        schema += std::string(",") + own;
    return schema + R"(},"additionalProperties":false})";
}

std::optional<shading::Weighting> WeightingNamed(const std::string& name) {
    static constexpr const char* kNames[] = {"even", "angle", "area", "area_angle"};
    for (u32 i = 0; i < std::size(kNames); ++i)
        if (name == kNames[i])
            return static_cast<shading::Weighting>(i);
    return std::nullopt;
}

CommandResult AutoSmooth(CommandContext& context, const json::Value& json) {
    return Run(context, json, "normals_auto_smooth", MeshLevel::Mesh, kAny,
               [](Args& args, const ElementScope& scope, MeshLevel level) {
                   AutoSmoothParams params;
                   params.angleDeg = args.Number("angle_deg", 60.0f);
                   params.keepHard = args.Bool("keep_hard", false);
                   params.hardAtUvSeams = args.Bool("hard_at_uv_seams", false);
                   return RunAutoSmooth(scope, level, params);
               });
}

CommandResult Group(CommandContext& context, const json::Value& json) {
    return Run(context, json, "normals_group", MeshLevel::Polygon, kFaces | kMeshes,
               [](Args&, const ElementScope& scope, MeshLevel level) { return RunGroup(scope, level); });
}

CommandResult ReshadeAll(CommandContext& context, const json::Value& json) {
    return Run(context, json, "normals_reshade_all", MeshLevel::Mesh, kMeshes,
               [](Args& args, const ElementScope& scope, MeshLevel) {
                   return RunReshadeAll(scope, args.Number("angle_deg", 60.0f));
               });
}

CommandResult Weighting(CommandContext& context, const json::Value& json) {
    return Run(context, json, "normals_weighting", MeshLevel::Mesh, kMeshes,
               [](Args& args, const ElementScope& scope, MeshLevel) {
                   const std::string name = args.String("weighting");
                   const std::optional<shading::Weighting> weighting = WeightingNamed(name);
                   if (!weighting) {
                       args.Fail("weighting '" + name + "' is not one of: even, angle, area, area_angle.");
                       return NormalsSaid{};
                   }
                   return RunWeighting(scope, *weighting);
               });
}

CommandResult Aim(CommandContext& context, const json::Value& json) {
    return Run(context, json, "normals_aim", MeshLevel::Polygon, kAny,
               [](Args& args, const ElementScope& scope, MeshLevel level) {
                   AimParams params;
                   const std::optional<Vector3f> point = args.Vec3("point");
                   if (!point) {
                       args.Fail("normals_aim needs point [x, y, z].");
                       return NormalsSaid{};
                   }
                   params.point = *point;
                   params.toward = args.Bool("toward", false);
                   params.parallel = args.Bool("parallel", false);
                   params.blend = std::clamp(args.Number("blend", 1.0f), 0.0f, 1.0f);
                   return RunAim(scope, level, params);
               });
}

CommandResult Rotate(CommandContext& context, const json::Value& json) {
    return Run(context, json, "normals_rotate", MeshLevel::Polygon, kAny,
               [](Args& args, const ElementScope& scope, MeshLevel level) {
                   const std::optional<Quaternion> turn = args.Rotation("rotate");
                   if (!turn) {
                       args.Fail("normals_rotate needs rotate: Euler degrees [x, y, z] or a quaternion [x, y, z, w].");
                       return NormalsSaid{};
                   }
                   return RunRotate(scope, level, *turn);
               });
}

CommandResult Paste(CommandContext& context, const json::Value& json) {
    return Run(context, json, "normals_paste", MeshLevel::Polygon, kAny,
               [](Args& args, const ElementScope& scope, MeshLevel level) {
                   const std::optional<Vector3f> normal = args.Vec3("normal");
                   if (!normal || normal->length() < 1e-6f) {
                       args.Fail("normals_paste needs normal [x, y, z], not zero.");
                       return NormalsSaid{};
                   }
                   return RunPaste(scope, level, *normal);
               });
}

CommandResult Favor(CommandContext& context, const json::Value& json) {
    return Run(context, json, "normals_favor", MeshLevel::Polygon, kFaces,
               [](Args&, const ElementScope& scope, MeshLevel level) { return RunFavor(scope, level); });
}

CommandResult Keep(CommandContext& context, const json::Value& json) {
    return Run(context, json, "normals_keep", MeshLevel::Polygon, kAny,
               [](Args&, const ElementScope& scope, MeshLevel level) { return RunKeep(scope, level); });
}

CommandResult Reset(CommandContext& context, const json::Value& json) {
    return Run(context, json, "normals_reset", MeshLevel::Polygon, kAny,
               [](Args&, const ElementScope& scope, MeshLevel level) { return RunReset(scope, level); });
}

CommandResult TangentsRebuild(CommandContext& context, const json::Value& json) {
    return Run(context, json, "tangents_rebuild", MeshLevel::Mesh, kAny,
               [](Args& args, const ElementScope& scope, MeshLevel level) {
                   return args.Bool("build_missing", false) ? RunBuildTangents(scope) : RunTangents(scope, level);
               });
}

} // namespace

void RegisterNormalsCommands(CommandRegistry& r) {
    constexpr CommandHints kWrites{};
    r.Add("normals_auto_smooth",
          "Auto smooth: every edge the selection names (every edge with none) set hard where its faces meet at more "
          "than angle_deg, soft elsewhere. A start: it finds about half the hard edges an artist draws.",
          Schema(R"("angle_deg":{"type":"number","minimum":0,"maximum":180,"default":60},)"
                 R"("keep_hard":{"type":"boolean","default":false,"description":"Only add hard edges."},)"
                 R"("hard_at_uv_seams":{"type":"boolean","default":false})"),
          kWrites, AutoSmooth);
    r.Add("normals_group", "One smooth group of the selected faces: soft between them, hard round them.",
          Schema(""), kWrites, Group);
    r.Add("normals_reshade_all",
          "Start over: Auto smooth every mesh at angle_deg, every normal back to automatic, every tangent rebuilt. "
          "Discards hand-made normals.",
          Schema(R"("angle_deg":{"type":"number","minimum":0,"maximum":180,"default":60})"), kWrites, ReshadeAll);
    r.Add("normals_weighting",
          "How a mesh's faces are weighted into each normal, and its automatic normals recomputed by it. A mesh "
          "takes the one that fits its file when it is first written.",
          Schema(R"("weighting":{"type":"string","enum":["even","angle","area","area_angle"]})"), kWrites, Weighting);
    r.Add("normals_aim",
          "The selection's normals aimed away from point (toward it with toward), or all along the one direction from "
          "point to the selection's centre (parallel). They become custom.",
          Schema(R"("point":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},)"
                 R"("toward":{"type":"boolean","default":false},"parallel":{"type":"boolean","default":false},)"
                 R"("blend":{"type":"number","minimum":0,"maximum":1,"default":1})"),
          kWrites, Aim);
    r.Add("normals_rotate", "The selection's normals turned. They become custom.",
          Schema(R"("rotate":{"description":"Euler degrees [x, y, z] or a quaternion [x, y, z, w]."})"), kWrites,
          Rotate);
    r.Add("normals_favor",
          "The selected faces shade flat and the faces round them bend to meet: face-weighted shading for bevels.",
          Schema(""), kWrites, Favor);
    r.Add("normals_paste", "One normal written to the selection. It becomes custom.",
          Schema(R"("normal":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3})"), kWrites, Paste);
    r.Add("normals_keep", "Mark the selection's normals custom as they stand, so reshaping the mesh turns them "
                          "with their faces instead of recomputing them.",
          Schema(""), kWrites, Keep);
    r.Add("normals_reset", "The selection's normals back to automatic.", Schema(""), kWrites, Reset);
    r.Add("tangents_rebuild",
          "Tangents from the normals and UVs: built for every mesh that has UVs and none, and where no mesh is "
          "without, the selection's rebuilt (every mesh's with none). build_missing only builds.",
          Schema(R"("build_missing":{"type":"boolean","default":false})"), kWrites, TangentsRebuild);
}

} // namespace whiteout::flakes::edit::commands
