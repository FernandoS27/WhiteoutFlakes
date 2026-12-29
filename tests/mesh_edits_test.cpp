// G15 — the Mesh workspace's edits (EDIT_MODE_MESH_DESIGN.md §14).
//
// Every value is read where the game reads it: in the exported `mdx::Model`,
// on the geoset animation record found by `geosetId` — never by table position,
// which the export rebuilds — and, where the file format decides, back through
// the bytes. Every undo is checked with `SameReflected` over the whole
// document.
//
// The fixture is §14's: six geosets — two sharing a material, one hidden by a
// static alpha of 0, one tinted with a partial alpha, one keyed alpha — and a
// bone gated on a geoset whose record carries DropShadow and the unnamed bits
// 0x18. The record table is deliberately not in geoset order. It comes as a
// v800 file (the classic profile) and a v1000 one (Reforged).

#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/mesh_edits.h"
#include "edit/node_edits.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/mdx/writer.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/validate.h>
#include <whiteout/models/wem/writer.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;

namespace {

constexpr u32 kSentinel = mdx::Bone::MULTIPLE_GEOSETS;

template <class T>
mdx::Track<T> MakeTrack(std::vector<u32> times, std::vector<T> values) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = mdx::InterpolationType::Linear;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(values);
    return track;
}

mdx::Node MakeNode(const std::string& name, u32 objectId, u32 parentId) {
    mdx::Node node;
    node.name = name;
    node.objectId = objectId;
    node.parentId = parentId;
    return node;
}

mdx::Layer SdLayer(u32 texture) {
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.shader = mdx::Layer::ShaderType::SD;
    layer.textureAnimationId = 0xFFFFFFFF;
    mdx::Layer::SubTexture sub;
    sub.textureId = texture;
    layer.subTextures.push_back(sub);
    return layer;
}

mdx::Layer HdLayer() {
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.shader = mdx::Layer::ShaderType::HD;
    layer.is_hd = true;
    layer.textureAnimationId = 0xFFFFFFFF;
    for (u32 s = 0; s < 6; ++s) {
        mdx::Layer::SubTexture sub;
        sub.textureId = s;
        sub.slot = static_cast<mdx::Layer::SlotType>(s);
        layer.subTextures.push_back(sub);
    }
    return layer;
}

