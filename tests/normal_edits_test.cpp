// ============================================================================
// The Normals workspace's commands (EDIT_MODE_NORMALS_PLAN.md N3-N5): Hard,
// Soft and Group at each level, Auto smooth, Reshade all, the normals set by
// hand and the tangents, each one journal entry with the first write in it, a
// command with nothing to do journalling nothing, a border between two meshes
// shading as one, and Check's rows. Headless: a session over a new document.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/commands/element_offer.h"
#include "edit/element_selection.h"
#include "edit/mesh_stats.h"
#include "edit/model_create.h"
#include "edit/normal_edits.h"
#include "edit/normals_wheel_commands.h"
#include "localization.h"
#include "mcp/command_batch.h"

#include <whiteout/models/wem/geometry/shading.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

edit::EditSession NewSession() {
    i18n::Localizer::instance().load(WDX_LANG_DIR);
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    spec.name = "normals";
    return edit::EditSession(edit::NewModelDocument(spec), spec.profile);
}

commands::CommandResult Call(edit::EditSession& session, const char* command, const std::string& args) {
    const commands::CommandSpec* spec = commands::Registry().Get(command);
    REQUIRE(spec != nullptr);
    json::ParseResult parsed = json::Parse(args);
    INFO(args);
    REQUIRE(parsed.ok());
    return mcp::RunGrouped(session, *spec, *parsed.value, std::string("MCP: ") + command);
}

commands::CommandResult Ok(edit::EditSession& session, const char* command, const std::string& args) {
    commands::CommandResult r = Call(session, command, args);
    INFO(command << " " << args << ": " << r.error);
    REQUIRE(r.ok);
    return r;
}

std::vector<u8> Bytes(const edit::EditSession& session) {
    return wem::ReflectBytes(session.Document());
}

const wem::Mesh& MeshNamed(const edit::EditSession& session, const char* handle) {
    const edit::HandleTable::Lookup found = session.Handles().Resolve(edit::HandleKind::Mesh, handle);
    INFO(found.error);
    REQUIRE(found.Found());
    return session.Document().models[session.ModelIndex()].meshes[found.index];
}

/// What `validate_normals` says of the document: the numbers every test reads.
struct Shading {
    f64 hardEdges = 0;
    f64 groups = 0;
    f64 custom = 0;
    f64 problems = 0;
    commands::CommandResult result;

    f64 Row(const char* row) const {
        const json::Value* rows = result.data.find("rows");
        REQUIRE(rows != nullptr);
        const json::Value* found = rows->find(row);
        REQUIRE(found != nullptr);
        return found->numberOf("count", -1);
    }
};

Shading ShadingOf(edit::EditSession& session) {
    Shading out;
    out.result = Ok(session, "validate_normals", "{}");
    out.hardEdges = out.result.data.numberOf("hard_edges", -1);
    out.groups = out.result.data.numberOf("groups", -1);
    out.custom = out.result.data.numberOf("custom_normals", -1);
    out.problems = out.result.data.numberOf("problems", -1);
    return out;
}

const char* kTop = R"({"normal":{"dir":[0,0,1],"within_deg":5}})";
/// A sphere's cap: the fan of triangles round its pole.
const char* kCap = R"({"normal":{"dir":[0,0,1],"within_deg":30}})";
const char* kTopVertices = R"({"position":{"axis":"z","above":9}})";

} // namespace

