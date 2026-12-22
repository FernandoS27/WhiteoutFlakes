// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// ============================================================================
// The Mesh workspace audit, edit layer (EDIT_MODE_MESH_AUDIT_PLAN.md §2.1):
// the element tools through `element_edits.h`, the session's journal and the
// MCP registry. Each test is named for its suspect and asserts the CORRECT
// behaviour (3ds Max, the plan's contract, §6's recommendations); one that
// fails as predicted is `[!shouldfail]` until its fix lands.
//
// The bench refreshes its views through the real `RefreshElementViews`, on
// the session's own cache, as the overlay and MCP do: a test that rebuilt
// them itself would hide what the refresh does to a selection.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/edit_session.h"
#include "edit/construction_preview.h"
#include "edit/element_edits.h"
#include "edit/element_refresh.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/live_symmetry.h"
#include "edit/model_create.h"
#include "localization.h"
#include "mcp/command_batch.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/geometry/kernel.h>
#include <whiteout/models/wem/geometry/prepare.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include "edit/mesh_pose.h"
#include "edit/tool_fields.h"
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/merge.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using edit::MeshLevel;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

constexpr f32 kDeg = 3.14159265358979f / 180.0f;

// ---- Shapes -----------------------------------------------------------------

struct Shape {
    std::vector<Vector3f> p;
    std::vector<std::vector<u32>> f;
};

/// A @p w x @p h grid of unit quads at @p at, in z = 0, wound to face +z;
/// the cells in @p skip left out (a hole).
Shape Grid(u32 w, u32 h, Vector3f at = {0, 0, 0}, std::vector<std::pair<u32, u32>> skip = {}) {
    Shape s;
    for (u32 y = 0; y <= h; ++y)
        for (u32 x = 0; x <= w; ++x)
            s.p.push_back(Vector3f{at.x + static_cast<f32>(x), at.y + static_cast<f32>(y), at.z});
    const auto id = [&](u32 x, u32 y) { return y * (w + 1) + x; };
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x)
            if (std::find(skip.begin(), skip.end(), std::pair<u32, u32>{x, y}) == skip.end())
                s.f.push_back({id(x, y), id(x + 1, y), id(x + 1, y + 1), id(x, y + 1)});
    return s;
}

/// The unit cube at @p at, six outward quads.
Shape Box(Vector3f at = {0, 0, 0}) {
    Shape s;
    for (const Vector3f c : {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}, Vector3f{0, 1, 0},
                             Vector3f{0, 0, 1}, Vector3f{1, 0, 1}, Vector3f{1, 1, 1}, Vector3f{0, 1, 1}})
        s.p.push_back(c + at);
    s.f = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
    return s;
}

/// A document of one model holding @p shapes, each made as `mesh_create`
/// makes a mesh from arrays (modelled, canonical, bound to the root bone), with
/// UVs = position / 4.
wem::Document MakeDoc(std::initializer_list<Shape> shapes, f32 crease = 60.0f) {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    spec.name = "audit";
    edit::EditSession maker(edit::NewModelDocument(spec), spec.profile);
    edit::ElementViews views;
    std::vector<u8> offered;
    u32 n = 0;
    for (const Shape& s : shapes) {
        edit::MeshArrays arrays;
        arrays.positions = s.p;
        arrays.faces = s.f;
        for (const Vector3f& p : s.p)
            arrays.uvs.push_back(Vector2f{p.x * 0.25f, p.y * 0.25f});
        arrays.name = "m" + std::to_string(n++);
        const edit::CreateMeshOutcome made = edit::RunCreateMesh({maker, views, offered}, arrays, crease * kDeg);
        INFO(made.error);
        REQUIRE(made.error.empty());
        REQUIRE_FALSE(made.refusal.Refused());
    }
    return maker.Document();
}

// ---- The bench --------------------------------------------------------------

struct Bench {
    edit::EditSession session;
    std::vector<u8> offered;

    explicit Bench(wem::Document doc) : session(std::move(doc), wem::ProfileId::Wc3Classic) {
        Refresh();
    }
    edit::ElementViews& Views() {
        return edit::SessionElementViews(session);
    }
    edit::ElementScope Scope() {
        return {session, Views(), offered};
    }
    wem::Model& Model() {
        return session.Document().models[session.ModelIndex()];
    }
    wem::Mesh& Mesh(u32 m) {
        return Model().meshes[m];
    }
    u32 Count() {
        return static_cast<u32>(Model().meshes.size());
    }
    /// The real refresh, every mesh offered, as a command prepares them.
    void Refresh() {
        offered.assign(Count(), 1);
        edit::RefreshOptions options;
        options.prepareNow = true;
        edit::RefreshElementViews(session, Views(), offered, options);
    }
    const edit::PreparedMesh& View(u32 m) {
        const edit::PreparedMesh* view = Views().Of(m);
        REQUIRE(view != nullptr);
        return *view;
    }
    const wem::Mesh& Seen(u32 m) {
        return View(m).View(Model(), m);
    }
    /// The vertices of @p m's view at @p at (every member of its point).
    std::vector<u32> MembersAt(u32 m, Vector3f at) {
        const edit::PreparedMesh& view = View(m);
        for (u32 v = 0; v < view.cast.positions.size(); ++v)
            if ((view.cast.positions[v] - at).length() < 1e-4f) {
                const std::span<const u32> members = view.points.membersOf(view.points.pointOfVertex(v));
                return {members.begin(), members.end()};
            }
        return {};
    }
    u32 PointAt(u32 m, Vector3f at) {
        const std::vector<u32> members = MembersAt(m, at);
        return members.empty() ? wem::kInvalidIndex : View(m).points.pointOfVertex(members.front());
    }
    u32 EdgeAt(u32 m, Vector3f a, Vector3f b) {
        const edit::ElementCast& cast = View(m).cast;
        for (u32 e = 0; e * 2 + 1 < cast.edgeVertex.size(); ++e) {
            const Vector3f p = cast.positions[cast.edgeVertex[e * 2]];
            const Vector3f q = cast.positions[cast.edgeVertex[e * 2 + 1]];
            if (((p - a).length() < 1e-4f && (q - b).length() < 1e-4f) ||
                ((p - b).length() < 1e-4f && (q - a).length() < 1e-4f))
                return e;
        }
        return wem::kInvalidIndex;
    }
    u32 FaceAt(u32 m, Vector3f centre) {
        const wem::Mesh& seen = Seen(m);
        const geom::Topology& t = seen.topology();
        const std::vector<Vector3f>& at = View(m).cast.positions;
        for (u32 f = 0; f < t.faceCount(); ++f) {
            if (t.isDeleted(geom::FaceId(f)))
                continue;
            Vector3f c{0, 0, 0};
            u32 n = 0;
            for (const geom::HalfedgeId h : t.fh(geom::FaceId(f))) {
                c = c + at[t.from(h).value()];
                ++n;
            }
            if ((c * (1.0f / static_cast<f32>(n)) - centre).length() < 1e-4f)
                return f;
        }
        return wem::kInvalidIndex;
    }
    void Pick(u32 m, MeshLevel level, std::vector<u32> ids) {
        for (const u32 id : ids)
            REQUIRE(id != wem::kInvalidIndex);
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        session.ElementPicksToChange().Of(m).At(level).SetAll(ids);
    }
    void PickPoints(u32 m, std::initializer_list<Vector3f> where) {
        std::vector<u32> ids;
        for (const Vector3f& at : where) {
            const std::vector<u32> members = MembersAt(m, at);
            REQUIRE_FALSE(members.empty());
            ids.insert(ids.end(), members.begin(), members.end());
        }
        Pick(m, MeshLevel::Vertex, ids);
    }
    void PickEdges(u32 m, MeshLevel level, std::initializer_list<std::pair<Vector3f, Vector3f>> where) {
        std::vector<u32> ids;
        for (const auto& [a, b] : where)
            ids.push_back(EdgeAt(m, a, b));
        Pick(m, level, ids);
    }
    void PickFaces(u32 m, std::initializer_list<Vector3f> centres) {
        std::vector<u32> ids;
        for (const Vector3f& c : centres)
            ids.push_back(FaceAt(m, c));
        Pick(m, MeshLevel::Polygon, ids);
    }
    void PickAllFaces(u32 m) {
        std::vector<u32> ids(Seen(m).faceCount());
        for (u32 f = 0; f < ids.size(); ++f)
            ids[f] = f;
        Pick(m, MeshLevel::Polygon, ids);
    }
    void PickAllPoints(u32 m) {
        std::vector<u32> ids(Seen(m).vertexCount());
        for (u32 v = 0; v < ids.size(); ++v)
            ids[v] = v;
        Pick(m, MeshLevel::Vertex, ids);
    }
};

// ---- What every step is checked for (§2.2) ------------------------------------

/// The document's meshes, the selection and the journal, at one moment.
struct Snap {
    std::vector<wem::Mesh> meshes;
    edit::ElementSelections picks;
    usize journal = 0;
};

Snap Take(Bench& bench) {
    return {bench.Model().meshes, bench.session.ElementPicks(), bench.session.JournalCursor()};
}

bool SameMeshes(const std::vector<wem::Mesh>& a, const std::vector<wem::Mesh>& b) {
    if (a.size() != b.size())
        return false;
    for (usize i = 0; i < a.size(); ++i)
        if (!wem::SameReflected(a[i], b[i]))
            return false;
    return true;
}

bool SamePicks(const edit::ElementSelections& a, const edit::ElementSelections& b) {
    const usize n = std::max(a.meshes.size(), b.meshes.size());
    for (usize m = 0; m < n; ++m)
        for (const MeshLevel level : {MeshLevel::Vertex, MeshLevel::Edge, MeshLevel::Border, MeshLevel::Polygon}) {
            static const std::vector<u32> kNone;
            const std::vector<u32>& x = m < a.meshes.size() ? a.meshes[m].At(level).Items() : kNone;
            const std::vector<u32>& y = m < b.meshes.size() ? b.meshes[m].At(level).Items() : kNone;
            if (x != y)
                return false;
        }
    return true;
}

/// P10: nothing changed and nothing journalled.
void CheckUntouched(Bench& bench, const Snap& before) {
    CHECK(bench.session.JournalCursor() == before.journal);
    CHECK(SameMeshes(bench.Model().meshes, before.meshes));
    CHECK(SamePicks(bench.session.ElementPicks(), before.picks));
}