/// A unit quad at x = 4·@p at, skinned whole to the bone of @p objectId.
mdx::Geoset Quad(u32 at, u32 material, u32 objectId) {
    mdx::Geoset geoset;
    geoset.lodName = "geoset_" + std::to_string(at);
    const f32 x = static_cast<f32>(at) * 4.0f;
    geoset.vertexPositions = {Vector3f{x, 0, 0}, Vector3f{x + 1, 0, 0}, Vector3f{x + 1, 1, 0},
                              Vector3f{x, 1, 0}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    // UVs that differ per geoset, so a merge that loses them cannot pass.
    const f32 u = static_cast<f32>(at) * 0.125f;
    geoset.textureCoordinateSets.push_back(
        {Vector2f{u, 0}, Vector2f{u + 0.1f, 0}, Vector2f{u + 0.1f, 0.1f}, Vector2f{u, 0.1f}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.materialId = material;
    geoset.matrixIndices = {objectId};
    geoset.matrixGroups = {1};
    geoset.vertexGroups = {0, 0, 0, 0};
    return geoset;
}

/// §14's fixture at @p version. Geosets 0, 1 and 4 wear material 0; 2, 3 and
/// 5 material 1. Geoset 1 is skinned to `arm`, the rest to `root`. At v1000
/// and later geoset 0 carries tangents and the others none. At v1100 a third,
/// HD-only material exists, which the classic set cannot bind.
/// @p keysOn0: geoset 0 is keyed exactly as geoset 4 is.
mdx::Model MakeModel(u32 version, bool keysOn0 = false) {
    mdx::Model model;
    model.version = version;
    model.modelName = "meshes";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    for (u32 t = 0; t < 6; ++t) {
        mdx::Texture texture;
        texture.fileName = "textures/t" + std::to_string(t) + ".blp";
        model.textures.push_back(texture);
    }
    for (u32 m = 0; m < 2; ++m) {
        mdx::Material material;
        material.layers.push_back(SdLayer(m));
        model.materials.push_back(material);
    }
    if (version >= 1100) {
        mdx::Material hd;
        hd.layers.push_back(HdLayer());
        model.materials.push_back(hd);
    }

    mdx::Bone root;
    root.node = MakeNode("root", 0, mdx::Node::NO_PARENT);
    mdx::Bone arm;
    arm.node = MakeNode("arm", 1, 0);
    mdx::Bone gate;
    gate.node = MakeNode("gate", 2, 0);
    gate.geosetId = 5;
    gate.geosetAnimationId = 0; // record 0 names geoset 5
    model.bones = {root, arm, gate};
    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 1}, Vector3f{0, 0, 2}};

    const u32 materials[6] = {0, 0, 1, 1, 0, 1};
    for (u32 g = 0; g < 6; ++g)
        model.geosets.push_back(Quad(g, materials[g], g == 1 ? 1u : 0u));
    if (version >= 1000) {
        model.geosets[0].tangents.assign(4, Vector4f{1, 0, 0, 1});
    }

    mdx::GeosetAnimation shadowed; // record 0: geoset 5
    shadowed.geosetId = 5;
    shadowed.flags = static_cast<mdx::GeosetAnimation::Flag>(0x1B); // DropShadow | Color | 0x18
    mdx::GeosetAnimation tinted;                                   // record 1: geoset 3
    tinted.geosetId = 3;
    tinted.color = Vector3f{0.25f, 0.5f, 0.75f};
    tinted.alpha = 0.5f;
    tinted.flags = mdx::GeosetAnimation::Flag::Color;
    mdx::GeosetAnimation hidden; // record 2: geoset 2
    hidden.geosetId = 2;
    hidden.alpha = 0.0f;
    hidden.flags = mdx::GeosetAnimation::Flag::Color;
    mdx::GeosetAnimation keyed; // record 3: geoset 4
    keyed.geosetId = 4;
    keyed.flags = mdx::GeosetAnimation::Flag::Color;
    keyed.alphaTracks = MakeTrack<f32>({0, 500}, {1.0f, 0.0f});
    model.geosetAnimations = {shadowed, tinted, hidden, keyed};
    if (keysOn0) {
        mdx::GeosetAnimation same = keyed;
        same.geosetId = 0;
        model.geosetAnimations.push_back(same);
    }
    return model;
}

wem::ProfileId ProfileOf(u32 version) {
    return version <= 800 ? wem::ProfileId::Wc3Classic : wem::ProfileId::Wc3Reforged;
}

wem::Document Convert(const mdx::Model& source) {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(source);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

struct Fixture {
    explicit Fixture(u32 v, bool keysOn0 = false)
        : version(v), profile(ProfileOf(v)), session(Convert(MakeModel(v, keysOn0)), ProfileOf(v)) {}

    u32 version;
    wem::ProfileId profile;
    edit::EditSession session;

    wem::Document& Doc() {
        return session.Document();
    }
    wem::Model& Model() {
        return session.Document().models[0];
    }
    mdx::Model Export() {
        const wem::MdxConverter converter;
        wem::Result<mdx::Model> out = converter.toMdx(Doc(), profile, version);
        REQUIRE(out.ok());
        return std::move(*out.value);
    }
    /// The geoset `toMdx` writes for @p mesh (its first section's).
    u32 GeosetOf(u32 mesh) {
        const wem::MdxExportMap map = wem::MdxExportMapOf(Doc(), 0, profile);
        REQUIRE(mesh < map.geosetsOfMesh.size());
        REQUIRE_FALSE(map.geosetsOfMesh[mesh].empty());
        return map.geosetsOfMesh[mesh].front();
    }
    /// One gesture of the form over @p meshes, as the panel commits it.
    template <class Change>
    bool Write(const std::vector<u32>& meshes, Change change) {
        auto before = edit::CaptureMeshPropsOf(Model(), meshes);
        edit::WriteMeshProps(Model(), meshes, change);
        return session.Commit(edit::MakeMeshPropsEdit(Model(), std::move(before)));
    }
    bool Merge(std::vector<u32> meshes, u32 keep) {
        session.MeshPicks().SetAll(meshes);
        session.MeshPicks().Add(keep);
        return session.MergeSelectedMeshes();
    }
};

const mdx::GeosetAnimation* RecordFor(const mdx::Model& model, u32 geoset) {
    for (const mdx::GeosetAnimation& record : model.geosetAnimations)
        if (record.geosetId == geoset)
            return &record;
    return nullptr;
}

/// The geoset a bone hides with, as the renderer and the game resolve it:
/// through the record, the bone's own `geosetId` read only against the sentinel.
u32 GateGeosetOf(const mdx::Model& model, const mdx::Bone& bone) {
    if (bone.geosetId == kSentinel || bone.geosetAnimationId >= model.geosetAnimations.size())
        return wem::kInvalidIndex;
    return model.geosetAnimations[bone.geosetAnimationId].geosetId;
}

const mdx::Bone* BoneNamed(const mdx::Model& model, const std::string& name) {
    for (const mdx::Bone& bone : model.bones)
        if (bone.node.name == name)
            return &bone;
    return nullptr;
}

mdx::Model ThroughBytes(const mdx::Model& model) {
    mdx::Writer writer;
    const std::vector<u8> bytes = writer.write(model);
    mdx::Parser parser(mdx::Parser::UpgradeMode::PreserveOriginal);
    return parser.parse(std::span<const u8>(bytes.data(), bytes.size()));
}

/// The bones @p vertex of @p geoset is skinned to, by name, in either of the
/// file's two conventions.
std::set<std::string> BonesOf(const mdx::Model& model, const mdx::Geoset& geoset, u32 vertex) {
    const auto nameOf = [&](u32 objectId) {
        for (const mdx::Bone& bone : model.bones)
            if (bone.node.objectId == objectId)
                return bone.node.name;
        return std::string("?");
    };
    std::set<std::string> names;
    if (!geoset.skinData.empty()) {
        for (u32 i = 0; i < 4; ++i) {
            const u16 slot = geoset.skinData[vertex * 8 + i];
            const u16 weight = geoset.skinData[vertex * 8 + 4 + i];
            if (weight != 0 && slot < geoset.matrixIndices.size())
                names.insert(nameOf(geoset.matrixIndices[slot]));
        }
        return names;
    }
    const u32 group = geoset.vertexGroups[vertex];
    u32 first = 0;
    for (u32 g = 0; g < group; ++g)
        first += geoset.matrixGroups[g];
    for (u32 i = 0; i < geoset.matrixGroups[group]; ++i)
        names.insert(nameOf(geoset.matrixIndices[first + i]));
    return names;
}

bool SameBits(f32 a, f32 b) {
    return std::bit_cast<u32>(a) == std::bit_cast<u32>(b);
}

bool SameBits(const Vector3f& a, const Vector3f& b) {
    return SameBits(a.x, b.x) && SameBits(a.y, b.y) && SameBits(a.z, b.z);
}

} // namespace

TEST_CASE("the mesh fixture carries what the arms need", "[mesh_edits]") {
    const u32 version = GENERATE(800u, 1000u);
    INFO("v" << version);
    Fixture f(version);
    REQUIRE(f.Model().meshes.size() == 6);
    REQUIRE(f.Model().setFor(f.profile) != nullptr);
    CHECK(edit::CaptureMeshProps(f.Model().meshes[2]).tint.hidden);
    CHECK(edit::CaptureMeshProps(f.Model().meshes[3]).tint.alpha == 0.5f);
    CHECK(edit::AnimationsKeyingMesh(f.Doc(), 0, 4) == 1);
    CHECK(edit::AnimationsKeyingMesh(f.Doc(), 0, 0) == 0);
    const edit::MeshProps shadowed = edit::CaptureMeshProps(f.Model().meshes[5]);
    CHECK((shadowed.flags.animation & wem::GeosetFlags::kDropShadow) != 0);

    // Unedited, the export puts every record back on its own geoset: the arms
    // below read nothing the fixture did not already get right.
    const mdx::Model out = f.Export();
    REQUIRE(out.geosets.size() == 6);
    REQUIRE(RecordFor(out, f.GeosetOf(3)) != nullptr);
    CHECK(RecordFor(out, f.GeosetOf(3))->color.x == 0.25f);
    CHECK(RecordFor(out, f.GeosetOf(2))->alpha == 0.0f);
    const mdx::Bone* gate = BoneNamed(out, "gate");
    REQUIRE(gate != nullptr);
    CHECK(GateGeosetOf(out, *gate) == f.GeosetOf(5));
}

// ---- Values, read where they are read ---------------------------------------------

TEST_CASE("a colour reaches the record found by geosetId, red first, in the bytes too",
          "[mesh_edits]") {
    const u32 version = GENERATE(800u, 1000u);
    INFO("v" << version);
    Fixture f(version);
    const Vector3f colour{0.125f, 0.5f, 1.0f};
    REQUIRE(f.Write({0, 3}, [&](edit::MeshProps& p) { p.tint.color = colour; }));

    const mdx::Model out = f.Export();
    const mdx::Model reread = ThroughBytes(out);
    for (const u32 mesh : {0u, 3u}) {
        INFO("mesh " << mesh);
        const u32 geoset = f.GeosetOf(mesh);
        for (const mdx::Model* model : {&out, &reread}) {
            const mdx::GeosetAnimation* record = RecordFor(*model, geoset);
            REQUIRE(record != nullptr);
            CHECK(record->color.x == colour.x);
            CHECK(record->color.y == colour.y);
            CHECK(record->color.z == colour.z);
        }
    }
    // The tinted mesh keeps its own alpha; the other keeps none.
    CHECK(RecordFor(out, f.GeosetOf(3))->alpha == 0.5f);
    CHECK(RecordFor(out, f.GeosetOf(0))->alpha == 1.0f);
}

TEST_CASE("an edited record keeps the unnamed flag bits", "[mesh_edits]") {
    const u32 version = GENERATE(800u, 1000u);
    INFO("v" << version);
    Fixture f(version);
    REQUIRE(f.Write({5}, [](edit::MeshProps& p) { p.tint.color = Vector3f{0.5f, 0.5f, 0.5f}; }));
    const mdx::Model out = ThroughBytes(f.Export());
    const mdx::GeosetAnimation* record = RecordFor(out, f.GeosetOf(5));
    REQUIRE(record != nullptr);
    CHECK(static_cast<u32>(record->flags) == 0x1Bu);
}

TEST_CASE("white writes no bag entry", "[mesh_edits]") {
    Fixture f(800);
    REQUIRE(f.Write({3}, [](edit::MeshProps& p) { p.tint.color = Vector3f{1, 1, 1}; }));
    for (const wem::NativeBag::Entry& entry : f.Model().meshes[3].sections[0].native.entries)
        CHECK(entry.name.rfind("geosetColor", 0) != 0);
    const mdx::Model out = f.Export();
    const mdx::GeosetAnimation* record = RecordFor(out, f.GeosetOf(3));
    REQUIRE(record != nullptr);
    CHECK(record->color.x == 1.0f);
    CHECK(record->alpha == 0.5f);
}

TEST_CASE("Hidden writes alpha 0 and keeps the stored alpha, and an alpha of 0 hides",
          "[mesh_edits]") {
    const u32 version = GENERATE(800u, 1000u);
    INFO("v" << version);
    Fixture f(version);
    REQUIRE(f.Write({3}, [](edit::MeshProps& p) { p.tint.hidden = true; }));
    CHECK(RecordFor(f.Export(), f.GeosetOf(3))->alpha == 0.0f);
    REQUIRE(f.Write({3}, [](edit::MeshProps& p) { p.tint.hidden = false; }));
    CHECK(RecordFor(f.Export(), f.GeosetOf(3))->alpha == 0.5f);

    // Typing 0: Hidden, and the alpha it had is what showing it gives back.
    REQUIRE(f.Write({3}, [](edit::MeshProps& p) { p.tint.alpha = 0.0f; }));
    const edit::MeshProps typed = edit::CaptureMeshProps(f.Model().meshes[3]);
    CHECK(typed.tint.hidden);
    CHECK(typed.tint.alpha == 0.5f);
    CHECK(RecordFor(f.Export(), f.GeosetOf(3))->alpha == 0.0f);
    REQUIRE(f.Write({3}, [](edit::MeshProps& p) { p.tint.hidden = false; }));
    CHECK(RecordFor(f.Export(), f.GeosetOf(3))->alpha == 0.5f);
}

TEST_CASE("Unselectable sets 0x4 of the exported word and keeps the other bits",
          "[mesh_edits]") {
    const u32 version = GENERATE(800u, 1000u);
    INFO("v" << version);
    Fixture f(version);
    // A raw bit nobody has named, typed into the word.
    REQUIRE(f.Write({1}, [](edit::MeshProps& p) { p.flags.selection = 0x10; }));
    REQUIRE(f.Write({1}, [](edit::MeshProps& p) { p.flags.selection |= wem::GeosetFlags::kUnselectable; }));
    CHECK(ThroughBytes(f.Export()).geosets[f.GeosetOf(1)].selectionFlags == 0x14u);
    REQUIRE(f.Write({1}, [](edit::MeshProps& p) { p.flags.selection &= ~wem::GeosetFlags::kUnselectable; }));
    CHECK(ThroughBytes(f.Export()).geosets[f.GeosetOf(1)].selectionFlags == 0x10u);
}

TEST_CASE("Name and every-level reach the file at v1000 and nothing at v800", "[mesh_edits]") {
    // A document holds LOD 0 and every-level meshes only
    // (EDIT_MODE_MODELLING_DESIGN.md §8.1), so the form writes one or the other.
    SECTION("v1000") {
        Fixture f(1000);
        REQUIRE(f.Write({1}, [](edit::MeshProps& p) {
            p.name = "renamed";
            p.lodLevel = wem::kAllLods;
        }));
        const mdx::Model out = ThroughBytes(f.Export());
        const mdx::Geoset& geoset = out.geosets[f.GeosetOf(1)];
        CHECK(geoset.lodName == "renamed");
        CHECK(geoset.lod == 0xFFFFFFFFu);
    }
    SECTION("v800") {
        Fixture f(800);
        REQUIRE(f.Write({1}, [](edit::MeshProps& p) {
            p.name = "renamed";
            p.lodLevel = wem::kAllLods;
        }));
        const mdx::Model out = ThroughBytes(f.Export());
        for (const mdx::Geoset& geoset : out.geosets) {
            CHECK(geoset.lodName.empty());
            CHECK(geoset.lod == 0u);
        }
        // The session and the document keep it.
        CHECK(f.Model().meshes[1].name == "renamed");
    }
}

// ---- The journal ---------------------------------------------------------------------

TEST_CASE("one gesture over three meshes is one entry, and undoes to the byte",
          "[mesh_edits]") {
    Fixture f(1000);
    const wem::Document original = f.Doc();
    const std::vector<u32> three = {0, 1, 3};
    auto before = edit::CaptureMeshPropsOf(f.Model(), three);
    // A drag: many writes, one entry.
    for (const f32 value : {0.9f, 0.7f, 0.5f}) {
        edit::WriteMeshProps(f.Model(), three, [&](edit::MeshProps& p) { p.tint.color = Vector3f{value, 1, 1}; });
        f.session.MarkWritten();
    }
    REQUIRE(f.session.Commit(edit::MakeMeshPropsEdit(f.Model(), std::move(before))));
    const wem::Document after = f.Doc();
    REQUIRE(f.session.Undo());
    CHECK_FALSE(f.session.CanUndo());
    CHECK(wem::SameReflected(f.Doc(), original));
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), after));
}

