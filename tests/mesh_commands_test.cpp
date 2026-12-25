// ============================================================================
// The modelling commands an agent calls (MCP_SERVER_PLAN.md G-M2 items 3-4):
// selection by query on primitives, every mesh_op taken back whole by one
// Undo, refusals in the editor's English, stale element ids refused, and a
// mesh from arrays with its bad index named. Headless: a session over a new
// document, no device.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/element_selection.h"
#include "edit/mesh_stats.h"
#include "edit/model_create.h"
#include "edit/soft_selection.h"
#include "localization.h"
#include "mcp/command_batch.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>
#include <string>
#include <tuple>

using namespace whiteout;
using namespace whiteout::flakes;
using Catch::Approx;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

edit::EditSession NewSession() {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    spec.name = "agent";
    return edit::EditSession(edit::NewModelDocument(spec), spec.profile);
}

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

std::vector<u8> Bytes(const edit::EditSession& session) {
    return wem::ReflectBytes(session.Document());
}

const wem::Mesh& MeshNamed(const edit::EditSession& session, const char* handle) {
    const edit::HandleTable::Lookup found = session.Handles().Resolve(edit::HandleKind::Mesh, handle);
    INFO(found.error);
    REQUIRE(found.Found());
    return session.Document().models[session.ModelIndex()].meshes[found.index];
}

/// How many elements the last `select` matched.
f64 Matched(const commands::CommandResult& r) {
    f64 total = 0;
    const json::Value& meshes = r.data.arrayOf("meshes");
    for (usize i = 0; i < meshes.size(); ++i)
        total += meshes.at(i).numberOf("matched");
    return total;
}

/// A UV result's Check rows.
const json::Value& Rows(const commands::CommandResult& r) {
    const json::Value* rows = r.data.find("rows");
    REQUIRE(rows != nullptr);
    REQUIRE(rows->isObject());
    return *rows;
}

const char* kTop = R"({"normal":{"dir":[0,0,1],"within_deg":5}})";

} // namespace

TEST_CASE("A box's faces by normal: exactly one faces +Z", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    const commands::CommandResult made = Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    CHECK(made.data.stringOf("mesh") == "Box");
    CHECK(MeshNamed(session, "Box").faceCount() == 6);
    const commands::CommandResult top =
        Ok(session, "select", std::string(R"({"target":"faces","mesh":"Box","where":)") + kTop + "}");
    CHECK(Matched(top) == 1);
    // Sides: four faces whose normal is level.
    const commands::CommandResult sides = Ok(
        session, "select",
        R"({"target":"faces","mesh":"Box","where":{"not":{"any":[{"normal":{"dir":[0,0,1],"within_deg":5}},{"normal":{"dir":[0,0,-1],"within_deg":5}}]}}})");
    CHECK(Matched(sides) == 4);
    // The top's four corners are eight points' worth of nothing: one point each.
    const commands::CommandResult corners =
        Ok(session, "select", R"({"target":"vertices","mesh":"Box","where":{"position":{"axis":"z","above":9}}})");
    CHECK(Matched(corners) >= 4);
    const commands::CommandResult nearest =
        Ok(session, "select", R"({"target":"faces","mesh":"Box","where":{"nearest":{"point":[30,0,0]}}})");
    CHECK(Matched(nearest) == 1);
    // One Undo puts the selection before the last select back: the four sides,
    // which the vertex-level select in between left alone.
    REQUIRE(session.Undo());
    CHECK(session.ElementPicks().CountAt(edit::MeshLevel::Polygon).first == 4);
}

TEST_CASE("mesh_create: a primitive binds whole to the bone named", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    Ok(session, "node_add", R"({"kind":"bone","name":"First"})");
    Ok(session, "node_add", R"({"kind":"bone","name":"Second","parent":"First","position":[0,0,20]})");
    const u32 second = session.Handles().Resolve(edit::HandleKind::Node, "Second").index;
    const std::vector<u8> before = Bytes(session);
    Ok(session, "mesh_create", R"({"primitive":"box","size":4,"name":"Box","bone":"Second"})");
    const wem::Mesh& box = MeshNamed(session, "Box");
    REQUIRE(box.skin.vertexCount() == box.vertexCount());
    for (u32 v = 0; v < box.vertexCount(); ++v) {
        INFO("vertex " << v);
        REQUIRE(box.skin.forVertex(v).size() == 1u);
        CHECK(box.skin.forVertex(v)[0].bone == second);
    }
    // The bind is part of the one step that made it.
    REQUIRE(session.Undo());
    CHECK(Bytes(session) == before);
}

