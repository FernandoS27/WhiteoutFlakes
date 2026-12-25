// The checks an agent runs after each stage (MCP_SERVER_PLAN.md M2.5, R§6.4):
// `mesh_info`, and the mesh and UV halves of `validate`. Read-only: the
// document's own validator, the welded surface's counts, and the UV
// workspace's Check rows, as the panels show them.

#include "edit/commands/command_args.h"
#include "edit/commands/element_offer.h"
#include "edit/mesh_stats.h"
#include "edit/normal_edits.h"
#include "edit/uv_edits.h"

#include <whiteout/models/wem/validate.h>

namespace whiteout::flakes::edit::commands {

namespace {

constexpr usize kIssueRows = 50;

/// A validator's `where`, as a handle when it names one.
std::string WhereOf(const EditSession& session, const wem::ElementRef& where) {
    const auto handle = [&](HandleKind kind) {
        return std::string(session.Handles().HandleOf(kind, where.index));
    };
    switch (where.kind) {
    case wem::ElementKind::Mesh:
        return "mesh " + handle(HandleKind::Mesh);
    case wem::ElementKind::Node:
        return "node " + handle(HandleKind::Node);
    case wem::ElementKind::Material:
    case wem::ElementKind::Slot:
        return "material " + handle(HandleKind::Material);
    case wem::ElementKind::Texture:
        return "texture " + handle(HandleKind::Texture);
    case wem::ElementKind::Clip:
        return "clip " + handle(HandleKind::Clip);
    default:
        return wem::Describe(where);
    }
}

json::Value Stats(const EditSession& session, u32 mesh, const MeshStats& stats) {
    json::Value out = json::Value::object();
    out.set("mesh", Str(session.Handles().HandleOf(HandleKind::Mesh, mesh)));
    out.set("vertices", Num(stats.vertices));
    out.set("faces", Num(stats.faces));
    out.set("triangles", Num(stats.triangles));
    out.set("quads", Num(stats.quads));
    out.set("ngons", Num(stats.ngons));
    out.set("parts", Num(stats.parts));
    out.set("open_edges", Num(stats.openEdges));
    out.set("non_manifold_edges", Num(stats.nonManifoldEdges));
    out.set("uv_sets", Num(stats.uvSets));
    return out;
}

CommandResult ValidateMesh(CommandContext& context, const json::Value& json) {
    const EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    if (!args.Ok())
        return args.Failed();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    CommandResult result;
    json::Value issues = json::Value::array();
    u32 errors = 0;
    u32 warnings = 0;
    const auto add = [&](const char* severity, std::string code, std::string message, std::string where) {
        (std::string(severity) == "error" ? errors : warnings) += 1;
        if (issues.size() >= kIssueRows)
            return;
        json::Value row = json::Value::object();
        row.set("severity", Str(severity));
        row.set("code", Str(code));
        row.set("message", Str(message));
        if (!where.empty())
            row.set("where", Str(where));
        issues.push(std::move(row));
    };
    // The document's own rules, to the profile's limits.
    const wem::Diagnostics found = wem::Validate(session.Document(), wem::ValidateLevel::Profile);
    u32 infos = 0;
    for (const wem::Diagnostic& d : found.all()) {
        if (d.severity == wem::Severity::Info) {
            ++infos;
            continue;
        }
        add(d.severity == wem::Severity::Error ? "error" : "warning", wem::ToString(d.code), d.message,
            WhereOf(session, d.where));
    }
    // The surface, as the weld sees it.
    json::Value rows = json::Value::array();
    for (const u32 m : meshes) {
        const MeshStats stats = CountMeshes(model, std::span<const u32>(&m, 1), true);
        const std::string name = session.Handles().HandleOf(HandleKind::Mesh, m);
        if (stats.nonManifoldEdges)
            add("error", "NonManifoldEdges",
                std::to_string(stats.nonManifoldEdges) + " edges hold three faces or more; the formats cannot "
                "carry that. Delete the extra faces, or detach them to their own mesh; pieces that only touch "
                "are kept apart by mesh_create's shells. meshes[].non_manifold_at says where (ends and face ids).",
                "mesh " + name);
        if (stats.openEdges)
            add("warning", "OpenEdges",
                std::to_string(stats.openEdges) + " edges have one face: the surface has holes. If it should be "
                "closed, select {target:\"borders\"} and mesh_op cap. meshes[].open_at says where.", "mesh " + name);
        if (stats.unweighted && !model.meshes[m].skin.empty())
            add("warning", "UnweightedVertices",
                std::to_string(stats.unweighted) + " vertices weigh to no bone; they will not follow the rig.",
                "mesh " + name);
        if (stats.faces == 0)
            add("error", "EmptyMesh", "The mesh has no faces.", "mesh " + name);
        json::Value row = Stats(session, m, stats);
        // Where each bad edge is, so a fix can go straight to it.
        const auto edges = [&](const std::vector<SurfaceEdge>& found) {
            json::Value list = json::Value::array();
            for (const SurfaceEdge& edge : found) {
                json::Value one = json::Value::object();
                one.set("from", Vec(edge.from));
                one.set("to", Vec(edge.to));
                json::Value faces = json::Value::array();
                for (const u32 f : edge.faces)
                    faces.push(Num(f));
                one.set("faces", std::move(faces));
                list.push(std::move(one));
            }
            return list;
        };
        if (!stats.nonManifoldAt.empty())
            row.set("non_manifold_at", edges(stats.nonManifoldAt));
        if (!stats.openAt.empty())
            row.set("open_at", edges(stats.openAt));
        if (!stats.nonManifoldAt.empty() || !stats.openAt.empty())
            row.set("topology_rev", Num(session.TopologyNumbering(m)));
        rows.push(std::move(row));
    }
    result.data.set("ok", json::Value::boolean(errors == 0));
    result.data.set("errors", Num(errors));
    result.data.set("warnings", Num(warnings));
    result.data.set("infos", Num(infos));
    result.data.set("issues", std::move(issues));
    result.data.set("meshes", std::move(rows));
    result.text = "mesh: " + std::to_string(errors) + " error(s), " + std::to_string(warnings) + " warning(s)" +
                  (errors + warnings > kIssueRows ? " (the first " + std::to_string(kIssueRows) + " listed)" : "") +
                  ".";
    return result;
}

CommandResult ValidateUv(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    const u32 set = static_cast<u32>(args.Number("set", static_cast<f32>(session.UvView().set)));
    if (!args.Ok())
        return args.Failed();
    ToolOptionsScope options(session);
    session.UvView().set = set;
    Offer offer(context, meshes);
    const UvProblems& problems = CachedProblems(offer.Scope());
    static constexpr const char* kRows[] = {"overlapping", "flipped", "stretched", "outside",
                                            "no_map",      "rings",   "density",   "flat_colour"};
    static constexpr const char* kAdvice[] = {
        "islands lie over each other: uv_unwrap again, or pack",
        "islands are mirrored: relax them",
        "islands are stretched past the threshold: relax them, or cut more seams",
        "islands leave the 0-1 square: pack",
        "faces have no UVs: uv_unwrap",
        "islands are rings: cut them open",
        "islands' texel density differs: match density",
        "islands sample one colour",
    };
    CommandResult result;
    json::Value rows = json::Value::object();
    std::string text;
    for (u32 r = 0; r < static_cast<u32>(UvCheckRow::Count); ++r) {
        const std::vector<UvProblemRef>& refs = problems.Row(static_cast<UvCheckRow>(r));
        json::Value row = json::Value::object();
        row.set("count", Num(static_cast<f64>(refs.size())));
        json::Value examples = json::Value::array();
        for (usize i = 0; i < refs.size() && i < 8; ++i) {
            json::Value one = json::Value::object();
            one.set("mesh", Str(session.Handles().HandleOf(HandleKind::Mesh, refs[i].mesh)));
            one.set("island", Num(refs[i].island));
            one.set("face", Num(refs[i].face));
            examples.push(std::move(one));
        }
        row.set("examples", std::move(examples));
        rows.set(kRows[r], std::move(row));
        if (!refs.empty() && r <= static_cast<u32>(UvCheckRow::NoMap))
            text += " " + std::to_string(refs.size()) + " " + kAdvice[r] + ".";
    }
    result.data.set("ok", json::Value::boolean(problems.Problems() == 0));
    result.data.set("problems", Num(problems.Problems()));
    result.data.set("set", Num(set));
    result.data.set("rows", std::move(rows));
    result.text = "uv (set " + std::to_string(set) + "): " + std::to_string(problems.Problems()) + " problem(s)." +
                  text;
    return result;
}

CommandResult ValidateNormals(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    if (!args.Ok())
        return args.Failed();
    ToolOptionsScope options(session);
    Offer offer(context, meshes);
    static constexpr const char* kRows[] = {"broken",          "seams",             "inside_out",
                                            "tangents_missing", "tangents_broken",   "tangents_mirrored",
                                            "faint_hard_edges", "facing_backwards",  "custom"};
    static constexpr const char* kAdvice[] = {
        "normals have no length or are not unit length: normals_reset them",
        "soft edges whose two sides disagree: normals_reset them",
        "faces of a closed part wound inward: mesh_flip them",
        "meshes are drawn with a normal map and have no tangents: tangents_rebuild builds them",
        "tangents have no length or lie along their normal: tangents_rebuild",
        "tangents are on the wrong side for their UVs: tangents_rebuild",
        "", "", "",
    };
    const std::vector<NormalsProblem>& problems = NormalsProblems(offer.Scope());
    CommandResult result;
    json::Value rows = json::Value::object();
    u32 total = 0;
    std::string text;
    for (const NormalsProblem& problem : problems) {
        const u32 r = static_cast<u32>(problem.row);
        json::Value row = json::Value::object();
        row.set("count", Num(problem.count));
        row.set("note", json::Value::boolean(problem.note));
        json::Value where = json::Value::array();
        for (u32 m = 0; m < problem.found.size(); ++m) {
            if (problem.found[m].empty())
                continue;
            json::Value one = json::Value::object();
            one.set("mesh", Str(session.Handles().HandleOf(HandleKind::Mesh, m)));
            one.set(problem.level == MeshLevel::Edge ? "edges" : "faces", Num(static_cast<f64>(problem.found[m].size())));
            where.push(std::move(one));
        }
        row.set("where", std::move(where));
        rows.set(kRows[r], std::move(row));
        if (!problem.note && problem.count != 0) {
            total += problem.count;
            text += " " + std::to_string(problem.count) + " " + kAdvice[r] + ".";
        }
    }
    const NormalsStatus& status = StatusOf(offer.Scope());
    result.data.set("ok", json::Value::boolean(total == 0));
    result.data.set("problems", Num(total));
    result.data.set("rows", std::move(rows));
    result.data.set("hard_edges", Num(status.hardEdges));
    result.data.set("groups", Num(status.groups));
    result.data.set("custom_normals", Num(status.custom));
    result.data.set("file_vertices", Num(WrittenVertices(session.Document(), session.ModelIndex(),
                                                    NormalsMeshes(offer.Scope()), session.DrawnProfile())));
    result.text = "normals: " + std::to_string(total) + " problem(s)." + text;
    return result;
}

CommandResult MeshInfo(CommandContext& context, const json::Value& json) {
    const EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> meshes = MeshesArg(args, session);
    if (!args.Ok())
        return args.Failed();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    CommandResult result;
    json::Value rows = json::Value::array();
    std::string text;
    for (const u32 m : meshes) {
        const wem::Mesh& mesh = model.meshes[m];
        const MeshStats stats = CountMeshes(model, std::span<const u32>(&m, 1), true);
        json::Value row = Stats(session, m, stats);
        row.set("topology_rev", Num(session.TopologyNumbering(m)));
        row.set("modelled", json::Value::boolean(wem::geom::IsModelled(mesh)));
        const wem::Extent box = MeshBox(mesh);
        json::Value bounds = json::Value::object();
        bounds.set("min", Vec(box.minimum));
        bounds.set("max", Vec(box.maximum));
        row.set("bounds", std::move(bounds));
        json::Value sections = json::Value::array();
        for (const wem::MeshSection& section : mesh.sections) {
            json::Value one = json::Value::object();
            one.set("material", section.materialSlot < model.materialSlots.size()
                                    ? Str(session.Handles().HandleOf(HandleKind::Material, section.materialSlot))
                                    : json::Value::null());
            if (section.rigidNode)
                one.set("rigid_node", Str(session.Handles().HandleOf(HandleKind::Node, *section.rigidNode)));
            sections.push(std::move(one));
        }
        row.set("sections", std::move(sections));
        json::Value skin = json::Value::object();
        skin.set("bones", HandleList(session, HandleKind::Node, stats.bones));
        skin.set("max_influences", Num(stats.maxInfluences));
        skin.set("unweighted", Num(mesh.skin.empty() ? 0 : stats.unweighted));
        row.set("skin", std::move(skin));
        row.set("tangents", json::Value::boolean(stats.tangents));
        // What an .mdx of the profile being edited holds once split at seams.
        const wem::ProfileId profile =
            session.Profile() == wem::ProfileId::Generic ? session.DrawnProfile() : session.Profile();
        row.set("written_vertices", Num(WrittenVertices(session.Document(), session.ModelIndex(),
                                                        std::span<const u32>(&m, 1), profile)));
        text += " " + std::string(session.Handles().HandleOf(HandleKind::Mesh, m)) + ": " +
                std::to_string(stats.vertices) + " vertices, " + std::to_string(stats.faces) + " faces, " +
                std::to_string(stats.parts) + " part(s), " +
                (stats.openEdges ? std::to_string(stats.openEdges) + " open edges" : std::string("closed")) + ".";
        rows.push(std::move(row));
    }
    result.data.set("meshes", std::move(rows));
    result.text = std::to_string(meshes.size()) + " mesh(es)." + text;
    return result;
}

} // namespace

void RegisterCheckCommands(CommandRegistry& r) {
    constexpr CommandHints kReads{true, false, true, false};
    r.Add("mesh_info", "Counts, bounds, parts, open and non-manifold edges, sections, UV sets and skin of meshes.",
          R"({"type":"object","properties":{
            "mesh":{"description":"A mesh handle or a list; every mesh when absent."}},
            "additionalProperties":false})",
          kReads, MeshInfo);
    r.Add("validate_mesh", "The document's validator to its profile's limits, and each mesh's surface: holes, "
                           "non-manifold edges, unweighted vertices.",
          R"({"type":"object","properties":{
            "mesh":{"description":"A mesh handle or a list; every mesh when absent."}},
            "additionalProperties":false})",
          kReads, ValidateMesh);
    r.Add("validate_uv", "The UV workspace's Check rows: overlapping, flipped, stretched, outside, no map, rings, "
                         "density.",
          R"({"type":"object","properties":{
            "mesh":{"description":"A mesh handle or a list; every mesh when absent."},
            "set":{"type":"integer","minimum":0,"maximum":7}},
            "additionalProperties":false})",
          kReads, ValidateUv);
    r.Add("validate_normals", "The Normals workspace's Check rows: broken normals, seams, inside-out parts, missing, "
                              "broken and mis-mirrored tangents; and as notes, faint hard edges, backward normals "
                              "and the custom count.",
          R"({"type":"object","properties":{
            "mesh":{"description":"A mesh handle or a list; every mesh when absent."}},
            "additionalProperties":false})",
          kReads, ValidateNormals);
}

} // namespace whiteout::flakes::edit::commands