TEST_CASE("a gesture that changes nothing is no entry", "[mesh_edits]") {
    Fixture f(800);
    const wem::Document original = f.Doc();
    // Written back to what it was — the tinted mesh's own colour, and a
    // hidden mesh hidden again.
    CHECK_FALSE(f.Write({3}, [](edit::MeshProps& p) { p.tint.color = Vector3f{0.25f, 0.5f, 0.75f}; }));
    CHECK_FALSE(f.Write({2}, [](edit::MeshProps& p) { p.tint.hidden = true; }));
    CHECK_FALSE(f.session.CanUndo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("a material pick is refused whole where one section cannot wear it", "[mesh_edits]") {
    Fixture f(1100);
    REQUIRE(f.Model().materialSlots.size() == 3);
    // Slot 2 is HD only; the classic set binds nothing there, and every
    // section of an SD geoset draws in the classic profile too.
    CHECK(edit::SetSectionMaterials(f.Doc(), 0, {{0, 0}, {3, 0}}, 2).empty());
    const wem::Document original = f.Doc();
    REQUIRE(f.session.Commit(edit::SetSectionMaterials(f.Doc(), 0, {{0, 0}, {3, 0}}, 1)));
    CHECK(f.Model().meshes[0].sections[0].materialSlot == 1u);
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

// ---- Levels of detail (EDIT_MODE_MODELLING_PLAN.md MX2) ------------------------

TEST_CASE("the geosets drawn with no material are the unset, the out of range and the sectionless",
          "[mesh_edits]") {
    wem::Model model;
    model.materialSlots = {"stone"};
    model.meshes.resize(3);
    model.meshes[0].sections.resize(2);
    model.meshes[0].sections[0].materialSlot = 0;
    model.meshes[0].sections[1].materialSlot = wem::kInvalidIndex;
    model.meshes[1].sections.resize(1);
    model.meshes[1].sections[0].materialSlot = 1;
    // No sections: `toMdx` still writes it one geoset, which names no material.
    const std::vector<std::vector<u32>> geosets = {{4, 5}, {6}, {7}};
    CHECK(edit::GeosetsWithoutMaterial(model, geosets, {}) == std::vector<u32>{5, 6, 7});
    model.meshes[1].sections[0].materialSlot = 0;
    CHECK(edit::GeosetsWithoutMaterial(model, geosets, {}) == std::vector<u32>{5, 7});
}

TEST_CASE("a composite's further passes wear their section's material", "[mesh_edits]") {
    // An `.m3` composite draws its one section three times, its passes after the
    // section's first part (DrawnFile's M3Parts).
    wem::Model model;
    model.materialSlots = {"lava"};
    model.meshes.resize(1);
    model.meshes[0].sections.resize(1);
    model.meshes[0].sections[0].materialSlot = 0;
    const std::vector<std::vector<u32>> geosets = {{0, 1, 2}};
    CHECK(edit::GeosetsWithoutMaterial(model, geosets, {{0, 0, 0}}).empty());
    model.meshes[0].sections[0].materialSlot = wem::kInvalidIndex;
    CHECK(edit::GeosetsWithoutMaterial(model, geosets, {{0, 0, 0}}) == std::vector<u32>{0, 1, 2});
}

TEST_CASE("only a levels-of-detail setting off its defaults is the model's own", "[mesh_edits][lod]") {
    wem::LodExport lods;
    CHECK_FALSE(lods.generate);
    CHECK(lods.ratios == std::array<f32, 3>{0.85f, 0.70f, 0.55f});
    CHECK_FALSE(edit::HasOwnLodExport(lods));
    SECTION("the defaults of an older .wem") {
        lods.ratios = {1.00f, 0.88f, 0.71f};
        CHECK_FALSE(edit::HasOwnLodExport(lods));
        lods.generate = true;
        CHECK(edit::HasOwnLodExport(lods));
    }
    SECTION("a size") {
        lods.ratios[1] = 0.6f;
        CHECK(edit::HasOwnLodExport(lods));
    }
    SECTION("the file's ladder") {
        lods.sourceHadLevels = true;
        CHECK(edit::HasOwnLodExport(lods));
    }
}

TEST_CASE("the levels-of-detail setting is one entry that undoes to the byte", "[mesh_edits][lod]") {
    Fixture f(1000);
    const wem::Document original = f.Doc();
    const u32 numbering = f.session.MeshNumbering();
    wem::LodExport lods = f.Model().lodExport;
    // The same setting again is no entry.
    CHECK(edit::SetLodExport(f.Doc(), 0, lods).empty());
    lods.generate = true;
    lods.ratios = {0.9f, 0.6f, 0.3f};
    lods.lockBorders = true;
    REQUIRE(f.session.Commit(edit::SetLodExport(f.Doc(), 0, lods)));
    CHECK(f.Model().lodExport.generate);
    CHECK(f.Model().lodExport.ratios[2] == 0.3f);
    // It renumbers nothing.
    CHECK(f.session.MeshNumbering() == numbering);
    const wem::Document after = f.Doc();
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), after));
}