TEST_CASE("Each mesh_op on a primitive undoes in one step", "[mcp][mesh]") {
    struct Case {
        const char* primitive;
        const char* command;
        std::string args;
    };
    const std::string top = std::string(R"("where":)") + kTop;
    const std::string topEdges = R"("level":"edges","where":{"all":[{"position":{"axis":"z","above":9}},{"border":false}]})";
    const Case cases[] = {
        {"box", "mesh_extrude", "{" + top + R"(,"amount":5,"auto_uv":true})"},
        {"box", "mesh_polygon_bevel", "{" + top + R"(,"height":2,"inset":1})"},
        {"box", "mesh_array", "{" + top + R"(,"count":3,"offset":[12,0,0]})"},
        {"box", "mesh_extrude", "{" + topEdges + R"(,"amount":2})"},
        {"box", "mesh_extrude",
         "{" + topEdges + R"(,"amount":2,"type":"by_edge","end":"point","angle_deg":30,"wall_uvs":"automatic"})"},
        {"box", "mesh_inset", "{" + top + R"(,"amount":2})"},
        {"box", "mesh_inset", "{" + topEdges + R"(,"amount":2})"},
        {"box", "mesh_inset", "{" + topEdges + R"(,"amount":1,"side":"both","segments":2,"depth":0.5})"},
        {"plane", "mesh_inset", R"({"level":"borders","where":{"border":true},"amount":1})"},
        {"box", "mesh_lattice", "{" + topEdges + R"(,"moves":[{"point":[0,0,0],"by":[0,0,2]}]})"},
        {"box", "mesh_poke", "{" + top + R"(,"height":3})"},
        {"box", "mesh_poke",
         "{" + top + R"(,"height":3,"segments":3,"taper":0.5,"twist_deg":45,"bend_deg":30,"offset":[2,0,0]})"},
        {"box", "mesh_extrude", "{" + top + R"(,"amount":5,"wall_uvs":"automatic"})"},
        {"box", "mesh_chamfer", "{" + topEdges + R"(,"amount":1})"},
        {"box", "mesh_bevel", "{" + topEdges + R"(,"amount":1,"segments":3})"},
        {"box", "mesh_delete", "{" + top + "}"},
        {"box", "mesh_flip", "{" + top + "}"},
        {"box", "mesh_soft", "{" + topEdges + "}"},
        {"box", "mesh_divide", "{" + topEdges + R"(,"segments":3})"},
        {"box", "mesh_loop_segment",
         R"({"segments":2,"where":{"position":{"axis":"z","above":-9,"below":9}}})"},
        {"box", "mesh_slice", R"({"axis":"z","origin":[0,0,2]})"},
        {"box", "mesh_triangulate", "{}"},
        {"box", "mesh_relax", R"({"level":"vertices","where":{"position":{"axis":"z","above":9}},"strength":0.2})"},
        {"plane", "mesh_solidify", R"({"where":{"position":{"axis":"z","above":-1}},"thickness":1})"},
        {"plane", "mesh_solidify",
         R"({"where":{"position":{"axis":"z","above":-1}},"thickness":1,"side":"both","even":false})"},
        {"box", "mesh_relax",
         R"({"level":"vertices","where":{"position":{"axis":"z","above":9}},"kind":"keep_volume","iterations":3})"},
        {"box", "mesh_circularize",
         R"({"level":"faces","where":{"position":{"axis":"z","above":9}},"axis":"z","radius":8})"},
        {"cylinder", "mesh_circularize",
         R"({"level":"faces","where":{"position":{"axis":"z","above":9}},"direction":[0,1,4],"fit":"outside","one_axis":true})"},
        {"box", "mesh_detach", "{" + top + R"(,"to":"new_mesh"})"},
        {"box", "mesh_duplicate", "{" + top + "}"},
        {"box", "mesh_collapse", R"({"level":"vertices","where":{"position":{"axis":"z","above":9}}})"},
        {"box", "mesh_mirror", R"({"axis":"x","copy":true})"},
        {"cylinder", "mesh_loop_cut", R"({"near":[10,0,0]})"},
        {"box", "mesh_subdivide", "{}"},
        {"box", "mesh_subdivide", R"({"scheme":"linear","levels":2})"},
        {"sphere", "mesh_smooth", R"({"iterations":3,"scheme":"taubin"})"},
        {"plane", "mesh_hinge", R"({"where":{"nearest":{"point":[5,5,0]}},"angle_deg":30,"hinge_near":[10,5,0]})"},
    };
    for (const Case& c : cases) {
        edit::EditSession session = NewSession();
        const std::string create = std::string(R"({"name":"Shape","size":10,"segments":2,"primitive":")") +
                                   c.primitive + "\"}";
        Ok(session, "mesh_create", create);
        const std::vector<u8> before = Bytes(session);
        std::string args = c.args;
        args.insert(1, R"("mesh":"Shape")" + std::string(args.size() > 2 ? "," : ""));
        const commands::CommandResult r = Ok(session, c.command, args);
        INFO(c.command << ": " << r.text);
        const std::vector<u8> after = Bytes(session);
        CHECK(after != before);
        REQUIRE(session.Undo());
        CHECK(Bytes(session) == before);
        REQUIRE(session.Redo());
        CHECK(Bytes(session) == after);
    }
}

TEST_CASE("mesh_symmetrize takes several planes, or wedges round an axis", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"segments":2,"name":"Box"})");
    const auto count = [&] { return MeshNamed(session, "Box").faceCount(); };
    Ok(session, "mesh_symmetrize", R"({"mesh":"Box","axes":["x","-y"]})");
    CHECK(count() % 4 == 0);
    Ok(session, "mesh_symmetrize", R"({"mesh":"Box","radial":{"axis":"z","count":3},"uvs":"offset","weld":0.01})");
    CHECK(count() % 6 == 0);
    CHECK_FALSE(Call(session, "mesh_symmetrize", R"({"mesh":"Box","axes":["x","-x"]})").ok);
    CHECK_FALSE(Call(session, "mesh_symmetrize", R"({"mesh":"Box","radial":{"count":1}})").ok);
    CHECK_FALSE(Call(session, "mesh_symmetrize", R"({"mesh":"Box","radial":{"start":[0,0,1]}})").ok);
    Ok(session, "mesh_symmetry", R"({"mesh":"Box","radial":{"count":4}})");
    Ok(session, "mesh_symmetry", R"({"mesh":"Box","on":false})");
}

TEST_CASE("mesh_symmetry: an edit after it lands on both sides, until it is off", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"segments":2,"name":"Box"})");
    const std::vector<u8> before = Bytes(session);
    Ok(session, "mesh_symmetry", R"({"mesh":"Box","axis":"x"})");
    const std::string right = R"({"mesh":"Box","where":{"normal":{"dir":[1,0,0]}},"amount":5})";
    Ok(session, "mesh_extrude", right);
    CHECK(MeshNamed(session, "Box").bounds.maximum.x == 15.0f); // from 10, half the box each way
    CHECK(MeshNamed(session, "Box").bounds.minimum.x == -15.0f);
    // The mirrored side follows: it is not edited itself.
    const commands::CommandResult copy =
        Call(session, "mesh_extrude", R"({"mesh":"Box","where":{"normal":{"dir":[-1,0,0]}},"amount":5})");
    CHECK_FALSE(copy.ok);
    CHECK(copy.error.find("Live Symmetry") != std::string::npos);
    Ok(session, "mesh_symmetry", R"({"mesh":"Box","on":false})");
    Ok(session, "mesh_extrude", right);
    CHECK(MeshNamed(session, "Box").bounds.maximum.x == 20.0f);
    CHECK(MeshNamed(session, "Box").bounds.minimum.x == -15.0f);
    while (Bytes(session) != before)
        REQUIRE(session.Undo());
}

