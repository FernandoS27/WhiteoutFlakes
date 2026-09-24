// ============================================================================
// A mesh may wear NO MATERIAL, and draws plain white when it does.
//
// A mesh made in the editor starts without one: `RunPrimitive` sets its
// section's `materialSlot` to `kInvalidIndex` rather than borrowing whichever
// mesh happened to be first, because a box that comes out wearing a face's
// texture reads as a choice somebody made. That state has to survive every
// layer that walks a section: validation must call it a state rather than a
// hole, and `toMdx` -- which is both the export AND the path the viewport is
// drawn through -- has to write something, because an MDX geoset carries an
// index and MDX has no way to spell "none".
//
// What it writes is one blank material, after every slot's so no slot moves,
// whose single layer is an SD layer naming a texture with no file. Warcraft III
// and this viewer both draw that plain white.
//
// Device-free: an in-memory `mdx::Model` through `fromMdx`, edited, and back.
// ============================================================================

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/validate.h>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace whiteout;
namespace wem = ::whiteout::models::wem;

namespace {

mdx::Node MakeNode(const char* name, u32 objectId, mdx::Node::NodeType type,
                   u32 parent = mdx::Node::NO_PARENT) {
    mdx::Node node;
    node.name = name;
    node.objectId = objectId;
    node.parentId = parent;
    node.type = type;
    return node;
}

/// One quad on one bone, wearing one material. Everything the converter needs
/// and nothing it does not.
mdx::Model QuadModel() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "no_material_fixture";
    model.modelExtent.minimum = Vector3f{-1, -1, 0};
    model.modelExtent.maximum = Vector3f{1, 1, 0};
    model.modelExtent.boundsRadius = 1.5f;

    mdx::Texture texture;
    texture.fileName = "textures\\stone.blp";
    model.textures.push_back(texture);

    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    mdx::Material material;
    material.layers.push_back(layer);
    model.materials.push_back(material);

    mdx::Geoset geoset;
    geoset.vertexPositions = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
    geoset.vertexNormals = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    geoset.textureCoordinateSets.push_back({{0, 0}, {1, 0}, {1, 1}, {0, 1}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.faceTypeGroups = {4};
    geoset.faceGroups = {6};
    geoset.vertexGroups = {0, 0, 0, 0};
    geoset.matrixGroups = {1};
    geoset.matrixIndices = {0};
    geoset.materialId = 0;
    geoset.extent = model.modelExtent;
    model.geosets.push_back(std::move(geoset));

    mdx::Bone root;
    root.node = MakeNode("root", 0, mdx::Node::NodeType::Bone);
    model.bones.push_back(std::move(root));
    model.pivotPoints = {{0, 0, 0}};

    mdx::Sequence sequence;
    sequence.name = "Stand";
    sequence.intervalStart = 0;
    sequence.intervalEnd = 1000;
    model.sequences.push_back(std::move(sequence));
    return model;
}

wem::Document Imported() {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> document = converter.fromMdx(QuadModel());
    REQUIRE(document.ok());
    REQUIRE(document->models.size() == 1);
    REQUIRE(document->models.front().meshes.size() == 1);
    REQUIRE(document->models.front().meshes.front().sections.size() == 1);
    return std::move(*document);
}

/// The one geoset's material in the `.mdx` @p document is written as.
const mdx::Material* WrittenMaterial(const wem::Document& document, mdx::Model& out) {
    const wem::MdxConverter converter;
    wem::Result<mdx::Model> written =
        converter.toMdx(document, document.models.front().profileSets.front().profile);
    REQUIRE(written.ok());
    out = std::move(*written);
    REQUIRE(out.geosets.size() == 1);
    const u32 id = out.geosets.front().materialId;
    REQUIRE(id < out.materials.size());
    return &out.materials[id];
}

} // namespace

TEST_CASE("A section naming no material is a state, not a hole") {
    wem::Document document = Imported();
    wem::MeshSection& section = document.models.front().meshes.front().sections.front();

    // As imported: the slot the file named, and a clean document.
    REQUIRE(section.materialSlot == 0);
    CHECK_FALSE(wem::Validate(document, wem::ValidateLevel::Profile).hasErrors());

    // And with none at all. The emitter links have spelt "no material" this way
    // since P3; a section spells it the same, so one rule covers both.
    section.materialSlot = wem::kInvalidIndex;
    const wem::Diagnostics diagnostics = wem::Validate(document, wem::ValidateLevel::Profile);
    for (const wem::Diagnostic& d : diagnostics.all())
        INFO(wem::ToString(d.severity) << ": " << d.message);
    CHECK_FALSE(diagnostics.hasErrors());
}

TEST_CASE("A mesh with no material is written a blank SD material") {
    wem::Document document = Imported();
    const std::size_t slots = document.models.front().materialSlots.size();
    REQUIRE(slots == 1);

    SECTION("with a material, the geoset names its slot and nothing is added") {
        mdx::Model written;
        const mdx::Material* material = WrittenMaterial(document, written);
        CHECK(written.geosets.front().materialId == 0u);
        CHECK(written.materials.size() == slots);
        REQUIRE(material->layers.size() == 1);
        CHECK(material->layers.front().textureId == 0u);
        REQUIRE(written.textures.size() == 1);
        CHECK(written.textures.front().fileName == "textures\\stone.blp");
    }

    SECTION("with none, one blank material is added AFTER every slot's") {
        document.models.front().meshes.front().sections.front().materialSlot = wem::kInvalidIndex;
        mdx::Model written;
        const mdx::Material* material = WrittenMaterial(document, written);
        // After the slots, so no slot's index moved: a geoset that names slot 0
        // still means the same material it meant before.
        CHECK(written.materials.size() == slots + 1);
        CHECK(written.geosets.front().materialId == static_cast<u32>(slots));
        // One layer, SD, opaque: the drawn answer to "nothing was said".
        REQUIRE(material->layers.size() == 1);
        const mdx::Layer& layer = material->layers.front();
        CHECK(layer.shader == mdx::Layer::ShaderType::SD);
        CHECK(layer.filterMode == mdx::Layer::FilterMode::None);
        CHECK_FALSE(layer.is_hd);
        // A texture with no file is the file's own way of saying "untextured",
        // and it is what the viewer draws as a 4x4 white.
        REQUIRE(layer.textureId < written.textures.size());
        CHECK(written.textures[layer.textureId].fileName.empty());
        CHECK(written.textures[layer.textureId].replaceableId == 0u);
        // The document's own texture keeps the index every other part of the
        // export assumes is its: the blank is appended, never inserted.
        REQUIRE(written.textures.size() >= 2);
        CHECK(written.textures.front().fileName == "textures\\stone.blp");
        CHECK(layer.textureId != 0u);
    }

    SECTION("a slot that does not exist takes the same blank material") {
        // The same question, asked by a document that has been mangled rather
        // than edited: a geoset naming a material the file does not hold is
        // worse than a white one.
        document.models.front().meshes.front().sections.front().materialSlot = 99;
        mdx::Model written;
        const mdx::Material* material = WrittenMaterial(document, written);
        CHECK(written.geosets.front().materialId == static_cast<u32>(slots));
        REQUIRE(material->layers.size() == 1);
        CHECK(written.textures[material->layers.front().textureId].fileName.empty());
    }
}