/// P8: every selected id is live in its mesh's view, after the real refresh.
void CheckLive(Bench& bench) {
    bench.Refresh();
    const edit::ElementSelections& picks = bench.session.ElementPicks();
    for (u32 m = 0; m < picks.meshes.size(); ++m) {
        const edit::ElementSelection& s = picks.meshes[m];
        if (m >= bench.Count()) {
            CHECK((s.vertices.Empty() && s.edges.Empty() && s.borders.Empty() && s.polygons.Empty()));
            continue;
        }
        const wem::Mesh& seen = bench.Seen(m);
        const geom::Topology& t = seen.topology();
        for (const u32 v : s.vertices.Items())
            CHECK((v < t.vertexCount() && !t.isDeleted(geom::VertexId(v))));
        for (const u32 e : s.edges.Items())
            CHECK((e < t.edgeCount() && !t.isDeleted(geom::EdgeId(e))));
        for (const u32 e : s.borders.Items())
            CHECK((e < t.edgeCount() && !t.isDeleted(geom::EdgeId(e)) && t.isBoundary(geom::EdgeId(e))));
        for (const u32 f : s.polygons.Items())
            CHECK((f < t.faceCount() && !t.isDeleted(geom::FaceId(f))));
    }
}

/// P9 (and P8 on the way): exactly one entry; Undo gives the document and the
/// selection back, Redo the result and its selection -- each read after the
/// real refresh, as the next frame would.
void CheckOneStep(Bench& bench, const Snap& before) {
    CHECK(bench.session.JournalCursor() == before.journal + 1);
    CheckLive(bench);
    const Snap after = Take(bench);
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    CHECK(SameMeshes(bench.Model().meshes, before.meshes));
    CHECK(SamePicks(bench.session.ElementPicks(), before.picks));
    REQUIRE(bench.session.Redo());
    bench.Refresh();
    CHECK(SameMeshes(bench.Model().meshes, after.meshes));
    CHECK(SamePicks(bench.session.ElementPicks(), after.picks));
}

/// A copy of @p mesh with its connectivity built.
wem::Mesh Built(const wem::Mesh& mesh) {
    wem::Mesh copy = mesh;
    (void)copy.ensureConnectivity();
    return copy;
}

Vector3f FaceNormal(const wem::Mesh& mesh, u32 f) {
    const geom::Topology& t = mesh.topology();
    const auto at = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    Vector3f n{0, 0, 0};
    for (const geom::HalfedgeId h : t.fh(geom::FaceId(f))) {
        const Vector3f& a = at[t.from(h).value()];
        const Vector3f& b = at[t.to(h).value()];
        n = n + Vector3f{(a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y)};
    }
    return n.length() > 0.0f ? n.normalized() : n;
}

/// Every interior edge of @p mesh whose faces meet at between @p low and
/// @p high degrees, with its `sharp` flag.
std::vector<std::pair<u32, bool>> EdgesBetween(const wem::Mesh& source, f32 low, f32 high) {
    const wem::Mesh mesh = Built(source);
    const geom::Topology& t = mesh.topology();
    const auto sharp = mesh.attributes.get<const u8>(geom::names::kSharp, geom::Domain::Edge);
    std::vector<std::pair<u32, bool>> out;
    for (u32 e = 0; e < t.edgeCount(); ++e) {
        if (t.isDeleted(geom::EdgeId(e)) || t.isBoundary(geom::EdgeId(e)))
            continue;
        const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
        const f32 c = std::clamp(FaceNormal(mesh, t.face(h).value())
                                     .dot(FaceNormal(mesh, t.face(geom::Topology::opposite(h)).value())),
                                 -1.0f, 1.0f);
        const f32 angle = std::acos(c) / kDeg;
        if (angle >= low && angle <= high)
            out.emplace_back(e, e < sharp.size() && sharp[e] != 0);
    }
    return out;
}

u32 BorderEdges(const wem::Mesh& source) {
    const wem::Mesh mesh = Built(source);
    u32 n = 0;
    for (u32 e = 0; e < mesh.topology().edgeCount(); ++e)
        n += !mesh.topology().isDeleted(geom::EdgeId(e)) && mesh.topology().isBoundary(geom::EdgeId(e));
    return n;
}

Vector3f Lowest(const wem::Mesh& mesh) {
    Vector3f low{1e30f, 1e30f, 1e30f};
    for (const Vector3f& p : mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
    return low;
}

f32 HighestZ(const wem::Mesh& mesh) {
    f32 high = -1e30f;
    for (const Vector3f& p : mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        high = std::max(high, std::abs(p.z));
    return high;
}

/// X1's control: the same tool on mesh A alone (B's picks, or B's offer at
/// the Mesh level, held back) changes A; then undone, and B put back.
template <class Run>
void ControlOnA(Bench& bench, bool meshLevel, Run&& run) {
    const edit::ElementSelections all = bench.session.ElementPicks();
    edit::ElementSelections onlyA = all;
    if (onlyA.meshes.size() > 1)
        onlyA.meshes[1].Clear();
    bench.session.ElementPicksToChange() = onlyA;
    if (meshLevel)
        bench.offered[1] = 0;
    const wem::Mesh was = bench.Mesh(0);
    const usize journal = bench.session.JournalCursor();
    run();
    bench.session.ApplyLive();
    {
        INFO("control: the tool on A alone changes A");
        CHECK_FALSE(wem::SameReflected(bench.Mesh(0), was));
    }
    if (bench.session.JournalCursor() > journal)
        bench.session.Undo();
    bench.Refresh();
    bench.session.ElementPicksToChange() = all;
}

// ---- MCP --------------------------------------------------------------------

json::Value Parsed(const std::string& text) {
    json::ParseResult parsed = json::Parse(text);
    INFO(text);
    REQUIRE(parsed.ok());
    return *parsed.value;
}

commands::CommandResult Call(edit::EditSession& session, const char* command, const std::string& args) {
    const commands::CommandSpec* spec = commands::Registry().Get(command);
    REQUIRE(spec != nullptr);
    return mcp::RunGrouped(session, *spec, Parsed(args), std::string("MCP: ") + command);
}

commands::CommandResult Ok(edit::EditSession& session, const char* command, const std::string& args) {
    commands::CommandResult r = Call(session, command, args);
    INFO(command << " " << args << ": " << r.error);
    REQUIRE(r.ok);
    return r;
}

edit::EditSession NewSession() {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    spec.name = "agent";
    return edit::EditSession(edit::NewModelDocument(spec), spec.profile);
}

const wem::Mesh& MeshNamed(const edit::EditSession& session, const char* handle) {
    const edit::HandleTable::Lookup found = session.Handles().Resolve(edit::HandleKind::Mesh, handle);
    INFO(found.error);
    REQUIRE(found.Found());
    return session.Document().models[session.ModelIndex()].meshes[found.index];
}

/// A material over a texture of its own, added by MCP: its handle and slot.
std::pair<std::string, u32> AddMaterial(edit::EditSession& session) {
    static u32 n = 0;
    const std::string texture =
        Ok(session, "texture_add", R"({"path":"Textures\\Audit)" + std::to_string(n++) + R"(.blp"})")
            .data.stringOf("handle");
    const std::string material =
        Ok(session, "material_add", R"({"texture":")" + texture + R"("})").data.stringOf("handle");
    return {material, session.Handles().Resolve(edit::HandleKind::Material, material).index};
}

/// The faces of @p mesh whose section wears material slot @p slot.
u32 MaterialFaces(const wem::Mesh& mesh, u32 slot) {
    const auto sectionOf = mesh.attributes.get<const u32>(geom::names::kSection, geom::Domain::Face);
    u32 n = 0;
    for (u32 f = 0; f < mesh.faceCount(); ++f) {
        const u32 s = f < sectionOf.size() ? sectionOf[f] : 0u;
        n += s < mesh.sections.size() && mesh.sections[s].materialSlot == slot;
    }
    return n;
}

/// A host of two shells in two sections: a 2 x 1 grid wearing @p first and a
/// quad at y 2..3 wearing @p second, prepared as a modelled mesh.
wem::Document TwoSectionHost(u32& first, u32& second) {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    spec.name = "host";
    edit::EditSession maker(edit::NewModelDocument(spec), spec.profile);
    first = AddMaterial(maker).second;
    second = AddMaterial(maker).second;
    edit::ElementViews views;
    std::vector<u8> offered;
    for (const Shape& s : {Grid(2, 1), Grid(1, 1, {0, 2, 0})}) {
        edit::MeshArrays arrays;
        arrays.positions = s.p;
        arrays.faces = s.f;
        for (const Vector3f& p : s.p)
            arrays.uvs.push_back(Vector2f{p.x * 0.25f, p.y * 0.25f});
        REQUIRE(edit::RunCreateMesh({maker, views, offered}, arrays, 60.0f * kDeg).error.empty());
    }
    wem::Model& model = maker.Document().models[maker.ModelIndex()];
    const std::vector<wem::Mesh> parts = model.meshes;
    wem::Mesh host = geom::MergeMeshes(parts);
    REQUIRE(host.sections.size() == 2);
    host.sections[0].materialSlot = first;
    host.sections[1].materialSlot = second;
    geom::PrepareForModelling(host);
    (void)host.ensureConnectivity();
    geom::Canonicalize(host);
    geom::MaterialiseRows(host);
    host.recomputeBounds();
    host.name = "host";
    model.meshes = {host};
    return maker.Document();
}

/// A geoset-alpha row (a Section channel) on @p mesh's first section.
void AddSectionChannel(wem::Document& doc, u32 mesh) {
    wem::AnimChannel channel;
    channel.id = 4242;
    channel.target.kind = wem::TrackTarget::Kind::Section;
    channel.target.mesh = mesh;
    channel.target.sub = 0;
    channel.target.channel = wem::Channel::Alpha;
    channel.valueType = geom::AttrType::F32;
    doc.models[0].animChannels.channels.push_back(channel);
}

u32 SectionChannelsOn(const wem::Model& model, u32 mesh) {
    u32 n = 0;
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        n += channel.target.kind == wem::TrackTarget::Kind::Section && channel.target.mesh == mesh;
    return n;
}

Vector3f PositionOf(const wem::Mesh& mesh, u32 v) {
    const auto at = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    return v < at.size() ? at[v] : Vector3f{1e30f, 1e30f, 1e30f};
}

} // namespace

// ============================================================================
// X1: one mesh refusing cancels every mesh (Q2: do the rest, one undo step)
// ============================================================================

TEST_CASE("audit X1 (Collapse): a refusing mesh leaves the other mesh's collapse standing",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3), Grid(3, 1, {10, 0, 0})}));
    bench.PickEdges(0, MeshLevel::Edge, {{{1, 1, 0}, {2, 1, 0}}});
    // B: a rung between two border vertices, which the kernel refuses (COL-3).
    bench.PickEdges(1, MeshLevel::Edge, {{{11, 0, 0}, {11, 1, 0}}});
    ControlOnA(bench, false, [&] { edit::RunCollapse(bench.Scope(), MeshLevel::Edge); });
    const Snap before = Take(bench);
    const edit::ToolRefusal r = edit::RunCollapse(bench.Scope(), MeshLevel::Edge);
    // Q2: done, and the result line counts what was left and says why.
    CHECK_FALSE(r.Refused());
    CHECK(r.kept == 1);
    CHECK(r.keptKey != nullptr);
    CHECK(bench.Mesh(0).vertexCount() == 15);
    CHECK(wem::SameReflected(bench.Mesh(1), before.meshes[1]));
    CheckOneStep(bench, before);
}