TEST_CASE("An extrude grows the box by its walls and selects the new top", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    const commands::CommandResult r =
        Ok(session, "mesh_extrude", std::string(R"({"mesh":"Box","where":)") + kTop + R"(,"amount":5})");
    CHECK(MeshNamed(session, "Box").faceCount() == 10);
    CHECK(MeshNamed(session, "Box").bounds.maximum.z == 15.0f);
    CHECK(session.ElementPicks().CountAt(edit::MeshLevel::Polygon).first == 1);
    CHECK(r.text.find("6 -> 10 faces") != std::string::npos);
}

TEST_CASE("Extrude on a border rolls, closes and stands up as it is told", "[mcp][mesh]") {
    // A box without its top: a rim of four edges, upright walls under it.
    const auto opened = [] {
        edit::EditSession session = NewSession();
        Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
        Ok(session, "mesh_delete", std::string(R"({"mesh":"Box","where":)") + kTop + "}");
        return session;
    };
    const std::string rim = R"("mesh":"Box","level":"borders","where":{"border":true},"amount":4)";
    {
        edit::EditSession session = opened();
        const Vector3f top = MeshNamed(session, "Box").bounds.maximum;
        // The rim runs on up the walls, and a cap closes it.
        Ok(session, "mesh_extrude", "{" + rim + R"(,"end":"cap","segments":2})");
        CHECK(MeshNamed(session, "Box").faceCount() == 5 + 8 + 1);
        CHECK(MeshNamed(session, "Box").bounds.maximum.z == Approx(top.z + 4.0f));
        // No border is left there to hold.
        CHECK(session.ElementPicks().CountAt(edit::MeshLevel::Border).first == 0);
    }
    {
        edit::EditSession session = opened();
        const Vector3f top = MeshNamed(session, "Box").bounds.maximum;
        // Turned a right angle off the walls, up their own normals: a brim.
        Ok(session, "mesh_extrude", "{" + rim + R"(,"angle_deg":90,"even_thickness":true})");
        CHECK(MeshNamed(session, "Box").bounds.maximum.z == Approx(top.z));
        CHECK(MeshNamed(session, "Box").bounds.maximum.x == Approx(top.x + 4.0f));
    }
    edit::EditSession session = opened();
    const std::vector<u8> before = Bytes(session);
    // What shapes a strip is refused on faces, by name, and changes nothing.
    const commands::CommandResult faces =
        Call(session, "mesh_extrude", R"({"mesh":"Box","where":{"normal":{"dir":[1,0,0]}},"amount":2,"curl_deg":90})");
    REQUIRE_FALSE(faces.ok);
    CHECK(faces.error.find("curl_deg") != std::string::npos);
    const commands::CommandResult both =
        Call(session, "mesh_extrude", "{" + rim + R"(,"angle_deg":90,"direction":[0,0,1]})");
    REQUIRE_FALSE(both.ok);
    CHECK(both.error.find("direction") != std::string::npos);
    const commands::CommandResult type = Call(session, "mesh_extrude", "{" + rim + R"(,"type":"by_polygon"})");
    REQUIRE_FALSE(type.ok);
    CHECK(type.error.find("by_edge") != std::string::npos);
}

TEST_CASE("Loop on a cut 12-sided cylinder selects its 12 edges", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    // [radius, radius, height] (PRM-6): 20 tall, z -10 to 10.
    Ok(session, "mesh_create", R"({"primitive":"cylinder","size":[10,10,20],"sides":12,"name":"Can"})");
    CHECK(MeshNamed(session, "Can").faceCount() == 14);
    Ok(session, "mesh_loop_cut", R"({"mesh":"Can","near":[10,0,0]})");
    CHECK(MeshNamed(session, "Can").faceCount() == 26);
    // The new ring's edge from 0 to 30 degrees, at the cut's height.
    const commands::CommandResult ring =
        Ok(session, "select", R"({"target":"edges","mesh":"Can","where":{"loop":{"near":[9.33,2.5,0]}}})");
    CHECK(Matched(ring) == 12);
    // ring {near} on an upright edge walks across the band: 12 of them.
    const commands::CommandResult across =
        Ok(session, "select", R"({"target":"edges","mesh":"Can","where":{"ring":{"near":[10,0,5]}}})");
    CHECK(Matched(across) == 12);
}

TEST_CASE("A stale topology_rev is refused, a fresh one runs", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    const commands::CommandResult first =
        Ok(session, "select", std::string(R"({"target":"faces","mesh":"Box","where":)") + kTop + "}");
    const u32 rev = static_cast<u32>(first.data.arrayOf("meshes").at(0).numberOf("topology_rev"));
    const u32 id = first.data.arrayOf("meshes").at(0).arrayOf("ids").at(0).asU32();
    Ok(session, "select",
       R"({"target":"faces","mesh":"Box","topology_rev":)" + std::to_string(rev) + R"(,"where":{"ids":[)" +
           std::to_string(id) + "]}}");
    Ok(session, "mesh_extrude", std::string(R"({"mesh":"Box","where":)") + kTop + R"(,"amount":5})");
    const commands::CommandResult stale =
        Call(session, "select",
             R"({"target":"faces","mesh":"Box","topology_rev":)" + std::to_string(rev) + R"(,"where":{"ids":[)" +
                 std::to_string(id) + "]}}");
    REQUIRE_FALSE(stale.ok);
    CHECK(stale.error.find("stale") != std::string::npos);
    const commands::CommandResult past =
        Call(session, "select", R"({"target":"faces","mesh":"Box","where":{"ids":[999]}})");
    REQUIRE_FALSE(past.ok);
    CHECK(past.error.find("999") != std::string::npos);
}