TEST_CASE("Hard and Soft run at every level, each one Undo", "[normals][commands]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    CHECK(ShadingOf(session).hardEdges == 12);
    const std::vector<u8> made = Bytes(session);

    // Vertices: every edge at them. The top's four corners: its four edges
    // and the four uprights.
    Ok(session, "mesh_soft", std::string(R"({"mesh":"Box","level":"vertices","where":)") + kTopVertices + "}");
    CHECK(ShadingOf(session).hardEdges == 4);
    CHECK(ShadingOf(session).groups == 1); // the top and the four sides; the bottom alone
    // Polygons, hard: every edge of them, so the top shades flat again.
    Ok(session, "mesh_hard", std::string(R"({"mesh":"Box","level":"faces","where":)") + kTop + "}");
    CHECK(ShadingOf(session).hardEdges == 8);
    // The mesh: every edge.
    Ok(session, "mesh_hard", R"({"mesh":"Box","level":"meshes"})");
    CHECK(ShadingOf(session).hardEdges == 12);
    Ok(session, "mesh_soft", R"({"mesh":"Box","level":"meshes"})");
    CHECK(ShadingOf(session).hardEdges == 0);

    // Each was one step, the first with the mesh's first write in it.
    CHECK(geom::shading::IsAdopted(MeshNamed(session, "Box")));
    for (int i = 0; i < 4; ++i)
        REQUIRE(session.Undo());
    CHECK(Bytes(session) == made);
    CHECK_FALSE(geom::shading::IsAdopted(MeshNamed(session, "Box")));
}

TEST_CASE("A command with nothing to do journals nothing and adopts nothing", "[normals][commands]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"cylinder","size":10,"sides":12,"name":"Can"})");
    const std::vector<u8> made = Bytes(session);
    const usize entries = session.JournalSize();
    // As it was made, a cylinder is already what the default 60 degrees gives.
    const commands::CommandResult r = Call(session, "normals_auto_smooth", R"({"mesh":"Can"})");
    CHECK_FALSE(r.ok);
    CHECK(r.error.find("already") != std::string::npos);
    CHECK(session.JournalSize() == entries);
    CHECK(Bytes(session) == made);
    CHECK_FALSE(geom::shading::IsAdopted(MeshNamed(session, "Can")));
    // Group with nothing selected says what it needs.
    const commands::CommandResult group = Call(session, "normals_group", R"({"mesh":"Can"})");
    CHECK_FALSE(group.ok);
    CHECK(group.error.find("Select polygons") != std::string::npos);
    CHECK(Bytes(session) == made);
}

TEST_CASE("W1: a faceted model smooths at the angle, and a first write is one Undo", "[normals][commands]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"cylinder","size":10,"sides":12,"name":"Can"})");
    // Faceted, as an earlier build left every moved mesh: every edge hard.
    Ok(session, "mesh_hard", R"({"mesh":"Can","level":"meshes"})");
    CHECK(ShadingOf(session).hardEdges == 36);
    const std::vector<u8> faceted = Bytes(session);
    const u32 facetedVertices = edit::WrittenVertices(session.Document(), session.ModelIndex(), std::vector<u32>{0},
                                                      wem::ProfileId::Wc3Classic);

    const commands::CommandResult smoothed = Ok(session, "normals_auto_smooth", R"({"mesh":"Can"})");
    INFO(smoothed.text);
    CHECK(smoothed.text.find("60") != std::string::npos);
    CHECK(smoothed.data.numberOf("hard_edges", -1) == 24); // the two rims
    CHECK(ShadingOf(session).groups == 1);
    CHECK(smoothed.data.numberOf("file_vertices", -1) < facetedVertices);
    // 20 degrees: the sides too, which meet at 30.
    Ok(session, "normals_auto_smooth", R"({"mesh":"Can","angle_deg":20})");
    CHECK(ShadingOf(session).hardEdges == 36);
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(Bytes(session) == faceted);
}

TEST_CASE("The angle's preview names the edges Auto smooth would leave hard, and writes nothing",
          "[normals][commands]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"cylinder","size":10,"sides":12,"name":"Can"})");
    Ok(session, "mesh_hard", R"({"mesh":"Can","level":"meshes"})");
    const std::vector<u8> before = Bytes(session);
    edit::ElementViews views;
    commands::CommandContext context{session, &views};
    commands::Offer offer(context, {0});
    std::vector<std::vector<u32>> hard;
    REQUIRE(edit::PreviewAutoSmooth(offer.Scope(), edit::MeshLevel::Mesh, {.angleDeg = 60.0f}, hard));
    REQUIRE(hard.size() == 1);
    CHECK(hard[0].size() == 24); // the two rims, as W1 has it
    REQUIRE(edit::PreviewAutoSmooth(offer.Scope(), edit::MeshLevel::Mesh, {.angleDeg = 20.0f}, hard));
    CHECK(hard[0].size() == 36);
    CHECK(Bytes(session) == before);
}