TEST_CASE("audit X1 (Remove): a border edge in one mesh leaves the other mesh's dissolve standing",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3), Grid(3, 3, {10, 0, 0})}));
    bench.PickEdges(0, MeshLevel::Edge, {{{1, 1, 0}, {2, 1, 0}}});
    bench.PickEdges(1, MeshLevel::Edge, {{{10, 0, 0}, {11, 0, 0}}}); // BorderEdgeRemove
    ControlOnA(bench, false, [&] { edit::RunRemove(bench.Scope(), MeshLevel::Edge); });
    const Snap before = Take(bench);
    edit::RunRemove(bench.Scope(), MeshLevel::Edge);
    CHECK(bench.Mesh(0).faceCount() == 8);
    CHECK(wem::SameReflected(bench.Mesh(1), before.meshes[1]));
    CheckOneStep(bench, before);
}

TEST_CASE("audit SLC-6: a Mesh-level Slice cuts the mesh the plane crosses though it misses another",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3), Grid(3, 3, {10, 0, 0})}));
    geom::SliceParams params;
    params.origin = Vector3f{1.5f, 0, 0};
    params.normal = Vector3f{1, 0, 0};
    ControlOnA(bench, true, [&] { edit::RunSlice(bench.Scope(), MeshLevel::Mesh, params); });
    const Snap before = Take(bench);
    const edit::ToolRefusal r = edit::RunSlice(bench.Scope(), MeshLevel::Mesh, params);
    CHECK_FALSE(r.Refused());
    CHECK(bench.Mesh(0).faceCount() == 12);
    CHECK(wem::SameReflected(bench.Mesh(1), before.meshes[1]));
    CheckOneStep(bench, before);
}

TEST_CASE("audit SYM-3: a Mesh-level Symmetrize runs on the mesh with a source side beside one with none",
          "[mesh-audit-edit]") {
    // A: columns at x = -1, 0, 2; its -x side becomes the mirror of +x (x = -2).
    Shape a;
    a.p = {{-1, 0, 0}, {0, 0, 0}, {2, 0, 0}, {-1, 1, 0}, {0, 1, 0}, {2, 1, 0}};
    a.f = {{0, 1, 4, 3}, {1, 2, 5, 4}};
    Bench bench(MakeDoc({a, Grid(1, 1, {-5, 0, 0})}));
    // Both picked: the Mesh level acts on the selected meshes (SYM-9).
    bench.session.MeshPicks().SetAll({0, 1});
    ControlOnA(bench, true, [&] { edit::RunSymmetrize(bench.Scope(), MeshLevel::Mesh, edit::SymmetryAbout(0, true)); });
    const Snap before = Take(bench);
    const edit::ToolRefusal r = edit::RunSymmetrize(bench.Scope(), MeshLevel::Mesh, edit::SymmetryAbout(0, true));
    CHECK_FALSE(r.Refused());
    CHECK(Lowest(bench.Mesh(0)).x == -2.0f);
    CHECK(wem::SameReflected(bench.Mesh(1), before.meshes[1]));
    CheckOneStep(bench, before);
}

TEST_CASE("audit PLN-2: Make Planar flattens one mesh though the other is already flat",
          "[mesh-audit-edit]") {
    Shape dome = Grid(2, 2);
    dome.p[4].z = 1.0f; // the centre lifted
    Bench bench(MakeDoc({dome, Grid(2, 2, {10, 0, 0})}));
    bench.PickAllPoints(0);
    bench.PickAllPoints(1);
    edit::PlanarRun run;
    run.rule.facing = 2;  // square to Z
    run.rule.through = 3; // through the origin: z = 0
    ControlOnA(bench, false, [&] { edit::RunMakePlanar(bench.Scope(), MeshLevel::Vertex, run); });
    const Snap before = Take(bench);
    const edit::ToolRefusal r = edit::RunMakePlanar(bench.Scope(), MeshLevel::Vertex, run);
    INFO("refusal " << (edit::RefusalKey(r) ? edit::RefusalKey(r) : "none"));
    CHECK_FALSE(r.Refused());
    CHECK(HighestZ(bench.Mesh(0)) == 0.0f);
    CHECK(wem::SameReflected(bench.Mesh(1), before.meshes[1]));
    CheckOneStep(bench, before);
}

TEST_CASE("audit X1 (Connect V): two points on no common face in one mesh leave the other's connect standing",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(2, 2), Grid(2, 2, {10, 0, 0})}));
    bench.PickPoints(0, {{0, 0, 0}, {1, 1, 0}});   // a diagonal of face (0, 0)
    bench.PickPoints(1, {{10, 0, 0}, {12, 2, 0}}); // NotOneFace
    ControlOnA(bench, false, [&] { edit::RunConnect(bench.Scope(), MeshLevel::Vertex, {}); });
    const Snap before = Take(bench);
    edit::RunConnect(bench.Scope(), MeshLevel::Vertex, {});
    CHECK(bench.Mesh(0).faceCount() == 5);
    CHECK(wem::SameReflected(bench.Mesh(1), before.meshes[1]));
    CheckOneStep(bench, before);
}

TEST_CASE("audit X1 (Chamfer): an unsupported triangle border leaves the other mesh's chamfer standing",
          "[mesh-audit-edit]") {
    // Quad borders now support one-sided chamfer. Keep testing the refused-mesh path.
    Shape triangle = {{{10, 0, 0}, {11, 0, 0}, {10, 1, 0}}, {{0, 1, 2}}};
    Bench bench(MakeDoc({Grid(3, 3), triangle}));
    bench.PickEdges(0, MeshLevel::Edge, {{{1, 1, 0}, {2, 1, 0}}});
    bench.PickEdges(1, MeshLevel::Edge, {{{10, 0, 0}, {11, 0, 0}}}); // BorderEdgeChamfer
    ControlOnA(bench, false, [&] { if (!edit::BeginChamfer(bench.Scope(), MeshLevel::Edge).Refused()) edit::SetLiveAmount(bench.session, 0.2f); });
    const Snap before = Take(bench);
    const edit::ToolRefusal r = edit::BeginChamfer(bench.Scope(), MeshLevel::Edge);
    REQUIRE_FALSE(r.Refused());
    edit::SetLiveAmount(bench.session, 0.2f);
    bench.session.ApplyLive();
    CHECK(bench.Mesh(0).faceCount() > 9);
    CHECK(wem::SameReflected(bench.Mesh(1), before.meshes[1]));
    CheckOneStep(bench, before);
}

TEST_CASE("audit DEL-3: deleting one mesh's every face leaves the other mesh's delete standing",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3), Grid(1, 1, {10, 0, 0})}));
    bench.PickFaces(0, {{1.5f, 1.5f, 0}});
    bench.PickAllFaces(1); // AllFaces: a mesh's last polygon is refused
    ControlOnA(bench, false, [&] { edit::RunDelete(bench.Scope(), MeshLevel::Polygon); });
    const Snap before = Take(bench);
    edit::RunDelete(bench.Scope(), MeshLevel::Polygon);
    CHECK(bench.Mesh(0).faceCount() == 8);
    CHECK(wem::SameReflected(bench.Mesh(1), before.meshes[1]));
    CheckOneStep(bench, before);
}

// ============================================================================
// CP-1: Create Polygon closes the loop in border order
// ============================================================================

TEST_CASE("audit CP-1: Create Polygon on a quad hole's four vertices closes it", "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3, {0, 0, 0}, {{1, 1}})}));
    bench.PickPoints(0, {{1, 1, 0}, {2, 1, 0}, {2, 2, 0}, {1, 2, 0}});
    INFO("points in id order: " << bench.PointAt(0, {1, 1, 0}) << " " << bench.PointAt(0, {2, 1, 0}) << " "
                                << bench.PointAt(0, {2, 2, 0}) << " " << bench.PointAt(0, {1, 2, 0}));
    const Snap before = Take(bench);
    const edit::ToolRefusal r = edit::RunCreatePolygon(bench.Scope(), MeshLevel::Vertex);
    INFO("refusal " << (edit::RefusalKey(r) ? edit::RefusalKey(r) : "none"));
    REQUIRE_FALSE(r.Refused());
    CHECK(bench.Mesh(0).faceCount() == 9);
    CHECK(BorderEdges(bench.Mesh(0)) == 12);
    CheckOneStep(bench, before);
}

TEST_CASE("audit CP-1 (Border): Create Polygon on a quad hole's border loop closes it",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3, {0, 0, 0}, {{1, 1}})}));
    bench.PickEdges(0, MeshLevel::Border,
                    {{{1, 1, 0}, {2, 1, 0}}, {{2, 1, 0}, {2, 2, 0}}, {{2, 2, 0}, {1, 2, 0}}, {{1, 2, 0}, {1, 1, 0}}});
    const Snap before = Take(bench);
    const edit::ToolRefusal r = edit::RunCreatePolygon(bench.Scope(), MeshLevel::Border);
    INFO("refusal " << (edit::RefusalKey(r) ? edit::RefusalKey(r) : "none"));
    REQUIRE_FALSE(r.Refused());
    CHECK(bench.Mesh(0).faceCount() == 9);
    CHECK(BorderEdges(bench.Mesh(0)) == 12);
    CheckOneStep(bench, before);
}

// ============================================================================
// X7: the amount tools and the Shift transforms finish at the user's crease
// ============================================================================

TEST_CASE("audit X7 (Chamfer): a chamfer strip at 45 degrees is hard under a 30 degree crease",
          "[mesh-audit-edit]") {
    // Every edge of the box soft, so a hard strip edge is the crease's doing.
    Bench bench(MakeDoc({Box()}, 100.0f));
    REQUIRE(EdgesBetween(bench.Mesh(0), 80.0f, 100.0f).size() == 12);
    for (const auto& [e, sharp] : EdgesBetween(bench.Mesh(0), 80.0f, 100.0f))
        REQUIRE_FALSE(sharp);
    bench.session.ElementToolState().creaseAngle = 30.0f;
    bench.PickEdges(0, MeshLevel::Edge, {{{0, 0, 1}, {1, 0, 1}}});
    const Snap before = Take(bench);
    REQUIRE_FALSE(edit::BeginChamfer(bench.Scope(), MeshLevel::Edge).Refused());
    edit::SetLiveAmount(bench.session, 0.2f);
    bench.session.ApplyLive();
    const std::vector<std::pair<u32, bool>> at45 = EdgesBetween(bench.Mesh(0), 40.0f, 50.0f);
    REQUIRE(at45.size() >= 2);
    for (const auto& [e, sharp] : at45) {
        INFO("edge " << e);
        CHECK(sharp);
    }
    CheckOneStep(bench, before);
}