TEST_CASE("A refusal reads in the editor's English and changes nothing", "[mcp][mesh]") {
    i18n::Localizer::instance().load(WDX_LANG_DIR, {}, "de");
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    const std::vector<u8> before = Bytes(session);
    // Nothing selected: the editor's own sentence, in English though the UI is German.
    const commands::CommandResult r = Call(session, "mesh_delete", R"({"mesh":"Box"})");
    REQUIRE_FALSE(r.ok);
    CHECK(r.error.find("Select something first.") != std::string::npos);
    CHECK(Bytes(session) == before);
    // A closed box has no border to cap.
    const commands::CommandResult cap = Call(session, "mesh_cap", R"({"mesh":"Box"})");
    REQUIRE_FALSE(cap.ok);
    CHECK(Bytes(session) == before);
    // A level the op does not run on is named.
    const commands::CommandResult level = Call(session, "mesh_poke", R"({"mesh":"Box","level":"edges"})");
    REQUIRE_FALSE(level.ok);
    CHECK(level.error.find("faces") != std::string::npos);
    // Inset's choices for polygons mean nothing along edges, nor the other way.
    const commands::CommandResult outset = Call(
        session, "mesh_inset",
        R"({"mesh":"Box","level":"edges","where":{"position":{"axis":"z","above":4}},"amount":1,"outset":true})");
    REQUIRE_FALSE(outset.ok);
    CHECK(outset.error.find("outset") != std::string::npos);
    const commands::CommandResult side = Call(
        session, "mesh_inset", R"({"mesh":"Box","where":{"normal":{"dir":[0,0,1]}},"amount":1,"side":"both"})");
    REQUIRE_FALSE(side.ok);
    CHECK(side.error.find("side") != std::string::npos);
    i18n::Localizer::instance().load(WDX_LANG_DIR);
}

TEST_CASE("A mesh from arrays welds its corners; a bad index is named", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    // A cube as six separate quads: 24 positions, every corner its own.
    std::string positions;
    std::string faces;
    const f32 s = 10.0f;
    const f32 corners[8][3] = {{-s, -s, -s}, {s, -s, -s}, {s, s, -s}, {-s, s, -s},
                               {-s, -s, s},  {s, -s, s},  {s, s, s},  {-s, s, s}};
    const u32 quads[6][4] = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
    u32 next = 0;
    for (const auto& quad : quads) {
        faces += std::string(faces.empty() ? "" : ",") + "[";
        for (u32 c = 0; c < 4; ++c) {
            const f32* p = corners[quad[c]];
            positions += std::string(positions.empty() ? "" : ",") + "[" + std::to_string(p[0]) + "," +
                         std::to_string(p[1]) + "," + std::to_string(p[2]) + "]";
            faces += (c ? "," : "") + std::to_string(next++);
        }
        faces += "]";
    }
    const commands::CommandResult made =
        Ok(session, "mesh_create", R"({"name":"Crate","positions":[)" + positions + R"(],"faces":[)" + faces + "]}");
    const wem::Mesh& crate = MeshNamed(session, "Crate");
    CHECK(crate.faceCount() == 6);
    CHECK(crate.vertexCount() <= 24);
    CHECK(made.data.numberOf("welded") > 0);
    // One Undo takes it away.
    const usize meshes = session.Document().models[0].meshes.size();
    REQUIRE(session.Undo());
    CHECK(session.Document().models[0].meshes.size() == meshes - 1);

    const commands::CommandResult bad = Call(
        session, "mesh_create", R"({"positions":[[0,0,0],[1,0,0],[0,1,0]],"faces":[[0,1,2],[0,2,7]]})");
    REQUIRE_FALSE(bad.ok);
    CHECK(bad.error.find("faces[1][2] is 7") != std::string::npos);
    CHECK(session.Document().models[0].meshes.size() == meshes - 1);

    // Redone, it is one closed part that passes validate.
    REQUIRE(session.Redo());
    const commands::CommandResult checked = Ok(session, "validate_mesh", R"({"mesh":"Crate"})");
    INFO(checked.text);
    CHECK(checked.data.boolOf("ok"));
    const json::Value& row = checked.data.arrayOf("meshes").at(0);
    CHECK(row.numberOf("open_edges") == 0);
    CHECK(row.numberOf("non_manifold_edges") == 0);
    CHECK(row.numberOf("parts") == 1);
}

TEST_CASE("mesh_bevel rounds a box's rim; a lathe turns a closed vase", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    const commands::CommandResult rim = Ok(
        session, "mesh_bevel",
        R"({"mesh":"Box","level":"edges","where":{"all":[{"position":{"axis":"z","above":9}},{"border":false}]},"amount":2,"segments":3})");
    // Six faces and the rim's four edges, three strips each; the corners'
    // strips meet along a shared chain, so no patch.
    CHECK(MeshNamed(session, "Box").faceCount() == 18);
    CHECK(MeshNamed(session, "Box").vertexCount() == 20);
    CHECK(rim.data.numberOf("amount", 0) == 2.0);
    const commands::CommandResult box = Ok(session, "mesh_info", R"({"mesh":"Box"})");
    CHECK(box.data.arrayOf("meshes").at(0).numberOf("open_edges", -1) == 0);

    // A pole below, three bands, a cap on top; placed at its `at`.
    const commands::CommandResult vase = Ok(
        session, "mesh_create",
        R"({"primitive":"lathe","name":"Vase","profile":[[0,0],[6,0],[9,8],[4,16],[5,20]],"sides":10,"at":[30,0,0]})");
    CHECK(MeshNamed(session, "Vase").faceCount() == 10 + 30 + 1);
    const json::Value* bounds = vase.data.find("made") ? vase.data.find("made")->find("bounds") : nullptr;
    REQUIRE(bounds != nullptr);
    CHECK(bounds->find("max")->at(2).asF32() == 20.0f);
    CHECK(bounds->find("min")->at(0).asF32() > 20.9f);
    CHECK(bounds->find("max")->at(0).asF32() < 39.1f);
    CHECK(Ok(session, "mesh_info", R"({"mesh":"Vase"})").data.arrayOf("meshes").at(0).numberOf("open_edges", -1) == 0);
    // About X: the profile's height runs along +X.
    const commands::CommandResult barrel =
        Ok(session, "mesh_create", R"({"primitive":"lathe","name":"Barrel","profile":[[4,0],[5,5],[4,10]],"axis":"x"})");
    const json::Value* along = barrel.data.find("made")->find("bounds");
    CHECK(along->find("max")->at(0).asF32() == 10.0f);
    CHECK(along->find("min")->at(0).asF32() == 0.0f);
    // A pinch on the axis is refused and named, and nothing is made.
    const usize meshes = session.Document().models[session.ModelIndex()].meshes.size();
    const commands::CommandResult pinch =
        Call(session, "mesh_create", R"({"primitive":"lathe","profile":[[5,0],[0,5],[5,10]]})");
    CHECK_FALSE(pinch.ok);
    CHECK(pinch.error.find("touches the axis") != std::string::npos);
    CHECK(session.Document().models[session.ModelIndex()].meshes.size() == meshes);
}

