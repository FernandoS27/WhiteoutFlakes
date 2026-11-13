#include "edit/commands/element_offer.h"

#include "edit/element_refresh.h"
#include "localization.h"

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes::edit::commands {

std::optional<MeshLevel> LevelNamed(std::string_view name) {
    if (name == "vertices")
        return MeshLevel::Vertex;
    if (name == "edges")
        return MeshLevel::Edge;
    if (name == "borders")
        return MeshLevel::Border;
    if (name == "faces")
        return MeshLevel::Polygon;
    if (name == "meshes")
        return MeshLevel::Mesh;
    return std::nullopt;
}

const char* LevelName(MeshLevel level) {
    switch (level) {
    case MeshLevel::Vertex:
        return "vertices";
    case MeshLevel::Edge:
        return "edges";
    case MeshLevel::Border:
        return "borders";
    case MeshLevel::Polygon:
        return "faces";
    case MeshLevel::Mesh:
        break;
    }
    return "meshes";
}

std::string RefusalText(const ToolRefusal& refusal) {
    const char* key = RefusalKey(refusal);
    return key ? i18n::English(key) : "The tool refused.";
}

std::string RunText(const ToolRefusal& ran) {
    if (ran.kept > 0 && ran.keptKey) {
        char line[384];
        std::snprintf(line, sizeof(line), i18n::English("edit.mesh.kept"), static_cast<int>(ran.kept),
                      i18n::English(ran.keptKey));
        return line;
    }
    return ran.unchanged ? i18n::English("edit.mesh.unchanged") : "";
}

std::vector<u32> MeshesArg(Args& args, const EditSession& session, std::string_view key) {
    if (args.Has(key))
        return args.Handles(HandleKind::Mesh, key);
    std::vector<u32> meshes;
    const wem::Document& document = session.Document();
    if (session.ModelIndex() >= document.models.size())
        return meshes;
    const wem::Model& model = document.models[session.ModelIndex()];
    for (u32 m = 0; m < model.meshes.size(); ++m)
        if (model.meshes[m].faceCount() > 0)
            meshes.push_back(m);
    return meshes;
}

Offer::Offer(CommandContext& context, std::vector<u32> meshes)
    : session_(context.session), views_(context.views ? *context.views : SessionElementViews(context.session)),
      meshes_(std::move(meshes)) {
    Refresh();
}

void Offer::Refresh() {
    const u32 count = static_cast<u32>(session_.Document().models[session_.ModelIndex()].meshes.size());
    offered_.assign(count, 0);
    for (const u32 m : meshes_)
        if (m < count)
            offered_[m] = 1;
    RefreshOptions options;
    options.prepareNow = true;
    RefreshElementViews(session_, views_, offered_, options);
}

ToolOptionsScope::ToolOptionsScope(EditSession& session)
    : session_(session), tools_(session.ElementToolState()), uv_(session.UvView()) {
    session.ElementToolState() = ElementTools{};
    UvViewOptions defaults;
    // The set the user is looking at stays the one a call works in, unless it
    // names another.
    defaults.set = uv_.set;
    session.UvView() = defaults;
}

ToolOptionsScope::~ToolOptionsScope() {
    session_.ElementToolState() = tools_;
    session_.UvView() = uv_;
}

u32 NearestEdgeOf(const PreparedMesh& view, const Vector3f& at, bool bordersOnly, f32* distance) {
    const ElementCast& cast = view.cast;
    u32 best = wem::kInvalidIndex;
    f32 closest = 0.0f;
    for (u32 e = 0; e * 2 + 1 < cast.edgeVertex.size(); ++e) {
        if (bordersOnly && (e >= cast.edgeBorder.size() || !cast.edgeBorder[e]))
            continue;
        const Vector3f& p = cast.positions[cast.edgeVertex[e * 2]];
        const Vector3f d = cast.positions[cast.edgeVertex[e * 2 + 1]] - p;
        const f32 len = d.length_squared();
        const f32 along = len > 0.0f ? std::clamp((at - p).dot(d) / len, 0.0f, 1.0f) : 0.0f;
        const f32 span = (p + d * along - at).length();
        if (best == wem::kInvalidIndex || span < closest) {
            best = e;
            closest = span;
        }
    }
    if (distance)
        *distance = closest;
    return best;
}

json::Value MeshSummary(const EditSession& session, u32 mesh, MeshLevel level) {
    json::Value out = json::Value::object();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (mesh >= model.meshes.size())
        return out;
    const wem::Mesh& m = model.meshes[mesh];
    out.set("mesh", Str(session.Handles().HandleOf(HandleKind::Mesh, mesh)));
    out.set("vertices", Num(m.vertexCount()));
    out.set("faces", Num(m.faceCount()));
    out.set("topology_rev", Num(session.TopologyNumbering(mesh)));
    if (level != MeshLevel::Mesh) {
        const ElementSelection* picks = session.ElementPicks().Find(mesh);
        out.set("selected", Num(picks ? static_cast<f64>(picks->At(level).Count()) : 0.0));
    }
    return out;
}

} // namespace whiteout::flakes::edit::commands