// ---- Merge: the result -------------------------------------------------------------

TEST_CASE("a merge exports one geoset with the inputs' vertices and the primary's look",
          "[mesh_edits][merge]") {
    const u32 version = GENERATE(800u, 1000u);
    INFO("v" << version);
    Fixture f(version);
    const mdx::Model before = f.Export();
    const mdx::Geoset primary = before.geosets[f.GeosetOf(3)];
    const mdx::Geoset absorbed = before.geosets[f.GeosetOf(1)];
    const mdx::GeosetAnimation primaryRecord = *RecordFor(before, f.GeosetOf(3));

    REQUIRE(f.Merge({1, 3}, 3));
    REQUIRE(f.Model().meshes.size() == 5);
    CHECK(f.session.MeshPicks().Items() == std::vector<u32>{2});
    CHECK(f.session.MeshPicks().Primary() == 2u);
    const mdx::Model out = f.Export();
    CHECK(out.geosets.size() == before.geosets.size() - 1);

    const mdx::Geoset& merged = out.geosets[f.GeosetOf(2)];
    const usize n = primary.vertexPositions.size() + absorbed.vertexPositions.size();
    REQUIRE(merged.vertexPositions.size() == n);
    REQUIRE(merged.textureCoordinateSets.size() >= 1);
    for (usize v = 0; v < n; ++v) {
        INFO("vertex " << v);
        const bool first = v < primary.vertexPositions.size();
        const mdx::Geoset& from = first ? primary : absorbed;
        const usize at = first ? v : v - primary.vertexPositions.size();
        CHECK(SameBits(merged.vertexPositions[v], from.vertexPositions[at]));
        CHECK(SameBits(merged.vertexNormals[v], from.vertexNormals[at]));
        CHECK(SameBits(merged.textureCoordinateSets[0][v].x, from.textureCoordinateSets[0][at].x));
        CHECK(SameBits(merged.textureCoordinateSets[0][v].y, from.textureCoordinateSets[0][at].y));
        CHECK(BonesOf(out, merged, static_cast<u32>(v)) ==
              BonesOf(before, from, static_cast<u32>(at)));
    }
    CHECK(BonesOf(out, merged, static_cast<u32>(n - 1)) == std::set<std::string>{"arm"});

    CHECK(merged.materialId == primary.materialId);
    const mdx::GeosetAnimation* record = RecordFor(out, f.GeosetOf(2));
    REQUIRE(record != nullptr);
    CHECK(record->color.x == primaryRecord.color.x);
    CHECK(record->color.z == primaryRecord.color.z);
    CHECK(record->alpha == primaryRecord.alpha);
    CHECK(record->flags == primaryRecord.flags);
}