TEST_CASE("A mesh whose file stored no extent reads the box round its points", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box","at":[30,0,0]})");
    // As a Reforged geoset reads: all zeros.
    wem::Model& model = session.Document().models[session.ModelIndex()];
    for (wem::Mesh& mesh : model.meshes)
        if (mesh.name == "Box")
            mesh.bounds = {};
    const commands::CommandResult listed = Ok(session, "scene_query", R"({"kind":"meshes","fields":["handle","bounds"]})");
    const json::Value* bounds = listed.data.arrayOf("items").at(listed.data.arrayOf("items").size() - 1).find("bounds");
    REQUIRE(bounds != nullptr);
    // A box of size 10 reaches ten each way from where it is put.
    CHECK(bounds->find("min")->at(0).asF32() == 20.0f);
    CHECK(bounds->find("max")->at(0).asF32() == 40.0f);
    const commands::CommandResult info = Ok(session, "mesh_info", R"({"mesh":"Box"})");
    const json::Value* read = info.data.arrayOf("meshes").at(0).find("bounds");
    REQUIRE(read != nullptr);
    CHECK(read->find("max")->at(2).asF32() - read->find("min")->at(2).asF32() == 20.0f);
}

TEST_CASE("mesh_info and validate read a box with a hole", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    const commands::CommandResult closed = Ok(session, "mesh_info", R"({"mesh":"Box"})");
    const json::Value& before = closed.data.arrayOf("meshes").at(0);
    CHECK(before.numberOf("faces") == 6);
    CHECK(before.numberOf("quads") == 6);
    CHECK(before.numberOf("open_edges") == 0);
    CHECK(before.numberOf("parts") == 1);
    Ok(session, "mesh_delete", std::string(R"({"mesh":"Box","where":)") + kTop + "}");
    const commands::CommandResult open = Ok(session, "validate_mesh", R"({"mesh":"Box"})");
    CHECK(open.data.arrayOf("meshes").at(0).numberOf("open_edges") == 4);
    CHECK(open.data.numberOf("warnings") >= 1);
    // Cap closes it again.
    Ok(session, "mesh_cap", R"({"mesh":"Box","where":{"border":true}})");
    CHECK(Ok(session, "mesh_info", R"({"mesh":"Box"})").data.arrayOf("meshes").at(0).numberOf("open_edges") == 0);
}

TEST_CASE("uv_unwrap asks before replacing a placed map, then lays one with no overlaps", "[mcp][uv]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    // The box comes with each side on the whole square: six islands stacked,
    // which Check counts as a stack, not an overlap.
    const commands::CommandResult stacked = Ok(session, "validate_uv", R"({"mesh":"Box"})");
    CHECK(Rows(stacked).find("overlapping") != nullptr);
    const commands::CommandResult asked = Call(session, "uv_unwrap", R"({"mesh":"Box"})");
    REQUIRE_FALSE(asked.ok);
    CHECK(asked.error.find("replace") != std::string::npos);
    const std::vector<u8> before = Bytes(session);
    const commands::CommandResult laid = Ok(session, "uv_unwrap", R"({"mesh":"Box","replace":true})");
    INFO(laid.text);
    CHECK(Rows(laid).numberOf("overlapping", -1) == 0);
    CHECK(Rows(laid).numberOf("outside", -1) == 0);
    // One Undo, as every call.
    REQUIRE(session.Undo());
    CHECK(Bytes(session) == before);
    // Seams by angle, Unwrap and Pack: the same result by the other road.
    const commands::CommandResult seams = Ok(session, "uv_unwrap", R"({"mesh":"Box","method":"seams"})");
    INFO(seams.text);
    CHECK(Rows(seams).numberOf("overlapping", -1) == 0);
}

TEST_CASE("mesh_normals turns an inside-out mesh to face out, one Undo", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    // A cube wound inward: each quad's corners clockwise seen from outside.
    Ok(session, "mesh_create",
       R"({"name":"Inside","positions":[[-10,-10,-10],[10,-10,-10],[10,10,-10],[-10,10,-10],[-10,-10,10],[10,-10,10],[10,10,10],[-10,10,10]],
           "faces":[[0,1,2,3],[7,6,5,4],[4,5,1,0],[5,6,2,1],[6,7,3,2],[7,4,0,3]]})");
    const std::vector<u8> before = Bytes(session);
    const commands::CommandResult r = Ok(session, "mesh_normals", R"({"mesh":"Inside"})");
    INFO(r.text);
    CHECK(Bytes(session) != before);
    // Turned once, a second call has nothing left to turn but re-shades alike.
    const std::vector<u8> turned = Bytes(session);
    Ok(session, "mesh_normals", R"({"mesh":"Inside"})");
    CHECK(Bytes(session) == turned);
    REQUIRE(session.Undo());
    CHECK(Bytes(session) == before);
}

// ---- What every Mesh edit writes (EDIT_MODE_NORMALS_PLAN.md N0) -----------------
// A move re-shades what it moved. While a recompute shaded flat, each of these
// wrote a vertex per corner and no test said so.

namespace {

/// The vertices the file gets for every mesh of the model.
u32 Written(const edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<u32> all(model.meshes.size());
    std::iota(all.begin(), all.end(), 0u);
    return edit::WrittenVertices(session.Document(), session.ModelIndex(), all, wem::ProfileId::Wc3Classic);
}

/// The (vertex, UV) pairs @p source's corners hold, and with @p normals the
/// normals too: what a mesh writes when nothing else parts its corners.
u32 CornerValues(const wem::Mesh& source, bool normals) {
    wem::Mesh mesh = source;
    REQUIRE(mesh.ensureConnectivity().ok());
    const wem::Mesh& built = mesh;
    const auto uv = built.attributes.get<const Vector2f>(wem::geom::names::uv(0), wem::geom::Domain::Halfedge);
    const auto normal =
        built.attributes.get<const Vector3f>(wem::geom::names::kNormal, wem::geom::Domain::Halfedge);
    std::set<std::tuple<u32, f32, f32, f32, f32, f32>> seen;
    for (u32 f = 0; f < built.faceCount(); ++f)
        for (const wem::geom::HalfedgeId h : built.topology().fh(wem::geom::FaceId(f))) {
            const Vector3f n = normals ? normal[h.index()] : Vector3f{};
            seen.emplace(static_cast<u32>(built.topology().from(h).index()), uv[h.index()].x, uv[h.index()].y, n.x,
                         n.y, n.z);
        }
    return static_cast<u32>(seen.size());
}

const char* kEveryVertex = R"("where":{"position":{"axis":"z","above":-100000}})";

} // namespace

