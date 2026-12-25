// Mesh ▸ Boolean's commits (EDIT_MODE_BOOLEAN_DESIGN.md §5.6, §7.3): one undo
// step that puts the whole document back, operands used up or kept where they
// were moved, a refusal that writes nothing, and Q3's material rule.

#include "edit/boolean_edits.h"
#include "edit/edit_session.h"

#include <whiteout/models/wem/geometry/primitives.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <utility>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
using Catch::Approx;

namespace {

wem::Mesh Box(f32 half, const Vector3f& at, const char* name) {
    geom::PrimitiveParams p;
    p.size = Vector3f(half, half, half);
    wem::Mesh mesh = geom::MakeBox(p);
    for (Vector3f& v : mesh.attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        v = Vector3f(v.x + at.x, v.y + at.y, v.z + at.z);
    mesh.name = name;
    mesh.recomputeBounds();
    return mesh;
}

f64 Volume(const wem::Mesh& mesh) {
    std::vector<u32> tri;
    geom::TriangulateMesh(mesh, tri);
    const auto p = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    f64 sum = 0.0;
    for (std::size_t i = 0; i + 2 < tri.size(); i += 3) {
        const Vector3f& a = p[tri[i]];
        const Vector3f& b = p[tri[i + 1]];
        const Vector3f& c = p[tri[i + 2]];
        sum += (static_cast<f64>(a.x) * (static_cast<f64>(b.y) * c.z - static_cast<f64>(b.z) * c.y) -
                static_cast<f64>(a.y) * (static_cast<f64>(b.x) * c.z - static_cast<f64>(b.z) * c.x) +
                static_cast<f64>(a.z) * (static_cast<f64>(b.x) * c.y - static_cast<f64>(b.y) * c.x)) /
               6.0;
    }
    return sum;
}

/// A wall and a box sticking half out of its +X face; the box wears no material.
wem::Document Scene(const Vector3f& cutterAt = {1.0f, 0.0f, 0.0f}) {
    wem::Document document;
    wem::Model& model = document.models.emplace_back();
    model.meshes.push_back(Box(1.0f, {0.0f, 0.0f, 0.0f}, "Wall"));
    model.meshes.push_back(Box(0.5f, cutterAt, "Cutter"));
    model.meshes[1].sections.front().materialSlot = wem::kInvalidIndex;
    return document;
}

edit::BooleanSetup Subtract() {
    edit::BooleanSetup setup;
    setup.targets = {0};
    setup.operands = {1};
    setup.op = geom::BooleanOp::Subtract;
    return setup;
}

} // namespace

TEST_CASE("a subtract is one step, and its undo puts the whole document back", "[boolean]") {
    edit::EditSession session{Scene(), wem::ProfileId::Wc3Reforged};
    const wem::Document before = session.Document();
    const edit::BooleanRun run = edit::RunBoolean(session, Subtract());
    REQUIRE(run.block == edit::BooleanBlock::None);
    REQUIRE(run.result.ok());
    const wem::Model& model = session.Document().models[0];
    // The box is used up; the wall has its hole, walls and all.
    REQUIRE(model.meshes.size() == 1);
    CHECK(model.meshes[0].name == "Wall");
    CHECK(Volume(model.meshes[0]) == Approx(8.0 - 0.5).epsilon(1e-5));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
    REQUIRE(session.Redo());
    CHECK(session.Document().models[0].meshes.size() == 1);
    CHECK(Volume(session.Document().models[0].meshes[0]) == Approx(7.5).epsilon(1e-5));
}

TEST_CASE("kept operands stay where they were moved", "[boolean]") {
    edit::EditSession session{Scene(), wem::ProfileId::Wc3Reforged};
    edit::BooleanSetup setup = Subtract();
    setup.keepOperands = true;
    setup.move = Matrix44f::translation(Vector3f(0.0f, 0.0f, 0.25f));
    const edit::BooleanRun run = edit::RunBoolean(session, setup);
    REQUIRE(run.result.ok());
    const wem::Model& model = session.Document().models[0];
    REQUIRE(model.meshes.size() == 2);
    const wem::Extent box = [&] {
        wem::Extent e;
        wem::ResetExtent(e);
        for (const Vector3f& p : model.meshes[1].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
            wem::GrowExtent(e, p);
        return e;
    }();
    CHECK(box.minimum.z == Approx(-0.25f));
    CHECK(box.maximum.z == Approx(0.75f));
    CHECK(Volume(model.meshes[0]) == Approx(7.5).epsilon(1e-5));
}

TEST_CASE("a refused boolean writes nothing and journals nothing", "[boolean]") {
    edit::EditSession session{Scene({5.0f, 0.0f, 0.0f}), wem::ProfileId::Wc3Reforged};
    const wem::Document before = session.Document();
    const edit::BooleanRun run = edit::RunBoolean(session, Subtract());
    CHECK(run.result.refusal == geom::BooleanRefusal::NothingToSubtract);
    CHECK(wem::SameReflected(session.Document(), before));
    CHECK_FALSE(session.Undo());
}

TEST_CASE("an operand's own material keeps its faces in a mesh of their own", "[boolean]") {
    wem::Document document = Scene();
    edit::BooleanSetup setup = Subtract();
    // No material of its own: it joins.
    CHECK(edit::FacesFor(document.models[0], setup) == geom::OperandFaces::JoinTarget);
    // The target's material: it joins.
    document.models[0].meshes[1].sections.front().materialSlot = document.models[0].meshes[0].sections.front().materialSlot;
    CHECK(edit::FacesFor(document.models[0], setup) == geom::OperandFaces::JoinTarget);
    // Another material: its own mesh, which the walls then are.
    document.models[0].meshes[1].sections.front().materialSlot = 7;
    CHECK(edit::FacesFor(document.models[0], setup) == geom::OperandFaces::OwnMesh);
    edit::EditSession session{std::move(document), wem::ProfileId::Wc3Reforged};
    const edit::BooleanRun run = edit::RunBoolean(session, setup);
    REQUIRE(run.result.ok());
    const wem::Model& model = session.Document().models[0];
    REQUIRE(model.meshes.size() == 2);
    CHECK(model.meshes[1].name == "Cutter");
    CHECK(model.meshes[1].sections.front().materialSlot == 7);
    CHECK(Volume(model.meshes[0]) + Volume(model.meshes[1]) == Approx(7.5).epsilon(1e-5));
}