TEST_CASE("audit X7 (Fast Extrude): a wall leaning 45 degrees is hard under a 30 degree crease",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3)}));
    bench.session.ElementToolState().creaseAngle = 30.0f;
    bench.PickFaces(0, {{1.5f, 1.5f, 0}});
    const Snap before = Take(bench);
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginExtrudeDrag(bench.Scope(), MeshLevel::Polygon, drag, wem::kInvalidIndex,
                                         wem::kInvalidIndex)
                      .Refused());
    edit::MoveTo(bench.session, drag, Matrix44f::translation({0.5f, 0, 0.5f}), std::nullopt, true);
    edit::EndMove(bench.Scope(), drag, false);
    const std::vector<std::pair<u32, bool>> at45 = EdgesBetween(bench.Mesh(0), 40.0f, 50.0f);
    REQUIRE(at45.size() >= 1);
    for (const auto& [e, sharp] : at45) {
        INFO("edge " << e);
        CHECK(sharp);
    }
    CheckOneStep(bench, before);
}

// ============================================================================
// PRM: Create as a shell, and mesh_create
// ============================================================================

TEST_CASE("audit PRM-1: a shell keeps the host's other sections' materials", "[mesh-audit-edit]") {
    u32 first = 0, second = 0;
    Bench bench(TwoSectionHost(first, second));
    REQUIRE(MaterialFaces(bench.Mesh(0), first) == 2);
    REQUIRE(MaterialFaces(bench.Mesh(0), second) == 1);
    const Snap before = Take(bench);
    geom::PrimitiveParams params;
    params.size = Vector3f{0.25f, 0.25f, 0.25f};
    REQUIRE_FALSE(edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Box, params, {5, 5, 0},
                                     edit::PrimitiveTo::Shell)
                      .Refused());
    CHECK(MaterialFaces(bench.Mesh(0), second) >= 1);
    CHECK(MaterialFaces(bench.Mesh(0), first) >= 2);
    CheckOneStep(bench, before);
}

TEST_CASE("audit PRM-2: a shell wears the selected polygon's material", "[mesh-audit-edit]") {
    u32 first = 0, second = 0;
    Bench bench(TwoSectionHost(first, second));
    bench.PickFaces(0, {{0.5f, 2.5f, 0}}); // the quad wearing `second`
    geom::PrimitiveParams params;
    params.size = Vector3f{0.25f, 0.25f, 0.25f};
    REQUIRE_FALSE(edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Box, params, {5, 5, 0},
                                     edit::PrimitiveTo::Shell)
                      .Refused());
    CHECK(MaterialFaces(bench.Mesh(0), second) == 1 + 6);
}

TEST_CASE("audit PRM-3: a shell goes into the mesh selected at the current level", "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(1, 1), Grid(1, 1, {10, 0, 0})}));
    bench.session.SetLevel(MeshLevel::Vertex);
    bench.PickPoints(1, {{10, 0, 0}});
    const u32 faces0 = bench.Mesh(0).faceCount();
    const u32 faces1 = bench.Mesh(1).faceCount();
    geom::PrimitiveParams params;
    params.size = Vector3f{0.25f, 0.25f, 0.25f};
    const edit::ToolRefusal r = edit::RunPrimitive(bench.Scope(), edit::PrimitiveKind::Box, params, {12, 0, 0},
                                                   edit::PrimitiveTo::Shell);
    INFO("refusal " << (edit::RefusalKey(r) ? edit::RefusalKey(r) : "none"));
    CHECK_FALSE(r.Refused());
    CHECK(bench.Mesh(0).faceCount() == faces0);
    CHECK(bench.Mesh(1).faceCount() == faces1 + 6);
}

TEST_CASE("audit PRM-5: mesh_create into a host with a material leaves the host's own faces' material",
          "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    const auto [m1, slot1] = AddMaterial(session);
    const auto [m2, slot2] = AddMaterial(session);
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Host","material":")" + m1 + R"("})");
    REQUIRE(MaterialFaces(MeshNamed(session, "Host"), slot1) == 6);
    Ok(session, "mesh_create",
       R"({"primitive":"box","size":2,"at":[30,0,0],"into":"Host","material":")" + m2 + R"("})");
    CHECK(MaterialFaces(MeshNamed(session, "Host"), slot1) == 6);
    CHECK(MaterialFaces(MeshNamed(session, "Host"), slot2) == 6);
}

TEST_CASE("audit PRM-6: mesh_create's cylinder size z is its height, as the schema says",
          "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"cylinder","size":[5,5,10],"name":"Can"})");
    const wem::Mesh& can = MeshNamed(session, "Can");
    f32 low = 1e30f, high = -1e30f;
    for (const Vector3f& p : can.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex)) {
        low = std::min(low, p.z);
        high = std::max(high, p.z);
    }
    CHECK(high - low == 10.0f);
}

TEST_CASE("audit PRM-7: mesh_create refuses a zero or negative size", "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    const commands::CommandResult zero = Call(session, "mesh_create", R"({"primitive":"box","size":0,"name":"Zero"})");
    CHECK_FALSE(zero.ok);
    const commands::CommandResult negative =
        Call(session, "mesh_create", R"({"primitive":"box","size":-5,"name":"Negative"})");
    CHECK_FALSE(negative.ok);
    CHECK(session.Document().models[session.ModelIndex()].meshes.empty());
}

// ============================================================================
// X3: Apply or Settle at amount 0
// ============================================================================

// Q3 (decided): Extrude, Extrude Border, Inset and Hinge at 0 keep their
// zero-height walls, as Max and Blender do; Chamfer at 0 changes nothing and
// says so, as Blender's Bevel does.
TEST_CASE("audit X3: Apply at 0 keeps an Extrude's or an Inset's walls, and a Chamfer at 0 changes nothing",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3)}));
    bench.PickFaces(0, {{1.5f, 1.5f, 0}});
    const Snap before = Take(bench);
    REQUIRE_FALSE(edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon, geom::ExtrudeType::Group).Refused());
    bench.session.ApplyLive();
    CHECK_FALSE(edit::AppliedOutcome(bench.session).Refused());
    CHECK(bench.Mesh(0).faceCount() == 9 + 4);
    CheckOneStep(bench, before);
    // Another tool's start settles the open one.
    bench.Refresh();
    const Snap inset = Take(bench);
    REQUIRE_FALSE(edit::BeginInset(bench.Scope(), MeshLevel::Polygon, geom::InsetType::Group).Refused());
    bench.session.Settle();
    CHECK(bench.Mesh(0).faceCount() == 13 + 4);
    CHECK(bench.session.JournalCursor() == inset.journal + 1);
    // A Chamfer at 0: nothing journalled, the mesh as it was, the refusal said.
    Bench chamfer(MakeDoc({Grid(3, 3)}));
    chamfer.PickEdges(0, MeshLevel::Edge, {{{1, 1, 0}, {2, 1, 0}}});
    const Snap was = Take(chamfer);
    REQUIRE_FALSE(edit::BeginChamfer(chamfer.Scope(), MeshLevel::Edge).Refused());
    chamfer.session.ApplyLive();
    CHECK(edit::AppliedOutcome(chamfer.session).model == geom::ModelRefusal::ZeroAmount);
    CheckUntouched(chamfer, was);
}

// ============================================================================
// X20: the selection after a renumbering
// ============================================================================

TEST_CASE("audit XFM-1: the primary element is valid after a renumbering tool", "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3)}));
    bench.PickPoints(0, {{1, 1, 0}, {2, 1, 0}});
    edit::ElementSelections& picks = bench.session.ElementPicksToChange();
    picks.primaryMesh = 0;
    picks.primaryElement = picks.meshes[0].vertices.Items().back();
    REQUIRE_FALSE(edit::RunCollapse(bench.Scope(), MeshLevel::Vertex).Refused());
    bench.Refresh();
    const edit::ElementSelections& after = bench.session.ElementPicks();
    INFO("primary " << after.primaryElement << " of " << bench.Mesh(0).vertexCount());
    CHECK((after.primaryElement == wem::kInvalidIndex || after.meshes[0].vertices.Contains(after.primaryElement)));
}

TEST_CASE("audit DET-2: Detach to a new mesh leaves no stale ids and the other meshes' selections",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(2, 2), Grid(1, 1, {10, 0, 0})}));
    bench.PickFaces(0, {{0.5f, 0.5f, 0}});
    bench.PickPoints(0, {{2, 2, 0}});
    bench.PickPoints(1, {{10, 0, 0}});
    REQUIRE_FALSE(edit::RunDetach(bench.Scope(), MeshLevel::Polygon, edit::DetachTo::NewMesh).Refused());
    // As committed, before any refresh (what MCP's result reads).
    for (const u32 v : bench.session.ElementPicks().meshes[0].vertices.Items()) {
        INFO("committed vertex " << v);
        CHECK((PositionOf(bench.Mesh(0), v) - Vector3f{2, 2, 0}).length() < 1e-4f);
    }
    bench.Refresh();
    const edit::ElementSelections& after = bench.session.ElementPicks();
    INFO("meshes in the selection after the refresh: " << after.meshes.size());
    CHECK((after.meshes.size() > 1 && !after.meshes[1].vertices.Empty())); // B was not touched
    if (!after.meshes.empty())
        for (const u32 v : after.meshes[0].vertices.Items())
            CHECK((PositionOf(bench.Mesh(0), v) - Vector3f{2, 2, 0}).length() < 1e-4f);
    CheckLive(bench);
}

TEST_CASE("audit DET-5: Undo and Redo of Detach to a new mesh give the selection back",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(2, 2)}));
    bench.PickFaces(0, {{0.5f, 0.5f, 0}});
    const Snap before = Take(bench);
    REQUIRE_FALSE(edit::RunDetach(bench.Scope(), MeshLevel::Polygon, edit::DetachTo::NewMesh).Refused());
    CheckOneStep(bench, before);
}

TEST_CASE("audit CUT-6: after a Cut the selected ids still name what was selected", "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3)}));
    bench.PickPoints(0, {{3, 3, 0}, {0, 3, 0}});
    bench.PickEdges(0, MeshLevel::Edge, {{{2, 3, 0}, {3, 3, 0}}});
    bench.session.SetLevel(MeshLevel::Vertex);
    REQUIRE_FALSE(edit::BeginCut(bench.Scope(), 0).Refused());
    geom::CutPoint from;
    from.edge = bench.EdgeAt(0, {1, 1, 0}, {2, 1, 0});
    geom::CutPoint to;
    to.edge = bench.EdgeAt(0, {1, 2, 0}, {2, 2, 0});
    const edit::ToolRefusal cut = edit::RunCutSegment(bench.Scope(), 0, from, to, Vector3f{1, 0, 0});
    INFO("refusal " << (edit::RefusalKey(cut) ? edit::RefusalKey(cut) : "none"));
    REQUIRE_FALSE(cut.Refused());
    bench.session.ApplyLive();
    REQUIRE(bench.Mesh(0).faceCount() == 10);
    bench.Refresh();
    const edit::ElementSelection& s = bench.session.ElementPicks().meshes[0];
    for (const u32 v : s.vertices.Items()) {
        const Vector3f at = PositionOf(bench.Mesh(0), v);
        INFO("vertex " << v << " at " << at.x << " " << at.y);
        CHECK(((at - Vector3f{3, 3, 0}).length() < 1e-4f || (at - Vector3f{0, 3, 0}).length() < 1e-4f));
    }
    const u32 edge = bench.EdgeAt(0, {2, 3, 0}, {3, 3, 0});
    for (const u32 e : s.edges.Items())
        CHECK(e == edge);
}