TEST_CASE("The Statistics section's numbers are of the meshes named, as they are written", "[mesh]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    Ok(session, "mesh_create", R"({"primitive":"sphere","size":10,"sides":16,"segments":8,"name":"Ball"})");
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 last = static_cast<u32>(model.meshes.size()) - 1;
    for (const std::vector<u32>& meshes : {std::vector<u32>{0}, std::vector<u32>{last}, std::vector<u32>{0, last}}) {
        const auto numbers = edit::LatestMeshNumbers(session, meshes);
        REQUIRE(numbers.fresh);
        CHECK(numbers->stats.triangles == edit::CountMeshes(model, meshes, false).triangles);
        CHECK(numbers->written ==
              edit::WrittenVertices(session.Document(), session.ModelIndex(), meshes, session.DrawnProfile()));
        CHECK(numbers->written > 0);
    }
    // Held by a drag, none is counted: the last ones stand, and are not these meshes'.
    CHECK_FALSE(edit::LatestMeshNumbers(session, {0}, /*held=*/true).fresh);
}

TEST_CASE("transform says how many vertices it moved", "[mcp][mesh][normals]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    const commands::CommandResult r = Ok(
        session, "transform", std::string(R"({"target":"faces","mesh":"Box","where":)") + kTop + R"(,"translate":[0,0,5]})");
    INFO(r.text);
    CHECK(r.data.numberOf("moved_vertices", -1) == 4);
    CHECK(r.text.find("Moved 4 vertices") != std::string::npos);
}

TEST_CASE("A sphere writes one vertex a point and UV, moved or not", "[mcp][mesh][normals]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"sphere","size":10,"sides":16,"segments":8,"name":"Ball"})");
    const u32 points = CornerValues(MeshNamed(session, "Ball"), false);
    CHECK(Written(session) == points);
    // Smooth all round: the normals part no corner the UVs do not.
    CHECK(CornerValues(MeshNamed(session, "Ball"), true) == points);

    const commands::CommandResult moved = Ok(
        session, "transform", std::string(R"({"target":"vertices","mesh":"Ball",)") + kEveryVertex + R"(,"translate":[3,0,0]})");
    CHECK(moved.data.numberOf("moved_vertices", -1) == MeshNamed(session, "Ball").vertexCount());
    CHECK(Written(session) == points);
    CHECK(CornerValues(MeshNamed(session, "Ball"), true) == points);
}

TEST_CASE("A cylinder's rims stay hard through a move, and its side smooth", "[mcp][mesh][normals]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"cylinder","size":10,"sides":12,"name":"Can"})");
    const u32 made = Written(session);
    // Two rings of twelve, each point once for the side and once for its cap,
    // and the side's UV seam once more at each end: not a vertex per corner (96).
    CHECK(made == 50);
    Ok(session, "transform",
       R"({"target":"vertices","mesh":"Can","where":{"position":{"axis":"z","above":0}},"translate":[0,0,4]})");
    CHECK(Written(session) == made);
    // Reshaped, not only moved: the flags hold where an angle would not.
    Ok(session, "transform",
       R"({"target":"vertices","mesh":"Can","where":{"position":{"axis":"z","above":0}},"scale":[0.2,0.2,1]})");
    CHECK(Written(session) == made);
}

TEST_CASE("mesh_normals states its angle as hard edges that a later move keeps", "[mcp][mesh][normals]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"cylinder","size":10,"sides":12,"name":"Can"})");
    const u32 made = Written(session);
    // At 20 degrees every side edge is hard too (the sides meet at 30).
    Ok(session, "mesh_normals", R"({"mesh":"Can","angle_deg":20})");
    const u32 faceted = Written(session);
    CHECK(faceted > made);
    Ok(session, "transform",
       std::string(R"({"target":"vertices","mesh":"Can",)") + kEveryVertex + R"(,"translate":[1,0,0]})");
    CHECK(Written(session) == faceted);
    // And back, by the default angle.
    Ok(session, "mesh_normals", R"({"mesh":"Can"})");
    CHECK(Written(session) == made);
}

TEST_CASE("transform moves the selected faces about their centre", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    const std::vector<u8> before = Bytes(session);
    Ok(session, "transform",
       std::string(R"({"target":"faces","mesh":"Box","where":)") + kTop + R"(,"translate":[0,0,5]})");
    CHECK(MeshNamed(session, "Box").bounds.maximum.z == 15.0f);
    CHECK(MeshNamed(session, "Box").faceCount() == 6);
    Ok(session, "transform", std::string(R"({"target":"faces","mesh":"Box","where":)") + kTop + R"(,"scale":0.5})");
    CHECK(MeshNamed(session, "Box").bounds.maximum.z == 15.0f);
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(Bytes(session) == before);
}

TEST_CASE("transform takes what is near along by soft alone, whatever the panel is set to", "[mcp][mesh][soft]") {
    edit::EditSession session = NewSession();
    // Sixteen quads, 5 a side: the middle point has four edges, and four quads
    // whose far corners are 7 off.
    Ok(session, "mesh_create", R"({"primitive":"plane","size":10,"segments":4,"name":"Sheet"})");
    const std::string one =
        R"({"target":"vertices","mesh":"Sheet","where":{"nearest":{"point":[0,0,0],"count":1}},"translate":[0,0,4])";
    // The user's own soft selection is on: a script does not see it.
    edit::SoftSelection& panel = session.State<edit::SoftSelection>();
    panel.on = true;
    panel.radius = 100.0f;
    CHECK(Ok(session, "transform", one + "}").data.numberOf("moved_vertices", -1) == 1);
    REQUIRE(session.Undo());

    const auto moved = [&](const char* soft) {
        const f64 count =
            Ok(session, "transform", one + ",\"soft\":" + soft + "}").data.numberOf("moved_vertices", -1);
        REQUIRE(session.Undo());
        return count;
    };
    CHECK(moved(R"({"radius":6})") == 5);
    // Over every quad, not only across the diagonal it is drawn with.
    CHECK(moved(R"({"radius":8})") == 9);
    CHECK(moved(R"({"radius":40,"falloff":"root"})") == 25);
    // Counted in edges, a diagonal is none.
    CHECK(moved(R"({"edges":1})") == 5);
    CHECK(moved(R"({"edges":2,"falloff":"constant"})") == 13);

    CHECK_FALSE(Call(session, "transform", one + R"(,"soft":{"falloff":"smooth"}})").ok);
    CHECK_FALSE(Call(session, "transform", one + R"(,"soft":{"radius":3,"falloff":"steep"}})").ok);
}

