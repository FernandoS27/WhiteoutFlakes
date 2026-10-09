// U6 — the UV sets of a model (EDIT_MODE_UV_DESIGN.md §9.1;
// EDIT_MODE_UV_PLAN.md §11).
//
// A set is four layers on every mesh and a number every material layer may
// name, and the two have to move together. Every case here is driven through
// `EditSession` the way the panel drives it, and every undo is checked with
// `SameReflected` over the whole document: "undo put it back" means
// byte-identical reflection.

#include "edit/edit_session.h"
#include "edit/edit_step.h"
#include "edit/element_edits.h"
#include "edit/uv_sets.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

namespace {

/// A quad with @p sets UV sets, each a different layout so a shift that took
/// the wrong one would show.
wem::Mesh quad(u32 sets) {
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = "card";
    section.materialSlot = 0;
    builder.addSection(std::move(section));
    const geom::VertexId v[4] = {
        builder.addVertex(Vector3f{0, 0, 0}), builder.addVertex(Vector3f{1, 0, 0}),
        builder.addVertex(Vector3f{1, 1, 0}), builder.addVertex(Vector3f{0, 1, 0})};
    const Vector2f uv0[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const u32 triangles[2][3] = {{0, 1, 2}, {0, 2, 3}};
    for (u32 t = 0; t < 2; ++t) {
        const geom::FaceId face =
            builder.addTriangle(v[triangles[t][0]], v[triangles[t][1]], v[triangles[t][2]], 0);
        for (u32 c = 0; c < 3; ++c) {
            const Vector2f first = uv0[triangles[t][c]];
            builder.setCornerAttr(face, c, geom::names::kNormal, Vector3f{0, 0, 1});
            for (u32 set = 0; set < sets; ++set) {
                // Each set a tenth further along, so no two are the same bytes.
                builder.setCornerAttr(face, c, geom::names::uv(set),
                                      Vector2f{first.x + 0.1f * static_cast<f32>(set), first.y});
            }
        }
    }
    return builder.build().mesh;
}

/// An MDX material whose layers read the sets @p reads names.
wem::Material mdxMaterial(const std::string& name, const std::vector<u32>& reads) {
    wem::native::MdxMaterial block;
    for (const u32 set : reads) {
        wem::native::MdxLayer layer;
        layer.coordId = set;
        block.layers.push_back(layer);
    }
    wem::Material material;
    material.name = name;
    // The common view too, so `LayerUvSet` has something to read either way.
    wem::CompositeBody body;
    for (const u32 set : reads) {
        wem::CompositeLayer layer;
        layer.input.uvSet = set;
        layer.input.mapping = wem::UVMappingMode::ExplicitUV;
        body.layers.push_back(layer);
    }
    material.InitCommon().body = std::move(body);
    material.SetNativeAuthoritative(std::move(block));
    return material;
}

/// Three meshes -- two sets, two sets and one -- and a Reforged material whose
/// two layers read sets 0 and 1.
wem::Document fixture() {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    document.name = "sets";

    wem::Model model;
    model.name = "sets";
    model.meshes.push_back(quad(2));
    model.meshes.push_back(quad(2));
    model.meshes.push_back(quad(1));
    model.addSlot("card");

    wem::ProfileMaterialSet set;
    set.profile = wem::ProfileId::Wc3Reforged;
    set.looks.looks.push_back(wem::Look{});
    set.resizeBindings(1);
    set.slotBindings[0].byLook[0] = 0;
    set.materials.push_back(mdxMaterial("card", {0, 1}));
    model.profileSets.push_back(std::move(set));
    document.models.push_back(std::move(model));
    return document;
}

/// A scope over a session, as the panel makes one.
struct Bench {
    edit::EditSession session;
    edit::ElementViews views;
    std::vector<u8> offered;

    explicit Bench(wem::ProfileId profile = wem::ProfileId::Wc3Reforged)
        : session(fixture(), profile) {
        offered.assign(session.Document().models.front().meshes.size(), 1);
    }

    edit::ElementScope Scope() {
        return edit::ElementScope{session, views,
                                  std::span<const u8>(offered.data(), offered.size())};
    }
    wem::Model& Model() {
        return session.Document().models.front();
    }
};

u32 setsOf(const wem::Mesh& mesh) {
    return geom::UvSetCount(mesh.attributes);
}

} // namespace

TEST_CASE("uv sets: the count is the widest contiguous run", "[edit][uv]") {
    Bench bench;
    // Two meshes hold two sets and one holds one, so the model holds two.
    CHECK(edit::UvSetCount(bench.Model()) == 2u);
    CHECK(setsOf(bench.Model().meshes[2]) == 1u);
    CHECK(edit::ExportedUvSets(wem::ProfileId::Wc3Reforged) == 2u);
    CHECK(edit::ExportedUvSets(wem::ProfileId::Wc3Classic) == 1u);
    CHECK(edit::ExportedUvSets(wem::ProfileId::Generic) == 8u);
}

TEST_CASE("uv sets: which set a layer reads, in every spelling", "[edit][uv]") {
    Bench bench;
    const wem::Material& material = bench.Model().profileSets[0].materials[0];
    REQUIRE(edit::LayerCountOf(material) == 2u);
    CHECK(edit::LayerUvSet(material, 0) == std::optional<u32>(0));
    CHECK(edit::LayerUvSet(material, 1) == std::optional<u32>(1));
    CHECK_FALSE(edit::LayerUvSet(material, 2).has_value());

    wem::Material moved = material;
    REQUIRE(edit::SetLayerUvSet(moved, 1, 0));
    CHECK(edit::LayerUvSet(moved, 1) == std::optional<u32>(0));
    // Both spellings moved: the native block is the truth and the common view
    // is what every other profile reads.
    const auto* block = std::get_if<wem::native::MdxMaterial>(&moved.Native());
    REQUIRE(block != nullptr);
    CHECK(block->layers[1].coordId == 0u);
    const auto* body = std::get_if<wem::CompositeBody>(&moved.Common().body);
    REQUIRE(body != nullptr);
    CHECK(body->layers[1].input.uvSet == 0u);

    // A layer that reads no set is not a layer to re-point.
    wem::Material projected = material;
    if (auto* mutableBody = std::get_if<wem::CompositeBody>(&projected.InitCommon().body)) {
        mutableBody->layers[0].input.mapping = wem::UVMappingMode::EnvSphere;
    }
    projected.ClearNative();
    CHECK_FALSE(edit::LayerUvSet(projected, 0).has_value());
    CHECK_FALSE(edit::SetLayerUvSet(projected, 0, 1));
}

TEST_CASE("uv sets: the readers of a set are named", "[edit][uv]") {
    Bench bench;
    const std::vector<edit::LayerRef> zero =
        edit::ReadersOfSet(bench.session.Document(), 0, 0);
    REQUIRE(zero.size() == 1u);
    CHECK(zero[0].profile == wem::ProfileId::Wc3Reforged);
    CHECK(zero[0].material == 0u);
    CHECK(zero[0].layer == 0u);
    CHECK(edit::ReadersOfSet(bench.session.Document(), 0, 1).size() == 1u);
    CHECK(edit::ReadersOfSet(bench.session.Document(), 0, 2).empty());
}

TEST_CASE("uv sets: add then delete is the document it was", "[edit][uv]") {
    Bench bench;
    const std::vector<u8> before = wem::ReflectBytes(bench.session.Document());

    edit::UvSetEdit add;
    REQUIRE_FALSE(edit::AddUvSet(bench.Scope(), 1, add).has_value());
    CHECK(add.activeAfter == 2u);
    REQUIRE(bench.session.Commit(add));
    CHECK(edit::UvSetCount(bench.Model()) == 3u);
    // The short mesh was filled in first, so the run is contiguous everywhere.
    for (const wem::Mesh& mesh : bench.Model().meshes) {
        CHECK(setsOf(mesh) == 3u);
    }
    // And the new set is a copy of the one it was made from.
    {
        const wem::Mesh& mesh = bench.Model().meshes[0];
        const std::span<const Vector2f> from =
            mesh.attributes.get<const Vector2f>(geom::names::uv(1), geom::Domain::Halfedge);
        const std::span<const Vector2f> made =
            mesh.attributes.get<const Vector2f>(geom::names::uv(2), geom::Domain::Halfedge);
        REQUIRE(from.size() == made.size());
        for (std::size_t i = 0; i < from.size(); ++i) {
            CHECK(from[i].x == made[i].x);
            CHECK(from[i].y == made[i].y);
        }
    }

    edit::UvSetEdit remove;
    REQUIRE_FALSE(edit::DeleteUvSet(bench.Scope(), 2, remove).has_value());
    REQUIRE(bench.session.Commit(remove));
    CHECK(edit::UvSetCount(bench.Model()) == 2u);

    // The third mesh had one set and now has two: the fill-in is a change, and
    // it is the only one. Undoing both puts every byte back.
    bench.session.Undo();
    bench.session.Undo();
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);
}

