// G-U2 (EDIT_MODE_SKIN_UX_PLAN.md): asking before destroying.
//
// EDIT_MODE_SKIN_UX_DESIGN.md §9's rule — a command asks when it would rewrite
// weights on points the user did not point at, and some of those points carry
// weights now — asserted row by row over two meshes either side of the
// Warcraft III mirror plane (y = 0). Everything else refuses without a
// selection, which is why it never needs to ask; the first case holds that.

#include "edit/edit_session.h"
#include "edit/skin_edits.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/skinning/points.h>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;
namespace skinning = ::whiteout::models::wem::skinning;
using edit::SkinAskCommand;

namespace {

/// A unit quad from y to y + 1, bound wholly to @p bone.
mdx::Geoset QuadAt(f32 y, u32 bone) {
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{0, y, 0}, Vector3f{1, y, 0}, Vector3f{1, y + 1, 0}, Vector3f{0, y + 1, 0}};
    geoset.vertexNormals.assign(4, Vector3f{0, 0, 1});
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}, Vector2f{0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.materialId = 0;
    geoset.matrixIndices = {bone};
    geoset.matrixGroups = {1};
    geoset.vertexGroups.assign(4, 0);
    return geoset;
}

/// Mesh 0 on the negative side of y = 0, mesh 1 on the positive side.
wem::Document Import() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "skinask";
    mdx::Texture texture;
    texture.fileName = "textures/t.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    mdx::Layer::SubTexture sub;
    sub.textureId = 0;
    layer.subTextures.push_back(sub);
    material.layers.push_back(layer);
    model.materials.push_back(material);
    for (u32 b = 0; b < 2; ++b) {
        mdx::Bone bone;
        bone.node.name = "bone" + std::to_string(b);
        bone.node.objectId = static_cast<i32>(b);
        bone.node.parentId = b == 0 ? mdx::Node::NO_PARENT : 0;
        model.bones.push_back(bone);
        model.pivotPoints.push_back(Vector3f{0, 0, static_cast<f32>(b)});
    }
    model.geosets.push_back(QuadAt(-3.0f, 0));
    model.geosets.push_back(QuadAt(2.0f, 1));
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

struct Fixture {
    wem::Document document = Import();
    std::vector<skinning::PointTable> tables;
    edit::SkinSelection picks;

    Fixture() {
        for (const wem::Mesh& mesh : Model().meshes)
            tables.push_back(skinning::BuildPointTable(mesh));
        picks.Resize(static_cast<u32>(Model().meshes.size()));
    }
    wem::Model& Model() {
        return document.models[0];
    }
    edit::SkinAsk Ask(SkinAskCommand command, std::vector<u32> sources = {}, bool alsoReforged = false) {
        edit::MirrorRequest mirror; // Y, writing the negative side from the positive one
        return edit::SkinAskOf(command, Model(), picks, tables, mirror, sources, alsoReforged);
    }
    void SelectAll(u32 mesh) {
        std::vector<u32> all(Model().meshes[mesh].vertexCount());
        for (u32 v = 0; v < all.size(); ++v)
            all[v] = v;
        picks.Of(mesh).SetAll(all);
    }
    /// A mesh with no weights at all, as a model never skinned is.
    void Unskin(u32 mesh) {
        Model().meshes[mesh].skin = wem::geom::SkinBinding{};
    }
};

} // namespace

TEST_CASE("U2 a weight command cannot reach an unselected point", "[skin][ask]") {
    // Why Rigid, Set, Remove, Replace, Smooth and the rest never ask: with
    // nothing selected they refuse, so what they write is what was selected.
    Fixture f;
    edit::SkinOpRequest request;
    request.op = edit::SkinOp::Rigid;
    request.bone = 0;
    CHECK(edit::CanRunSkin(f.Model(), f.picks, f.tables, request).refusal == edit::SkinRefusal::NoSelection);
}