TEST_CASE("an input read back from a .wem keeps its normals and UVs", "[mesh_edits][merge]") {
    // A mesh read from `.wem` has no connectivity, and without its rebuild the
    // merge would read zero normals and UVs, and say nothing. Nothing touches
    // the read-back document before the merge — an export would build the
    // connectivity itself — so what it should hold is read off the seed.
    Fixture seed(1000);
    const mdx::Model before = seed.Export();
    const mdx::Geoset primary = before.geosets[seed.GeosetOf(0)];
    const mdx::Geoset absorbed = before.geosets[seed.GeosetOf(4)];
    REQUIRE(absorbed.vertexNormals.size() == 4);

    wem::Writer writer;
    const std::vector<u8> bytes = writer.write(seed.Doc());
    REQUIRE_FALSE(bytes.empty());
    wem::Parser parser;
    std::optional<wem::Document> read = parser.parse(std::span<const u8>(bytes.data(), bytes.size()));
    REQUIRE(read.has_value());
    REQUIRE_FALSE(read->models[0].meshes[4].hasConnectivity());
    edit::EditSession session(std::move(*read), wem::ProfileId::Wc3Reforged);
    session.MeshPicks().SetAll({0, 4});
    session.MeshPicks().Add(0);
    REQUIRE(session.MergeSelectedMeshes());

    const wem::MdxConverter converter;
    wem::Result<mdx::Model> out = converter.toMdx(session.Document(), wem::ProfileId::Wc3Reforged, 1000);
    REQUIRE(out.ok());
    const u32 geoset =
        wem::MdxExportMapOf(session.Document(), 0, wem::ProfileId::Wc3Reforged).geosetsOfMesh[0].front();
    const mdx::Geoset& merged = out->geosets[geoset];
    REQUIRE(merged.vertexNormals.size() == 8);
    for (u32 v = 0; v < 4; ++v) {
        INFO("vertex " << v);
        CHECK(SameBits(merged.vertexNormals[v], primary.vertexNormals[v]));
        CHECK(SameBits(merged.vertexNormals[4 + v], absorbed.vertexNormals[v]));
        CHECK(merged.vertexNormals[4 + v].z == 1.0f);
        CHECK(SameBits(merged.textureCoordinateSets[0][4 + v].x, absorbed.textureCoordinateSets[0][v].x));
        CHECK(SameBits(merged.textureCoordinateSets[0][4 + v].y, absorbed.textureCoordinateSets[0][v].y));
    }
    CHECK(merged.textureCoordinateSets[0][4 + 1].x != 0.0f);
}