TEST_CASE("uv sets: a set a layer still reads is not deleted", "[edit][uv]") {
    Bench bench;
    edit::UvSetEdit remove;
    const std::optional<edit::UvSetRefusal> refusal =
        edit::DeleteUvSet(bench.Scope(), 1, remove);
    REQUIRE(refusal.has_value());
    CHECK(std::string(refusal->key) == "edit.uv.sets.delete.refused.reader");
    CHECK(refusal->reader.material == 0u);
    CHECK(refusal->reader.layer == 1u);
    // Refused means untouched.
    CHECK(remove.empty());
    CHECK(edit::UvSetCount(bench.Model()) == 2u);
}

TEST_CASE("uv sets: the last set stays", "[edit][uv]") {
    Bench bench;
    // Free set 1 of its reader first, so the refusal under test is the last-set
    // one and not the reader one.
    edit::SetLayerUvSet(bench.Model().profileSets[0].materials[0], 1, 0);
    edit::UvSetEdit first;
    REQUIRE_FALSE(edit::DeleteUvSet(bench.Scope(), 1, first).has_value());
    REQUIRE(bench.session.Commit(first));
    CHECK(edit::UvSetCount(bench.Model()) == 1u);

    edit::UvSetEdit second;
    const std::optional<edit::UvSetRefusal> refusal =
        edit::DeleteUvSet(bench.Scope(), 0, second);
    REQUIRE(refusal.has_value());
    CHECK(std::string(refusal->key) == "edit.uv.sets.delete.refused.last");
}