TEST_CASE("W3: Group makes the selected polygons one smooth group", "[normals][commands]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    // The top and the +x side.
    const commands::CommandResult grouped = Ok(
        session, "normals_group",
        R"({"mesh":"Box","where":{"any":[{"normal":{"dir":[0,0,1],"within_deg":5}},{"normal":{"dir":[1,0,0],"within_deg":5}}]}})");
    INFO(grouped.text);
    CHECK(grouped.text.find("Grouped 2 polygons") != std::string::npos);
    CHECK(grouped.data.numberOf("hard_edges", -1) == 11);
    CHECK(grouped.data.numberOf("groups", -1) == 1);
    // Again: it is one group already.
    CHECK_FALSE(Call(session, "normals_group", R"({"mesh":"Box"})").ok);
}

TEST_CASE("W9: Reshade all starts a model over", "[normals][commands]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"sphere","size":10,"sides":16,"segments":8,"name":"Ball"})");
    Ok(session, "mesh_hard", R"({"mesh":"Ball","level":"meshes"})");
    Ok(session, "normals_keep", std::string(R"({"mesh":"Ball","where":)") + kCap + "}");
    CHECK(ShadingOf(session).custom > 0);
    const commands::CommandResult again = Ok(session, "normals_reshade_all", R"({"mesh":"Ball"})");
    INFO(again.text);
    CHECK(again.data.numberOf("hard_edges", -1) == 0);
    CHECK(again.data.numberOf("custom_normals", -1) == 0);
    CHECK(again.data.numberOf("groups", -1) == 1);
}

TEST_CASE("A border between two meshes shades as one when it is soft", "[normals][commands]") {
    edit::EditSession session = NewSession();
    // A roof in two meshes, as a material border would cut it: they meet
    // along x = 1, each with a column of vertices of its own there.
    Ok(session, "mesh_create",
       R"({"name":"Left","positions":[[0,0,0],[1,0,1],[1,1,1],[0,1,0]],"faces":[[0,1,2,3]]})");
    Ok(session, "mesh_create",
       R"({"name":"Right","positions":[[1,0,1],[2,0,0],[2,1,0],[1,1,1]],"faces":[[0,1,2,3]]})");
    const auto ridge = [&](const char* mesh) {
        const wem::Mesh& held = MeshNamed(session, mesh);
        wem::Mesh copy = held;
        REQUIRE(copy.ensureConnectivity().ok());
        const wem::Mesh& built = copy;
        const auto positions = built.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto normals = built.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
        for (const geom::HalfedgeId h : built.topology().fh(geom::FaceId(0)))
            if (std::abs(positions[built.topology().from(h).index()].x - 1.0f) < 1e-4f)
                return normals[h.index()];
        FAIL("no corner on the ridge");
        return Vector3f{};
    };
    // Each mesh shades to its own border until they are told otherwise.
    CHECK((ridge("Left") - ridge("Right")).length() > 0.5f);

    const char* onRidge = R"("level":"edges","where":{"nearest":{"point":[1,0.5,1]}})";
    const std::string both = std::string(R"({"mesh":["Left","Right"],)") + onRidge + "}";
    const commands::CommandResult soft = Ok(session, "mesh_soft", both);
    INFO(soft.text);
    CHECK((ridge("Left") - ridge("Right")).length() < 1e-5f);
    CHECK(std::abs(ridge("Left").z - 1.0f) < 1e-5f); // straight up: the mean of the two slopes
    CHECK(ShadingOf(session).hardEdges == 0);

    Ok(session, "mesh_hard", both);
    CHECK((ridge("Left") - ridge("Right")).length() > 0.5f);
    CHECK(ShadingOf(session).hardEdges == 1); // one edge, in two meshes
}