TEST_CASE("an absorbed channel stops driving, and the popup counts only keys that differ",
          "[mesh_edits][merge]") {
    SECTION("keyed differently: named in the popup, gone from the merged geoset") {
        Fixture f(800);
        edit::MeshSelection pair;
        pair.SetAll({0, 4});
        pair.Add(0);
        const std::vector<edit::MergeDifference> said = edit::MergeDifferences(f.Doc(), 0, pair);
        const auto keyed = std::find_if(said.begin(), said.end(), [](const edit::MergeDifference& d) {
            return d.kind == edit::MergeDifference::Kind::Keyed;
        });
        REQUIRE(keyed != said.end());
        CHECK(keyed->mesh == 4u);
        CHECK(keyed->count == 1);

        REQUIRE(f.Merge({0, 4}, 0));
        // Its channel joins on nothing now; no surviving mesh is keyed.
        usize invalidated = 0;
        for (const wem::AnimChannel& channel : f.Model().animChannels.channels)
            if (channel.target.kind == wem::TrackTarget::Kind::Section)
                invalidated += channel.target.mesh == wem::kInvalidIndex ? 1 : 0;
        CHECK(invalidated == 1);
        for (u32 m = 0; m < f.Model().meshes.size(); ++m)
            CHECK(edit::AnimationsKeyingMesh(f.Doc(), 0, m) == 0);
        const mdx::Model out = f.Export();
        const mdx::GeosetAnimation* record = RecordFor(out, f.GeosetOf(0));
        CHECK((record == nullptr || !record->alphaTracks.isUsed));
    }
    SECTION("keyed the same: nothing to say, and the primary's keys play") {
        Fixture f(800, true);
        REQUIRE(edit::AnimationsKeyingMesh(f.Doc(), 0, 0) == 1);
        edit::MeshSelection pair;
        pair.SetAll({0, 4});
        pair.Add(0);
        for (const edit::MergeDifference& d : edit::MergeDifferences(f.Doc(), 0, pair))
            CHECK(d.kind != edit::MergeDifference::Kind::Keyed);
        REQUIRE(f.Merge({0, 4}, 0));
        CHECK(edit::AnimationsKeyingMesh(f.Doc(), 0, 0) == 1);
        const mdx::Model out = f.Export();
        const mdx::GeosetAnimation* record = RecordFor(out, f.GeosetOf(0));
        REQUIRE(record != nullptr);
        CHECK(record->alphaTracks.isUsed);
    }
}

TEST_CASE("a bone gated on an absorbed mesh gates the merged geoset", "[mesh_edits][merge]") {
    const u32 version = GENERATE(800u, 1000u);
    INFO("v" << version);
    Fixture f(version);
    edit::MeshSelection pair;
    pair.SetAll({3, 5});
    pair.Add(3);
    const std::vector<edit::MergeDifference> said = edit::MergeDifferences(f.Doc(), 0, pair);
    const auto links = std::find_if(said.begin(), said.end(), [](const edit::MergeDifference& d) {
        return d.kind == edit::MergeDifference::Kind::Links;
    });
    REQUIRE(links != said.end());
    CHECK(links->count == 1);

    REQUIRE(f.Merge({3, 5}, 3));
    const mdx::Model out = ThroughBytes(f.Export());
    const mdx::Bone* gate = BoneNamed(out, "gate");
    REQUIRE(gate != nullptr);
    CHECK(GateGeosetOf(out, *gate) == f.GeosetOf(3));
    // The absorbed mesh's DropShadow went with it: flags are the primary's.
    const mdx::GeosetAnimation* record = RecordFor(out, f.GeosetOf(3));
    REQUIRE(record != nullptr);
    CHECK((static_cast<u32>(record->flags) & 0x1u) == 0u);
}

TEST_CASE("a classic geoset merged into an HD one exports real tangents", "[mesh_edits][merge]") {
    Fixture f(1000);
    REQUIRE(f.Merge({0, 1}, 0));
    const mdx::Model out = f.Export();
    const mdx::Geoset& merged = out.geosets[f.GeosetOf(0)];
    REQUIRE(merged.tangents.size() == merged.vertexPositions.size());
    REQUIRE(merged.tangents.size() == 8);
    for (usize v = 0; v < merged.tangents.size(); ++v) {
        INFO("vertex " << v);
        const Vector4f& t = merged.tangents[v];
        const f32 length = std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z);
        CHECK(std::isfinite(length));
        CHECK(length > 0.5f);
    }
}

// ---- Merge: the refusals -----------------------------------------------------------