TEST_CASE("mesh_clip takes the faces where picks; mesh_paste brings them in, one Undo", "[mcp][mesh][clipboard]") {
    edit::EditSession session = NewSession();
    Ok(session, "node_add", R"({"kind":"bone","name":"Root"})");
    Ok(session, "node_add", R"({"kind":"bone","name":"Arm","parent":"Root","position":[0,0,20]})");
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"segments":2,"name":"Box","bone":"Arm"})");
    const u32 arm = session.Handles().Resolve(edit::HandleKind::Node, "Arm").index;
    const u32 boxFaces = MeshNamed(session, "Box").faceCount();
    const commands::CommandResult clip =
        Ok(session, "mesh_clip", std::string(R"({"mesh":"Box","where":)") + kTop + "}");
    const u32 top = static_cast<u32>(clip.data.numberOf("faces"));
    CHECK(top > 0);
    CHECK(top < boxFaces);

    // Back home: a mesh of the top alone, on the same bone, no node added.
    const std::vector<u8> before = Bytes(session);
    const usize nodes = session.Nodes()->size();
    Ok(session, "mesh_paste", "{}");
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    REQUIRE(model.meshes.size() == 2);
    const wem::Mesh& pasted = model.meshes.back();
    CHECK(pasted.faceCount() == top);
    CHECK(session.Nodes()->size() == nodes);
    for (u32 v = 0; v < pasted.vertexCount(); ++v) {
        REQUIRE(pasted.skin.forVertex(v).size() == 1u);
        CHECK(pasted.skin.forVertex(v)[0].bone == arm);
    }
    REQUIRE(session.Undo());
    CHECK(Bytes(session) == before);

    // Into another model, each way of skinning it, each one Undo.
    struct Case {
        const char* bones;
        usize nodes;     ///< The other model's after: its first bone and Arm, plus.
        const char* on;  ///< The bone the faces ride; the last one made when none.
    };
    for (const Case& c : {Case{"new_bone", 3, nullptr}, Case{"copy", 4, "Arm01"}, Case{"assign", 2, "Arm"}}) {
        INFO(c.bones);
        edit::EditSession other = NewSession();
        Ok(other, "node_add", R"({"kind":"bone","name":"Arm","position":[5,0,0]})");
        const std::vector<u8> was = Bytes(other);
        const commands::CommandResult r = Ok(other, "mesh_paste", std::string(R"({"bones":")") + c.bones + "\"}");
        const wem::Model& m = other.Document().models[other.ModelIndex()];
        REQUIRE(m.meshes.size() == 1);
        CHECK(m.meshes.front().faceCount() == top);
        CHECK(other.Nodes()->size() == c.nodes);
        const u32 on = c.on ? other.Handles().Resolve(edit::HandleKind::Node, c.on).index : other.Nodes()->size() - 1;
        for (u32 v = 0; v < m.meshes.front().vertexCount(); ++v) {
            REQUIRE(m.meshes.front().skin.forVertex(v).size() == 1u);
            CHECK(m.meshes.front().skin.forVertex(v)[0].bone == on);
        }
        REQUIRE(other.Undo());
        CHECK(Bytes(other) == was);
    }
}

namespace {

/// A box's six quads, every corner its own position, from @p low to @p high:
/// two boxes that touch share corners only by place.
void BoxArrays(const Vector3f& low, const Vector3f& high, std::string& positions, std::string& faces, u32& next) {
    const f32 x[2] = {low.x, high.x}, y[2] = {low.y, high.y}, z[2] = {low.z, high.z};
    const u32 corners[8][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
    const u32 quads[6][4] = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
    for (const auto& quad : quads) {
        faces += std::string(faces.empty() ? "" : ",") + "[";
        for (u32 c = 0; c < 4; ++c) {
            const u32* at = corners[quad[c]];
            positions += std::string(positions.empty() ? "" : ",") + "[" + std::to_string(x[at[0]]) + "," +
                         std::to_string(y[at[1]]) + "," + std::to_string(z[at[2]]) + "]";
            faces += (c ? "," : "") + std::to_string(next++);
        }
        faces += "]";
    }
}

/// A copy: the row outlives the result it came from.
json::Value MeshRow(const commands::CommandResult& checked) {
    const json::Value& rows = checked.data.arrayOf("meshes");
    REQUIRE(rows.size() == 1);
    return rows.at(0);
}

constexpr const char* kAll = R"("where":{"position":{"axis":"z","above":-1000}})";

} // namespace

TEST_CASE("mesh_create shells keep touching boxes apart; validate says where a weld went wrong", "[mcp][mesh]") {
    std::string positions, faces;
    u32 next = 0;
    BoxArrays({0, 0, 0}, {1, 1, 1}, positions, faces, next);
    BoxArrays({1, 0, 0}, {2, 1, 1}, positions, faces, next);
    const std::string arrays = R"("positions":[)" + positions + R"(],"faces":[)" + faces + "]";

    // Welded as one: the shared square's edges carry four faces each.
    edit::EditSession welded = NewSession();
    Ok(welded, "mesh_create", R"({"name":"Pair",)" + arrays + "}");
    const commands::CommandResult bad = Ok(welded, "validate_mesh", R"({"mesh":"Pair"})");
    const json::Value& badRow = MeshRow(bad);
    CHECK(badRow.numberOf("non_manifold_edges") > 0);
    const json::Value& where = badRow.arrayOf("non_manifold_at");
    REQUIRE(where.size() == static_cast<usize>(badRow.numberOf("non_manifold_edges")));
    for (usize i = 0; i < where.size(); ++i) {
        CHECK(where.at(i).arrayOf("from").at(0).asNumber(0) == 1.0);
        CHECK(where.at(i).arrayOf("to").at(0).asNumber(0) == 1.0);
        CHECK(where.at(i).arrayOf("faces").size() == 4);
    }
    CHECK(badRow.find("topology_rev") != nullptr);

    // A shell each: two closed parts.
    edit::EditSession apart = NewSession();
    std::string shells;
    for (u32 f = 0; f < 12; ++f)
        shells += std::string(f ? "," : "") + (f < 6 ? "0" : "1");
    Ok(apart, "mesh_create", R"({"name":"Pair",)" + arrays + R"(,"shells":[)" + shells + "]}");
    const json::Value& good = MeshRow(Ok(apart, "validate_mesh", R"({"mesh":"Pair"})"));
    CHECK(good.numberOf("non_manifold_edges") == 0);
    CHECK(good.numberOf("open_edges") == 0);
    CHECK(good.numberOf("parts") == 2);
    CHECK(good.find("non_manifold_at") == nullptr);

    // One shell too few, or a position two shells share: refused, named.
    const commands::CommandResult short_ =
        Call(apart, "mesh_create", R"({)" + arrays + R"(,"shells":[0,1]})");
    REQUIRE_FALSE(short_.ok);
    CHECK(short_.error.find("shells") != std::string::npos);
    const commands::CommandResult shared = Call(
        apart, "mesh_create",
        R"({"positions":[[0,0,0],[1,0,0],[0,1,0],[1,1,0]],"faces":[[0,1,2],[1,3,2]],"shells":[0,1]})");
    REQUIRE_FALSE(shared.ok);
    CHECK(shared.error.find("shell") != std::string::npos);
}

TEST_CASE("mesh_slice remove with fill closes what it cuts; open_at says where a hole is", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":10,"name":"Box"})");
    const wem::Extent box = MeshNamed(session, "Box").bounds;
    const f32 middle = (box.minimum.z + box.maximum.z) * 0.5f;
    const std::string plane = R"("mesh":"Box","origin":[0,0,)" + std::to_string(middle) + R"(],"normal":[0,0,-1])";