TEST_CASE("Normals set by hand are custom, and Reset takes them back", "[normals][commands]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"sphere","size":10,"sides":16,"segments":8,"name":"Ball"})");
    const std::vector<u8> made = Bytes(session);
    const std::string top = std::string(R"({"mesh":"Ball","where":)") + kCap;

    const commands::CommandResult aimed = Ok(session, "normals_aim", top + R"(,"point":[0,0,-100]})");
    INFO(aimed.text);
    const f64 custom = aimed.data.numberOf("custom_normals", -1);
    CHECK(custom > 0);
    // Away from a point far below: straight up, near enough.
    {
        wem::Mesh copy = MeshNamed(session, "Ball");
        REQUIRE(copy.ensureConnectivity().ok());
        const wem::Mesh& built = copy;
        const auto normals = built.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
        const auto marked = built.attributes.get<const u8>(geom::names::kNormalCustom, geom::Domain::Halfedge);
        u32 seen = 0;
        for (usize h = 0; h < marked.size(); ++h) {
            if (marked[h] == 0)
                continue;
            ++seen;
            CHECK(normals[h].z > 0.99f);
        }
        CHECK(seen == custom);
    }
    // A smoothing command elsewhere leaves them; one on their own fans
    // re-derives them.
    Ok(session, "mesh_hard", R"({"mesh":"Ball","level":"faces","where":{"normal":{"dir":[0,0,-1],"within_deg":30}}})");
    CHECK(ShadingOf(session).custom == custom);
    Ok(session, "mesh_hard", top + R"(,"level":"faces"})");
    CHECK(ShadingOf(session).custom == 0);
    REQUIRE(session.Undo());
    CHECK(ShadingOf(session).custom == custom);

    Ok(session, "normals_rotate", top + R"(,"rotate":[90,0,0]})");
    Ok(session, "normals_paste", top + R"(,"normal":[0,0,2]})");
    Ok(session, "normals_favor", top + "}");
    CHECK(ShadingOf(session).custom >= custom);
    Ok(session, "normals_reset", R"({"mesh":"Ball","level":"meshes"})");
    CHECK(ShadingOf(session).custom == 0);
    CHECK(ShadingOf(session).Row("facing_backwards") == 0);
    while (session.CanUndo() && Bytes(session) != made)
        session.Undo();
    CHECK(Bytes(session) == made);
}

TEST_CASE("GN5: a custom normal turns with its face in the Mesh workspace", "[normals][commands]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"sphere","size":10,"sides":16,"segments":8,"name":"Ball"})");
    const std::string top = std::string(R"({"mesh":"Ball","where":)") + kCap;
    const f64 custom = Ok(session, "normals_aim", top + R"(,"point":[0,0,-100000]})").data.numberOf("custom_normals", -1);
    REQUIRE(custom > 0);

    // Each custom corner by where its vertex is, so it is found after the move.
    const auto customNormals = [&]() {
        wem::Mesh copy = MeshNamed(session, "Ball");
        REQUIRE(copy.ensureConnectivity().ok());
        const wem::Mesh& built = copy;
        const auto normals = built.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
        const auto marked = built.attributes.get<const u8>(geom::names::kNormalCustom, geom::Domain::Halfedge);
        std::vector<Vector3f> out;
        for (usize h = 0; h < marked.size() && h < normals.size(); ++h)
            if (marked[h] != 0)
                out.push_back(normals[h]);
        return out;
    };
    for (const Vector3f& n : customNormals())
        CHECK(n.z > 0.999f);

    // The whole ball a quarter turn about X: up becomes -Y or +Y, and which
    // is the move's to say, so the test reads it off an ordinary corner.
    const char* kEveryVertex = R"("where":{"position":{"axis":"z","above":-100000}})";
    Ok(session, "transform",
       std::string(R"({"target":"vertices","mesh":"Ball",)") + kEveryVertex + R"(,"rotate":[90,0,0],"pivot":"origin"})");
    const std::vector<Vector3f> turned = customNormals();
    CHECK(turned.size() == custom);
    for (const Vector3f& n : turned) {
        INFO(n.x << " " << n.y << " " << n.z);
        CHECK(std::fabs(n.z) < 0.01f);
        CHECK(std::fabs(n.x) < 0.01f);
        CHECK(std::fabs(std::fabs(n.y) - 1.0f) < 0.001f);
    }
    // They all turned one way, and the way the faces did: outward still.
    CHECK(ShadingOf(session).Row("facing_backwards") == 0);
    // One Undo puts each back as it was aimed.
    REQUIRE(session.Undo());
    for (const Vector3f& n : customNormals())
        CHECK(n.z > 0.999f);
}