namespace {

/// A strip of @p vertices, consistently wound, every vertex bound to the
/// bone whose objectId is @p boneOf(v).
template <class BoneOf>
mdx::Geoset Strip(u32 vertices, f32 y, BoneOf boneOf) {
    mdx::Geoset geoset;
    geoset.materialId = 0;
    std::vector<Vector2f> uvs;
    std::vector<u32> bones;
    for (u32 v = 0; v < vertices; ++v) {
        geoset.vertexPositions.push_back(Vector3f{static_cast<f32>(v / 2), y + static_cast<f32>(v % 2), 0});
        geoset.vertexNormals.push_back(Vector3f{0, 0, 1});
        uvs.push_back(Vector2f{static_cast<f32>(v / 2) * 0.01f, static_cast<f32>(v % 2)});
        const u32 bone = boneOf(v);
        auto at = std::find(bones.begin(), bones.end(), bone);
        if (at == bones.end()) {
            bones.push_back(bone);
            at = bones.end() - 1;
        }
        geoset.vertexGroups.push_back(static_cast<u8>(at - bones.begin()));
    }
    geoset.textureCoordinateSets.push_back(std::move(uvs));
    geoset.matrixIndices = bones;
    geoset.matrixGroups.assign(bones.size(), 1u);
    for (u32 i = 0; i + 2 < vertices; ++i) {
        const u16 a = static_cast<u16>(i), b = static_cast<u16>(i + 1), c = static_cast<u16>(i + 2);
        if (i % 2 == 0)
            geoset.faces.insert(geoset.faces.end(), {a, b, c});
        else
            geoset.faces.insert(geoset.faces.end(), {b, a, c});
    }
    return geoset;
}

/// Two strips and @p bones bones, at @p version.
mdx::Model TwoStrips(u32 version, u32 bones, const mdx::Geoset& a, const mdx::Geoset& b) {
    mdx::Model model;
    model.version = version;
    model.modelName = "strips";
    mdx::Texture texture;
    texture.fileName = "textures/t.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    material.layers.push_back(SdLayer(0));
    model.materials.push_back(material);
    for (u32 i = 0; i < bones; ++i) {
        mdx::Bone bone;
        bone.node = MakeNode("b" + std::to_string(i), i, mdx::Node::NO_PARENT);
        model.bones.push_back(bone);
        model.pivotPoints.push_back(Vector3f{0, 0, 0});
    }
    model.geosets = {a, b};
    return model;
}

edit::MergeCheck CheckTwo(const mdx::Model& source) {
    const wem::Document document = Convert(source);
    edit::MeshSelection pair;
    pair.SetAll({0, 1});
    pair.Add(0);
    return edit::CanMerge(document, 0, pair, ProfileOf(source.version), source.version);
}

} // namespace

TEST_CASE("a merge of an every-level mesh with a LOD 0 one is refused", "[mesh_edits][merge]") {
    Fixture f(1000);
    REQUIRE(f.Write({1}, [](edit::MeshProps& p) { p.lodLevel = wem::kAllLods; }));
    edit::MeshSelection pair;
    pair.SetAll({0, 1});
    pair.Add(0);
    CHECK(edit::CanMerge(f.Doc(), 0, pair, f.profile, f.version).refusal == edit::MergeRefusal::Lod);
    pair.SetAll({0, 4});
    pair.Add(0);
    CHECK(edit::CanMerge(f.Doc(), 0, pair, f.profile, f.version).refusal == edit::MergeRefusal::None);
}

// The game builds no geoset past 65,535 vertices (`kMaxGeosetVertices`). The
// count is what the export writes, cut pieces' shared vertices included.
TEST_CASE("a merge past 65,535 written vertices is refused, and one at it is not",
          "[mesh_edits][merge]") {
    const auto one = [](u32) { return 0u; };
    const edit::MergeCheck at = CheckTwo(TwoStrips(800, 1, Strip(32768, 0, one), Strip(32767, 4, one)));
    CHECK(at.refusal == edit::MergeRefusal::None);
    const edit::MergeCheck past = CheckTwo(TwoStrips(800, 1, Strip(32768, 0, one), Strip(32768, 4, one)));
    CHECK(past.refusal == edit::MergeRefusal::Vertices);
    CHECK(past.count > 65535);
}

TEST_CASE("a classic merge past 256 bone groups is refused, and one at it is not",
          "[mesh_edits][merge]") {
    // One bone per vertex, so each vertex's set is its own group.
    const edit::MergeCheck at = CheckTwo(TwoStrips(800, 257, Strip(128, 0, [](u32 v) { return v; }),
                                                   Strip(128, 4, [](u32 v) { return 128 + v; })));
    CHECK(at.refusal == edit::MergeRefusal::None);
    const edit::MergeCheck past = CheckTwo(TwoStrips(800, 257, Strip(128, 0, [](u32 v) { return v; }),
                                                     Strip(129, 4, [](u32 v) { return 128 + v; })));
    CHECK(past.refusal == edit::MergeRefusal::Groups);
    CHECK(past.count == 257);
}

TEST_CASE("a Reforged merge past a 256-bone palette is refused, and one at it is not",
          "[mesh_edits][merge]") {
    const edit::MergeCheck at = CheckTwo(TwoStrips(1000, 257, Strip(128, 0, [](u32 v) { return v; }),
                                                   Strip(128, 4, [](u32 v) { return 128 + v; })));
    CHECK(at.refusal == edit::MergeRefusal::None);
    const edit::MergeCheck past = CheckTwo(TwoStrips(1000, 257, Strip(128, 0, [](u32 v) { return v; }),
                                                     Strip(129, 4, [](u32 v) { return 128 + v; })));
    CHECK(past.refusal == edit::MergeRefusal::Palette);
    CHECK(past.count == 257);
}

// ---- Merge: the journal -------------------------------------------------------------

