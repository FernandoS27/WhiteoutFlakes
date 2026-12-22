// The Mesh workspace's verbs as commands (MCP_SERVER_PLAN.md M2.3, M2.4):
// `mesh_op`'s ops, `transform` on elements, and `mesh_create`. Each runs the
// editor's own command (element_edits.h) over the session's views, on the
// default tool options plus its own arguments, so one call is what one press
// of the tool is: one journal entry, with its output selected.

#include "edit/commands/command_args.h"
#include "edit/commands/element_offer.h"
#include "edit/commands/selection_query.h"
#include "edit/element_edits.h"
#include "edit/live_symmetry.h"
#include "edit/material_edits.h"
#include "edit/mesh_edits.h"
#include "edit/node_clipboard.h"
#include "edit/shape_tools.h"
#include "edit/skin_edits.h"
#include "edit/soft_selection.h"

#include <whiteout/models/wem/geometry/ops.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <functional>
#include <utility>

namespace whiteout::flakes::edit::commands {

namespace {

constexpr f32 kDegrees = 0.0174532925f;

constexpr u8 Bit(MeshLevel level) {
    return static_cast<u8>(1u << static_cast<u8>(level));
}
constexpr u8 kVertices = Bit(MeshLevel::Vertex);
constexpr u8 kEdges = Bit(MeshLevel::Edge);
constexpr u8 kBorders = Bit(MeshLevel::Border);
constexpr u8 kFaces = Bit(MeshLevel::Polygon);
constexpr u8 kMeshes = Bit(MeshLevel::Mesh);

std::string LevelsIn(u8 allowed) {
    std::string out;
    for (const MeshLevel level : {MeshLevel::Vertex, MeshLevel::Edge, MeshLevel::Border, MeshLevel::Polygon,
                                  MeshLevel::Mesh})
        if (allowed & Bit(level))
            out += (out.empty() ? "" : ", ") + std::string(LevelName(level));
    return out;
}

/// What a body hands back besides its refusal: the amount an opened gesture
/// is applied at.
struct OpRun {
    std::optional<f32> amount;
};

using OpBody = std::function<ToolRefusal(Args& args, Offer& offer, MeshLevel level, OpRun& run)>;

/// @p where made the selection at @p level in the offered meshes, as one
/// selection step -- or, not @p journal, as a read-only verb's scratch that
/// it puts back. The count it selected, or an error.
std::optional<usize> SelectWhere(EditSession& session, Offer& offer, MeshLevel level, const json::Value& where,
                                 std::string& error, bool journal = true) {
    std::vector<std::pair<u32, std::vector<u32>>> found;
    usize count = 0;
    for (const u32 m : offer.Meshes()) {
        const PreparedMesh* view = offer.View(m);
        if (!view)
            continue;
        found.emplace_back(m, QueryElements(session, *view, m, level, where, error));
        if (!error.empty())
            return std::nullopt;
        count += found.back().second.size();
    }
    const auto select = [&] {
        ElementSelections& picks = session.ElementPicksToChange();
        picks.ClearAt(level);
        for (const auto& [m, ids] : found)
            picks.Of(m).At(level).SetAll(ids);
    };
    if (journal)
        session.SetSelectionAsStep(select);
    else
        select();
    return count;
}

/// The selection at @p level without Live Symmetry's copies, which follow the
/// source and are never edited themselves. False when that leaves nothing of it.
bool KeepToSource(EditSession& session, const Offer& offer, MeshLevel level) {
    if (level == MeshLevel::Mesh || !AnySymmetry(session) || session.ElementPicks().EmptyAt(level))
        return true;
    ElementSelections kept = session.ElementPicks();
    for (const u32 m : offer.Meshes())
        if (const wem::geom::SymmetryLayout* layout = kept.Find(m) ? SymmetryLayoutOf(session, m) : nullptr)
            KeepSource(kept.Of(m), std::as_const(session).Document().models[session.ModelIndex()].meshes[m], *layout);
    if (kept.CountAt(level) != session.ElementPicks().CountAt(level))
        session.SetSelectionAsStep([&] { session.ElementPicksToChange() = kept; });
    return !kept.EmptyAt(level);
}

constexpr std::string_view kOnTheCopies =
    "Live Symmetry is on, and what is selected is on its mirrored side, which follows the other: select the source's "
    "side, or turn the mode off with mesh_symmetry {on: false}.";

/// Every op's frame: its meshes and level, `where` selecting first, the tool
/// options at their defaults, the body, then an opened gesture applied at its
/// amount -- one press, one entry, as the panel's button is.
CommandResult RunOp(CommandContext& context, const json::Value& json, std::string_view name, MeshLevel natural,
                    u8 allowed, const OpBody& body) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    MeshLevel level = natural;
    if (args.Has("level")) {
        const std::string named = args.String("level");
        const std::optional<MeshLevel> wanted = LevelNamed(named);
        if (!wanted || !(allowed & Bit(*wanted)))
            return CommandResult::Fail(std::string(name) + " runs on " + LevelsIn(allowed) + "; not '" + named + "'.");
        level = *wanted;
    }
    if (!args.Ok())
        return args.Failed();
    if (meshes.empty())
        return CommandResult::Fail("no mesh has faces; make one with mesh_create first.");
    wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 meshCount = static_cast<u32>(model.meshes.size());
    std::vector<std::pair<u32, u32>> before;
    for (const u32 m : meshes)
        before.emplace_back(model.meshes[m].vertexCount(), model.meshes[m].faceCount());
    ToolOptionsScope options(session);
    Offer offer(context, meshes);
    if (const json::Value* where = args.Raw("where"); where && !where->isNull()) {
        if (level == MeshLevel::Mesh)
            return CommandResult::Fail(std::string(name) + " at the meshes level takes mesh, not where.");
        std::string error;
        const std::optional<usize> chosen = SelectWhere(session, offer, level, *where, error);
        if (!chosen)
            return CommandResult::Fail(error);
        if (*chosen == 0)
            return CommandResult::Fail("where matched no " + std::string(LevelName(level)) + "; " + std::string(name) +
                                       " did not run. Read the mesh with mesh_info, or loosen the clause.");
    }
    if (!KeepToSource(session, offer, level))
        return CommandResult::Fail(std::string(kOnTheCopies));
    OpRun run;
    const ToolRefusal refused = body(args, offer, level, run);
    if (!args.Ok() || refused.Refused()) {
        session.CancelLive();
        if (!args.Ok())
            return args.Failed();
        return CommandResult::Fail(RefusalText(refused) + " (" + std::string(name) + " on " + LevelName(level) +
                                   "; select with select {target:\"" + LevelName(level) + "\"} or pass where.)");
    }
    std::optional<f32> landed;
    ToolRefusal ran = refused;
    if (session.HasLive()) {
        if (run.amount)
            landed = SetLiveAmount(session, *run.amount);
        session.ApplyLive();
        const ToolRefusal applied = AppliedOutcome(session);
        if (applied.Refused())
            return CommandResult::Fail(RefusalText(applied) + " (" + std::string(name) + ")");
        ran.unchanged = applied.unchanged;
    }
    // The user's level is the user's: the op's output is selected at its own
    // level, which the reply names (MCP-3).
    CommandResult result;
    json::Value rows = json::Value::array();
    std::string counts;
    for (usize i = 0; i < meshes.size(); ++i) {
        const u32 m = meshes[i];
        json::Value row = MeshSummary(session, m, level);
        row.set("vertices_before", Num(before[i].first));
        row.set("faces_before", Num(before[i].second));
        if (m < model.meshes.size() && (model.meshes[m].faceCount() != before[i].second ||
                                        model.meshes[m].vertexCount() != before[i].first))
            counts += (counts.empty() ? " " : "; ") + std::string(session.Handles().HandleOf(HandleKind::Mesh, m)) +
                      ": " + std::to_string(before[i].second) + " -> " +
                      std::to_string(model.meshes[m].faceCount()) + " faces";
        rows.push(std::move(row));
    }
    result.data.set("meshes", std::move(rows));
    std::vector<u32> made;
    for (u32 m = meshCount; m < model.meshes.size(); ++m)
        made.push_back(m);
    if (!made.empty())
        result.data.set("made", HandleList(session, HandleKind::Mesh, made));
    const auto [selected, in] = session.ElementPicks().CountAt(level);
    result.text = std::string(name) + " ran on " + LevelName(level) + "." + counts;
    if (landed) {
        result.data.set("amount", Num(*landed));
        if (std::abs(*landed - *run.amount) > 1e-5f)
            result.text += " The amount was clamped to " + std::to_string(*landed) + ", the most the tool allows here.";
    }
    if (!made.empty())
        result.text += " New mesh(es): " + std::to_string(made.size()) + ".";
    if (ran.kept > 0)
        result.data.set("kept", Num(ran.kept));
    if (ran.unchanged)
        result.data.set("changed", Num(0));
    if (const std::string said = RunText(ran); !said.empty())
        result.text += " " + said;
    if (level != MeshLevel::Mesh)
        result.text += " " + std::to_string(selected) + " " + LevelName(level) + " selected now.";
    return result;
}

u32 AxisIndex(Args& args, std::string_view key, u32 fallback, bool fit) {
    const std::string axis = args.String(key);
    if (axis.empty())
        return fallback;
    if (axis == "x" || axis == "y" || axis == "z")
        return static_cast<u32>(axis[0] - 'x');
    if (fit && axis == "fit")
        return 3;
    args.Fail(std::string(key) + " '" + axis + "' is not one of: x, y, z" + (fit ? ", fit" : ""));
    return fallback;
}

Vector3f AxisVector(u32 axis) {
    return axis == 0 ? Vector3f{1, 0, 0} : axis == 1 ? Vector3f{0, 1, 0} : Vector3f{0, 0, 1};
}

/// Axis "fit" (X19): the plane fitted to what the op acts on -- every point of
/// the offered meshes at the meshes level, the selection's below -- through
/// its centre, as Make Planar's Best fit. Not `any` when the points fit none.
SelectionFrame FittedPlane(Offer& offer, MeshLevel level) {
    PlanarRule rule;
    rule.facing = 3;
    if (level != MeshLevel::Mesh)
        return PlanarStart(offer.Scope(), level, rule);
    std::vector<Vector3f> points;
    for (const u32 m : offer.Meshes())
        if (const PreparedMesh* view = offer.View(m))
            points.insert(points.end(), view->cast.positions.begin(), view->cast.positions.end());
    SelectionFrame plane;
    PlanarPlaneOf(points, Vector3f{0, 0, 0}, rule, plane);
    return plane;
}

/// The axis a plane leans on most: what picks the bones that mirror.
u32 NearestAxis(const Vector3f& normal) {
    const Vector3f size{std::abs(normal.x), std::abs(normal.y), std::abs(normal.z)};
    return size.x >= size.y && size.x >= size.z ? 0u : size.y >= size.z ? 1u : 2u;
}

/// A required, non-zero amount.
std::optional<f32> AmountArg(Args& args, std::string_view key, std::string_view what, bool positive) {
    if (!args.Has(key)) {
        args.Fail(std::string(key) + " is required: " + std::string(what) + ".");
        return std::nullopt;
    }
    const f32 amount = args.Number(key, 0.0f);
    if (amount == 0.0f || (positive && amount < 0.0f)) {
        args.Fail(std::string(key) + " must be " + (positive ? "above 0" : "non-zero") + ": " + std::string(what) +
                  ".");
        return std::nullopt;
    }
    return amount;
}

// ---- The ops -------------------------------------------------------------------

/// What Extrude takes alike on faces and on edges. auto_uv was the walls' own
/// tiling; it is now the plan's Strip.
template <class Params>
void ReadExtrudeShape(Args& args, Params& params) {
    params.segments = static_cast<u32>(std::clamp(args.Number("segments", 1.0f), 1.0f, 64.0f));
    params.taper = std::clamp(args.Number("taper", 0.0f), -0.95f, 4.0f);
    params.twist = std::clamp(args.Number("twist_deg", 0.0f), -720.0f, 720.0f);
    params.bend = std::clamp(args.Number("bend_deg", 0.0f), -180.0f, 180.0f);
    if (const std::optional<Vector3f> toward = args.Vec3("bend_toward"))
        params.bendToward = *toward;
    if (const std::optional<Vector3f> direction = args.Vec3("direction"))
        params.direction = *direction;
    params.wallUv = args.Enum("wall_uvs",
                              {{"preserve", wem::geom::WallUv::Preserve},
                               {"extend", wem::geom::WallUv::Extend},
                               {"strip", wem::geom::WallUv::Strip},
                               {"project", wem::geom::WallUv::Project},
                               {"automatic", wem::geom::WallUv::Automatic}},
                              args.Bool("auto_uv", false) ? wem::geom::WallUv::Strip : wem::geom::WallUv::Preserve);
    params.projectAxis = args.Enum("project_axis", {{"x", 0u}, {"y", 1u}, {"z", 2u}}, 2u);
}

/// Extrude on edges and borders: a strip, with what only a strip has.
ToolRefusal ExtrudeStrips(Args& args, Offer& offer, MeshLevel level) {
    wem::geom::EdgeExtrudeParams params;
    params.type = args.Enum("type",
                            {{"local_normal", wem::geom::EdgeExtrudeType::Local},
                             {"group", wem::geom::EdgeExtrudeType::Group},
                             {"by_edge", wem::geom::EdgeExtrudeType::ByEdge}},
                            wem::geom::EdgeExtrudeType::Local);
    ReadExtrudeShape(args, params);
    if (args.Has("angle_deg") && args.Has("direction"))
        args.Fail("angle_deg turns a strip off its own way; with direction there is none. Pass one of the two.");
    params.angle = std::clamp(args.Number("angle_deg", 0.0f), -180.0f, 180.0f);
    params.curl = std::clamp(args.Number("curl_deg", 0.0f), -360.0f, 360.0f);
    params.evenWidth = args.Bool("even_thickness", false);
    params.levelEnd = args.Bool("flat_end", false);
    params.end = args.Enum("end",
                           {{"open", wem::geom::EdgeExtrudeEnd::Open},
                            {"cap", wem::geom::EdgeExtrudeEnd::Cap},
                            {"point", wem::geom::EdgeExtrudeEnd::Point}},
                           wem::geom::EdgeExtrudeEnd::Open);
    if (!args.Ok())
        return {};
    return BeginExtrudeBorder(offer.Scope(), level, params);
}

ToolRefusal OpExtrude(Args& args, Offer& offer, MeshLevel level, OpRun& run) {
    run.amount = AmountArg(args, "amount", "the distance in model units, negative pushes in", false);
    if (!args.Ok())
        return {};
    if (level != MeshLevel::Polygon)
        return ExtrudeStrips(args, offer, level);
    for (const char* key : {"angle_deg", "curl_deg", "flat_end", "end"})
        if (args.Has(key))
            args.Fail(std::string(key) + " shapes a strip: it is for level edges or borders.");
    wem::geom::ExtrudeParams params;
    params.type = args.Enum("type",
                            {{"group", wem::geom::ExtrudeType::Group},
                             {"local_normal", wem::geom::ExtrudeType::LocalNormal},
                             {"by_polygon", wem::geom::ExtrudeType::ByPolygon}},
                            wem::geom::ExtrudeType::Group);
    ReadExtrudeShape(args, params);
    params.evenThickness = args.Bool("even_thickness", false);
    if (!args.Ok())
        return {};
    return BeginExtrude(offer.Scope(), level, params);
}

/// Inset along edges and borders: a rim beside them.
ToolRefusal InsetRims(Args& args, Offer& offer, MeshLevel level) {
    for (const char* key : {"type", "outset", "keep_borders", "corner_segments"})
        if (args.Has(key))
            args.Fail(std::string(key) + " shapes an inset of polygons: it is for level faces.");
    wem::geom::EdgeInsetParams params;
    params.side = args.Enum("side",
                            {{"inside", wem::geom::InsetSide::Inside},
                             {"outside", wem::geom::InsetSide::Outside},
                             {"both", wem::geom::InsetSide::Both}},
                            wem::geom::InsetSide::Inside);
    params.even = args.Bool("even", true);
    params.relative = args.Bool("relative", false);
    params.clamp = args.Bool("clamp", true);
    params.depth = args.Number("depth", 0.0f);
    params.segments = static_cast<u32>(std::clamp(args.Number("segments", 1.0f), 1.0f, 64.0f));
    if (!args.Ok())
        return {};
    return BeginInsetEdges(offer.Scope(), level, params);
}

ToolRefusal OpInset(Args& args, Offer& offer, MeshLevel level, OpRun& run) {
    run.amount = AmountArg(args, "amount", "how far the new rim moves in, in model units", true);
    if (!args.Ok())
        return {};
    if (level != MeshLevel::Polygon)
        return InsetRims(args, offer, level);
    for (const char* key : {"side", "segments"})
        if (args.Has(key))
            args.Fail(std::string(key) + " shapes a rim along edges: it is for level edges or borders.");
    const wem::geom::InsetType type = args.Enum(
        "type", {{"group", wem::geom::InsetType::Group}, {"by_polygon", wem::geom::InsetType::ByPolygon}},
        wem::geom::InsetType::Group);
    wem::geom::InsetParams params;
    params.type = type;
    params.even = args.Bool("even", true);
    params.relative = args.Bool("relative", false);
    params.outset = args.Bool("outset", false);
    params.borders = !args.Bool("keep_borders", false);
    params.clamp = args.Bool("clamp", true);
    params.depth = args.Number("depth", 0.0f);
    params.cornerSegments = static_cast<u32>(std::clamp(args.Number("corner_segments", 0.0f), 0.0f, 16.0f));
    if (!args.Ok())
        return {};
    return BeginInset(offer.Scope(), level, params);
}

ToolRefusal OpPoke(Args& args, Offer& offer, MeshLevel level, OpRun& run) {
    // A flat poke is a fan and nothing more, so 0 is a height like any other.
    run.amount = args.Number("height", 0.0f);
    wem::geom::PokeParams params;
    params.segments = static_cast<u32>(std::clamp(args.Number("segments", 1.0f), 1.0f, 64.0f));
    params.taper = std::clamp(args.Number("taper", 0.0f), -0.95f, 4.0f);
    params.twist = std::clamp(args.Number("twist_deg", 0.0f), -720.0f, 720.0f);
    params.bend = std::clamp(args.Number("bend_deg", 0.0f), -180.0f, 180.0f);
    if (const std::optional<Vector3f> toward = args.Vec3("bend_toward"))
        params.bendToward = *toward;
    if (const std::optional<Vector3f> offset = args.Vec3("offset"))
        params.offset = *offset;
    if (!args.Ok())
        return {};
    return BeginPoke(offer.Scope(), level, params);
}

ToolRefusal OpChamfer(Args& args, Offer& offer, MeshLevel level, OpRun& run) {
    run.amount = AmountArg(args, "amount",
                           "how far each new edge moves from the old one, or each point along its edge, in model units",
                           true);
    wem::geom::ChamferParams params;
    params.open = args.Bool("open", false);
    if (!args.Ok())
        return {};
    return BeginChamfer(offer.Scope(), level, params);
}

ToolRefusal OpBevel(Args& args, Offer& offer, MeshLevel level, OpRun& run) {
    run.amount = AmountArg(args, "amount", "how far each new edge moves from the old one, in model units", true);
    wem::geom::ChamferParams params;
    params.segments = static_cast<u32>(std::clamp(args.Number("segments", 2.0f), 1.0f, 64.0f));
    params.profile = std::clamp(args.Number("profile", 0.5f), 0.0f, 1.0f);
    if (!args.Ok())
        return {};
    return BeginChamfer(offer.Scope(), level, params);
}

ToolRefusal OpHinge(Args& args, Offer& offer, MeshLevel level, OpRun& run) {
    run.amount = AmountArg(args, "angle_deg", "the swing in degrees", false);
    const std::optional<Vector3f> near = args.Vec3("hinge_near");
    if (!near)
        args.Fail("hinge_near is required: a point on the edge to swing about, on the selection's border.");
    if (!args.Ok())
        return {};
    const ElementScope scope = offer.Scope();
    const std::vector<u32> meshes = SelectedMeshes(scope, level);
    if (meshes.size() != 1)
        return {.model = meshes.empty() ? wem::geom::ModelRefusal::EmptySelection
                                        : wem::geom::ModelRefusal::DifferentMeshes};
    const PreparedMesh* view = offer.View(meshes.front());
    const u32 edge = view ? NearestEdgeOf(*view, *near, false) : wem::kInvalidIndex;
    return BeginHinge(scope, level, meshes.front(), edge);
}

ToolRefusal OpLoopCut(Args& args, Offer& offer, MeshLevel, OpRun& run) {
    const std::optional<Vector3f> near = args.Vec3("near");
    if (!near)
        args.Fail("near is required: a point on an edge the cut crosses; the loop runs round its ring.");
    wem::geom::ConnectParams params;
    params.segments = static_cast<u32>(std::clamp(args.Number("segments", 1.0f), 1.0f, 64.0f));
    if (args.Has("slide"))
        run.amount = args.Number("slide", 0.0f);
    if (!args.Ok())
        return {};
    u32 mesh = wem::kInvalidIndex;
    u32 edge = wem::kInvalidIndex;
    f32 closest = 0.0f;
    for (const u32 m : offer.Meshes()) {
        const PreparedMesh* view = offer.View(m);
        f32 distance = 0.0f;
        const u32 e = view ? NearestEdgeOf(*view, *near, false, &distance) : wem::kInvalidIndex;
        if (e != wem::kInvalidIndex && (mesh == wem::kInvalidIndex || distance < closest)) {
            mesh = m;
            edge = e;
            closest = distance;
        }
    }
    if (mesh == wem::kInvalidIndex)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return BeginLoopCut(offer.Scope(), mesh, edge, params);
}

ToolRefusal OpConnect(Args& args, Offer& offer, MeshLevel level, OpRun& run) {
    wem::geom::ConnectParams params;
    params.segments = static_cast<u32>(std::clamp(args.Number("segments", 1.0f), 1.0f, 64.0f));
    if (args.Has("slide"))
        run.amount = args.Number("slide", 0.0f);
    return RunConnect(offer.Scope(), level, params);
}

ToolRefusal OpWeld(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    return RunWeld(offer.Scope(), level, (std::max)(0.0f, args.Number("threshold", 0.0f)));
}

ToolRefusal OpCollapse(Args&, Offer& offer, MeshLevel level, OpRun&) {
    return RunCollapse(offer.Scope(), level);
}

ToolRefusal OpDissolve(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    offer.Scope().session.ElementToolState().cleanVertices = args.Bool("clean_vertices", false);
    return RunRemove(offer.Scope(), level);
}

ToolRefusal OpDelete(Args&, Offer& offer, MeshLevel level, OpRun&) {
    return RunDelete(offer.Scope(), level);
}

ToolRefusal OpCap(Args&, Offer& offer, MeshLevel level, OpRun&) {
    return RunCap(offer.Scope(), level);
}

ToolRefusal OpFlip(Args&, Offer& offer, MeshLevel level, OpRun&) {
    return RunFlip(offer.Scope(), level);
}

ToolRefusal OpHard(Args&, Offer& offer, MeshLevel level, OpRun&) {
    return RunSharpen(offer.Scope(), level, true);
}

ToolRefusal OpSoft(Args&, Offer& offer, MeshLevel level, OpRun&) {
    return RunSharpen(offer.Scope(), level, false);
}

ToolRefusal OpDivide(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    return RunDivide(offer.Scope(), level, static_cast<u32>(std::clamp(args.Number("segments", 2.0f), 2.0f, 64.0f)));
}

ToolRefusal OpSlice(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    wem::geom::SliceParams params;
    params.origin = args.Vec3("origin").value_or(Vector3f{0, 0, 0});
    const u32 axis = AxisIndex(args, "axis", 2, true);
    params.normal = args.Vec3("normal").value_or(AxisVector(axis));
    if (axis == 3 && args.Ok()) {
        const SelectionFrame fit = FittedPlane(offer, level);
        if (!fit.any)
            return {.viewer = ViewerRefusal::NoPlane};
        params.origin = args.Vec3("origin").value_or(fit.origin);
        params.normal = args.Vec3("normal").value_or(fit.axis[2]);
    }
    params.mode = args.Enum("mode",
                            {{"cut", wem::geom::SliceMode::Cut},
                             {"split", wem::geom::SliceMode::Split},
                             {"remove", wem::geom::SliceMode::Remove}},
                            wem::geom::SliceMode::Cut);
    params.keepPositive = args.Bool("keep_positive", true);
    const bool fill = args.Bool("fill", false);
    if (fill && params.mode != wem::geom::SliceMode::Remove)
        args.Fail("fill goes with mode remove: it caps the opening the removed side leaves.");
    if (!args.Ok())
        return {};
    if (params.normal.length() <= 0.0f) {
        args.Fail("normal must not be zero.");
        return {};
    }
    params.normal = params.normal.normalized();
    return RunSlice(offer.Scope(), level, params, fill);
}

ToolRefusal OpDetach(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    const DetachTo to = args.Enum(
        "to", {{"new_mesh", DetachTo::NewMesh}, {"clone", DetachTo::Clone}, {"element", DetachTo::Element}},
        DetachTo::NewMesh);
    if (!args.Ok())
        return {};
    return RunDetach(offer.Scope(), level, to);
}

ToolRefusal OpDuplicate(Args&, Offer& offer, MeshLevel level, OpRun&) {
    // At the meshes level Duplicate copies the selected meshes: these (MCP-4).
    if (level == MeshLevel::Mesh) {
        EditSession& session = offer.Scope().session;
        session.SetSelectionAsStep([&] { session.MeshPicks().SetAll(offer.Meshes()); });
    }
    return RunDuplicate(offer.Scope(), level);
}

// ---- The click tools, each at a point (MCP-4) -------------------------------------

/// The offered mesh (or @p only) and the point of its view nearest @p at.
std::pair<u32, u32> NearestPoint(Offer& offer, const Vector3f& at, u32 only = wem::kInvalidIndex) {
    std::pair<u32, u32> best{wem::kInvalidIndex, wem::kInvalidIndex};
    f32 closest = 0.0f;
    for (const u32 m : offer.Meshes()) {
        const PreparedMesh* view = only != wem::kInvalidIndex && m != only ? nullptr : offer.View(m);
        if (!view)
            continue;
        for (u32 v = 0; v < view->cast.positions.size(); ++v) {
            const f32 span = (view->cast.positions[v] - at).length();
            const u32 p = view->points.pointOfVertex(v);
            if (p != wem::kInvalidIndex && (best.first == wem::kInvalidIndex || span < closest)) {
                best = {m, p};
                closest = span;
            }
        }
    }
    return best;
}

/// The offered mesh and its edge nearest @p at, and how far along it @p at
/// stands from the edge's first end.
std::pair<u32, u32> NearestEdge(Offer& offer, const Vector3f& at, bool borders, f32* along = nullptr) {
    std::pair<u32, u32> best{wem::kInvalidIndex, wem::kInvalidIndex};
    f32 closest = 0.0f;
    for (const u32 m : offer.Meshes()) {
        const PreparedMesh* view = offer.View(m);
        f32 distance = 0.0f;
        const u32 e = view ? NearestEdgeOf(*view, at, borders, &distance) : wem::kInvalidIndex;
        if (e != wem::kInvalidIndex && (best.first == wem::kInvalidIndex || distance < closest)) {
            best = {m, e};
            closest = distance;
        }
    }
    if (along && best.first != wem::kInvalidIndex) {
        const ElementCast& cast = offer.View(best.first)->cast;
        const Vector3f p = cast.positions[cast.edgeVertex[best.second * 2]];
        const Vector3f d = cast.positions[cast.edgeVertex[best.second * 2 + 1]] - p;
        *along = d.length_squared() > 0.0f ? std::clamp((at - p).dot(d) / d.length_squared(), 0.0f, 1.0f) : 0.5f;
    }
    return best;
}

std::optional<Vector3f> PointArg(Args& args, std::string_view key, std::string_view what) {
    const std::optional<Vector3f> at = args.Vec3(key);
    if (!at)
        args.Fail(std::string(key) + " is required: " + std::string(what) + ".");
    return at;
}

ToolRefusal OpInsertVertex(Args& args, Offer& offer, MeshLevel, OpRun&) {
    const std::optional<Vector3f> near = PointArg(args, "near", "a point on the edge to split, [x,y,z]");
    if (!args.Ok())
        return {};
    f32 along = 0.5f;
    const auto [mesh, edge] = NearestEdge(offer, *near, false, &along);
    if (mesh == wem::kInvalidIndex)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // Where the point is, unless t says otherwise.
    const f32 t = args.Has("t") ? std::clamp(args.Number("t", 0.5f), 0.0f, 1.0f) : along;
    return RunInsertVertex(offer.Scope(), mesh, edge, t);
}

ToolRefusal OpTurn(Args& args, Offer& offer, MeshLevel, OpRun&) {
    const std::optional<Vector3f> near = PointArg(args, "near", "a point on the diagonal to turn, [x,y,z]");
    if (!args.Ok())
        return {};
    u32 mesh = wem::kInvalidIndex;
    u32 diagonal = wem::kInvalidIndex;
    f32 closest = 0.0f;
    for (const u32 m : offer.Meshes()) {
        const PreparedMesh* view = offer.View(m);
        if (!view)
            continue;
        const ElementCast& cast = view->cast;
        for (u32 d = 0; d * 2 + 1 < cast.diagonalVertex.size(); ++d) {
            const Vector3f p = cast.positions[cast.diagonalVertex[d * 2]];
            const Vector3f q = cast.positions[cast.diagonalVertex[d * 2 + 1]] - p;
            const f32 t = q.length_squared() > 0.0f ? std::clamp((*near - p).dot(q) / q.length_squared(), 0.0f, 1.0f)
                                                   : 0.0f;
            const f32 span = (p + q * t - *near).length();
            if (mesh == wem::kInvalidIndex || span < closest) {
                mesh = m;
                diagonal = d;
                closest = span;
            }
        }
    }
    if (mesh == wem::kInvalidIndex)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return RunTurn(offer.Scope(), mesh, diagonal);
}

ToolRefusal OpEditTriangulation(Args& args, Offer& offer, MeshLevel, OpRun&) {
    const std::optional<Vector3f> from = PointArg(args, "from", "one corner of the new diagonal, [x,y,z]");
    const std::optional<Vector3f> to = PointArg(args, "to", "the other corner, on the same polygon, [x,y,z]");
    if (!args.Ok())
        return {};
    const auto [mesh, a] = NearestPoint(offer, *from);
    if (mesh == wem::kInvalidIndex)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return RunEditTriangulation(offer.Scope(), mesh, a, NearestPoint(offer, *to, mesh).second);
}

ToolRefusal OpTargetWeld(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    const std::optional<Vector3f> from = PointArg(args, "from", "the vertex (or border edge) that moves, [x,y,z]");
    const std::optional<Vector3f> onto = PointArg(args, "onto", "the vertex (or border edge) it lands on, [x,y,z]");
    if (!args.Ok())
        return {};
    if (level == MeshLevel::Border) {
        const auto [mesh, source] = NearestEdge(offer, *from, true);
        const auto [other, target] = NearestEdge(offer, *onto, true);
        if (mesh == wem::kInvalidIndex)
            return {.model = wem::geom::ModelRefusal::EmptySelection};
        if (other != mesh)
            return {.model = wem::geom::ModelRefusal::DifferentMeshes};
        return RunTargetWeld(offer.Scope(), level, mesh, source, target);
    }
    const auto [mesh, source] = NearestPoint(offer, *from);
    if (mesh == wem::kInvalidIndex)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return RunTargetWeld(offer.Scope(), level, mesh, source, NearestPoint(offer, *onto, mesh).second);
}

/// A Cut's end at @p at in @p view: the vertex there, else a point along the
/// edge there, else a point inside the face nearest it.
wem::geom::CutPoint CutPointAt(const PreparedMesh& view, const Vector3f& at, f32 near) {
    const ElementCast& cast = view.cast;
    wem::geom::CutPoint point;
    for (u32 v = 0; v < cast.positions.size(); ++v)
        if ((cast.positions[v] - at).length() <= near) {
            point.vertex = v;
            return point;
        }
    f32 distance = 0.0f;
    const u32 e = NearestEdgeOf(view, at, false, &distance);
    if (e != wem::kInvalidIndex && distance <= near) {
        const Vector3f p = cast.positions[cast.edgeVertex[e * 2]];
        const Vector3f d = cast.positions[cast.edgeVertex[e * 2 + 1]] - p;
        point.edge = e;
        point.t = d.length_squared() > 0.0f ? std::clamp((at - p).dot(d) / d.length_squared(), 0.0f, 1.0f) : 0.5f;
        return point;
    }
    // Inside a face: the one whose drawn triangle stands nearest.
    f32 closest = 0.0f;
    for (u32 t = 0; t < cast.triangleFace.size(); ++t) {
        const Vector3f centre = (cast.positions[cast.triangleVertex[t * 3]] +
                                 cast.positions[cast.triangleVertex[t * 3 + 1]] +
                                 cast.positions[cast.triangleVertex[t * 3 + 2]]) *
                                (1.0f / 3.0f);
        const f32 span = (centre - at).length();
        if (point.face == wem::geom::kInvalidId || span < closest) {
            point.face = cast.triangleFace[t];
            closest = span;
        }
    }
    point.at = at;
    return point;
}

ToolRefusal OpCut(Args& args, Offer& offer, MeshLevel, OpRun&) {
    const std::optional<Vector3f> from = PointArg(args, "from", "where the cut starts, on the surface, [x,y,z]");
    const std::optional<Vector3f> to = PointArg(args, "to", "where it ends, [x,y,z]");
    const std::optional<Vector3f> normal = args.Vec3("normal");
    if (!args.Ok())
        return {};
    const u32 mesh = NearestPoint(offer, *from).first;
    const PreparedMesh* view = mesh == wem::kInvalidIndex ? nullptr : offer.View(mesh);
    if (!view)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const ElementCast& cast = view->cast;
    // Within a thousandth of the mesh's size a point is on a vertex or an edge.
    Vector3f low{FLT_MAX, FLT_MAX, FLT_MAX};
    Vector3f high{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (const Vector3f& p : cast.positions) {
        low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    const f32 near = std::max((high - low).length() * 1e-3f, 1e-6f);
    const wem::geom::CutPoint start = CutPointAt(*view, *from, near);
    const wem::geom::CutPoint end = CutPointAt(*view, *to, near);
    // The cut's plane holds the segment and the surface's normal under its
    // start, as a view looking straight down at it would.
    Vector3f plane = normal.value_or(Vector3f{0, 0, 0});
    if (!(plane.length() > 1e-12f)) {
        Vector3f facing{0, 0, 0};
        f32 closest = FLT_MAX;
        for (u32 t = 0; t < cast.triangleFace.size(); ++t) {
            const Vector3f a = cast.positions[cast.triangleVertex[t * 3]];
            const Vector3f b = cast.positions[cast.triangleVertex[t * 3 + 1]];
            const Vector3f c = cast.positions[cast.triangleVertex[t * 3 + 2]];
            const f32 span = ((a + b + c) * (1.0f / 3.0f) - *from).length();
            if (span < closest) {
                closest = span;
                facing = ::whiteout::cross(b - a, c - a);
            }
        }
        plane = ::whiteout::cross(*to - *from, facing);
    }
    if (!(plane.length() > 1e-12f)) {
        args.Fail("the cut has no plane: from and to are one point, or the surface has no area there.");
        return {};
    }
    if (const ToolRefusal opened = BeginCut(offer.Scope(), mesh); opened.Refused())
        return opened;
    return RunCutSegment(offer.Scope(), mesh, start, end, plane.normalized());
}

ToolRefusal OpPolygon(Args&, Offer& offer, MeshLevel level, OpRun&) {
    return RunCreatePolygon(offer.Scope(), level);
}

ToolRefusal OpBridge(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    ConstructionSettings settings;
    settings.segments = static_cast<i32>(std::clamp(args.Number("segments", 1), 1.f, 64.f));
    settings.twist = static_cast<i32>(std::clamp(args.Number("twist", 0), -4096.f, 4096.f));
    settings.taper = std::clamp(args.Number("taper", 0), -0.95f, 2.f);
    return args.Ok() ? RunBridge(offer.Scope(), level, settings) : ToolRefusal{};
}

/// Array as a row: `to` (from `from`, else the selection's centre) is where the
/// last copy lands, `count` or `spacing` says how many lie between; with
/// `offset` instead, spacing is its length. `trim` cuts the row back to a plane.
void RowOf(Args& args, Offer& offer, MeshLevel level, ConstructionSettings& s) {
    const std::optional<Vector3f> to = args.Vec3("to");
    std::optional<Vector3f> from = args.Vec3("from");
    const bool counted = args.Has("count");
    const f32 spacing = args.Number("spacing", 0.f);
    if (args.Has("spacing") && spacing <= 0)
        args.Fail("spacing must be above 0.");
    if (to && args.Has("offset"))
        args.Fail("give offset, or to (and from): not both.");
    if (from && !to)
        args.Fail("from goes with to: the row runs from one to the other.");
    if (!args.Ok())
        return;
    if (to) {
        if (!from) {
            const SelectionFrame centre = FittedPlane(offer, level);
            if (!centre.any) {
                args.Fail("from is needed: the selection has no centre to start the row at.");
                return;
            }
            from = centre.origin;
        }
        const Vector3f run = *to - *from;
        const f32 length = run.length();
        if (length <= 0) {
            args.Fail("to is where the row starts: give a point the last copy should reach.");
            return;
        }
        if (spacing <= 0) {
            s.offset = run * (1.f / static_cast<f32>(s.count - 1));
        } else {
            s.offset = run * (spacing / length);
            const f32 fits = std::floor(length / spacing + 1e-4f) + 1;
            if (!counted && fits < 2)
                args.Fail("the row is shorter than one spacing: no copy fits between from and to.");
            else if (!counted && fits > 128)
                args.Fail("the row holds " + std::to_string(static_cast<i64>(fits)) +
                          " at that spacing; 128 is the most. Space them wider or split the row.");
            else if (!counted)
                s.count = static_cast<i32>(fits);
        }
    } else if (spacing > 0) {
        if (s.offset.length() <= 0)
            args.Fail("offset gives the row's direction: it must not be zero.");
        else
            s.offset = s.offset.normalized() * spacing;
    }
    const json::Value* trim = args.Raw("trim");
    if (!trim || trim->isNull() || !args.Ok())
        return;
    Args plane(*trim, offer.Scope().session);
    wem::geom::SliceParams params;
    params.mode = wem::geom::SliceMode::Remove;
    const std::optional<Vector3f> origin = plane.Vec3("origin");
    const std::optional<Vector3f> normal = plane.Vec3("normal");
    params.keepPositive = plane.Bool("keep_positive", true);
    if (!plane.Ok())
        args.Fail("trim: " + plane.Error());
    else if (!origin || !normal || normal->length() <= 0)
        args.Fail("trim needs origin and a non-zero normal: the plane the row is cut back to.");
    if (!args.Ok())
        return;
    params.origin = *origin;
    params.normal = normal->normalized();
    s.trim = params;
}

template <Construction Action>
ToolRefusal OpConstruct(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    ConstructionSettings s;
    if constexpr (Action == Construction::Grid) {
        s.span = static_cast<i32>(std::clamp(args.Number("span", 0), 0.f, 4096.f));
        s.corner = static_cast<i32>(std::clamp(args.Number("corner", 0), -4096.f, 4096.f));
    } else if constexpr (Action == Construction::Stitch) {
        s.meet = std::clamp(args.Number("meet", 0.5f), 0.f, 1.f);
    } else if constexpr (Action == Construction::Bevel) {
        s.height = args.Number("height", 1);
        s.inset = args.Number("inset", 0.1f);
        s.autoUV = args.Bool("auto_uv", false);
    } else {
        s.count = static_cast<i32>(std::clamp(args.Number("count", 2), 2.f, 128.f));
        s.angle = args.Number("angle", 0);
        s.scale = std::clamp(args.Number("scale", 1), 0.01f, 10.f);
        s.offset = args.Vec3("offset").value_or(s.offset);
        s.pivot = args.Vec3("pivot").value_or(s.pivot);
        RowOf(args, offer, level, s);
    }
    return args.Ok() ? RunConstruction(offer.Scope(), level, Action, s) : ToolRefusal{};
}

/// What mesh_symmetrize and mesh_symmetry (@p live) are given: a plane, several
/// by their axes, or `radial`'s wedges; and what the copies are made with.
/// @p noPlane when "fit" was asked of points that fit none.
SymmetrySetting SymmetryArgs(Args& args, Offer& offer, MeshLevel level, bool live, bool& noPlane) {
    // Y by default: a WC3 model's left and right.
    u32 axis = AxisIndex(args, "axis", 1, true);
    std::optional<Vector3f> origin = args.Vec3("origin");
    std::optional<Vector3f> normal = args.Vec3("normal");
    const bool fromPositive = args.Bool("from_positive", true);
    SymmetrySetting setting;
    const json::Value* radial = args.Raw("radial");
    const json::Value* axes = args.Raw("axes");
    if (radial && !radial->isNull()) {
        Args turns(*radial, offer.Scope().session);
        const u32 around = AxisIndex(turns, "axis", 2, false);
        wem::geom::SymmetryTurns form;
        form.origin = origin.value_or(form.origin);
        form.axis = turns.Vec3("direction").value_or(AxisVector(around));
        form.start = turns.Vec3("start").value_or(AxisVector((around + 1) % 3));
        const f32 count = turns.Number("count", 6);
        form.count = static_cast<u32>(std::clamp(count, 2.f, 64.f));
        form.mirrored = live || turns.Bool("mirrored", true);
        if (!turns.Ok())
            args.Fail("radial: " + turns.Error());
        else if (count < 2 || count > 64)
            args.Fail("radial.count is from 2 to 64.");
        else if (cross(form.axis, form.start).length() < 1e-6f)
            args.Fail("radial.start must point away from the line it turns round.");
        setting.form.turns = form;
    } else if (axes && !axes->isNull()) {
        for (usize i = 0; i < axes->size(); ++i) {
            const std::string name = axes->at(i).asString();
            const bool far = name.starts_with('-');
            const std::string letter = far ? name.substr(1) : name;
            const u32 at = letter == "x" ? 0u : letter == "y" ? 1u : letter == "z" ? 2u : 3u;
            if (at == 3 || std::find(setting.axes.begin(), setting.axes.end(), at) != setting.axes.end()) {
                args.Fail("axes holds each of x, y and z once at most, with a - for a source on the negative side.");
                break;
            }
            setting.axes.push_back(at);
            setting.form.planes.push_back(
                {origin.value_or(Vector3f{0, 0, 0}), AxisVector(at) * (far ? -1.0f : 1.0f)});
        }
        if (args.Ok() && setting.axes.empty())
            args.Fail("axes names no plane.");
    } else {
        if (axis == 3 && args.Ok()) {
            const SelectionFrame fit = FittedPlane(offer, level);
            noPlane = !fit.any;
            origin = origin.value_or(fit.origin);
            normal = normal.value_or(fit.axis[2]);
            axis = NearestAxis(*normal);
        }
        // A plane turned off the axis is the gizmo's; the axis still picks the bones.
        setting = SymmetryAbout(axis, fromPositive, origin.value_or(Vector3f{0, 0, 0}),
                                normal ? normal->normalized() : AxisVector(axis));
    }
    using wem::geom::CopyUvs;
    setting.form.uvs = args.Enum("uvs",
                                 {{"same", CopyUvs::Same},
                                  {"flip_u", CopyUvs::FlipU},
                                  {"flip_v", CopyUvs::FlipV},
                                  {"offset", CopyUvs::Offset}},
                                 CopyUvs::Same);
    setting.bones = args.Bool("bones", true);
    setting.weld = std::clamp(args.Number("weld", 0.005f), 0.f, 0.05f);
    return setting;
}

ToolRefusal OpSymmetrize(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    bool noPlane = false;
    const SymmetrySetting setting = SymmetryArgs(args, offer, level, false, noPlane);
    if (!args.Ok())
        return {};
    if (noPlane)
        return {.viewer = ViewerRefusal::NoPlane};
    // At the meshes level Symmetrize acts on the selected meshes: these.
    EditSession& session = offer.Scope().session;
    if (level == MeshLevel::Mesh)
        session.SetSelectionAsStep([&] { session.MeshPicks().SetAll(offer.Meshes()); });
    return RunSymmetrize(offer.Scope(), level, setting);
}

ToolRefusal OpSymmetry(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    const bool on = args.Bool("on", true);
    bool noPlane = false;
    const SymmetrySetting setting = SymmetryArgs(args, offer, level, true, noPlane);
    if (!args.Ok())
        return {};
    EditSession& session = offer.Scope().session;
    if (level == MeshLevel::Mesh)
        session.SetSelectionAsStep([&] { session.MeshPicks().SetAll(offer.Meshes()); });
    if (!on)
        return EndSymmetry(offer.Scope(), level);
    if (noPlane)
        return {.viewer = ViewerRefusal::NoPlane};
    const ToolRefusal began = BeginSymmetry(offer.Scope(), level, setting, /*live=*/true);
    if (!began.Refused())
        session.ApplyLive();
    return began;
}

ToolRefusal OpMirror(Args& args, Offer& offer, MeshLevel, OpRun&) {
    u32 axis = AxisIndex(args, "axis", 1, true);
    Vector3f origin = args.Vec3("origin").value_or(Vector3f{0, 0, 0});
    const bool copy = args.Bool("copy", false);
    const bool bones = args.Bool("bones", false);
    if (!args.Ok())
        return {};
    Vector3f normal = AxisVector(axis);
    if (axis == 3) {
        const SelectionFrame fit = FittedPlane(offer, MeshLevel::Mesh);
        if (!fit.any)
            return {.viewer = ViewerRefusal::NoPlane};
        origin = args.Vec3("origin").value_or(fit.origin);
        normal = fit.axis[2];
        axis = NearestAxis(normal);
    }
    // Mirror reflects the selected meshes: these, for this call.
    EditSession& session = offer.Scope().session;
    session.SetSelectionAsStep([&] { session.MeshPicks().SetAll(offer.Meshes()); });
    return RunMirror(offer.Scope(), origin, normal, axis, copy, bones);
}

ToolRefusal OpPlanar(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    PlanarRun run;
    // The caddy's Plane, but for the view: a call has no eye to face.
    run.rule.facing = args.Enum("axis", {{"x", 0u}, {"y", 1u}, {"z", 2u}, {"fit", 3u}, {"normal", 4u}}, 3u);
    run.rule.through = args.Enum("through", {{"centre", 0u}, {"lowest", 1u}, {"highest", 2u}, {"origin", 3u}}, 0u);
    run.eachPart = args.Bool("each_part", false);
    run.strength = std::clamp(args.Number("strength", 1.0f), 0.0f, 1.0f);
    const std::optional<Vector3f> origin = args.Vec3("origin");
    const std::optional<Vector3f> normal = args.Vec3("normal");
    if (!args.Ok())
        return {};
    // A plane the call names stands as given, as the gizmo's does.
    if (normal && normal->length() > 1e-12f) {
        run.placed.any = true;
        run.placed.origin = origin.value_or(Vector3f{0, 0, 0});
        run.placed.axis[2] = normal->normalized();
        run.start = run.placed;
    }
    return RunMakePlanar(offer.Scope(), level, run);
}

/// The Control Gizmo as one press (MCP_NEXT_PLAN.md 5.8): a lattice boxed round
/// the selection on the model's axes, its named control points moved, the
/// shape bent with them.
ToolRefusal OpLattice(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    u32 divisions[3] = {3, 3, 3};
    if (const json::Value* list = args.Raw("divisions"); list && list->isArray() && list->size() == 3)
        for (u32 a = 0; a < 3; ++a)
            divisions[a] = std::clamp(list->at(a).asU32(3), 1u, 15u);
    const json::Value* moves = args.Raw("moves");
    if (!moves || !moves->isArray() || moves->size() == 0) {
        args.Fail("moves is required: [{\"point\": [i,j,k], \"by\": [x,y,z]}], each index 0 to its divisions");
        return {};
    }
    EditSession& session = offer.Scope().session;
    // At the meshes level the lattice boxes the selected meshes: these.
    if (level == MeshLevel::Mesh)
        session.SetSelectionAsStep([&] { session.MeshPicks().SetAll(offer.Meshes()); });
    const Vector3f axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    LatticeDrag drag;
    if (const ToolRefusal refused = BeginLattice(offer.Scope(), level, drag, axes, divisions); refused.Refused())
        return refused;
    wem::geom::Lattice& lattice = drag.lattice;
    for (usize i = 0; i < moves->size(); ++i) {
        const json::Value& point = moves->at(i).arrayOf("point");
        const json::Value& by = moves->at(i).arrayOf("by");
        if (point.size() != 3 || by.size() != 3) {
            args.Fail("moves[" + std::to_string(i) + "] takes point [i,j,k] and by [x,y,z]");
            return {};
        }
        u32 at[3];
        for (u32 a = 0; a < 3; ++a) {
            at[a] = point.at(a).asU32();
            if (at[a] >= lattice.points[a]) {
                args.Fail("moves[" + std::to_string(i) + "].point is past the lattice: " +
                          std::to_string(lattice.points[a]) + " points along that axis, from 0");
                return {};
            }
        }
        lattice.controls[lattice.index(at[0], at[1], at[2])] +=
            Vector3f{by.at(0).asF32(), by.at(1).asF32(), by.at(2).asF32()};
    }
    DeformLattice(session, drag, /*reshade=*/true);
    return {};
}

ToolRefusal OpTriangulate(Args&, Offer& offer, MeshLevel level, OpRun&) {
    return RunTriangulate(offer.Scope(), level);
}

ToolRefusal OpRetriangulate(Args&, Offer& offer, MeshLevel level, OpRun&) {
    return RunRetriangulate(offer.Scope(), level);
}

ToolRefusal OpToQuads(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    wem::geom::JoinTrianglesParams params;
    params.faceAngle = args.Number("face_angle_deg", 40.0f) * kDegrees;
    params.shapeAngle = args.Number("shape_angle_deg", 40.0f) * kDegrees;
    params.delimitFlagged = args.Bool("flagged", true); // the panel's Delimit row (JP-2)
    return BeginToQuads(offer.Scope(), level, params);
}

ToolRefusal OpToPolygons(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    wem::geom::LimitedDissolveParams params;
    params.angle = args.Number("angle_deg", 5.0f) * kDegrees;
    params.delimitFlagged = args.Bool("flagged", true);
    return RunToPolygons(offer.Scope(), level, params);
}

ToolRefusal OpSubdivide(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    wem::geom::SubdivideParams params;
    params.levels = static_cast<u32>(std::clamp(args.Number("levels", 1.0f), 1.0f, 4.0f));
    params.scheme = args.Enum("scheme",
                              {{"catmull_clark", wem::geom::SubdivideScheme::CatmullClark},
                               {"linear", wem::geom::SubdivideScheme::Linear}},
                              wem::geom::SubdivideScheme::CatmullClark);
    params.creases = args.Bool("creases", true);
    if (!args.Ok())
        return {};
    return RunSubdivide(offer.Scope(), level, params);
}

ToolRefusal OpSmooth(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    wem::geom::SmoothParams params;
    params.iterations = static_cast<u32>(std::clamp(args.Number("iterations", 1.0f), 1.0f, 100.0f));
    params.factor = std::clamp(args.Number("factor", 0.5f), 0.0f, 1.0f);
    params.scheme = args.Enum(
        "scheme", {{"laplacian", wem::geom::SmoothScheme::Laplacian}, {"taubin", wem::geom::SmoothScheme::Taubin}},
        wem::geom::SmoothScheme::Laplacian);
    params.pinBorders = args.Bool("pin_borders", true);
    if (!args.Ok())
        return {};
    return RunSmooth(offer.Scope(), level, params);
}

ToolRefusal OpNormals(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    return RunNormals(offer.Scope(), level, args.Bool("outside", true), args.Number("angle_deg", 60.0f) * kDegrees);
}

struct OpEntry {
    const char* command;
    const char* summary;
    MeshLevel natural;
    u8 allowed;
    const char* schema; ///< The op's own properties, beside mesh, level and where.
    ToolRefusal (*body)(Args&, Offer&, MeshLevel, OpRun&);
    CommandHints hints;
};

constexpr CommandHints kWrites{};
constexpr CommandHints kRemoves{false, true, false, false};

template <LiveTool Tool>
ToolRefusal OpShape(Args& args, Offer& offer, MeshLevel level, OpRun&) {
    ShapeTools settings;
    f32 amount = 100.0f;
    const auto strength = [&](f32 usual) { return std::clamp(args.Number("strength", usual), 0.0f, 1.0f); };
    const auto passes = [&] { return static_cast<u32>(std::clamp(args.Number("iterations", 1.0f), 1.0f, 50.0f)); };
    if constexpr (Tool == LiveTool::Relax) {
        settings.relaxStep = strength(0.5f);
        settings.relaxPasses = passes();
        settings.relaxHoldBorders = args.Bool("pin_borders", true);
        settings.relaxKind = args.Enum("kind",
                                       {{"smooth", RelaxKind::Smooth},
                                        {"keep_volume", RelaxKind::KeepVolume},
                                        {"along_surface", RelaxKind::AlongSurface}},
                                       RelaxKind::Smooth);
    } else if constexpr (Tool == LiveTool::SetFlow) {
        settings.flowStep = strength(1.0f);
        settings.flowPasses = passes();
        settings.flowHoldBorders = args.Bool("pin_borders", true);
    } else if constexpr (Tool == LiveTool::Conform) {
        amount *= strength(1.0f);
        const f32 target = args.Number("target", -1.0f);
        if (target >= 0.0f)
            settings.conformTarget = static_cast<u32>(std::min(target, 1000000.0f));
        settings.conformOffset = args.Number("offset", 0.0f);
        settings.conformWay = args.Enum("toward",
                                        {{"nearest", ConformWay::Nearest},
                                         {"normals", ConformWay::Normals},
                                         {"x", ConformWay::X},
                                         {"y", ConformWay::Y},
                                         {"z", ConformWay::Z}},
                                        ConformWay::Nearest);
    } else if constexpr (Tool == LiveTool::Circularize) {
        amount = std::max(args.Number("radius", 0.0f), 0.0f); // 0 is the one that fits
        settings.circleAxis = args.Enum(
            "axis", {{"fit", CircleAxis::Fit}, {"x", CircleAxis::X}, {"y", CircleAxis::Y}, {"z", CircleAxis::Z}},
            CircleAxis::Fit);
        if (const auto way = args.Vec3("direction"); way && way->length() > 1e-6f)
            AimCircle(settings, *way);
        settings.circleMove = args.Vec3("move").value_or(Vector3f{0, 0, 0});
        settings.circleFit = args.Enum("fit",
                                       {{"average", CircleFit::Average},
                                        {"inside", CircleFit::Inside},
                                        {"outside", CircleFit::Outside}},
                                       CircleFit::Average);
        settings.circleStrength = strength(1.0f) * 100.0f;
        settings.circleRotation = args.Number("rotation_deg", 0.0f);
        settings.circleFlatten = args.Bool("flatten", true);
        settings.circleEven = args.Bool("even", true);
        settings.circleOneAxis = args.Bool("one_axis", false);
        settings.circleOneRadius = args.Bool("one_radius", false);
    } else {
        amount = std::max(args.Number("thickness", 1.0f), 0.0f);
        settings.solidifySide = args.Enum("side",
                                          {{"inward", SolidifySide::Inward},
                                           {"both", SolidifySide::Both},
                                           {"outward", SolidifySide::Outward}},
                                          SolidifySide::Inward);
        settings.solidifyEven = args.Bool("even", true);
    }
    if (!args.Ok())
        return {};
    return RunShape(offer.Scope(), level, Tool, settings, amount);
}

constexpr auto kRelaxFields =
    R"("strength":{"type":"number","minimum":0,"maximum":1},"iterations":{"type":"integer","minimum":1,"maximum":50},"pin_borders":{"type":"boolean","default":true},"kind":{"type":"string","enum":["smooth","keep_volume","along_surface"],"default":"smooth"})";
constexpr auto kFlowFields =
    R"("strength":{"type":"number","minimum":0,"maximum":1},"iterations":{"type":"integer","minimum":1,"maximum":50},"pin_borders":{"type":"boolean","default":true})";

const OpEntry kOps[] = {
    {"mesh_grid_fill", "Fill one even border with quads. Span zero balances the grid.", MeshLevel::Border, kBorders,
     R"("span":{"type":"integer"},"corner":{"type":"integer"})", OpConstruct<Construction::Grid>, kWrites},
    {"mesh_stitch", "Weld two equal border chains where they meet: 0 at the first, 1 at the second, 0.5 halfway.",
     MeshLevel::Edge, kEdges | kBorders, R"("meet":{"type":"number","minimum":0,"maximum":1,"default":0.5})",
     OpConstruct<Construction::Stitch>, kWrites},
    {"mesh_polygon_bevel", "Inset and lift each selected polygon.", MeshLevel::Polygon, kFaces,
     R"("height":{"type":"number"},"inset":{"type":"number","minimum":0},"auto_uv":{"type":"boolean"})",
     OpConstruct<Construction::Bevel>, kWrites},
    {"mesh_array", "Repeat polygons with translation, rotation about Z in degrees and scale per step. Count includes "
                   "the original. A row: to (from from, else the selection's centre) is where the last copy lands, "
                   "count or spacing how many lie between. trim cuts the row, the original too, back to a plane "
                   "(keep_positive: the side the normal points at stays) and caps each cut.",
     MeshLevel::Polygon, kFaces,
     R"("count":{"type":"integer","minimum":2,"maximum":128},"angle":{"type":"number"},"scale":{"type":"number"},"offset":{"type":"array","items":{"type":"number"}},"pivot":{"type":"array","items":{"type":"number"}},"from":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"to":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"spacing":{"type":"number","minimum":0},"trim":{"type":"object","properties":{"origin":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"normal":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"keep_positive":{"type":"boolean","default":true}},"required":["origin","normal"],"additionalProperties":false})",
     OpConstruct<Construction::Array>, kWrites},
    {"mesh_relax", "Average neighbouring point positions across the selection. kind keep_volume gives back what that "
                   "shrinks, along_surface evens the spacing alone.",
     MeshLevel::Vertex, kVertices | kEdges | kBorders | kFaces, kRelaxFields, OpShape<LiveTool::Relax>, kWrites},
    {"mesh_set_flow", "Fit selected points to the curvature across a loop.",
     MeshLevel::Edge, kVertices | kEdges, kFlowFields, OpShape<LiveTool::SetFlow>, kWrites},
    {"mesh_conform", "Project selected points onto the surface of another mesh by index: the nearest place on it, or "
                     "along their normals or an axis.",
     MeshLevel::Vertex, kVertices | kEdges | kFaces | kBorders,
     R"("target":{"type":"integer","minimum":0},"offset":{"type":"number"},"strength":{"type":"number","minimum":0,"maximum":1},"toward":{"type":"string","enum":["nearest","normals","x","y","z"],"default":"nearest"})",
     OpShape<LiveTool::Conform>, kWrites},
    {"mesh_circularize",
     "Turn each selected loop, bent row or outline into a circle or an arc, seen along an axis: its own (fit), the "
     "model's x, y or z, or direction. radius 0 is the one that fits; with several circles it is the first one's and "
     "the others keep their size next to it. move takes the centre off the one that fits, one_axis puts every circle "
     "round one line and one_radius makes them one size.",
     MeshLevel::Edge, kVertices | kEdges | kBorders | kFaces,
     R"("radius":{"type":"number","minimum":0,"default":0},"axis":{"type":"string","enum":["fit","x","y","z"],"default":"fit"},"direction":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"move":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"fit":{"type":"string","enum":["average","inside","outside"],"default":"average"},"strength":{"type":"number","minimum":0,"maximum":1,"default":1},"rotation_deg":{"type":"number","default":0},"flatten":{"type":"boolean","default":true},"even":{"type":"boolean","default":true},"one_axis":{"type":"boolean","default":false},"one_radius":{"type":"boolean","default":false})",
     OpShape<LiveTool::Circularize>, kWrites},
    {"mesh_solidify", "Thicken every open sheet a selected face is on and close its rims. even keeps the thickness "
                      "at bends.",
     MeshLevel::Polygon, kFaces,
     R"("thickness":{"type":"number","minimum":0},"side":{"type":"string","enum":["inward","both","outward"],"default":"inward"},"even":{"type":"boolean","default":true})",
     OpShape<LiveTool::Solidify>, kWrites},
    {"mesh_extrude", "Extrude selected faces or edges by a distance and select the new faces or far edges. Faces: type "
                     "group (the default), local_normal or by_polygon. Edges and borders grow a strip, a border's "
                     "on along the surface: type local_normal (the default), group or by_edge; angle_deg turns it "
                     "about its edge (90 stands it up, -90 folds it under), curl_deg rolls it over its segments, "
                     "even_thickness keeps its width round corners, flat_end brings the far side onto one plane, and "
                     "end closes that: cap a face across a closed run, point one vertex a run (by_edge: teeth). "
                     "direction replaces the way and the angle.",
     MeshLevel::Polygon, kFaces | kBorders | kEdges,
     R"("amount":{"type":"number"},"type":{"type":"string","enum":["group","local_normal","by_polygon","by_edge"]},"angle_deg":{"type":"number","minimum":-180,"maximum":180},"curl_deg":{"type":"number","minimum":-360,"maximum":360},"flat_end":{"type":"boolean"},"end":{"type":"string","enum":["open","cap","point"]},"auto_uv":{"type":"boolean"},"segments":{"type":"integer","minimum":1,"maximum":64,"default":1},"taper":{"type":"number","minimum":-0.95,"maximum":4,"default":0},"twist_deg":{"type":"number","default":0},"bend_deg":{"type":"number","minimum":-180,"maximum":180,"default":0},"bend_toward":{"type":"array","items":{"type":"number"}},"direction":{"type":"array","items":{"type":"number"}},"even_thickness":{"type":"boolean","default":false},"wall_uvs":{"type":"string","enum":["preserve","extend","strip","project","automatic"],"default":"preserve"},"project_axis":{"type":"string","enum":["x","y","z"],"default":"z"})",
     OpExtrude, kWrites},
    {"mesh_inset", "Inset the selected faces: a rim of new faces, the inner ones selected. Edges and borders get a rim "
                   "beside them, in the surface: side says which (inside a loop or a bend, outside it, or both; a "
                   "border has one side), segments cuts it into rows, and an edges inset leaves its new line selected.",
     MeshLevel::Polygon, kFaces | kEdges | kBorders, R"("amount":{"type":"number","minimum":0},"side":{"type":"string","enum":["inside","outside","both"],"default":"inside"},"segments":{"type":"integer","minimum":1,"maximum":64,"default":1},"type":{"type":"string","enum":["group","by_polygon"],"default":"group"},"even":{"type":"boolean","default":true},"relative":{"type":"boolean","default":false},"outset":{"type":"boolean","default":false},"keep_borders":{"type":"boolean","default":false},"clamp":{"type":"boolean","default":true},"depth":{"type":"number","default":0},"corner_segments":{"type":"integer","minimum":0,"maximum":16,"default":0})",
     OpInset, kWrites},
    {"mesh_poke", "Poke the selected faces: a vertex on each, fanned to its corners and raised by height along the "
                  "face's normal into a spike. segments rings it, which taper (0 a straight cone, above swells, "
                  "below pinches), twist_deg and bend_deg shape as Extrude's; offset moves each tip off its face's "
                  "middle, in its plane, held inside. The new faces selected.",
     MeshLevel::Polygon, kFaces,
     R"("height":{"type":"number","default":0},"segments":{"type":"integer","minimum":1,"maximum":64,"default":1},"taper":{"type":"number","minimum":-0.95,"maximum":4,"default":0},"twist_deg":{"type":"number","default":0},"bend_deg":{"type":"number","minimum":-180,"maximum":180,"default":0},"bend_toward":{"type":"array","items":{"type":"number"}},"offset":{"type":"array","items":{"type":"number"}})",
     OpPoke, kWrites},
    {"mesh_chamfer", "Chamfer the selected edges, each becoming a strip of the given width; or the selected vertices, "
                     "each cut off with a polygon where it was, or with open a hole.",
     MeshLevel::Edge, kEdges | kVertices, R"("amount":{"type":"number","minimum":0},"open":{"type":"boolean","default":false})",
     OpChamfer, kWrites},
    {"mesh_bevel", "Bevel the selected edges: each becomes segments strips across a curve (profile 0.5 round, "
                   "0.25 flat, toward 1 square); corners close with a fan.",
     MeshLevel::Edge, kEdges,
     R"("amount":{"type":"number","minimum":0},"segments":{"type":"integer","minimum":1,"maximum":64,"default":2},"profile":{"type":"number","minimum":0,"maximum":1,"default":0.5})",
     OpBevel, kWrites},
    {"mesh_hinge", "Swing the selected faces about an edge on their border, building the walls.", MeshLevel::Polygon,
     kFaces, R"("angle_deg":{"type":"number"},"hinge_near":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3})",
     OpHinge, kWrites},
    {"mesh_loop_cut", "Cut a loop round the ring of the edge nearest a point; slide moves it toward one side.",
     MeshLevel::Edge, kEdges | kFaces | kVertices | kMeshes,
     R"("near":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"segments":{"type":"integer","minimum":1,"maximum":64,"default":1},"slide":{"type":"number"})",
     OpLoopCut, kWrites},
    {"mesh_loop_segment", "Add parallel loops along a selected row of quads.", MeshLevel::Polygon, kFaces,
     R"("segments":{"type":"integer","minimum":1,"maximum":64,"default":1},"slide":{"type":"number"})", OpConnect,
     kWrites},
    {"mesh_connect", "Connect: split each face between its selected vertices, or join selected edges' midpoints.",
     MeshLevel::Edge, kEdges | kVertices,
     R"("segments":{"type":"integer","minimum":1,"maximum":64,"default":1},"slide":{"type":"number"})", OpConnect,
     kWrites},
    {"mesh_weld", "Weld selected points closer than threshold (0: the mesh's own tolerance).", MeshLevel::Vertex,
     kVertices | kBorders, R"("threshold":{"type":"number","minimum":0,"default":0})", OpWeld, kRemoves},
    {"mesh_collapse", "Collapse each connected part to its centre or merge two disconnected vertices at their midpoint.",
     MeshLevel::Vertex, kVertices | kEdges | kFaces, "", OpCollapse, kRemoves},
    {"mesh_dissolve", "Dissolve the selected edges (or vertices), merging the faces either side.", MeshLevel::Edge,
     kEdges | kVertices, R"("clean_vertices":{"type":"boolean","default":false})", OpDissolve, kRemoves},
    {"mesh_delete", "Delete the selected faces, or every face using the selected vertices or edges, leaving a hole.",
     MeshLevel::Polygon, kFaces | kVertices | kEdges | kBorders, "", OpDelete, kRemoves},
    {"mesh_cap", "Close each selected border loop with one face.", MeshLevel::Border, kBorders, "", OpCap, kWrites},
    {"mesh_flip", "Reverse the selected faces' winding.", MeshLevel::Polygon, kFaces, "", OpFlip, kWrites},
    {"mesh_hard", "Hard shading: the selected edges; every edge of the selected faces, so they shade flat; every "
                  "edge at the selected vertices; or every edge of the meshes. A border takes the border lying on "
                  "it in another mesh with it.",
     MeshLevel::Edge, kEdges | kFaces | kVertices | kMeshes, "", OpHard, kWrites},
    {"mesh_soft", "Smooth shading: the selected edges; every edge between two selected faces; every edge at the "
                  "selected vertices; or every edge of the meshes.",
     MeshLevel::Edge, kEdges | kFaces | kVertices | kMeshes, "", OpSoft, kWrites},
    {"mesh_divide", "Divide each selected edge into equal segments.", MeshLevel::Edge, kEdges,
     R"("segments":{"type":"integer","minimum":2,"maximum":64,"default":2})", OpDivide, kWrites},
    {"mesh_slice", "Slice the meshes (or the selected faces) with a plane: cut, split or remove one side; remove "
                   "with fill caps each opening it closes round.",
     MeshLevel::Mesh, kMeshes | kFaces,
     R"("origin":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"normal":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"axis":{"type":"string","enum":["x","y","z","fit"]},"mode":{"type":"string","enum":["cut","split","remove"],"default":"cut"},"keep_positive":{"type":"boolean","default":true},"fill":{"type":"boolean","default":false})",
     OpSlice, kWrites},
    {"mesh_detach", "Detach the selected faces to a new mesh, a copy, or a separate element in place.",
     MeshLevel::Polygon, kFaces, R"("to":{"type":"string","enum":["new_mesh","clone","element"],"default":"new_mesh"})",
     OpDetach, kWrites},
    {"mesh_duplicate", "Copy the selected faces in place as a shell of their own; at meshes, copy the meshes whole.",
     MeshLevel::Polygon, kFaces | kMeshes, "", OpDuplicate, kWrites},
    {"mesh_polygon", "Make one face over the selected border vertices, in border order.", MeshLevel::Vertex,
     kVertices | kBorders, "", OpPolygon, kWrites},
    {"mesh_bridge", "Bridge two selected border loops, two faces, or two border edges or runs of them, with a band "
                    "of polygons.",
     MeshLevel::Border, kEdges | kBorders | kFaces, R"("segments":{"type":"integer","minimum":1,"maximum":64},"twist":{"type":"integer"},"taper":{"type":"number"})", OpBridge, kWrites},
    {"mesh_insert_vertex", "Insert a vertex on the edge nearest a point: where the point is, or at t from the "
                           "edge's first end.",
     MeshLevel::Edge, kEdges, R"("near":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"t":{"type":"number","minimum":0,"maximum":1})", OpInsertVertex,
     kWrites},
    {"mesh_cut", "Cut the surface from one point to another, through the faces between: a vertex or an edge where a "
                 "point lies on one, else the face under it; normal is the cut's plane, else square to the surface.",
     MeshLevel::Vertex, kVertices | kEdges | kFaces,
     R"("from":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"to":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"normal":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3})", OpCut, kWrites},
    {"mesh_target_weld", "Weld the vertex nearest from onto the one nearest onto; at borders, the border edge onto "
                         "the other.",
     MeshLevel::Vertex, kVertices | kBorders, R"("from":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"onto":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3})", OpTargetWeld, kRemoves},
    {"mesh_turn", "Turn the drawn diagonal nearest a point to the polygon's other corners.", MeshLevel::Polygon,
     kFaces | kEdges | kVertices, R"("near":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3})", OpTurn, kWrites},
    {"mesh_edit_triangulation", "Draw a polygon's diagonal between the corners nearest from and to.",
     MeshLevel::Polygon, kFaces | kEdges | kVertices, R"("from":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"to":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3})", OpEditTriangulation, kWrites},
    {"mesh_symmetrize", "Make one side the mirror of the other across an axis plane (y: left and right); axes mirrors "
                        "in two or three planes at once (\"-x\": from the negative side); radial repeats a wedge round "
                        "an axis, each mirrored in its own middle unless mirrored is false. weld is the seam's, as a "
                        "share of the mesh's size; uvs flips or shifts the copies' by a tile each.",
     MeshLevel::Mesh, kMeshes | kVertices | kEdges | kFaces,
     R"("axis":{"type":"string","enum":["x","y","z","fit"],"default":"y"},"from_positive":{"type":"boolean","default":true},"origin":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"normal":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"axes":{"type":"array","items":{"type":"string","enum":["x","y","z","-x","-y","-z"]},"minItems":1,"maxItems":3},"radial":{"type":"object","properties":{"axis":{"type":"string","enum":["x","y","z"],"default":"z"},"count":{"type":"integer","minimum":2,"maximum":64,"default":6},"mirrored":{"type":"boolean","default":true},"direction":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"start":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3}},"additionalProperties":false},"uvs":{"type":"string","enum":["same","flip_u","flip_v","offset"],"default":"same"},"bones":{"type":"boolean","default":true},"weld":{"type":"number","minimum":0,"maximum":0.05,"default":0.005})",
     OpSymmetrize, kWrites},
    {"mesh_symmetry", "Live Symmetry on or off: the side the plane's normal points at (from_positive false: the "
                      "other) is the source, and every mesh edit after it is mirrored to the other side. Takes "
                      "mesh_symmetrize's axes, radial (its wedges always mirrored), uvs, bones and weld.",
     MeshLevel::Mesh, kMeshes | kVertices | kEdges | kFaces,
     R"("on":{"type":"boolean","default":true},"axis":{"type":"string","enum":["x","y","z","fit"],"default":"y"},"from_positive":{"type":"boolean","default":true},"origin":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"normal":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"axes":{"type":"array","items":{"type":"string","enum":["x","y","z","-x","-y","-z"]},"minItems":1,"maxItems":3},"radial":{"type":"object","properties":{"axis":{"type":"string","enum":["x","y","z"],"default":"z"},"count":{"type":"integer","minimum":2,"maximum":64,"default":6},"mirrored":{"type":"boolean","default":true},"direction":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"start":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3}},"additionalProperties":false},"uvs":{"type":"string","enum":["same","flip_u","flip_v","offset"],"default":"same"},"bones":{"type":"boolean","default":true},"weld":{"type":"number","minimum":0,"maximum":0.05,"default":0.005})",
     OpSymmetry, kWrites},
    {"mesh_mirror", "Reflect whole meshes in an axis plane, in place or as copies; bones crosses the skin over.",
     MeshLevel::Mesh, kMeshes,
     R"("axis":{"type":"string","enum":["x","y","z","fit"],"default":"y"},"origin":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"copy":{"type":"boolean","default":false},"bones":{"type":"boolean","default":false})",
     OpMirror, kWrites},
    {"mesh_planar", "Flatten the selection onto a plane: square to an axis, the best fit or the faces' mean normal, "
                    "through its centre, its lowest or highest point or the origin; or onto one given. each_part "
                    "gives every connected part its own; strength goes part of the way.",
     MeshLevel::Polygon, kFaces | kVertices | kEdges,
     R"("axis":{"type":"string","enum":["x","y","z","fit","normal"],"default":"fit"},"through":{"type":"string","enum":["centre","lowest","highest","origin"],"default":"centre"},"each_part":{"type":"boolean","default":false},"strength":{"type":"number","minimum":0,"maximum":1,"default":1},"origin":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"normal":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3})",
     OpPlanar, kWrites},
    {"mesh_triangulate", "Cut every face (of the meshes, or the selected ones) into triangles.", MeshLevel::Mesh,
     kMeshes | kFaces, "", OpTriangulate, kWrites},
    {"mesh_retriangulate", "Re-cut each polygon's triangles for the best shape; no face count changes.",
     MeshLevel::Mesh, kMeshes | kFaces, "", OpRetriangulate, kWrites},
    {"mesh_to_quads", "Join triangle pairs into quads where the shape allows.", MeshLevel::Mesh, kMeshes | kFaces,
     R"("face_angle_deg":{"type":"number","minimum":0,"maximum":180,"default":40},"shape_angle_deg":{"type":"number","minimum":0,"maximum":180,"default":40},"flagged":{"type":"boolean","default":true,"description":"Never join across a seam or a sharp edge."})",
     OpToQuads, kWrites},
    {"mesh_to_polygons", "Dissolve the edges between nearly flat faces into larger polygons.", MeshLevel::Mesh,
     kMeshes | kFaces,
     R"("angle_deg":{"type":"number","minimum":0,"maximum":180,"default":5},"flagged":{"type":"boolean","default":true,"description":"Never dissolve a seam or a sharp edge."})",
     OpToPolygons,
     kWrites},
    {"mesh_subdivide", "Subdivide the meshes (or the selected faces): one quad per corner; Catmull-Clark rounds, "
                       "linear keeps the shape. Creased edges hold.",
     MeshLevel::Mesh, kMeshes | kFaces,
     R"("levels":{"type":"integer","minimum":1,"maximum":4,"default":1},"scheme":{"type":"string","enum":["catmull_clark","linear"],"default":"catmull_clark"},"creases":{"type":"boolean","default":true})",
     OpSubdivide, kWrites},
    {"mesh_smooth", "Smooth vertices toward their neighbours (laplacian; taubin does not shrink); borders pinned.",
     MeshLevel::Mesh, kMeshes | kFaces | kVertices,
     R"("iterations":{"type":"integer","minimum":1,"maximum":100,"default":1},"factor":{"type":"number","minimum":0,"maximum":1,"default":0.5},"scheme":{"type":"string","enum":["laplacian","taubin"],"default":"laplacian"},"pin_borders":{"type":"boolean","default":true})",
     OpSmooth, kWrites},
    {"mesh_normals", "Recalculate normals: every part turned to face outside first (outside), then each edge "
                     "between two of the faces set hard where they meet at more than angle_deg and soft elsewhere.",
     MeshLevel::Mesh, kMeshes | kFaces,
     R"("outside":{"type":"boolean","default":true},"angle_deg":{"type":"number","minimum":0,"maximum":180,"default":60})",
     OpNormals, kWrites},
    {"mesh_lattice", "Bend the meshes (or the selected vertices, edges, borders or faces) with a lattice boxed round "
                     "them on the model's axes: divisions+1 control points along each, the named ones moved by an "
                     "offset.",
     MeshLevel::Mesh, kMeshes | kVertices | kEdges | kBorders | kFaces,
     R"("divisions":{"type":"array","items":{"type":"integer","minimum":1,"maximum":15},"minItems":3,"maxItems":3},"moves":{"type":"array","items":{"type":"object"},"description":"[{point: [i,j,k], by: [x,y,z]}]: (0,0,0) is the box's lowest corner."})",
     OpLattice, kWrites},
};

std::string OpSchema(const char* own) {
    std::string schema = R"({"type":"object","properties":{)"
                         R"("mesh":{"description":"A mesh handle or a list; every mesh when absent."},)"
                         R"("level":{"type":"string","enum":["vertices","edges","borders","faces","meshes"]},)"
                         R"("where":{"type":"object","description":"Selects at the op's level first, as select's where does."})";
    if (own && *own)
        schema += std::string(",") + own;
    return schema + R"(},"additionalProperties":false})";
}

template <usize I>
CommandResult RunEntry(CommandContext& context, const json::Value& args) {
    const OpEntry& entry = kOps[I];
    return RunOp(context, args, entry.command, entry.natural, entry.allowed, entry.body);
}

template <usize... I>
constexpr std::array<CommandRun, sizeof...(I)> Runs(std::index_sequence<I...>) {
    return {&RunEntry<I>...};
}

// ---- transform, on elements ----------------------------------------------------

/// The row-vector matrix of the affine map @p f: what `MoveTo` takes.
Matrix44f MatrixOf(const std::function<Vector3f(const Vector3f&)>& f) {
    Matrix44f m = Matrix44f::identity();
    const Vector3f o = f(Vector3f{0, 0, 0});
    const Vector3f axes[3] = {f(Vector3f{1, 0, 0}) - o, f(Vector3f{0, 1, 0}) - o, f(Vector3f{0, 0, 1}) - o};
    for (u32 r = 0; r < 3; ++r) {
        m.data[r][0] = axes[r].x;
        m.data[r][1] = axes[r].y;
        m.data[r][2] = axes[r].z;
        m.data[r][3] = 0.0f;
    }
    m.data[3][0] = o.x;
    m.data[3][1] = o.y;
    m.data[3][2] = o.z;
    m.data[3][3] = 1.0f;
    return m;
}

/// `transform`'s soft: the reach it states, off when it is absent. The user's
/// own setting is never read, so a script does the same whatever it is.
SoftSelection SoftArg(Args& args, const EditSession& session) {
    SoftSelection soft;
    const json::Value* given = args.Raw("soft");
    if (!given || given->isNull())
        return soft;
    if (!given->isObject()) {
        args.Fail("soft is an object: {radius or edges, falloff, distance, ...}.");
        return soft;
    }
    Args of(*given, session);
    soft.on = true;
    soft.distance = of.Enum<SoftDistance>("distance",
                                          {{"surface", SoftDistance::Surface},
                                           {"straight", SoftDistance::Straight},
                                           {"edges", SoftDistance::Edges}},
                                          of.Has("edges") ? SoftDistance::Edges : SoftDistance::Surface);
    soft.falloff = of.Enum<SoftFalloff>("falloff",
                                        {{"smooth", SoftFalloff::Smooth},
                                         {"sphere", SoftFalloff::Sphere},
                                         {"root", SoftFalloff::Root},
                                         {"inverse_square", SoftFalloff::InverseSquare},
                                         {"sharp", SoftFalloff::Sharp},
                                         {"linear", SoftFalloff::Linear},
                                         {"constant", SoftFalloff::Constant},
                                         {"random", SoftFalloff::Random},
                                         {"custom", SoftFalloff::Custom}},
                                        SoftFalloff::Smooth);
    soft.radius = of.Number("radius", 0.0f);
    soft.edges = std::clamp(static_cast<i32>(of.Number("edges", 3.0f)), 1, kSoftMostEdges);
    soft.pinch = std::clamp(of.Number("pinch", 0.0f), -kSoftShapeLimit, kSoftShapeLimit);
    soft.bubble = std::clamp(of.Number("bubble", 0.0f), -kSoftShapeLimit, kSoftShapeLimit);
    soft.connected = of.Bool("connected", false);
    soft.acrossMeshes = of.Bool("across_meshes", false);
    soft.backfacing = of.Bool("backfacing", true);
    if (!of.Ok())
        args.Fail("soft: " + of.Error());
    else if (soft.distance != SoftDistance::Edges && !(soft.radius > 0.0f))
        args.Fail("soft needs a radius above 0, in the model's units, or edges.");
    return soft;
}

CommandResult TransformElements(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::string target = args.String("target");
    const std::optional<MeshLevel> named = target.empty() ? std::nullopt : LevelNamed(target);
    const MeshLevel level = named ? *named
                            : session.Level() != MeshLevel::Mesh ? session.Level()
                                                                 : MeshLevel::Polygon;
    if (level == MeshLevel::Mesh)
        return CommandResult::Fail("transform on elements: target vertices, edges, borders or faces.");
    const std::vector<u32> meshes = MeshesArg(args, session);
    const std::optional<Vector3f> translate = args.Vec3("translate");
    const std::optional<Quaternion> rotate = args.Rotation("rotate");
    std::optional<Vector3f> scale;
    if (const json::Value* s = args.Raw("scale"); s && s->isNumber())
        scale = Vector3f{s->asF32(), s->asF32(), s->asF32()};
    else
        scale = args.Vec3("scale");
    std::optional<Vector3f> point = args.Vec3("pivot_point");
    const std::string pivot = args.String("pivot", point ? "point" : "centre");
    const std::optional<u32> space = args.OptionalHandle(HandleKind::Node, "space_node");
    const SoftSelection soft = SoftArg(args, session);
    if (!args.Ok())
        return args.Failed();
    if (!translate && !rotate && !scale)
        return CommandResult::Fail("Give translate, rotate or scale.");
    if (pivot != "centre" && pivot != "origin" && pivot != "point")
        return CommandResult::Fail("pivot '" + pivot + "' is not one of: centre, origin, point.");
    if (pivot == "point" && !point)
        return CommandResult::Fail("pivot point needs pivot_point [x, y, z].");
    ToolOptionsScope options(session);
    Offer offer(context, meshes);
    if (const json::Value* where = args.Raw("where"); where && !where->isNull()) {
        std::string error;
        const std::optional<usize> chosen = SelectWhere(session, offer, level, *where, error);
        if (!chosen)
            return CommandResult::Fail(error);
        if (*chosen == 0)
            return CommandResult::Fail("where matched no " + std::string(LevelName(level)) + "; nothing moved.");
    }
    if (!KeepToSource(session, offer, level))
        return CommandResult::Fail(std::string(kOnTheCopies));
    const ElementScope scope = offer.Scope();
    const SelectionFrame frame = FrameOfSelection(scope, level, false);
    if (!frame.any)
        return CommandResult::Fail("Nothing is selected at the " + std::string(LevelName(level)) +
                                   " level; pass where, or select first.");
    const Vector3f about = pivot == "origin" ? Vector3f{0, 0, 0} : pivot == "point" ? *point : frame.origin;
    // A node's frame turns the axes the numbers are read along; the pivot
    // stays where it is in the document.
    Quaternion turn = Quaternion::identity();
    if (space)
        turn = session.Nodes()->worldBind(*space).rotation;
    const Quaternion back = turn.inverse();
    const Matrix44f delta = MatrixOf([&](const Vector3f& v) {
        Vector3f local = back.rotate_vector(v - about);
        if (scale)
            local = Vector3f{local.x * scale->x, local.y * scale->y, local.z * scale->z};
        if (rotate)
            local = rotate->rotate_vector(local);
        if (translate)
            local = local + *translate;
        return turn.rotate_vector(local) + about;
    });
    MoveDrag drag;
    const ToolRefusal began = BeginMove(scope, level, drag, wem::kInvalidIndex, wem::kInvalidIndex, soft, false);
    if (began.Refused()) {
        session.CancelLive();
        return CommandResult::Fail(RefusalText(began));
    }
    MoveTo(session, drag, delta, std::nullopt, true);
    // Counted here: `EndMove` hands the drag back empty.
    usize moved = 0;
    for (const MoveDrag::Part& part : drag.parts)
        moved += part.vertices.size();
    const ToolRefusal ended = EndMove(scope, drag, false);
    if (ended.Refused())
        return CommandResult::Fail(RefusalText(ended));
    offer.Refresh();
    const SelectionFrame now = FrameOfSelection(offer.Scope(), level, false);
    CommandResult result;
    json::Value rows = json::Value::array();
    for (const u32 m : meshes)
        rows.push(MeshSummary(session, m, level));
    result.data.set("meshes", std::move(rows));
    result.data.set("moved_vertices", Num(static_cast<f64>(moved)));
    if (now.any)
        result.data.set("centre", Vec(now.origin));
    result.text = "Moved " + std::to_string(moved) + " vertices of the selected " + LevelName(level) + ", about " +
                  pivot + (space ? " in the node's axes" : "") + ".";
    return result;
}

constexpr const char* kSoftSchema =
    R"({"type":"object","description":"Elements: what is near the selection follows it, less the further it is.",
              "properties":{
              "radius":{"type":"number","description":"How far it reaches, in the model's units."},
              "edges":{"type":"integer","minimum":1,"maximum":100,"description":"Its reach in edges instead."},
              "falloff":{"type":"string","enum":["smooth","sphere","root","inverse_square","sharp","linear",
                "constant","random","custom"],"default":"smooth"},
              "pinch":{"type":"number","minimum":-2,"maximum":2,"description":"custom: the curve's tip."},
              "bubble":{"type":"number","minimum":-2,"maximum":2,"description":"custom: its belly."},
              "distance":{"type":"string","enum":["surface","straight","edges"],"default":"surface",
                "description":"Along the edges, through the air, or counted in edges."},
              "connected":{"type":"boolean","default":false,"description":"straight: only what the selection is joined to."},
              "across_meshes":{"type":"boolean","default":false,"description":"The other meshes named, too."},
              "backfacing":{"type":"boolean","default":true,"description":"Points facing away from the selection, too."}},
              "additionalProperties":false})";

/// `transform`'s one command: nodes when it names them, elements otherwise.
CommandResult Transform(CommandContext& context, const json::Value& json) {
    const std::string& target = json.stringOf("target");
    const bool nodes = target == "nodes" || (target.empty() && json.find("nodes"));
    if (nodes) {
        json::Value rest = json::Value::object();
        for (usize i = 0; i < json.size(); ++i)
            if (json.memberAt(i).key != "target")
                rest.set(json.memberAt(i).key, json.memberAt(i).value);
        return Registry().Get("transform_nodes")->run(context, rest);
    }
    return TransformElements(context, json);
}

// ---- mesh_create ---------------------------------------------------------------

void RenameMesh(EditSession& session, u32 mesh, const std::string& name) {
    wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<MeshPropsEdit::Change> captured = CaptureMeshPropsOf(model, {mesh});
    WriteMeshProps(model, {mesh}, [&](MeshProps& props) { props.name = name; });
    MeshPropsEdit edit = MakeMeshPropsEdit(model, std::move(captured));
    if (!edit.empty())
        session.Commit(std::move(edit));
}

/// The Mesh level's form as a verb (MSH-10): each field given written to every
/// mesh named, as the form writes it, in one entry.
CommandResult MeshEdit(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    const std::string name = args.String("name");
    const std::optional<Vector3f> colour = args.Vec3("colour");
    const bool alpha = args.Has("alpha");
    const f32 alphaValue = args.Number("alpha", 1.0f);
    const bool group = args.Has("selection_group");
    const f32 groupValue = args.Number("selection_group", 0.0f);
    if (!args.Ok())
        return args.Failed();
    if (meshes.empty())
        return CommandResult::Fail("no mesh named; mesh is a handle or a list.");
    if (args.Has("name") && name.empty())
        return CommandResult::Fail("name is empty; a mesh needs one.");
    if (alpha && !(alphaValue >= 0.0f && alphaValue <= 1.0f))
        return CommandResult::Fail("alpha is 0 (hidden) to 1.");
    if (group && !(groupValue >= 0.0f && groupValue <= 65535.0f))
        return CommandResult::Fail("selection_group is 0 to 65535.");
    const auto bit = [](u32 word, u32 mask, bool on) { return on ? (word | mask) : (word & ~mask); };
    wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<MeshPropsEdit::Change> captured = CaptureMeshPropsOf(model, meshes);
    WriteMeshProps(model, meshes, [&](MeshProps& p) {
        if (!name.empty())
            p.name = name;
        if (colour)
            p.tint.color = *colour;
        if (alpha)
            p.tint.alpha = alphaValue;
        if (args.Has("hidden"))
            p.tint.hidden = args.Bool("hidden", false);
        if (args.Has("unselectable"))
            p.flags.selection =
                bit(p.flags.selection, wem::GeosetFlags::kUnselectable, args.Bool("unselectable", false));
        if (args.Has("drop_shadow"))
            p.flags.animation = bit(p.flags.animation, wem::GeosetFlags::kDropShadow, args.Bool("drop_shadow", false));
        if (group)
            p.selectionGroup = static_cast<u16>(groupValue);
    });
    MeshPropsEdit edit = MakeMeshPropsEdit(model, std::move(captured));
    CommandResult out;
    const usize changed = edit.changes.size();
    if (edit.empty()) {
        out.text = "Nothing changed: the meshes already had those values.";
    } else {
        session.Commit(std::move(edit));
        out.text = "Set " + std::to_string(changed) + " mesh(es).";
    }
    out.data.set("meshes", HandleList(session, HandleKind::Mesh, meshes));
    out.data.set("changed", Num(static_cast<f64>(changed)));
    return out;
}

std::optional<std::vector<Vector3f>> Triples(Args& args, const json::Value* list, std::string_view key) {
    std::vector<Vector3f> out;
    if (!list || list->isNull())
        return out;
    for (usize i = 0; i < list->size(); ++i) {
        const json::Value& v = list->at(i);
        if (!v.isArray() || v.size() != 3) {
            args.Fail(std::string(key) + "[" + std::to_string(i) + "] must be [x, y, z]");
            return std::nullopt;
        }
        out.push_back(Vector3f{v.at(0).asF32(), v.at(1).asF32(), v.at(2).asF32()});
    }
    return out;
}

/// `profile`'s [radius, height] pairs for a lathe, or an error named.
std::optional<std::vector<Vector2f>> LatheProfile(Args& args) {
    std::vector<Vector2f> out;
    const json::Value* list = args.Raw("profile");
    if (!list || !list->isArray() || list->size() < 2) {
        args.Fail("lathe needs profile: two or more [radius, height] points, in order; radius 0 sits on the axis.");
        return std::nullopt;
    }
    for (usize i = 0; i < list->size(); ++i) {
        const json::Value& p = list->at(i);
        if (!p.isArray() || p.size() != 2 || !p.at(0).isNumber() || !p.at(1).isNumber()) {
            args.Fail("profile[" + std::to_string(i) + "] must be [radius, height]");
            return std::nullopt;
        }
        if (p.at(0).asF32() < 0.0f) {
            args.Fail("profile[" + std::to_string(i) + "] has radius " + std::to_string(p.at(0).asF32()) +
                      "; a radius is 0 or more.");
            return std::nullopt;
        }
        out.push_back(Vector2f{p.at(0).asF32(), p.at(1).asF32()});
    }
    return out;
}

/// The lathe's shape about @p axis: built about Z, its coordinates turned
/// round so Z lands on the axis (a cyclic turn, so the winding holds).
void TurnToAxis(wem::Mesh& mesh, u32 axis) {
    if (axis == 2)
        return;
    const std::span<Vector3f> places =
        mesh.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    for (Vector3f& p : places)
        p = axis == 0 ? Vector3f{p.z, p.x, p.y} : Vector3f{p.y, p.z, p.x};
    // The lathe flagged its creases; a turn moves none of them.
    wem::geom::RecomputeNormals(mesh, wem::geom::ShadingAngle(mesh));
    mesh.recomputeBounds();
}

CommandResult MeshCreate(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::string primitive = args.String("primitive");
    const std::string name = args.String("name");
    const std::optional<u32> material = args.OptionalHandle(HandleKind::Material, "material");
    const std::optional<u32> bone = args.OptionalHandle(HandleKind::Node, "bone");
    if (!args.Ok())
        return args.Failed();
    // Skin weighs bones alone: a helper or an attachment carries no vertex (CRM-2).
    if (const wem::NodeTree* nodes = session.Nodes();
        bone && nodes && (*bone >= nodes->nodes.size() || nodes->nodes[*bone].kind != wem::NodeKind::Bone))
        return CommandResult::Fail("bone names a node that is not a bone; a mesh binds to bones. Nothing was made.");
    if (primitive.empty() == !args.Has("positions"))
        return CommandResult::Fail("Give primitive (box, plane, cylinder, cone, sphere, lathe) or positions and "
                                   "faces, not both.");
    wem::Model& model = session.Document().models[session.ModelIndex()];
    ToolOptionsScope options(session);
    u32 made = wem::kInvalidIndex;
    bool fresh = false;
    CommandResult result;
    if (primitive == "lathe") {
        wem::geom::LatheParams params;
        const std::optional<std::vector<Vector2f>> profile = LatheProfile(args);
        params.sides = static_cast<u32>(std::clamp(args.Number("sides", 12.0f), 3.0f, 256.0f));
        params.angle = std::clamp(args.Number("angle_deg", 360.0f), 1.0f, 360.0f) * kDegrees;
        params.caps = args.Bool("caps", true);
        const u32 axis = AxisIndex(args, "axis", 2, false);
        const Vector3f at = args.Vec3("at").value_or(Vector3f{0, 0, 0});
        const std::optional<u32> into = args.OptionalHandle(HandleKind::Mesh, "into");
        if (!args.Ok())
            return args.Failed();
        params.profile = *profile;
        wem::Mesh shape = wem::geom::MakeLathe(params);
        if (shape.faceCount() == 0)
            return CommandResult::Fail("lathe made no surface: the profile touches the axis (radius 0) somewhere "
                                       "but its ends, or has fewer than two distinct points. Nothing was made.");
        TurnToAxis(shape, axis);
        const u32 before = static_cast<u32>(model.meshes.size());
        Offer offer(context, into ? std::vector<u32>{*into} : std::vector<u32>{});
        const ToolRefusal refused =
            RunMadeMesh(offer.Scope(), std::move(shape), at, into ? PrimitiveTo::Shell : PrimitiveTo::NewMesh,
                        into && material ? *material : wem::kInvalidIndex);
        if (refused.Refused())
            return CommandResult::Fail(RefusalText(refused));
        made = into ? *into : before;
        fresh = !into;
        if (!into && !name.empty())
            RenameMesh(session, made, name);
    } else if (!primitive.empty()) {
        const PrimitiveKind kind = args.Enum("primitive",
                                             {{"box", PrimitiveKind::Box},
                                              {"plane", PrimitiveKind::Plane},
                                              {"cylinder", PrimitiveKind::Cylinder},
                                              {"cone", PrimitiveKind::Cone},
                                              {"sphere", PrimitiveKind::Sphere}},
                                             PrimitiveKind::Box);
        wem::geom::PrimitiveParams params;
        params.size = Vector3f{10.0f, 10.0f, 10.0f};
        const bool round = kind != PrimitiveKind::Box && kind != PrimitiveKind::Plane;
        if (const json::Value* size = args.Raw("size"); size && size->isNumber()) {
            params.size = Vector3f{size->asF32(), size->asF32(), size->asF32()};
        } else if (const std::optional<Vector3f> given = args.Vec3("size")) {
            params.size = *given;
            // The schema's [radius, radius, height]; the kernel takes half the
            // height, as a box's half-extent (PRM-6).
            if (round)
                params.size.z *= 0.5f;
        }
        // Every extent the shape is measured by is above 0 (PRM-7): the kernel
        // takes a magnitude, and a box of -5 is not what was asked for.
        const bool sized = params.size.x > 0.0f && (kind == PrimitiveKind::Plane || params.size.z > 0.0f) &&
                           (round || params.size.y > 0.0f);
        if (!sized)
            return CommandResult::Fail("size must be above 0 in every extent the shape has. Nothing was made.");
        params.sides = static_cast<u32>(std::clamp(args.Number("sides", 12.0f), 3.0f, 256.0f));
        params.segments = static_cast<u32>(std::clamp(args.Number("segments", 1.0f), 1.0f, 256.0f));
        const Vector3f at = args.Vec3("at").value_or(Vector3f{0, 0, 0});
        const std::optional<u32> into = args.OptionalHandle(HandleKind::Mesh, "into");
        if (!args.Ok())
            return args.Failed();
        const u32 before = static_cast<u32>(model.meshes.size());
        Offer offer(context, into ? std::vector<u32>{*into} : std::vector<u32>{});
        const ToolRefusal refused =
            RunPrimitive(offer.Scope(), kind, params, at, into ? PrimitiveTo::Shell : PrimitiveTo::NewMesh,
                         into && material ? *material : wem::kInvalidIndex);
        if (refused.Refused())
            return CommandResult::Fail(RefusalText(refused));
        made = into ? *into : before;
        fresh = !into;
        if (!into && !name.empty())
            RenameMesh(session, made, name);
    } else {
        MeshArrays arrays;
        const std::optional<std::vector<Vector3f>> positions = Triples(args, args.Raw("positions"), "positions");
        const std::optional<std::vector<Vector3f>> normals = Triples(args, args.Raw("normals"), "normals");
        if (!args.Ok())
            return args.Failed();
        arrays.positions = *positions;
        arrays.normals = *normals;
        if (const json::Value* faces = args.Raw("faces"))
            for (usize f = 0; f < faces->size(); ++f) {
                std::vector<u32> loop;
                for (usize c = 0; c < faces->at(f).size(); ++c)
                    loop.push_back(faces->at(f).at(c).asU32(~0u));
                arrays.faces.push_back(std::move(loop));
            }
        if (const json::Value* uvs = args.Raw("uvs"))
            for (usize i = 0; i < uvs->size(); ++i)
                arrays.uvs.push_back(Vector2f{uvs->at(i).at(0).asF32(), uvs->at(i).at(1).asF32()});
        if (const json::Value* shells = args.Raw("shells"))
            for (usize i = 0; i < shells->size(); ++i)
                arrays.shells.push_back(shells->at(i).asU32());
        arrays.material = material.value_or(wem::kInvalidIndex);
        arrays.bone = bone.value_or(wem::kInvalidIndex);
        arrays.name = name;
        Offer offer(context, {});
        const CreateMeshOutcome outcome =
            RunCreateMesh(offer.Scope(), arrays, args.Number("crease_angle_deg", 60.0f) * kDegrees);
        if (!outcome.error.empty())
            return CommandResult::Fail("mesh_create: " + outcome.error + ". Nothing was made.");
        if (outcome.refusal.Refused())
            return CommandResult::Fail(RefusalText(outcome.refusal));
        made = outcome.mesh;
        result.data.set("welded", Num(outcome.verticesWelded));
        result.data.set("repaired_vertices", Num(outcome.repairs.verticesAdded));
        result.data.set("dropped_faces", Num(outcome.repairs.facesDropped));
        if (outcome.repairs.verticesAdded || outcome.repairs.facesDropped)
            result.text = "The faces were not a manifold surface: " + std::to_string(outcome.repairs.verticesAdded) +
                          " vertices were split and " + std::to_string(outcome.repairs.facesDropped) +
                          " faces dropped to make one. ";
    }
    // A primitive is made bound to the first bone; bone moves it whole.
    if (bone && fresh && made < model.meshes.size()) {
        const u32 one[] = {made};
        SkinCapture capture = CaptureSkinWhole(model, one);
        const wem::geom::Influence whole{*bone, 1.0f};
        for (u32 v = 0; v < model.meshes[made].vertexCount(); ++v)
            WriteVertexInfluences(model.meshes[made], v, std::span<const wem::geom::Influence>(&whole, 1));
        if (SkinEdit edit = MakeSkinEdit(model, std::move(capture)); !edit.empty())
            session.Commit(std::move(edit));
    }
    // A shell wore its material as it went in; the host's own faces keep theirs
    // (PRM-5). A mesh of its own wears it whole.
    if (material && fresh && !primitive.empty() && made < model.meshes.size()) {
        std::vector<SectionRef> sections;
        for (u32 s = 0; s < model.meshes[made].sections.size(); ++s)
            sections.push_back({made, s});
        SectionMaterialEdit edit = SetSectionMaterials(session.Document(), session.ModelIndex(), sections, *material);
        if (!edit.empty())
            session.Commit(std::move(edit));
    }
    const wem::Mesh& mesh = model.meshes[made];
    json::Value summary = MeshSummary(session, made, MeshLevel::Mesh);
    const wem::Extent box = MeshBox(mesh);
    json::Value bounds = json::Value::object();
    bounds.set("min", Vec(box.minimum));
    bounds.set("max", Vec(box.maximum));
    summary.set("bounds", std::move(bounds));
    result.data.set("mesh", Str(session.Handles().HandleOf(HandleKind::Mesh, made)));
    result.data.set("made", std::move(summary));
    result.text += "Made mesh '" + std::string(session.Handles().HandleOf(HandleKind::Mesh, made)) + "': " +
                   std::to_string(mesh.vertexCount()) + " vertices, " + std::to_string(mesh.faceCount()) + " faces.";
    return result;
}

// ---- The clipboard (edit/node_clipboard.h) ---------------------------------------

/// The named meshes, or the faces `where` picks in them, onto the clipboard
/// Paste reads, in this document or another: Copy in Mesh.
CommandResult MeshClip(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    if (!args.Ok())
        return args.Failed();
    bool copied = false;
    if (const json::Value* where = args.Raw("where"); where && !where->isNull()) {
        ToolOptionsScope options(session);
        Offer offer(context, meshes);
        // A read-only verb: the faces are picked to be copied and the picks put
        // back, with nothing journalled (CLP-11).
        const ElementSelections held = session.ElementPicks();
        std::string error;
        const std::optional<usize> chosen =
            SelectWhere(session, offer, MeshLevel::Polygon, *where, error, /*journal=*/false);
        if (chosen && *chosen != 0)
            copied = CopyToClipboard(offer.Scope(), MeshLevel::Polygon);
        session.ElementPicksToChange() = held;
        if (!chosen)
            return CommandResult::Fail(error);
        if (*chosen == 0)
            return CommandResult::Fail("where matched no faces; nothing was copied.");
    } else {
        const wem::Model& model = session.Document().models[session.ModelIndex()];
        std::vector<CopiedMesh> taken;
        for (const u32 m : meshes)
            taken.push_back({m, model.meshes[m]});
        NodeClipboard clip =
            CopyMeshesToClipboard(session.Document(), session.ModelIndex(), std::move(taken), session.Serial());
        if ((copied = !clip.empty()))
            SharedNodeClipboard() = std::move(clip);
    }
    if (!copied)
        return CommandResult::Fail("Nothing was copied: those meshes have no faces.");
    const NodeClipboard& clip = SharedNodeClipboard();
    const wem::Model& kept = clip.document.models.front();
    u32 faces = 0;
    for (const wem::Mesh& mesh : kept.meshes)
        faces += mesh.faceCount();
    json::Value bones = json::Value::array();
    for (const u32 n : MeshBones(clip))
        bones.push(Str(kept.nodes.nodes[n].name));
    CommandResult result;
    result.text = "Copied " + std::to_string(kept.meshes.size()) + " mesh(es), " + std::to_string(faces) +
                  " face(s), to the clipboard, skinned to " + std::to_string(bones.size()) + " bone(s) (" +
                  std::to_string(kept.nodes.size()) + " node(s) with those above them), with " +
                  std::to_string(kept.materialSlots.size()) + " material(s) and " +
                  std::to_string(clip.document.textures.size()) +
                  " texture(s). mesh_paste puts them in this document or another one.";
    result.data.set("meshes", Num(kept.meshes.size()));
    result.data.set("faces", Num(faces));
    result.data.set("bones", std::move(bones));
    result.data.set("materials", Num(kept.materialSlots.size()));
    result.data.set("textures", Num(clip.document.textures.size()));
    return result;
}

/// The clipboard's meshes into this document's model: Paste in Mesh, the
/// question answered by `materials`, `bones` and `assign`.
CommandResult MeshPaste(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const NodeClipboard& clip = SharedNodeClipboard();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    PasteOptions options;
    options.materials =
        args.Enum("materials", {{"copy", PasteMaterials::Copy}, {"link", PasteMaterials::Link}}, PasteMaterials::Copy);
    options.bones = args.Enum(
        "bones", {{"new_bone", PasteBones::NewBone}, {"copy", PasteBones::Copy}, {"assign", PasteBones::Assign}},
        DefaultBones(clip, document, model));
    if (!args.Ok())
        return args.Failed();
    if (!clip.HasMeshes())
        return CommandResult::Fail("The clipboard holds no meshes: mesh_clip puts some there first (node_paste "
                                   "pastes nodes).");
    if (options.bones == PasteBones::Assign) {
        options.assigned = GuessBones(clip, document, model);
        const wem::NodeTree& theirs = clip.document.models.front().nodes;
        const std::vector<u32> rows = MeshBones(clip);
        if (const json::Value* assign = args.Raw("assign"); assign && assign->isArray()) {
            for (usize i = 0; i < assign->size(); ++i) {
                Args row(assign->at(i), session);
                const std::string from = row.String("from");
                const u32 to = row.Handle(HandleKind::Node, "to");
                if (!row.Ok())
                    return CommandResult::Fail("assign[" + std::to_string(i) + "]: " + row.Error());
                const auto named = std::find_if(rows.begin(), rows.end(),
                                                [&](u32 n) { return theirs.nodes[n].name == from; });
                if (named == rows.end())
                    return CommandResult::Fail("assign[" + std::to_string(i) + "]: '" + from +
                                               "' is not a bone the clipboard's meshes are skinned to; mesh_clip "
                                               "lists them.");
                if (session.Nodes()->nodes[to].kind != wem::NodeKind::Bone)
                    return CommandResult::Fail("assign[" + std::to_string(i) + "]: '" +
                                               session.Nodes()->nodes[to].name + "' is not a bone.");
                options.assigned[*named] = to;
            }
        }
        for (const u32 n : rows)
            if (n >= options.assigned.size() || options.assigned[n] == wem::kInvalidNode)
                return CommandResult::Fail("bones: assign needs a bone of this model, and it has none; use "
                                           "new_bone or copy.");
    }
    const PasteOutcome outcome = Paste(session, clip, options);
    if (!outcome.ok) {
        const std::string why = outcome.refusal ? outcome.refusal : "";
        if (why == "node.paste.refused.rig")
            return CommandResult::Fail("Not pasted: the clipboard's model and this one store their bones another way "
                                       "(Warcraft III's pivots, StarCraft II's binds); paste with bones: new_bone "
                                       "or assign.");
        if (why == "node.paste.refused.materials")
            return CommandResult::Fail("Not pasted: their materials cannot be copied into this document; paste with "
                                       "materials: link.");
        return CommandResult::Fail("Nothing was pasted.");
    }
    CommandResult result;
    result.text = "Pasted " + std::to_string(outcome.meshes.size()) + " mesh(es)";
    if (!outcome.made.empty())
        result.text += options.bones == PasteBones::NewBone
                           ? ", each on a new bone"
                           : " and " + std::to_string(outcome.made.size()) + " copied node(s) they ride";
    result.text += ", with " + std::to_string(outcome.slots) + " new material(s) and " +
                   std::to_string(outcome.textures) + " new texture(s).";
    if (outcome.keysLeft != 0)
        result.text += " " + std::to_string(outcome.keysLeft) +
                       " sub-track(s) or event(s) stayed behind: this model has no animation of that name.";
    if (outcome.unlinked != 0)
        result.text += " " + std::to_string(outcome.unlinked) +
                       " material link(s) found nothing of that name here and draw with none.";
    result.data.set("made", HandleList(session, HandleKind::Mesh, outcome.meshes));
    result.data.set("nodes", HandleList(session, HandleKind::Node, outcome.made));
    return result;
}

} // namespace

