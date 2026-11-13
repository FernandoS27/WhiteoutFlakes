// `select` and `selection_get` (MCP_SERVER_PLAN.md M1.4, M2.2). A selection
// the agent sets is one journal entry, made through `SetSelectionAsStep` (F4),
// so one Undo puts the user's selection back.

#include "edit/commands/command_args.h"
#include "edit/commands/element_offer.h"
#include "edit/commands/selection_query.h"
#include "edit/skin_state.h"
#include "edit/timeline_state.h"

#include <algorithm>

namespace whiteout::flakes::edit::commands {

namespace {

enum class Mode : u8 { Set, Add, Remove };

void Apply(IndexSelection& selection, const std::vector<u32>& picks, Mode mode) {
    switch (mode) {
    case Mode::Set:
        selection.SetAll(picks);
        break;
    case Mode::Add:
        selection.AddAll(picks);
        break;
    case Mode::Remove:
        for (const u32 i : picks)
            selection.Remove(i);
        break;
    }
}

json::Value Bounds(const std::vector<Vector3f>& points) {
    if (points.empty())
        return {};
    Vector3f lo = points.front();
    Vector3f hi = points.front();
    for (const Vector3f& p : points) {
        lo = Vector3f{(std::min)(lo.x, p.x), (std::min)(lo.y, p.y), (std::min)(lo.z, p.z)};
        hi = Vector3f{(std::max)(hi.x, p.x), (std::max)(hi.y, p.y), (std::max)(hi.z, p.z)};
    }
    json::Value out = json::Value::object();
    out.set("min", Vec(lo));
    out.set("max", Vec(hi));
    return out;
}

/// The revision @p mesh's ids were read at, when the call says: a number for
/// a one-mesh call, or `{handle: rev}`.
std::optional<u32> RevisionOf(const json::Value* given, const EditSession& session, u32 mesh) {
    if (!given || given->isNull())
        return std::nullopt;
    if (given->isNumber())
        return given->asU32();
    if (const json::Value* one = given->find(session.Handles().HandleOf(HandleKind::Mesh, mesh)))
        return one->asU32();
    return std::nullopt;
}

CommandResult SelectElements(CommandContext& context, Args& args, MeshLevel level, Mode mode,
                             const json::Value& where) {
    EditSession& session = context.session;
    const std::vector<u32> meshes = MeshesArg(args, session);
    if (!args.Ok())
        return args.Failed();
    if (meshes.empty())
        return CommandResult::Fail("no mesh has faces to select in; make one with mesh_create first.");
    // Ids are only as good as the numbering they were read in (R§5.4).
    if (NamesElementIds(where))
        for (const u32 m : meshes)
            if (const std::optional<u32> rev = RevisionOf(args.Raw("topology_rev"), session, m);
                rev && *rev != session.TopologyNumbering(m))
                return CommandResult::Fail("topology_rev " + std::to_string(*rev) + " is stale: mesh '" +
                                           std::string(session.Handles().HandleOf(HandleKind::Mesh, m)) +
                                           "' is at " + std::to_string(session.TopologyNumbering(m)) +
                                           ". Its element ids moved; select again by a query (normal, position, "
                                           "nearest, loop) rather than by ids.");
    Offer offer(context, meshes);
    std::vector<std::pair<u32, std::vector<u32>>> found;
    std::string error;
    for (const u32 m : meshes) {
        const PreparedMesh* view = offer.View(m);
        if (!view)
            return CommandResult::Fail("mesh '" + std::string(session.Handles().HandleOf(HandleKind::Mesh, m)) +
                                       "' has no faces to select in; mesh_info shows what it holds.");
        found.emplace_back(m, QueryElements(session, *view, m, level, where, error));
        if (!error.empty())
            return CommandResult::Fail(error);
    }
    session.SetSelectionAsStep([&] {
        ElementSelections& picks = session.ElementPicksToChange();
        if (mode == Mode::Set)
            picks.ClearAt(level);
        for (const auto& [m, ids] : found)
            Apply(picks.Of(m).At(level), ids, mode == Mode::Set ? Mode::Add : mode);
        for (const auto& [m, ids] : found)
            if (!ids.empty() && mode != Mode::Remove) {
                picks.primaryMesh = m;
                picks.primaryElement = ids.front();
            }
    });
    // The level the selection is at is the one the user's Mesh workspace
    // shows, so what the agent chose is what they see.
    session.SetLevel(level);
    CommandResult result;
    json::Value rows = json::Value::array();
    usize matched = 0;
    usize selected = 0;
    for (const auto& [m, ids] : found) {
        json::Value row = MeshSummary(session, m, level);
        row.set("matched", Num(static_cast<f64>(ids.size())));
        const ElementSelection* now = session.ElementPicks().Find(m);
        // Ids to hand back to a later call, while they are few enough to read.
        if (now && now->At(level).Count() <= 256) {
            json::Value list = json::Value::array();
            for (const u32 id : now->At(level).Items())
                list.push(Num(id));
            row.set("ids", std::move(list));
        }
        matched += ids.size();
        selected += now ? now->At(level).Count() : 0;
        rows.push(std::move(row));
    }
    const SelectionFrame frame = FrameOfSelection(offer.Scope(), level, false);
    result.data.set("level", Str(LevelName(level)));
    result.data.set("meshes", std::move(rows));
    if (frame.any) {
        result.data.set("centre", Vec(frame.origin));
        result.data.set("radius", Num(frame.radius));
    }
    result.text = std::to_string(matched) + " " + LevelName(level) + " matched; " + std::to_string(selected) +
                  " selected now" + (level == MeshLevel::Vertex ? " (a point counts each of its seam twins)" : "") +
                  ".";
    return result;
}

CommandResult Select(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::string target = args.String("target", "nodes");
    const Mode mode = args.Enum("mode", {{"set", Mode::Set}, {"add", Mode::Add}, {"remove", Mode::Remove}}, Mode::Set);
    if (!args.Ok())
        return args.Failed();
    const json::Value* where = args.Raw("where");
    const json::Value none;
    if (const std::optional<MeshLevel> level = LevelNamed(target); level && *level != MeshLevel::Mesh)
        return SelectElements(context, args, *level, mode, where ? *where : none);
    std::string error;
    std::vector<u32> picks;
    if (target == "nodes")
        picks = QueryNodes(session, where ? *where : none, error);
    else if (target == "meshes")
        picks = QueryMeshes(session, where ? *where : none, error);
    else
        return CommandResult::Fail("target '" + target + "': nodes, meshes, vertices, edges, borders or faces.");
    if (!error.empty())
        return CommandResult::Fail(error);
    const bool nodes = target == "nodes";
    session.SetSelectionAsStep([&] { Apply(nodes ? session.Selection() : session.MeshPicks(), picks, mode); });
    const IndexSelection& now = nodes ? session.Selection() : session.MeshPicks();
    CommandResult result;
    const HandleKind kind = nodes ? HandleKind::Node : HandleKind::Mesh;
    result.data.set("matched", HandleList(session, kind, picks));
    result.data.set("selected", HandleList(session, kind, now.Items()));
    result.text = std::to_string(picks.size()) + " " + target + " matched; " + std::to_string(now.Count()) +
                  " selected now.";
    return result;
}

CommandResult SelectionGet(CommandContext& context, const json::Value&) {
    const EditSession& session = context.session;
    CommandResult result;
    const wem::NodeTree* tree = session.Nodes();
    json::Value nodes = json::Value::object();
    nodes.set("handles", HandleList(session, HandleKind::Node, session.Selection().Items()));
    if (session.Selection().Primary() != wem::kInvalidNode)
        nodes.set("primary", Str(session.Handles().HandleOf(HandleKind::Node, session.Selection().Primary())));
    std::vector<Vector3f> points;
    if (tree)
        for (const u32 n : session.Selection().Items())
            if (n < tree->size())
                points.push_back(tree->worldBind(n).translation);
    nodes.set("bounds", Bounds(points));
    result.data.set("nodes", std::move(nodes));
    result.data.set("meshes", HandleList(session, HandleKind::Mesh, session.MeshPicks().Items()));
    json::Value elements = json::Value::object();
    const auto [count, meshes] = session.ElementPicks().CountAt(session.Level());
    elements.set("count", Num(static_cast<f64>(count)));
    elements.set("meshes", Num(meshes));
    result.data.set("elements", std::move(elements));
    result.data.set("skin_vertices", Num(static_cast<f64>(session.SkinPicks().VertexCount())));
    result.data.set("keys", Num(static_cast<f64>(session.Timeline().keys.size())));
    result.text = "The user's selection: " + std::to_string(session.Selection().Count()) + " node(s), " +
                  std::to_string(session.MeshPicks().Count()) + " mesh(es), " + std::to_string(count) +
                  " element(s).";
    return result;
}

} // namespace

void RegisterSelectionCommands(CommandRegistry& r) {
    r.Add("select", "Set, add to or remove from the selection by a where clause: nodes and meshes by name, kind, "
                    "rig role/side/limb or material; vertices, edges, borders and faces by normal, position, box, "
                    "sphere, nearest, loop/ring, grow/shrink/connected, material, bone weight, side or ids. One Undo "
                    "restores the selection before it.",
          R"({"type":"object","properties":{
            "target":{"type":"string","enum":["nodes","meshes","vertices","edges","borders","faces"],"default":"nodes"},
            "mode":{"type":"string","enum":["set","add","remove"],"default":"set"},
            "mesh":{"description":"Elements only: a mesh handle or a list; every mesh when absent."},
            "where":{"type":"object","description":"Predicates, all of which must hold; all/any/not combine clauses. Nodes and meshes: name (glob), handles, kind, role, side, limb, material. Elements: normal {dir, within_deg}, position {axis, above|below}, in_box {min, max}, in_sphere {center, radius}, nearest {point, count}, loop|ring {near}, grow|shrink {by, of}, connected {clause}, ids, material, section, bone_weight {bone, min}, side, border, selected."},
            "topology_rev":{"description":"With ids: the topology_rev they were read at (a number, or {mesh: rev}); a stale one is refused."}},
            "additionalProperties":false})",
          {}, Select);
    r.Add("selection_get", "Read the user's selection: nodes (with their world bounds), meshes, element and skin "
                           "counts, keys.",
          R"({"type":"object","properties":{},"additionalProperties":false})", {true, false, true, false},
          SelectionGet);
}

} // namespace whiteout::flakes::edit::commands