TEST_CASE("undoing a merge restores every mesh, those after the absorbed ones too",
          "[mesh_edits][merge]") {
    const u32 version = GENERATE(800u, 1000u);
    INFO("v" << version);
    Fixture f(version);
    const wem::Document original = f.Doc();
    REQUIRE(f.Merge({1, 3}, 1));
    const wem::Document merged = f.Doc();
    CHECK(f.Model().meshes.size() == 5);
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    CHECK(f.session.MeshPicks().Items() == std::vector<u32>{1, 3});
    CHECK(f.session.MeshPicks().Primary() == 1u);
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), merged));
}

TEST_CASE("a mixed history with two merges undoes to the start and redoes to the end",
          "[mesh_edits][merge]") {
    Fixture f(1000);
    const wem::Document original = f.Doc();
    const u32 numbering = f.session.MeshNumbering();
    REQUIRE(f.Merge({0, 1}, 0));
    REQUIRE(f.Write({1}, [](edit::MeshProps& p) { p.tint.hidden = false; })); // was mesh 2
    REQUIRE(f.session.Commit(edit::SetSectionMaterials(f.Doc(), 0, {{0, 0}}, 1)));
    wem::Transform moved = f.Model().nodes.nodes[0].local;
    moved.translation.x += 3.0f;
    REQUIRE(f.session.Commit(edit::SetNodeLocal(f.Model().nodes, 0, moved)));
    REQUIRE(f.Merge({1, 2, 4}, 4)); // was meshes 2, 3 and 5
    CHECK(f.Model().meshes.size() == 3);
    const wem::Document end = f.Doc();
    CHECK(f.session.MeshNumbering() == numbering + 2);

    while (f.session.CanUndo())
        REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    while (f.session.CanRedo())
        REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), end));
}

// ---- Delete (§7.5) ---------------------------------------------------------
//
// The one command in this workspace that takes geometry AWAY, so the one whose
// undo has to put back more than a value: the meshes, the `Section` channels
// that drove them, those channels' sub-tracks, and every §5.12 referencer that
// named a mesh by index.

TEST_CASE("a deleted mesh takes its channel with it, and undo puts the document back to the byte",
          "[mesh_edits][delete]") {
    Fixture f(800);
    const wem::Document before = f.Doc();
    const usize meshes = f.Model().meshes.size();
    const usize channels = f.Model().animChannels.channels.size();
    // Mesh 4 is the one with an alpha track of its own (§14's fixture).
    REQUIRE(edit::AnimationsKeyingMesh(f.Doc(), 0, 4) == 1);

    f.session.MeshPicks().SetAll({4});
    REQUIRE(f.session.DeleteSelectedMeshes());
    CHECK(f.Model().meshes.size() == meshes - 1);
    // ERASED, not invalidated: a channel naming a mesh that is gone fails
    // `Validate`, and nothing would ever repoint it.
    CHECK(f.Model().animChannels.channels.size() == channels - 1);
    for (const wem::AnimChannel& channel : f.Model().animChannels.channels)
        CHECK(channel.target.mesh != wem::kInvalidIndex);
    CHECK_FALSE(wem::Validate(f.Doc(), wem::ValidateLevel::Profile).hasErrors());
    // The file the export would write has one geoset fewer and no record for it.
    CHECK(f.Export().geosets.size() == meshes - 1);

    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(before, f.Doc()));
    // And the selection is what it took back.
    CHECK(f.session.MeshPicks().Items() == std::vector<u32>{4});
}

TEST_CASE("a delete renumbers what named the meshes after it", "[mesh_edits][delete]") {
    Fixture f(800);
    // The bone gated on mesh 3, before and after mesh 0 goes: the gate follows
    // the mesh, it does not follow the index (§5.12's table).
    const auto gateOf = [&](const char* name) {
        for (const wem::Node& node : f.Model().nodes.nodes)
            if (node.name == name)
                if (const auto* bone = std::get_if<wem::BonePayload>(&node.payload))
                    return bone->gateMesh;
        return wem::kInvalidIndex;
    };
    const u32 gated = gateOf("gate");
    REQUIRE(gated != wem::kInvalidIndex);
    REQUIRE(gated != 0u);
    const wem::Mesh kept = f.Model().meshes[gated];

    f.session.MeshPicks().SetAll({0});
    REQUIRE(f.session.DeleteSelectedMeshes());
    REQUIRE(gateOf("gate") == gated - 1);
    CHECK(wem::SameReflected(kept, f.Model().meshes[gated - 1]));
    CHECK_FALSE(wem::Validate(f.Doc(), wem::ValidateLevel::Profile).hasErrors());

    REQUIRE(f.session.Undo());
    CHECK(gateOf("gate") == gated);
}

TEST_CASE("every mesh can go, and the model is still a model", "[mesh_edits][delete]") {
    Fixture f(800);
    const wem::Document before = f.Doc();
    std::vector<u32> all(f.Model().meshes.size());
    for (u32 m = 0; m < all.size(); ++m)
        all[m] = m;
    f.session.MeshPicks().SetAll(all);
    REQUIRE(f.session.DeleteSelectedMeshes());
    CHECK(f.Model().meshes.empty());
    // No geometry is a state, not a corruption: nothing names a mesh that is
    // not there, and Create is how it stops being that state.
    CHECK_FALSE(wem::Validate(f.Doc(), wem::ValidateLevel::Profile).hasErrors());
    CHECK(f.Export().geosets.empty());

    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(before, f.Doc()));
}

TEST_CASE("a delete redoes to exactly what it undid", "[mesh_edits][delete]") {
    Fixture f(800);
    f.session.MeshPicks().SetAll({1, 4});
    REQUIRE(f.session.DeleteSelectedMeshes());
    const wem::Document deleted = f.Doc();
    REQUIRE(f.session.Undo());
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(deleted, f.Doc()));
}

TEST_CASE("deleting nothing is no entry", "[mesh_edits][delete]") {
    Fixture f(800);
    f.session.MeshPicks().Clear();
    CHECK_FALSE(f.session.DeleteSelectedMeshes());
    CHECK(f.session.JournalSize() == 0);
}