// ============================================================================
// X17: a mesh appended keeps its mesh-axis rows
// ============================================================================

TEST_CASE("audit DUP-3: a Mesh-level Duplicate copies the mesh's Section channel", "[mesh-audit-edit]") {
    wem::Document doc = MakeDoc({Grid(1, 1)});
    AddSectionChannel(doc, 0);
    Bench bench(std::move(doc));
    bench.session.MeshPicks().SetAll({0});
    const Snap before = Take(bench);
    REQUIRE_FALSE(edit::RunDuplicate(bench.Scope(), MeshLevel::Mesh).Refused());
    REQUIRE(bench.Count() == 2);
    CHECK(SectionChannelsOn(bench.Model(), 1) == 1);
    CheckOneStep(bench, before);
}

TEST_CASE("audit MIR-4: a Mirror copy keeps the Section channel and takes a name of its own",
          "[mesh-audit-edit]") {
    wem::Document doc = MakeDoc({Grid(1, 1, {1, 0, 0})});
    AddSectionChannel(doc, 0);
    Bench bench(std::move(doc));
    bench.session.MeshPicks().SetAll({0});
    REQUIRE_FALSE(edit::RunMirror(bench.Scope(), {0, 0, 0}, {1, 0, 0}, 0, true, false).Refused());
    REQUIRE(bench.Count() == 2);
    CHECK(SectionChannelsOn(bench.Model(), 1) == 1);
    CHECK(bench.Mesh(1).name != bench.Mesh(0).name);
}

TEST_CASE("audit X17 (Detach): a detached new mesh and a clone keep the Section channel",
          "[mesh-audit-edit]") {
    wem::Document doc = MakeDoc({Grid(2, 1)});
    AddSectionChannel(doc, 0);
    Bench bench(std::move(doc));
    bench.PickFaces(0, {{0.5f, 0.5f, 0}});
    REQUIRE_FALSE(edit::RunDetach(bench.Scope(), MeshLevel::Polygon, edit::DetachTo::NewMesh).Refused());
    REQUIRE(bench.Count() == 2);
    CHECK(SectionChannelsOn(bench.Model(), 1) == 1);
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    bench.PickFaces(0, {{0.5f, 0.5f, 0}});
    REQUIRE_FALSE(edit::RunDetach(bench.Scope(), MeshLevel::Polygon, edit::DetachTo::Clone).Refused());
    REQUIRE(bench.Count() == 2);
    CHECK(SectionChannelsOn(bench.Model(), 1) == 1);
}

TEST_CASE("audit MIR-3: after Undo of a Mirror copy no mesh pick names a mesh that is gone",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(1, 1, {1, 0, 0})}));
    bench.session.MeshPicks().SetAll({0});
    REQUIRE_FALSE(edit::RunMirror(bench.Scope(), {0, 0, 0}, {1, 0, 0}, 0, true, false).Refused());
    CHECK(bench.session.MeshPicks().Items() == std::vector<u32>{1});
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    for (const u32 m : bench.session.MeshPicks().Items())
        CHECK(m < bench.Count());
}

// ============================================================================
// X19: MCP's axis "fit"
// ============================================================================

TEST_CASE("audit X19: mesh_symmetrize and mesh_slice take the axis fit their schemas offer",
          "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box","at":[3,0,0]})");
    const commands::CommandResult sym = Call(session, "mesh_symmetrize", R"({"mesh":"Box","axis":"fit"})");
    INFO("symmetrize: " << sym.error);
    CHECK(sym.ok);
    // A box of its own: the symmetrized one has a loop on that very plane, and a
    // slice along an existing loop is SLC-3's refusal, not this one's.
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box2","at":[3,0,0]})");
    const commands::CommandResult slice = Call(session, "mesh_slice", R"({"mesh":"Box2","axis":"fit"})");
    INFO("slice: " << slice.error);
    CHECK(slice.ok);
}

// ============================================================================
// Presses that say what they did (X11, HS-1, JQ-1, INS-5), and refusals
// ============================================================================

namespace {

/// Whether an MCP result tells what the tool did or left: a count field, or
/// a sentence saying nothing happened.
bool SaysWhatItDid(const commands::CommandResult& r) {
    return !r.ok || r.data.find("changed") != nullptr || r.data.find("kept") != nullptr ||
           r.text.find("nothing") != std::string::npos || r.text.find("Nothing") != std::string::npos ||
           r.text.find("unchanged") != std::string::npos;
}

} // namespace

TEST_CASE("audit X11 (Weld): a weld that merges nothing says so", "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    const commands::CommandResult r = Call(
        session, "mesh_weld",
        R"({"mesh":"Box","level":"vertices","where":{"position":{"axis":"z","above":-100}},"threshold":0.001})");
    INFO(r.text << r.error);
    CHECK(SaysWhatItDid(r));
}

TEST_CASE("audit X11 (Triangulate): triangulating triangles says nothing changed", "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"name":"Tris","positions":[[0,0,0],[1,0,0],[1,1,0],[0,1,0]],"faces":[[0,1,2],[0,2,3]]})");
    const commands::CommandResult r = Call(session, "mesh_triangulate", R"({"mesh":"Tris"})");
    INFO(r.text << r.error);
    CHECK(SaysWhatItDid(r));
}

TEST_CASE("audit MIR-1: a Mirror with bones says how many influences found no mirror", "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    // Off the plane, so it has no mirror: a bone at the origin mirrors onto
    // itself (MirrorSource::Self), which is no influence left behind.
    Ok(session, "node_add", R"({"kind":"bone","name":"Spine","position":[10,0,0]})");
    Ok(session, "mesh_create", R"({"primitive":"box","size":5,"name":"Box","at":[10,0,0],"bone":"Spine"})");
    const commands::CommandResult r =
        Call(session, "mesh_mirror", R"({"mesh":"Box","axis":"x","copy":true,"bones":true})");
    INFO(r.text << r.error);
    REQUIRE(r.ok);
    CHECK((r.data.find("kept") != nullptr || r.text.find("no mirror") != std::string::npos ||
           r.text.find("unpaired") != std::string::npos || r.text.find("kept") != std::string::npos));
}

TEST_CASE("audit HS-1: Hard on edges already hard is a refusal, not a success", "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Box()})); // made at 60 degrees: every cube edge hard
    bench.PickEdges(0, MeshLevel::Edge, {{{0, 0, 1}, {1, 0, 1}}});
    const Snap before = Take(bench);
    const edit::ToolRefusal r = edit::RunSharpen(bench.Scope(), MeshLevel::Edge, true);
    CHECK(r.Refused());
    CheckUntouched(bench, before);
}

TEST_CASE("audit JQ-1: To Quads that joins nothing keeps the selection, or journals its change",
          "[mesh-audit-edit]") {
    Shape folded;
    folded.p = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 2}};
    folded.f = {{0, 1, 2}, {0, 2, 3}}; // folded far past the 40 degree face angle
    Bench bench(MakeDoc({folded}));
    bench.PickAllFaces(0);
    const Snap before = Take(bench);
    const edit::ToolRefusal r =
        edit::BeginToQuads(bench.Scope(), MeshLevel::Polygon, edit::JoinParamsOf(edit::ElementTools{}));
    INFO("refusal " << (edit::RefusalKey(r) ? edit::RefusalKey(r) : "none"));
    bench.session.ApplyLive();
    bench.Refresh();
    INFO("polygons selected after: " << bench.session.ElementPicks().CountAt(MeshLevel::Polygon).first);
    CHECK(SameMeshes(bench.Model().meshes, before.meshes));
    CHECK((bench.session.JournalCursor() > before.journal || SamePicks(bench.session.ElementPicks(), before.picks)));
}

TEST_CASE("audit INS-5: Inset of a whole closed mesh refuses or does something", "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Box()}));
    bench.PickAllFaces(0);
    const Snap before = Take(bench);
    const edit::ToolRefusal r = edit::BeginInset(bench.Scope(), MeshLevel::Polygon, geom::InsetType::Group);
    if (!r.Refused()) {
        const auto [low, high] = edit::LiveAmountRange(bench.session);
        INFO("range " << low << " " << high);
        edit::SetLiveAmount(bench.session, 0.1f);
        bench.session.ApplyLive();
    }
    CHECK((r.Refused() || !SameMeshes(bench.Model().meshes, before.meshes)));
}

TEST_CASE("audit DEL-4 (edit half): Delete with nothing selected refuses and changes nothing", "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(2, 2)}));
    const Snap before = Take(bench);
    const edit::ToolRefusal r = edit::RunDelete(bench.Scope(), MeshLevel::Polygon);
    CHECK(r.model == geom::ModelRefusal::EmptySelection);
    CheckUntouched(bench, before);
}

TEST_CASE("audit COL-9: an Edge-level Collapse leaves its survivor selected at that level",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3)}));
    bench.PickEdges(0, MeshLevel::Edge, {{{1, 1, 0}, {2, 1, 0}}});
    const Snap before = Take(bench);
    REQUIRE_FALSE(edit::RunCollapse(bench.Scope(), MeshLevel::Edge).Refused());
    CheckOneStep(bench, before);
    CHECK(bench.session.ElementPicks().CountAt(MeshLevel::Edge).first > 0);
}

TEST_CASE("audit AMT-1: a refused re-plan keeps the open preview and its amount", "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3)}));
    bench.PickFaces(0, {{1.5f, 1.5f, 0}});
    const u32 hinge = bench.EdgeAt(0, {1, 1, 0}, {2, 1, 0});
    const u32 away = bench.EdgeAt(0, {0, 0, 0}, {1, 0, 0}); // not on the selection's boundary
    REQUIRE_FALSE(edit::BeginHinge(bench.Scope(), MeshLevel::Polygon, 0, hinge).Refused());
    edit::SetLiveAmount(bench.session, 30.0f);
    const edit::ToolRefusal r = edit::BeginHinge(bench.Scope(), MeshLevel::Polygon, 0, away);
    CHECK(r.Refused());
    REQUIRE(bench.session.HasLive());
    CHECK(bench.session.Live()->amount == 30.0f);
}

// ============================================================================
// Bridge's edit half (BRG-1, BRG-2), Divide (DIV-1), Weld (WLD-2, WLD-6, WLD-7)
// ============================================================================