TEST_CASE("uv sets: deleting a set brings every reader above it down",
          "[edit][uv]") {
    Bench bench;
    // A third set, with the material's second layer moved onto it: deleting
    // set 1 must leave that layer reading 1, not 2.
    edit::UvSetEdit add;
    REQUIRE_FALSE(edit::AddUvSet(bench.Scope(), 1, add).has_value());
    REQUIRE(bench.session.Commit(add));
    wem::Material& material = bench.Model().profileSets[0].materials[0];
    REQUIRE(edit::SetLayerUvSet(material, 1, 2));
    CHECK(edit::LayerUvSet(material, 1) == std::optional<u32>(2));

    edit::UvSetEdit remove;
    REQUIRE_FALSE(edit::DeleteUvSet(bench.Scope(), 1, remove).has_value());
    REQUIRE(bench.session.Commit(remove));
    const wem::Material& moved = bench.Model().profileSets[0].materials[0];
    CHECK(edit::LayerUvSet(moved, 1) == std::optional<u32>(1));
    // In the generic spelling too.
    const auto* body = std::get_if<wem::CompositeBody>(&moved.Common().body);
    REQUIRE(body != nullptr);
    CHECK(body->layers[1].input.uvSet == 1u);
    CHECK(edit::UvSetCount(bench.Model()) == 2u);
}

TEST_CASE("uv sets: eight is the most there are", "[edit][uv]") {
    Bench bench;
    for (u32 added = 2; added < 8; ++added) {
        edit::UvSetEdit add;
        REQUIRE_FALSE(edit::AddUvSet(bench.Scope(), 0, add).has_value());
        REQUIRE(bench.session.Commit(add));
        CHECK(edit::UvSetCount(bench.Model()) == added + 1);
    }
    edit::UvSetEdit past;
    const std::optional<edit::UvSetRefusal> refusal = edit::AddUvSet(bench.Scope(), 0, past);
    REQUIRE(refusal.has_value());
    CHECK(std::string(refusal->key) == "edit.uv.sets.add.refused.limit");
}

TEST_CASE("uv sets: the journal answers for the new kind", "[edit][uv]") {
    Bench bench;
    edit::UvSetEdit add;
    REQUIRE_FALSE(edit::AddUvSet(bench.Scope(), 0, add).has_value());
    const edit::EditStep step = add;
    CHECK_FALSE(edit::Empty(step));
    // It reshapes every mesh it touched -- a set changes the drawn vertex
    // split -- and renumbers nothing until a Transfer interns a texture.
    CHECK(edit::ReshapesMeshes(step).size() == bench.Model().meshes.size());
    CHECK_FALSE(edit::RenumbersMaterials(step));
    CHECK_FALSE(edit::RenumbersNodes(step));
    CHECK_FALSE(edit::RenumbersMeshes(step));
    CHECK_FALSE(edit::RenumbersClips(step));
    CHECK(edit::SkinMeshesOf(step).empty());

    edit::UvSetEdit withTexture = add;
    withTexture.textures.push_back(wem::TextureRef{});
    CHECK(edit::RenumbersMaterials(edit::EditStep(withTexture)));
}