void RegisterMeshCommands(CommandRegistry& r) {
    static constexpr std::array<CommandRun, std::size(kOps)> kRuns = Runs(std::make_index_sequence<std::size(kOps)>{});
    for (usize i = 0; i < std::size(kOps); ++i)
        r.Add(kOps[i].command, kOps[i].summary, OpSchema(kOps[i].schema), kOps[i].hints, kRuns[i]);
    const std::string soft = kSoftSchema;
    r.Add("transform_elements", "Move, turn or scale the selected vertices, edges, borders or faces, about their "
                                "centre, the origin or a point, in document axes or a node's.",
          R"({"type":"object","properties":{
            "target":{"type":"string","enum":["vertices","edges","borders","faces"]},
            "mesh":{"description":"A mesh handle or a list; every mesh when absent."},
            "where":{"type":"object","description":"Selects at the target level first, as select's where does."},
            "translate":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "rotate":{"description":"[x, y, z] degrees (XYZ), {euler_deg} or {quat}."},
            "scale":{"description":"A number or [x, y, z]."},
            "pivot":{"type":"string","enum":["centre","origin","point"],"default":"centre"},
            "pivot_point":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "space_node":{"type":"string","description":"Read translate, rotate and scale along this node's axes."},
            "soft":)" + soft + R"(},
            "additionalProperties":false})",
          {}, TransformElements);
    r.Add("transform", "Move, turn or scale nodes (target nodes, with nodes) or the selected mesh elements "
                       "(target vertices, edges, borders or faces), about a stated pivot.",
          R"({"type":"object","properties":{
            "target":{"type":"string","enum":["nodes","vertices","edges","borders","faces"]},
            "nodes":{"description":"Nodes: a node handle or a list."},
            "mesh":{"description":"Elements: a mesh handle or a list; every mesh when absent."},
            "where":{"type":"object","description":"Elements: selects at the target level first."},
            "translate":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "rotate":{"description":"[x, y, z] degrees (XYZ), {euler_deg} or {quat}."},
            "scale":{"description":"Nodes: [x, y, z]. Elements: a number or [x, y, z]."},
            "pivot":{"type":"string","enum":["centre","each","origin","point"],"default":"centre"},
            "pivot_point":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "space_node":{"type":"string","description":"Elements: read the numbers along this node's axes."},
            "soft":)" + soft + R"(},
            "additionalProperties":false})",
          {}, Transform);
    r.Add("mesh_create", "Make a mesh: a primitive (box, plane, cylinder, cone, sphere; UV'd), a lathe of a "
                         "profile, or from arrays of positions and faces (with optional uvs, normals and shells: "
                         "pieces kept apart where they touch). New meshes bind whole to a bone.",
          R"({"type":"object","properties":{
            "primitive":{"type":"string","enum":["box","plane","cylinder","cone","sphere","lathe"]},
            "profile":{"type":"array","items":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"minItems":2,"description":"Lathe: [radius, height] points in order, turned about axis; radius 0 sits on the axis (a pole), and a last point equal to the first closes a loop (a torus)."},
            "angle_deg":{"type":"number","minimum":1,"maximum":360,"default":360,"description":"Lathe: the sweep; under 360 leaves it open."},
            "caps":{"type":"boolean","default":true,"description":"Lathe: close a full turn's ends that stop off the axis."},
            "axis":{"type":"string","enum":["x","y","z"],"default":"z","description":"Lathe: the axis it turns about."},
            "size":{"description":"Above 0. Box and plane: half-extents [x, y, z] or one number. Cylinder, cone, sphere: [radius, radius, height], or one number for the radius (as tall as it is wide)."},
            "sides":{"type":"integer","minimum":3,"maximum":256,"default":12},
            "segments":{"type":"integer","minimum":1,"maximum":256,"default":1},
            "at":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
            "into":{"type":"string","description":"Primitive only: add it to this mesh as a shell."},
            "positions":{"type":"array","items":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3}},
            "faces":{"type":"array","items":{"type":"array","items":{"type":"integer","minimum":0},"minItems":3},"description":"Corner lists into positions, counter-clockwise seen from outside."},
            "uvs":{"type":"array","items":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"description":"One per position, or one per face corner in face order."},
            "normals":{"type":"array","items":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"description":"One per face corner; absent shades by crease_angle_deg."},
            "shells":{"type":"array","items":{"type":"integer","minimum":0},"description":"One per face: its shell, a number of your choosing. Coincident corners weld only within a shell, so pieces that touch (a post on a tile, two boxes face to face) stay closed surfaces of their own at their exact sizes. Absent welds every coincident corner."},
            "crease_angle_deg":{"type":"number","minimum":0,"maximum":180,"default":60},
            "name":{"type":"string"},
            "material":{"type":"string","description":"A material handle."},
            "bone":{"type":"string","description":"Bind the mesh whole to this bone; the first bone when absent."}},
            "additionalProperties":false})",
          {}, MeshCreate);
    r.Add("mesh_edit", "Set meshes' fields as the Mesh level's form does: name, colour, alpha (0 hides), hidden, "
                       "unselectable, drop shadow and selection group, on every section. One undo step.",
          R"({"type":"object","properties":{
            "mesh":{"description":"A mesh handle or a list."},
            "name":{"type":"string"},
            "colour":{"type":"array","items":{"type":"number","minimum":0,"maximum":1},"minItems":3,"maxItems":3,"description":"The static colour, red first."},
            "alpha":{"type":"number","minimum":0,"maximum":1,"description":"The opacity; 0 hides the mesh, as the file does."},
            "hidden":{"type":"boolean"},
            "unselectable":{"type":"boolean","description":"The game's click skips it."},
            "drop_shadow":{"type":"boolean"},
            "selection_group":{"type":"integer","minimum":0,"maximum":65535}},
            "required":["mesh"],"additionalProperties":false})",
          {.idempotent = true}, MeshEdit);
    r.Add("mesh_clip", "Copy meshes to the clipboard, or the faces where picks in them, with the bones they are "
                       "skinned to (and every node above), their animation and the materials and textures they "
                       "use, for mesh_paste in this document or another one.",
          R"({"type":"object","properties":{
            "mesh":{"description":"A mesh handle or a list; every mesh when absent."},
            "where":{"type":"object","description":"Copies only the faces it picks, as select's where does."}},
            "additionalProperties":false})",
          {true, false, true, false}, MeshClip);
    r.Add("mesh_paste", "Paste the clipboard's meshes into this document's model, as Paste in Mesh does; each is a "
                        "new mesh. Back in their own model they keep their bones. From another one, bones: new_bone "
                        "gives each a bone of its own at its middle, copy copies the bones they are skinned to "
                        "(keys and all, those above too), assign puts them on this model's (by name, else the "
                        "nearest; assign [{from, to}] overrides). materials: copy brings the materials and textures "
                        "they use, link names this model's of the same name. One undo step.",
          R"({"type":"object","properties":{
            "materials":{"type":"string","enum":["copy","link"],"default":"copy"},
            "bones":{"type":"string","enum":["new_bone","copy","assign"],"description":"Default: assign when every bone has one of its name here or the rigs differ, else copy."},
            "assign":{"type":"array","items":{"type":"object","properties":{"from":{"type":"string","description":"A bone the clipboard's meshes are skinned to, by name."},"to":{"type":"string","description":"A bone of this model."}},"required":["from","to"]}}},
            "additionalProperties":false})",
          {}, MeshPaste);
}

} // namespace whiteout::flakes::edit::commands