TEST_CASE("The wheel dims an entry exactly where its command refuses for want of a selection",
          "[normals][commands][wheel]") {
    using W = edit::NormalsWheelCommand;
    struct Level {
        const char* name;
        edit::MeshLevel level;
        const char* where; ///< What selects something at it, on the ball.
    };
    const Level kLevels[] = {
        {"vertices", edit::MeshLevel::Vertex, R"({"position":{"axis":"z","above":3}})"},
        {"edges", edit::MeshLevel::Edge, R"({"position":{"axis":"z","above":3}})"},
        {"faces", edit::MeshLevel::Polygon, kCap},
        {"meshes", edit::MeshLevel::Mesh, nullptr},
    };
    struct Verb {
        W wheel;
        const char* command;
        u32 levels; ///< A bit a `kLevels` row the command's schema takes.
    };
    const Verb kVerbs[] = {
        {W::Hard, "mesh_hard", 0b1111},     {W::Soft, "mesh_soft", 0b1111},   {W::Reset, "normals_reset", 0b1111},
        {W::Keep, "normals_keep", 0b1111},  {W::Group, "normals_group", 0b1100}, {W::Favor, "normals_favor", 0b0100},
        {W::AutoSmooth, "normals_auto_smooth", 0b1111},
    };
    u32 dim = 0, lit = 0;
    for (const Verb& verb : kVerbs)
        for (u32 l = 0; l < 4; ++l) {
            if (!(verb.levels & (1u << l)))
                continue;
            for (const bool picked : {false, true}) {
                if (picked && !kLevels[l].where)
                    continue;
                // A ball each time: nothing on it is hard, grouped or custom yet.
                edit::EditSession session = NewSession();
                Ok(session, "mesh_create", R"({"primitive":"sphere","size":10,"sides":16,"segments":8,"name":"Ball"})");
                std::string args = std::string(R"({"mesh":"Ball","level":")") + kLevels[l].name + "\"";
                if (picked)
                    args += std::string(R"(,"where":)") + kLevels[l].where;
                args += "}";
                const commands::CommandResult r = Call(session, verb.command, args);
                INFO(verb.command << " " << args << ": " << (r.ok ? r.text : r.error));
                // Which of the two sentences it was refused with, if either: "nothing
                // to change" is a different answer, and not the wheel's to give.
                const auto says = [&](const char* key) { return !r.ok && r.error.find(i18n::tr(key)) != std::string::npos; };
                const char* said = says("edit.normals.refused.polygons")                                        ? "edit.normals.refused.polygons"
                                   : says("edit.normals.refused.empty") || says("edit.mesh.refused.empty_selection") ? "edit.normals.refused.empty"
                                                                                                                 : "";
                edit::NormalsWheelState state;
                state.level = kLevels[l].level;
                state.selection = picked;
                const char* wheel = edit::NormalsWheelRefusal(verb.wheel, state);
                CHECK(std::string(wheel ? wheel : "") == said);
                (wheel ? dim : lit) += 1;
            }
        }
    // Both answers were met, or the comparison compared nothing.
    CHECK(dim >= 6);
    CHECK(lit >= 20);
}