TEST_CASE("Construction tools preserve the source on undo", "[construction]") {
    using edit::Construction;
    edit::ConstructionSettings settings;
    SECTION("Grid Fill creates a two by two quad patch") {
        Bench bench(MakeDoc({Grid(4, 4, {0, 0, 0}, {{1, 1}, {1, 2}, {2, 1}, {2, 2}})}));
        const auto before = bench.Mesh(0);
        bench.PickEdges(0, MeshLevel::Border, {{{1, 1, 0}, {2, 1, 0}}});
        REQUIRE_FALSE(edit::RunConstruction(bench.Scope(), MeshLevel::Border, Construction::Grid, settings).Refused());
        CHECK(bench.Mesh(0).faceCount() == 16);
        for (auto n : bench.Mesh(0).faceSet().faceValence)
            CHECK(n == 4);
        CHECK(edit::InspectMesh(bench.Mesh(0)).borders.size() == 16);
        REQUIRE(bench.session.Undo());
        CHECK(wem::SameReflected(before, bench.Mesh(0)));
    }
    SECTION("Two independent cards") {
        Shape cards = {{{0,0,0},{1,0,0},{1,1,0},{0,1,0},{2,0,0},{3,0,0},{3,1,0},{2,1,0}},
                       {{0,1,2,3},{4,5,6,7}}};
        Bench bench(MakeDoc({cards}));
        const auto before = bench.Mesh(0);
        bench.PickEdges(0, MeshLevel::Edge, {{{1,0,0},{1,1,0}}, {{2,0,0},{2,1,0}}});
        REQUIRE_FALSE(edit::RunConstruction(bench.Scope(), MeshLevel::Edge, Construction::Stitch, settings).Refused());
        CHECK(bench.Mesh(0).vertexCount() == 6);
        CHECK(edit::InspectMesh(bench.Mesh(0)).borders.size() == 6);
        REQUIRE(bench.session.Undo());
        CHECK(wem::SameReflected(before, bench.Mesh(0)));
        // Met at the first chain, the second comes all the way over to it.
        bench.Refresh();
        bench.PickEdges(0, MeshLevel::Edge, {{{1,0,0},{1,1,0}}, {{2,0,0},{2,1,0}}});
        settings.meet = 0.0f;
        REQUIRE_FALSE(edit::RunConstruction(bench.Scope(), MeshLevel::Edge, Construction::Stitch, settings).Refused());
        bench.Refresh();
        CHECK_FALSE(bench.MembersAt(0, {1,0,0}).empty());
        CHECK(bench.MembersAt(0, {2,0,0}).empty());
    }
    SECTION("Bridge with intermediate rings") {
        Shape cards = {{{0,0,0},{1,0,0},{1,1,0},{0,1,0},{0,0,3},{1,0,3},{1,1,3},{0,1,3}},
                       {{3,2,1,0},{4,5,6,7}}};
        Bench bench(MakeDoc({cards}));
        bench.PickEdges(0, MeshLevel::Border, {{{0,0,0},{1,0,0}}, {{0,0,3},{1,0,3}}});
        settings.segments = 3;
        settings.taper = 0.2f;
        bench.session.SetLevel(MeshLevel::Border);
        edit::ConstructionWire wire;
        wire.Update(bench.Scope(), edit::ConstructionPreview::Bridge, settings);
        CHECK_FALSE(wire.lines.empty());
        CHECK_FALSE(wire.refusal.Refused());
        CHECK(bench.Mesh(0).faceCount() == 2);
        wire.Update(bench.Scope(), edit::ConstructionPreview::None, settings);
        CHECK(wire.lines.empty());
        REQUIRE_FALSE(edit::RunBridge(bench.Scope(), MeshLevel::Border, settings).Refused());
        CHECK(bench.Mesh(0).faceCount() == 14);
        CHECK(bench.Mesh(0).vertexCount() == 16);
        CHECK(edit::InspectMesh(bench.Mesh(0)).borders.empty());
        REQUIRE(bench.session.Undo());
    }
    SECTION("Bridge joins two edges with a band of rows, tapered, and shows it first") {
        // Two cards 2 apart; their facing edges.
        Shape cards = {{{0,0,0},{1,0,0},{1,1,0},{0,1,0},{3,0,0},{4,0,0},{4,1,0},{3,1,0}},
                       {{0,1,2,3},{4,5,6,7}}};
        Bench bench(MakeDoc({cards}));
        const auto before = bench.Mesh(0);
        bench.PickEdges(0, MeshLevel::Edge, {{{1,0,0},{1,1,0}}, {{3,0,0},{3,1,0}}});
        CHECK(edit::BridgeSidesHeld(bench.Scope()) == 2u);
        bench.session.SetLevel(MeshLevel::Edge);
        edit::ConstructionWire wire;
        wire.Update(bench.Scope(), edit::ConstructionPreview::Bridge, settings);
        CHECK(wire.lines.size() == 8); // one quad, two points a line
        settings.segments = 2;
        settings.taper = -0.5f;
        wire.Update(bench.Scope(), edit::ConstructionPreview::Bridge, settings);
        CHECK_FALSE(wire.refusal.Refused());
        CHECK(wire.lines.size() == 14);
        REQUIRE_FALSE(edit::RunBridge(bench.Scope(), MeshLevel::Edge, settings).Refused());
        CHECK(bench.Mesh(0).faceCount() == 4);
        CHECK(bench.Mesh(0).vertexCount() == 10);
        bench.Refresh();
        // The middle row at half its width.
        CHECK_FALSE(bench.MembersAt(0, {2, 0.25f, 0}).empty());
        CHECK_FALSE(bench.MembersAt(0, {2, 0.75f, 0}).empty());
        REQUIRE(bench.session.Undo());
        CHECK(wem::SameReflected(before, bench.Mesh(0)));
    }
    SECTION("Bridge fills a notch, its rows closing on the corner") {
        // Two cards from one corner, a thin wedge open between them.
        Shape notch = {{{0,0,0},{4,-0.5f,0},{4,-2,0},{0,-2,0},{4,0.5f,0},{4,2,0},{0,2,0},{-1,0,0}},
                       {{0,3,2,1},{0,4,5,6},{0,6,7},{0,7,3}}};
        Bench bench(MakeDoc({notch}));
        bench.PickEdges(0, MeshLevel::Edge, {{{0,0,0},{4,-0.5f,0}}, {{0,0,0},{4,0.5f,0}}});
        // One run of touching edges, and both sides all the same.
        CHECK(edit::BridgeSidesHeld(bench.Scope()) == 2u);
        settings.segments = 3;
        REQUIRE_FALSE(edit::RunBridge(bench.Scope(), MeshLevel::Edge, settings).Refused());
        CHECK(bench.Mesh(0).faceCount() == 4 + 3);
        CHECK(bench.Mesh(0).vertexCount() == 8 + 2);
        REQUIRE(bench.session.Undo());
    }
    SECTION("Bridge between a hole's two sides cuts its rows into the sides it closes on") {
        Bench bench(MakeDoc({Grid(3, 3, {0, 0, 0}, {{1, 1}})}));
        bench.PickEdges(0, MeshLevel::Edge, {{{1,1,0},{2,1,0}}, {{1,2,0},{2,2,0}}});
        settings.segments = 2;
        settings.taper = 0.5f;
        REQUIRE_FALSE(edit::RunBridge(bench.Scope(), MeshLevel::Edge, settings).Refused());
        CHECK(bench.Mesh(0).faceCount() == 8 + 2);
        CHECK(edit::InspectMesh(bench.Mesh(0)).borders.size() == 12);
        bench.Refresh();
        // The hole's other two sides are the surface's: no taper moves them.
        CHECK_FALSE(bench.MembersAt(0, {1, 1.5f, 0}).empty());
        CHECK_FALSE(bench.MembersAt(0, {2, 1.5f, 0}).empty());
        REQUIRE(bench.session.Undo());
    }
    SECTION("Bridge says what it needs of the edges, and writes nothing") {
        Bench bench(MakeDoc({Grid(3, 1)}));
        const auto before = bench.Mesh(0);
        const auto refusal = [&] { return edit::RunBridge(bench.Scope(), MeshLevel::Edge, settings).model; };
        bench.PickEdges(0, MeshLevel::Edge, {{{1,0,0},{1,1,0}}});
        CHECK(edit::BridgeSidesHeld(bench.Scope()) == 0u);
        CHECK(refusal() == geom::ModelRefusal::InteriorEdges);
        // A straight run is one side, waiting for the other.
        bench.PickEdges(0, MeshLevel::Edge, {{{0,0,0},{1,0,0}}, {{1,0,0},{2,0,0}}});
        CHECK(edit::BridgeSidesHeld(bench.Scope()) == 1u);
        CHECK(refusal() == geom::ModelRefusal::NeedsTwoRuns);
        CHECK(wem::SameReflected(before, bench.Mesh(0)));
        for (const auto why : {geom::ModelRefusal::InteriorEdges, geom::ModelRefusal::NeedsTwoRuns,
                               geom::ModelRefusal::RunsCross})
            CHECK(edit::RefusalKey(why) != nullptr);
    }
    SECTION("Extrude maps wall UVs without flattening them") {
        Bench bench(MakeDoc({Grid(1, 1)}));
        bench.Pick(0, MeshLevel::Polygon, {0});
        auto& tools = bench.session.ElementToolState();
        tools.extrudeWallUv = static_cast<u32>(geom::WallUv::Strip);
        REQUIRE_FALSE(edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon, edit::ExtrudeParamsOf(tools)).Refused());
        edit::SetLiveAmount(bench.session, 2.f);
        REQUIRE(bench.session.ApplyLive());
        const auto& mesh = bench.Mesh(0);
        auto uv = mesh.attributes.get<Vector2f>(geom::names::uv(0), geom::Domain::Halfedge);
        REQUIRE_FALSE(uv.empty());
        const auto& t = mesh.topology();
        REQUIRE(t.faceCount() == 5);
        for (u32 f = 1; f < 5; ++f) {
            float area = 0;
            for (auto h : t.fh(geom::FaceId(f))) {
                auto a = uv[h.index()], b = uv[t.next(h).index()];
                area += a.x * b.y - a.y * b.x;
            }
            CHECK(std::abs(area) > 0.01f);
        }
        REQUIRE(bench.session.Undo());
    }
    SECTION("A lone chain refuses without writing") {
        Bench bench(MakeDoc({Grid(2, 1)}));
        auto before = bench.Mesh(0);
        bench.PickEdges(0, MeshLevel::Edge, {{{0,0,0},{1,0,0}}});
        CHECK(edit::RunConstruction(bench.Scope(), MeshLevel::Edge, Construction::Stitch, settings).Refused());
        CHECK(wem::SameReflected(before, bench.Mesh(0)));
    }
    SECTION("Array and bevel") {
        Bench bench(MakeDoc({Grid(1, 1)}));
        bench.Pick(0, MeshLevel::Polygon, {0});
        settings.count = 4;
        settings.offset = {2,0,0};
        REQUIRE_FALSE(edit::RunConstruction(bench.Scope(), MeshLevel::Polygon, Construction::Array, settings).Refused());
        CHECK(bench.Mesh(0).faceCount() == 4);
        CHECK(bench.Mesh(0).vertexCount() == 16);
        REQUIRE(bench.session.Undo());
        bench.Refresh();
        bench.Pick(0, MeshLevel::Polygon, {0});
        settings.autoUV = true;
        REQUIRE_FALSE(edit::RunConstruction(bench.Scope(), MeshLevel::Polygon, Construction::Bevel, settings).Refused());
        CHECK(bench.Mesh(0).faceCount() == 5);
        bench.Refresh();
        CHECK_FALSE(bench.MembersAt(0, {0.1f,0.1f,1}).empty());
        REQUIRE(bench.session.Undo());
    }
}