TEST_CASE("U2 Auto asks for the whole model only when it has weights", "[skin][ask]") {
    Fixture f;
    const edit::SkinAsk whole = f.Ask(SkinAskCommand::Auto);
    CHECK(whole.ask);
    CHECK(whole.points == 8);
    CHECK(whole.meshes == 2);

    SECTION("with a selection it writes that, and does not ask") {
        f.SelectAll(0);
        CHECK_FALSE(f.Ask(SkinAskCommand::Auto).ask);
    }
    SECTION("a first skin on a bare model does not ask") {
        f.Unskin(0);
        f.Unskin(1);
        CHECK_FALSE(f.Ask(SkinAskCommand::Auto).ask);
    }
    SECTION("one weighted mesh is enough to ask") {
        f.Unskin(1);
        CHECK(f.Ask(SkinAskCommand::Auto).ask);
    }
}

TEST_CASE("U2 Mirror asks about the half it writes", "[skin][ask]") {
    Fixture f;
    // Positive to negative: the negative half, mesh 0, is what is written.
    const edit::SkinAsk half = f.Ask(SkinAskCommand::MirrorModel);
    CHECK(half.ask);
    CHECK(half.points == 4);
    CHECK(half.meshes == 1);

    SECTION("a bare destination half does not ask, whatever the source holds") {
        f.Unskin(0);
        CHECK_FALSE(f.Ask(SkinAskCommand::MirrorModel).ask);
    }
    SECTION("the source half's weights alone never ask") {
        f.Unskin(0);
        CHECK(f.Ask(SkinAskCommand::MirrorModel).points == 4);
        CHECK_FALSE(f.Ask(SkinAskCommand::MirrorModel).ask);
    }
    SECTION("with a selection it writes that, and does not ask") {
        f.SelectAll(0);
        CHECK_FALSE(f.Ask(SkinAskCommand::MirrorModel).ask);
    }
}

TEST_CASE("U2 Transfer asks about every mesh that is not a source", "[skin][ask]") {
    Fixture f;
    const edit::SkinAsk onto = f.Ask(SkinAskCommand::TransferModel, {0});
    CHECK(onto.ask);
    CHECK(onto.points == 4);
    CHECK(onto.meshes == 1);
    CHECK_FALSE(f.Ask(SkinAskCommand::TransferModel, {0, 1}).ask);
    f.SelectAll(1);
    CHECK_FALSE(f.Ask(SkinAskCommand::TransferModel, {0}).ask);
}

TEST_CASE("U2 To LODs asks when a LOD mesh has weights", "[skin][ask]") {
    Fixture f;
    CHECK_FALSE(f.Ask(SkinAskCommand::ToLods).ask); // no LOD mesh at all
    f.Model().meshes[1].lodLevel = 1;
    const edit::SkinAsk lods = f.Ask(SkinAskCommand::ToLods);
    CHECK(lods.ask);
    CHECK(lods.points == 4);
    CHECK(lods.meshes == 1);
    SECTION("a bare LOD mesh does not ask") {
        f.Unskin(1);
        CHECK_FALSE(f.Ask(SkinAskCommand::ToLods).ask);
    }
    SECTION("nothing is written without a LOD 0 mesh to read") {
        f.Model().meshes[0].lodLevel = 1;
        CHECK_FALSE(f.Ask(SkinAskCommand::ToLods).ask);
    }
}

TEST_CASE("U2 Quantize asks only when Reforged is carried too", "[skin][ask]") {
    Fixture f;
    f.SelectAll(1);
    CHECK_FALSE(f.Ask(SkinAskCommand::Quantize, {}, /*alsoReforged=*/false).ask);
    const edit::SkinAsk both = f.Ask(SkinAskCommand::Quantize, {}, /*alsoReforged=*/true);
    CHECK(both.ask);
    CHECK(both.points == 4);
    CHECK(both.meshes == 1);
}