    Ok(session, "mesh_slice", "{" + plane + R"(,"mode":"remove"})");
    const json::Value& open = MeshRow(Ok(session, "validate_mesh", R"({"mesh":"Box"})"));
    CHECK(open.numberOf("open_edges") == 4);
    const json::Value& holes = open.arrayOf("open_at");
    REQUIRE(holes.size() == 4);
    for (usize i = 0; i < holes.size(); ++i) {
        CHECK(holes.at(i).arrayOf("faces").size() == 1);
        CHECK(std::abs(holes.at(i).arrayOf("from").at(2).asNumber(0) - middle) < 1e-3);
    }
    REQUIRE(session.Undo());

    Ok(session, "mesh_slice", "{" + plane + R"(,"mode":"remove","fill":true})");
    const json::Value& closed = MeshRow(Ok(session, "validate_mesh", R"({"mesh":"Box"})"));
    CHECK(closed.numberOf("open_edges") == 0);
    CHECK(closed.numberOf("non_manifold_edges") == 0);
    CHECK(MeshNamed(session, "Box").faceCount() == 6);
    CHECK(MeshNamed(session, "Box").bounds.maximum.z == Approx(middle));

    const commands::CommandResult cut = Call(session, "mesh_slice", "{" + plane + R"(,"fill":true})");
    REQUIRE_FALSE(cut.ok);
    CHECK(cut.error.find("fill goes with mode remove") != std::string::npos);
}

TEST_CASE("mesh_array lays a row between two points by spacing, and trims it to a slope", "[mcp][mesh]") {
    edit::EditSession session = NewSession();
    Ok(session, "mesh_create", R"({"primitive":"box","size":1,"name":"Post","at":[0,0,0]})");
    const wem::Extent post = MeshNamed(session, "Post").bounds;
    const f32 height = post.maximum.z - post.minimum.z;

    // From the post to 40 along X, 10 apart: five posts, the last at 40.
    const commands::CommandResult row = Ok(
        session, "mesh_array",
        std::string(R"({"mesh":"Post",)") + kAll + R"(,"from":[0,0,0],"to":[40,0,0],"spacing":10})");
    INFO(row.text);
    CHECK(MeshNamed(session, "Post").faceCount() == 30);
    CHECK(MeshNamed(session, "Post").bounds.maximum.x == Approx(40 + post.maximum.x));
    const json::Value& five = MeshRow(Ok(session, "validate_mesh", R"({"mesh":"Post"})"));
    CHECK(five.numberOf("parts") == 5);
    REQUIRE(session.Undo());

    // Too many for one row, and spacing past the row: refused, nothing made.
    const commands::CommandResult many = Call(
        session, "mesh_array",
        std::string(R"({"mesh":"Post",)") + kAll + R"(,"from":[0,0,0],"to":[4000,0,0],"spacing":1})");
    REQUIRE_FALSE(many.ok);
    CHECK(many.error.find("128 is the most") != std::string::npos);
    CHECK(MeshNamed(session, "Post").faceCount() == 6);

    // Trimmed under a roof line falling along X: each post cut and capped, the
    // far one shorter than the near one.
    const f32 top = post.maximum.z;
    const std::string trim = R"(,"trim":{"origin":[0,0,)" + std::to_string(top - height * 0.25f) +
                             R"(],"normal":[-0.01,0,-1]})";
    Ok(session, "mesh_array",
       std::string(R"({"mesh":"Post",)") + kAll + R"(,"from":[0,0,0],"to":[40,0,0],"count":5)" + trim + "}");
    const wem::Mesh& trimmed = MeshNamed(session, "Post");
    CHECK(trimmed.faceCount() == 30);
    const json::Value& capped = MeshRow(Ok(session, "validate_mesh", R"({"mesh":"Post"})"));
    CHECK(capped.numberOf("open_edges") == 0);
    CHECK(capped.numberOf("non_manifold_edges") == 0);
    CHECK(capped.numberOf("parts") == 5);
    f32 nearTop = -1e9f, farTop = -1e9f;
    const auto at = trimmed.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    for (const Vector3f& p : at)
        (p.x < 5 ? nearTop : farTop) = std::max(p.x < 5 ? nearTop : farTop, p.z);
    CHECK(nearTop < top);
    CHECK(farTop < nearTop);
    REQUIRE(session.Undo());
    CHECK(MeshNamed(session, "Post").faceCount() == 6);
}