TEST_CASE("audit BRG-1 (edit half): Bridge with one loop says it needs two, not 'select something'",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3, {0, 0, 0}, {{1, 1}})}));
    bench.PickEdges(0, MeshLevel::Border,
                    {{{1, 1, 0}, {2, 1, 0}}, {{2, 1, 0}, {2, 2, 0}}, {{2, 2, 0}, {1, 2, 0}}, {{1, 2, 0}, {1, 1, 0}}});
    const edit::ToolRefusal r = edit::RunBridge(bench.Scope(), MeshLevel::Border);
    INFO("refusal " << (edit::RefusalKey(r) ? edit::RefusalKey(r) : "none"));
    REQUIRE(r.Refused());
    CHECK(r.model != geom::ModelRefusal::EmptySelection);
}

TEST_CASE("audit BRG-2 (edit half): Bridge with three loops does not say 'different meshes'",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(5, 3, {0, 0, 0}, {{1, 1}, {3, 1}})}));
    std::vector<u32> borders;
    const std::vector<u8>& isBorder = bench.View(0).cast.edgeBorder;
    for (u32 e = 0; e < isBorder.size(); ++e)
        if (isBorder[e])
            borders.push_back(e);
    bench.Pick(0, MeshLevel::Border, borders);
    const edit::ToolRefusal r = edit::RunBridge(bench.Scope(), MeshLevel::Border);
    INFO("refusal " << (edit::RefusalKey(r) ? edit::RefusalKey(r) : "none"));
    REQUIRE(r.Refused());
    CHECK(r.model != geom::ModelRefusal::DifferentMeshes);
}

TEST_CASE("audit WLD-2: the Weld ring's count is what the press makes", "[mesh-audit-edit]") {
    // A 3 x 3 grid whose middle column and row are 0.001 wide: a tiny centre quad.
    Shape grid;
    const f32 at[4] = {0.0f, 1.0f, 1.001f, 2.0f};
    for (u32 y = 0; y < 4; ++y)
        for (u32 x = 0; x < 4; ++x)
            grid.p.push_back(Vector3f{at[x], at[y], 0});
    for (u32 y = 0; y < 3; ++y)
        for (u32 x = 0; x < 3; ++x)
            grid.f.push_back({y * 4 + x, y * 4 + x + 1, (y + 1) * 4 + x + 1, (y + 1) * 4 + x});
    Bench bench(MakeDoc({grid}));
    bench.PickPoints(0, {{1, 1, 0}, {1.001f, 1, 0}, {1.001f, 1.001f, 0}, {1, 1.001f, 0}});
    const edit::WeldCount count = edit::CountWeld(bench.Scope(), MeshLevel::Vertex, 0.01f);
    REQUIRE(count.merging == 4);
    const edit::ToolRefusal r = edit::RunWeld(bench.Scope(), MeshLevel::Vertex, 0.01f);
    INFO("refusal " << (edit::RefusalKey(r) ? edit::RefusalKey(r) : "none"));
    REQUIRE_FALSE(r.Refused());
    std::vector<Vector3f> distinct;
    for (const Vector3f& p :
         bench.Mesh(0).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        if ((p - Vector3f{1.0005f, 1.0005f, 0}).length() < 0.002f &&
            std::none_of(distinct.begin(), distinct.end(), [&](const Vector3f& q) { return (p - q).length() < 1e-6f; }))
            distinct.push_back(p);
    INFO("the ring said " << count.merging << " into " << count.into);
    CHECK(distinct.size() == count.into);
}

TEST_CASE("audit WLD-6: Weld on Snap keeps the moved selection", "[mesh-audit-edit]") {
    SECTION("Vertex level: the welded point and the moved one that landed on nothing") {
        Bench bench(MakeDoc({Grid(3, 3)}));
        bench.PickPoints(0, {{1, 1, 0}, {2, 2, 0}});
        const u32 primary = bench.MembersAt(0, {1, 1, 0}).front();
        edit::MoveDrag drag;
        REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Vertex, drag, 0, primary).Refused());
        edit::MoveTo(bench.session, drag, Matrix44f::translation({-1, 0, 0.5f}), Vector3f{0, 1, 0}, true);
        edit::EndMove(bench.Scope(), drag, true);
        REQUIRE(bench.Mesh(0).vertexCount() == 15); // the primary welded onto (0, 1)
        bench.Refresh();
        bool moved = false;
        for (const u32 v : bench.session.ElementPicks().meshes[0].vertices.Items())
            moved = moved || (PositionOf(bench.Mesh(0), v) - Vector3f{1, 2, 0.5f}).length() < 1e-4f;
        CHECK(moved);
    }
    SECTION("Edge level: the moved edge stays selected") {
        Bench bench(MakeDoc({Grid(3, 3)}));
        bench.PickEdges(0, MeshLevel::Edge, {{{1, 1, 0}, {2, 1, 0}}});
        const u32 primary = bench.MembersAt(0, {1, 1, 0}).front();
        edit::MoveDrag drag;
        REQUIRE_FALSE(edit::BeginMove(bench.Scope(), MeshLevel::Edge, drag, 0, primary).Refused());
        edit::MoveTo(bench.session, drag, Matrix44f::translation({-1, 0, 0}), Vector3f{0, 1, 0}, true);
        edit::EndMove(bench.Scope(), drag, true);
        REQUIRE(bench.Mesh(0).vertexCount() == 15);
        bench.Refresh();
        CHECK(bench.session.ElementPicks().CountAt(MeshLevel::Edge).first > 0);
    }
}

TEST_CASE("audit WLD-7: Weld on Snap while posed welds what meets on screen", "[mesh-audit-edit]") {
    // Two bones: x = 2 rides "B", which the pose lifts by 1; the rest the root.
    wem::Document doc = MakeDoc({Grid(2, 1)});
    u32 lifted = 0;
    {
        edit::EditSession maker(std::move(doc), wem::ProfileId::Wc3Classic);
        Ok(maker, "node_add", R"({"kind":"bone","name":"B"})");
        lifted = maker.Handles().Resolve(edit::HandleKind::Node, "B").index;
        doc = maker.Document();
    }
    wem::Mesh& mesh = doc.models[0].meshes[0];
    const auto at = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    mesh.skin.reset(mesh.vertexCount());
    for (u32 v = 0; v < mesh.vertexCount(); ++v) {
        const geom::Influence one{at[v].x == 2.0f ? lifted : 0u, 1.0f};
        mesh.skin.assignVertex(v, std::span<const geom::Influence>(&one, 1));
    }
    Bench bench(std::move(doc));
    edit::ViewPose pose;
    pose.key = 7;
    pose.skin.assign(bench.Model().nodes.size(), Matrix44f::identity());
    pose.skin[lifted] = Matrix44f::translation({0, 0, 1});
    edit::RefreshOptions options;
    options.prepareNow = true;
    options.pose = &pose;
    edit::RefreshElementViews(bench.session, bench.Views(), bench.offered, options);
    bench.PickPoints(0, {{1, 0, 0}});
    const u32 primary = bench.MembersAt(0, {1, 0, 0}).front();
    edit::ElementScope scope{bench.session, bench.Views(), bench.offered, &pose};
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(scope, MeshLevel::Vertex, drag, 0, primary).Refused());
    // On screen (2, 0, 1) is where "B" shows the corner at rest at (2, 0, 0).
    edit::MoveTo(bench.session, drag, Matrix44f::translation({1, 0, 1}), Vector3f{2, 0, 1}, true);
    edit::EndMove(scope, drag, true);
    CHECK(bench.Mesh(0).vertexCount() == 5);
}

// ============================================================================
// Symmetrize and Make Planar through MCP and at the Mesh level
// ============================================================================

TEST_CASE("audit SYM-6: mesh_symmetrize at the vertex level runs on the vertices where picks",
          "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":5,"name":"Box","at":[3,0,0]})");
    const commands::CommandResult r = Call(
        session, "mesh_symmetrize",
        R"({"mesh":"Box","axis":"x","level":"vertices","where":{"position":{"axis":"x","above":0}}})");
    INFO(r.error);
    CHECK(r.ok);
}

TEST_CASE("audit SYM-9: a Mesh-level Symmetrize acts on the picked meshes alone, as Mirror does",
          "[mesh-audit-edit]") {
    Shape a;
    a.p = {{-1, 0, 0}, {0, 0, 0}, {2, 0, 0}, {-1, 1, 0}, {0, 1, 0}, {2, 1, 0}};
    a.f = {{0, 1, 4, 3}, {1, 2, 5, 4}};
    Shape b = a;
    for (Vector3f& p : b.p)
        p.y += 5.0f;
    Bench bench(MakeDoc({a, b}));
    bench.session.MeshPicks().SetAll({0});
    const Snap before = Take(bench);
    REQUIRE_FALSE(edit::RunSymmetrize(bench.Scope(), MeshLevel::Mesh, edit::SymmetryAbout(0, true)).Refused());
    CHECK(Lowest(bench.Mesh(0)).x == -2.0f);
    CHECK(wem::SameReflected(bench.Mesh(1), before.meshes[1]));
    // And with no mesh picked it refuses, as Mirror does.
    REQUIRE(bench.session.Undo());
    bench.Refresh();
    bench.session.MeshPicks().SetAll({});
    CHECK(edit::RunMirror(bench.Scope(), {0, 0, 0}, {1, 0, 0}, 0, false, false).Refused());
    CHECK(edit::RunSymmetrize(bench.Scope(), MeshLevel::Mesh, edit::SymmetryAbout(0, true)).Refused());
}

TEST_CASE("audit PLN-4: mesh_planar each_part with a normal along Y flattens along Y", "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create",
       R"({"name":"Bent","positions":[[0,0,0],[1,0.5,0],[2,0,0],[0,0,1],[1,0.5,1],[2,0,1]],"faces":[[0,1,4,3],[1,2,5,4]]})");
    const commands::CommandResult r = Call(
        session, "mesh_planar",
        R"({"mesh":"Bent","level":"vertices","where":{"position":{"axis":"z","above":-100}},"each_part":true,"normal":[0,1,0]})");
    INFO(r.error);
    CHECK(r.ok);
    f32 low = 1e30f, high = -1e30f;
    for (const Vector3f& p :
         MeshNamed(session, "Bent").attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex)) {
        low = std::min(low, p.y);
        high = std::max(high, p.y);
    }
    CHECK(high - low < 1e-4f);
}