TEST_CASE("Tangents are built where a mesh has none, and a rebuild that changes nothing says so",
          "[normals][commands]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"sphere","size":10,"sides":16,"segments":8,"name":"Ball"})");
    CHECK_FALSE(MeshNamed(session, "Ball").attributes.has(geom::names::kTangent, geom::Domain::Halfedge));
    // The one command builds what is missing: no mesh has to have tangents first.
    const commands::CommandResult built = Ok(session, "tangents_rebuild", R"({"mesh":"Ball"})");
    INFO(built.text);
    CHECK(built.text.find("Built tangents for 1 meshes") != std::string::npos);
    CHECK(MeshNamed(session, "Ball").attributes.has(geom::names::kTangent, geom::Domain::Halfedge));
    CHECK(ShadingOf(session).Row("tangents_broken") == 0);
    CHECK(ShadingOf(session).Row("tangents_mirrored") == 0);
    // With none missing it rebuilds, and they are what a rebuild gives:
    // nothing to journal.
    const usize entries = session.JournalSize();
    const commands::CommandResult same = Call(session, "tangents_rebuild", R"({"mesh":"Ball"})");
    CHECK_FALSE(same.ok);
    CHECK(same.error.find(i18n::tr("edit.normals.refused.tangents_same")) != std::string::npos);
    CHECK_FALSE(Call(session, "tangents_rebuild", R"({"mesh":"Ball","build_missing":true})").ok);
    CHECK(session.JournalSize() == entries);

    // A model that lacks a few: those are built and the rest left as they are.
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    const auto held =
        MeshNamed(session, "Ball").attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
    const std::vector<Vector4f> before(held.begin(), held.end());
    const commands::CommandResult few = Ok(session, "tangents_rebuild", "{}");
    INFO(few.text);
    CHECK(few.text.find("Built tangents for 1 meshes") != std::string::npos);
    CHECK(MeshNamed(session, "Box").attributes.has(geom::names::kTangent, geom::Domain::Halfedge));
    const auto after =
        MeshNamed(session, "Ball").attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
    REQUIRE(after.size() == before.size());
    for (usize i = 0; i < before.size(); ++i)
        CHECK((before[i].x == after[i].x && before[i].y == after[i].y && before[i].z == after[i].z &&
               before[i].w == after[i].w));
    // One undo takes the build back.
    REQUIRE(session.Undo());
    CHECK_FALSE(MeshNamed(session, "Box").attributes.has(geom::names::kTangent, geom::Domain::Halfedge));
}

TEST_CASE("validate_normals reports the rows, and a clean primitive has no problem", "[normals][commands]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    const Shading clean = ShadingOf(session);
    CHECK(clean.result.data.boolOf("ok", false));
    CHECK(clean.problems == 0);
    for (const char* row : {"broken", "seams", "inside_out", "tangents_missing", "tangents_broken", "tangents_mirrored",
                            "faint_hard_edges", "facing_backwards", "custom"})
        CHECK(clean.Row(row) == 0);
    // A cube wound inward is inside out, and the row's advice names the fix.
    Ok(session, "mesh_create",
       R"({"name":"Inside","positions":[[-10,-10,-10],[10,-10,-10],[10,10,-10],[-10,10,-10],[-10,-10,10],[10,-10,10],[10,10,10],[-10,10,10]],
           "faces":[[0,1,2,3],[7,6,5,4],[4,5,1,0],[5,6,2,1],[6,7,3,2],[7,4,0,3]]})");
    const Shading inward = ShadingOf(session);
    CHECK_FALSE(inward.result.data.boolOf("ok", true));
    CHECK(inward.Row("inside_out") == 6);
    CHECK(inward.result.text.find("mesh_flip") != std::string::npos);
}