// ============================================================================
// Create from arrays (CRM)
// ============================================================================

TEST_CASE("audit CRM-1: per-position UVs land on their own vertices whatever corner a face starts at",
          "[mesh-audit-edit]") {
    edit::NewModelSpec spec;
    edit::EditSession session(edit::NewModelDocument(spec), spec.profile);
    edit::ElementViews views;
    std::vector<u8> offered;
    edit::MeshArrays arrays;
    arrays.positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
    arrays.faces = {{1, 2, 3, 0}};
    arrays.uvs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const edit::CreateMeshOutcome made = edit::RunCreateMesh({session, views, offered}, arrays, 60.0f * kDeg);
    REQUIRE(made.error.empty());
    const wem::Mesh mesh = Built(session.Document().models[0].meshes[made.mesh]);
    const auto uv = mesh.attributes.get<const Vector2f>(geom::names::uv(0), geom::Domain::Halfedge);
    const auto at = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    REQUIRE_FALSE(uv.empty());
    for (const geom::HalfedgeId h : mesh.topology().fh(geom::FaceId(0))) {
        const Vector3f p = at[mesh.topology().from(h).value()];
        INFO("corner at " << p.x << " " << p.y << ": uv " << uv[h.index()].x << " " << uv[h.index()].y);
        CHECK(uv[h.index()].x == p.x);
        CHECK(uv[h.index()].y == p.y);
    }
}

TEST_CASE("audit CRM-2: mesh_create refuses to bind to a node that is not a bone", "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    Ok(session, "node_add", R"({"kind":"helper","name":"Helper"})");
    const commands::CommandResult r = Call(
        session, "mesh_create", R"({"name":"Tri","positions":[[0,0,0],[1,0,0],[0,1,0]],"faces":[[0,1,2]],"bone":"Helper"})");
    INFO(r.text);
    CHECK_FALSE(r.ok);
}

TEST_CASE("audit CRM-3: a mesh from arrays refuses a NaN position and a zero normal", "[mesh-audit-edit]") {
    edit::NewModelSpec spec;
    edit::EditSession session(edit::NewModelDocument(spec), spec.profile);
    edit::ElementViews views;
    std::vector<u8> offered;
    edit::MeshArrays nan;
    nan.positions = {{0, 0, 0}, {1, 0, 0}, {0, std::nanf(""), 0}};
    nan.faces = {{0, 1, 2}};
    const edit::CreateMeshOutcome a = edit::RunCreateMesh({session, views, offered}, nan, 60.0f * kDeg);
    CHECK((!a.error.empty() || a.refusal.Refused()));
    edit::MeshArrays zero;
    zero.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    zero.faces = {{0, 1, 2}};
    zero.normals = {{0, 0, 0}, {0, 0, 1}, {0, 0, 1}};
    const edit::CreateMeshOutcome b = edit::RunCreateMesh({session, views, offered}, zero, 60.0f * kDeg);
    bool finite = true;
    if (b.error.empty() && !b.refusal.Refused())
        for (const Vector3f& n : session.Document().models[0].meshes[b.mesh].attributes.get<const Vector3f>(
                 geom::names::kNormal, geom::Domain::Halfedge))
            finite = finite && std::isfinite(n.x) && std::isfinite(n.y) && std::isfinite(n.z) && n.length() > 0.5f;
    CHECK(((!b.error.empty() || b.refusal.Refused()) || finite));
}

// ============================================================================
// The caddy's fields (CHF-7)
// ============================================================================

TEST_CASE("audit CHF-7: Chamfer's Segments at the Edge level is a built field", "[mesh-audit-edit]") {
    bool found = false;
    for (const edit::ToolField& field : edit::FieldsOf(edit::ToolId::Chamfer, MeshLevel::Edge, edit::ElementTools{}))
        if (field.param == edit::ToolParam::ChamferSegments) {
            found = true;
            CHECK(field.built);
        }
    CHECK(found);
}

// ============================================================================
// MCP (MCP-1 to MCP-4, JP-2)
// ============================================================================

TEST_CASE("audit MCP-1: select at the borders level takes a picked edge's whole loop", "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    Ok(session, "mesh_delete", R"({"mesh":"Box","where":{"normal":{"dir":[0,0,1],"within_deg":5}}})");
    const commands::CommandResult r =
        Ok(session, "select", R"({"target":"borders","mesh":"Box","where":{"nearest":{"point":[0,-10,10]}}})");
    f64 matched = 0;
    for (usize i = 0; i < r.data.arrayOf("meshes").size(); ++i)
        matched += r.data.arrayOf("meshes").at(i).numberOf("matched");
    CHECK(matched == 4);
}

TEST_CASE("audit MCP-2: an MCP op under the user's open preview settles it at the user's amount",
          "[mesh-audit-edit]") {
    Bench bench(MakeDoc({Grid(3, 3)}));
    bench.PickFaces(0, {{1.5f, 1.5f, 0}});
    REQUIRE_FALSE(edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon, geom::ExtrudeType::Group).Refused());
    edit::SetLiveAmount(bench.session, 0.5f);
    const commands::CommandResult r = Call(bench.session, "mesh_extrude", R"({"amount":2})");
    INFO(r.text << r.error);
    REQUIRE(r.ok);
    bool half = false;
    f32 top = -1e30f;
    for (const Vector3f& p : bench.Mesh(0).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex)) {
        half = half || std::abs(p.z - 0.5f) < 1e-4f;
        top = std::max(top, p.z);
    }
    CHECK(half);         // the user's extrusion stands, at the user's amount
    CHECK(top == 2.5f);  // and the agent's went on from it
    // A call that fails before it runs leaves the user's preview alone.
    bench.Refresh();
    bench.PickFaces(0, {{1.5f, 1.5f, 2.5f}});
    REQUIRE_FALSE(edit::BeginExtrude(bench.Scope(), MeshLevel::Polygon, geom::ExtrudeType::Group).Refused());
    edit::SetLiveAmount(bench.session, 0.25f);
    CHECK_FALSE(Call(bench.session, "mesh_inset", "{}").ok); // no amount
    bool kept = bench.session.HasLive();
    for (const Vector3f& p : bench.Mesh(0).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        kept = kept || std::abs(p.z - 2.75f) < 1e-4f;
    CHECK(kept);
}

TEST_CASE("audit MCP-3: an op leaves the user's level, and one Undo takes its where and its edit back",
          "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    session.SetLevel(MeshLevel::Polygon);
    const std::vector<u8> bytes = wem::ReflectBytes(session.Document());
    const edit::ElementSelections picks = session.ElementPicks();
    Ok(session, "mesh_delete", R"({"mesh":"Box","level":"vertices","where":{"position":{"axis":"z","above":9}}})");
    CHECK(session.Level() == MeshLevel::Polygon);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == bytes);
    CHECK(SamePicks(session.ElementPicks(), picks));
}

TEST_CASE("audit MCP-4: the element tools the panel has are reachable over MCP", "[mesh-audit-edit]") {
    // The verbs the panel has and no command reaches (named as the rest are).
    // The Mesh level's form is `mesh_edit` (MSH-10), not the name this guessed.
    for (const char* name : {"mesh_cut", "mesh_target_weld", "mesh_turn", "mesh_edit_triangulation",
                             "mesh_insert_vertex", "mesh_edit"}) {
        INFO("command " << name);
        CHECK(commands::Registry().Get(name) != nullptr);
    }
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    const commands::CommandResult dup = Call(session, "mesh_duplicate", R"({"mesh":"Box","level":"meshes"})");
    INFO("mesh-level duplicate: " << dup.error);
    CHECK(dup.ok);
}

TEST_CASE("audit MCP-4: the click tools run over MCP at a point", "[mesh-audit-edit]") {
    const auto strip = [] {
        edit::EditSession session = NewSession();
        Ok(session, "mesh_create",
           R"({"name":"Strip","positions":[[0,0,0],[1,0,0],[2,0,0],[0,1,0],[1,1,0],[2,1,0]],"faces":[[0,1,4,3],[1,2,5,4]]})");
        return session;
    };
    const auto ran = [](edit::EditSession& session, const char* command, const std::string& args) {
        const commands::CommandResult r = Call(session, command, args);
        INFO(command << ": " << r.error << r.text);
        CHECK(r.ok);
        return MeshNamed(session, "Strip");
    };
    {
        edit::EditSession session = strip();
        CHECK(ran(session, "mesh_insert_vertex", R"({"near":[0.5,0,0]})").vertexCount() == 7);
    }
    {
        edit::EditSession session = strip();
        CHECK(ran(session, "mesh_cut", R"({"from":[0.5,0,0],"to":[0.5,1,0]})").faceCount() == 3);
    }
    {
        edit::EditSession session = strip();
        CHECK(ran(session, "mesh_target_weld", R"({"from":[0,1,0],"onto":[0,0,0]})").vertexCount() == 5);
    }
    {
        edit::EditSession session = strip();
        ran(session, "mesh_turn", R"({"near":[0.5,0.5,0]})");
    }
}

TEST_CASE("audit JP-2: mesh_to_quads and mesh_to_polygons take flagged", "[mesh-audit-edit]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    Ok(session, "mesh_triangulate", R"({"mesh":"Box"})");
    const commands::CommandResult quads = Call(session, "mesh_to_quads", R"({"mesh":"Box","flagged":false})");
    INFO("to_quads: " << quads.error);
    CHECK(quads.ok);
    const commands::CommandResult polygons = Call(session, "mesh_to_polygons", R"({"mesh":"Box","flagged":false})");
    INFO("to_polygons: " << polygons.error);
    CHECK(polygons.ok);
}

TEST_CASE("audit DIV-1: Divide splits every selected edge, so no part of it fails silently", "[mesh-audit-edit]") {
    // `SplitEdge` refuses only a dead edge, so a partial Divide has no input
    // that reaches it; this locks the whole one.
    Bench bench(MakeDoc({Grid(2, 2), Grid(1, 1, {10, 0, 0})}));
    bench.PickEdges(0, MeshLevel::Edge, {{{0, 0, 0}, {1, 0, 0}}, {{1, 1, 0}, {1, 2, 0}}});
    bench.PickEdges(1, MeshLevel::Edge, {{{10, 0, 0}, {11, 0, 0}}});
    const Snap before = Take(bench);
    REQUIRE_FALSE(edit::RunDivide(bench.Scope(), MeshLevel::Edge, 3).Refused());
    CHECK(bench.Mesh(0).vertexCount() == 9 + 4);
    CHECK(bench.Mesh(1).vertexCount() == 4 + 2);
    CheckOneStep(bench, before);
}
