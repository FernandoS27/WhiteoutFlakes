// G11 — the Materials workspace's edits (EDIT_MODE_MATERIALS_DESIGN.md §14).
//
// Every case is driven through `EditSession`, the way the panel drives it, and
// every undo is checked with `SameReflected` over the whole `wem::Document`:
// "undo put it back" means byte-identical reflection, not "the fields someone
// remembered to compare look right".
//
// The fixture is §14's: a v1100 file whose materials land in both Warcraft III
// sets, four slots, a particle emitter with a texture, a ribbon with a material,
// and keyed alpha, flipbook, fresnel and UV animation. A Reforged model uses SD
// materials as well as HD ones and a classic model SD alone, so the Reforged set
// binds every slot and the classic set only the SD ones.

#include "edit/create_commit.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/material_edits.h"
#include "edit/material_preview.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/validate.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;

namespace {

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

mdx::Layer SdLayer(u32 texture, mdx::Layer::FilterMode filter = mdx::Layer::FilterMode::None) {
    mdx::Layer layer;
    layer.filterMode = filter;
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

mdx::Geoset GeosetOn(u32 material) {
    mdx::Geoset geoset;
    geoset.lodName = "geoset" + std::to_string(material);
    geoset.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = material;
    return geoset;
}

/// Slot 0: SD, keyed alpha and a keyed TXAN, worn by geoset 0 and the ribbon.
/// Slot 1: HD only, a keyed fresnel, geoset 1. Slot 2: an SD layer flipbooking
/// over textures 0 and 6, and an HD layer, geoset 2. Slot 3: SD, worn by
/// nothing. Every slot is bound in Reforged; slot 1 is not in classic.
mdx::Model MakeModel() {
    mdx::Model model;
    model.version = 1100;
    model.modelName = "materials";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    for (u32 t = 0; t < 7; ++t) {
        mdx::Texture texture;
        texture.fileName = "textures/t" + std::to_string(t) + ".blp";
        texture.flags = mdx::Texture::Flag::WrapWidth | mdx::Texture::Flag::WrapHeight;
        model.textures.push_back(texture);
    }

    mdx::Material keyed;
    keyed.layers.push_back(SdLayer(0));
    keyed.layers[0].alphaTracks = MakeTrack<f32>({0, 1000}, {1.0f, 0.25f});
    keyed.layers[0].textureAnimationId = 0;
    model.materials.push_back(keyed);

    mdx::Material rim;
    rim.layers.push_back(HdLayer());
    rim.layers[0].fresnelOpacity = 0.5f;
    rim.layers[0].fresnelAlphaTracks = MakeTrack<f32>({0, 1000}, {0.5f, 1.0f});
    model.materials.push_back(rim);

    mdx::Material both;
    both.layers.push_back(SdLayer(6));
    both.layers[0].textureIdTracks = MakeTrack<u32>({0, 500}, {0, 6});
    both.layers.push_back(HdLayer());
    model.materials.push_back(both);

    mdx::Material spare;
    spare.layers.push_back(SdLayer(1));
    model.materials.push_back(spare);

    mdx::TextureAnimation scroll;
    scroll.translationTracks =
        MakeTrack<Vector3f>({0, 1000}, {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}});
    model.textureAnimations.push_back(scroll);

    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    model.bones.push_back(root);

    mdx::ParticleEmitter2 particles;
    particles.node.name = "particles";
    particles.node.objectId = 1;
    particles.node.parentId = 0;
    particles.textureId = 6;
    model.particleEmitters2.push_back(particles);

    mdx::RibbonEmitter ribbon;
    ribbon.node.name = "ribbon";
    ribbon.node.objectId = 2;
    ribbon.node.parentId = 0;
    ribbon.materialId = 0;
    ribbon.rows = 2;
    ribbon.columns = 2;
    ribbon.textureSlotTracks = MakeTrack<u32>({0, 500}, {0, 3});
    model.ribbonEmitters.push_back(ribbon);

    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 0}, Vector3f{0, 0, 0}};
    for (u32 m = 0; m < 3; ++m)
        model.geosets.push_back(GeosetOn(m));
    return model;
}

wem::Document Convert() {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(MakeModel());
    REQUIRE(result.ok());
    return std::move(*result.value);
}

struct Fixture {
    edit::EditSession session{Convert(), wem::ProfileId::Wc3Reforged};

    wem::Document& Doc() {
        return session.Document();
    }
    wem::Model& Model() {
        return session.Document().models[0];
    }
    const wem::ProfileMaterialSet& Set(wem::ProfileId profile) {
        const wem::ProfileMaterialSet* set = Model().setFor(profile);
        REQUIRE(set != nullptr);
        return *set;
    }
    mdx::Model Export(wem::ProfileId profile) {
        const wem::MdxConverter converter;
        wem::Result<mdx::Model> out = converter.toMdx(Doc(), profile, 1100);
        REQUIRE(out.ok());
        return std::move(*out.value);
    }
};

u32 Bound(const wem::ProfileMaterialSet& set, u32 slot) {
    return slot < set.slotBindings.size() ? set.slotBindings[slot].byLook[0] : wem::kInvalidIndex;
}

usize ChannelsOnSlot(const wem::Model& model, u32 slot) {
    usize count = 0;
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        count += wem::IsMaterialTarget(channel.target.kind) && channel.target.material.slot == slot;
    return count;
}

u32 ErrorsOf(const wem::Document& document) {
    u32 errors = 0;
    for (const wem::Diagnostic& entry : wem::Validate(document, wem::ValidateLevel::Profile).all())
        errors += entry.severity == wem::Severity::Error;
    return errors;
}

} // namespace

TEST_CASE("the fixture carries what the arms need", "[material_edits]") {
    Fixture f;
    REQUIRE(f.Model().materialSlots.size() == 4u);
    CHECK(Bound(f.Set(wem::ProfileId::Wc3Classic), 0) != wem::kInvalidIndex);
    // An HD model uses SD materials too; a classic one never uses HD.
    CHECK(Bound(f.Set(wem::ProfileId::Wc3Reforged), 0) != wem::kInvalidIndex);
    CHECK(Bound(f.Set(wem::ProfileId::Wc3Classic), 1) == wem::kInvalidIndex);
    CHECK(Bound(f.Set(wem::ProfileId::Wc3Reforged), 1) != wem::kInvalidIndex);
    CHECK(Bound(f.Set(wem::ProfileId::Wc3Classic), 2) != wem::kInvalidIndex);
    CHECK(Bound(f.Set(wem::ProfileId::Wc3Reforged), 2) != wem::kInvalidIndex);
    CHECK(ChannelsOnSlot(f.Model(), 0) >= 2u); // alpha and UV translation
    CHECK(ChannelsOnSlot(f.Model(), 1) == 1u); // the fresnel alpha
    CHECK(ChannelsOnSlot(f.Model(), 2) >= 1u); // the flipbook
    CHECK(edit::UsersOfSlot(f.Model(), 0).nodes.size() == 1u); // the ribbon
    CHECK(edit::UnusedSlots(f.Model()) == std::vector<u32>{3});
    CHECK(ErrorsOf(f.Doc()) == 0u);
}

TEST_CASE("New binds every carried set, interns the neutrals once, and undoes exactly",
          "[material_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const usize textures = f.Doc().textures.size();

    REQUIRE(f.session.Commit(edit::AddMaterial(f.Doc(), 0, 0)));
    CHECK(f.Model().materialSlots.size() == 5u);
    CHECK(f.Model().materialSlots[4] == "Material 1");
    CHECK(f.session.MaterialPicks().slot == 4u);
    const wem::ProfileMaterialSet& classic = f.Set(wem::ProfileId::Wc3Classic);
    const wem::ProfileMaterialSet& hd = f.Set(wem::ProfileId::Wc3Reforged);
    REQUIRE(Bound(classic, 4) < classic.materials.size());
    REQUIRE(Bound(hd, 4) < hd.materials.size());
    CHECK(classic.materials[Bound(classic, 4)].sync() == wem::NativeSync::InSync);
    CHECK(hd.materials[Bound(hd, 4)].name == "Material 1");
    // Four neutrals the fixture's own six textures do not already name by path
    // (normal, ORM, black, environment) plus the team colour replaceable.
    const usize afterFirst = f.Doc().textures.size();
    CHECK(afterFirst == textures + 5u);

    REQUIRE(f.session.Commit(edit::AddMaterial(f.Doc(), 0, 1)));
    CHECK(f.Model().materialSlots[5] == "Material 2");
    CHECK(f.Doc().textures.size() == afterFirst); // interned once, reused after
    CHECK(ErrorsOf(f.Doc()) == 0u);
    const wem::Document added = f.Doc();

    REQUIRE(f.session.Undo());
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    CHECK(f.session.MaterialPicks().slot == 3u); // pruned back into the list
    REQUIRE(f.session.Redo());
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), added));
}

TEST_CASE("New with no texture to wear is refused", "[material_edits]") {
    Fixture f;
    CHECK(edit::AddMaterial(f.Doc(), 0, 99).empty());
}

TEST_CASE("Copy binds where the source did and animates as it does", "[material_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const usize channels = f.Model().animChannels.channels.size();

    REQUIRE(f.session.Commit(edit::CopyMaterial(f.Doc(), 0, 1)));
    CHECK(f.Model().materialSlots[4] == "material_1 copy");
    // Only Reforged binds the source, so only Reforged binds the copy.
    CHECK(Bound(f.Set(wem::ProfileId::Wc3Classic), 4) == wem::kInvalidIndex);
    CHECK(Bound(f.Set(wem::ProfileId::Wc3Reforged), 4) != wem::kInvalidIndex);
    // The fresnel channel duplicated with a fresh id, retargeted.
    REQUIRE(f.Model().animChannels.channels.size() == channels + 1u);
    const wem::AnimChannel& copy = f.Model().animChannels.channels.back();
    CHECK(copy.target.material.slot == 4u);
    for (usize i = 0; i < channels; ++i)
        CHECK(f.Model().animChannels.channels[i].id != copy.id);

    // What matters: the copy's exported material carries the same track.
    const mdx::Model out = f.Export(wem::ProfileId::Wc3Reforged);
    REQUIRE(out.materials.size() == 5u);
    const mdx::Track<f32>& source = out.materials[1].layers[0].fresnelAlphaTracks;
    const mdx::Track<f32>& copied = out.materials[4].layers[0].fresnelAlphaTracks;
    REQUIRE(source.isUsed);
    REQUIRE(copied.isUsed);
    CHECK(copied.keys_data == source.keys_data);
    CHECK(copied.timestamps == source.timestamps);

    // A second copy is "copy 2".
    REQUIRE(f.session.Commit(edit::CopyMaterial(f.Doc(), 0, 1)));
    CHECK(f.Model().materialSlots[5] == "material_1 copy 2");

    REQUIRE(f.session.Undo());
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("A copy of a UV-animated material scrolls as the source does", "[material_edits]") {
    Fixture f;
    REQUIRE(f.session.Commit(edit::CopyMaterial(f.Doc(), 0, 0)));
    const mdx::Model out = f.Export(wem::ProfileId::Wc3Classic);
    REQUIRE(out.materials.size() == 5u);
    const u32 source = out.materials[0].layers[0].textureAnimationId;
    const u32 copied = out.materials[4].layers[0].textureAnimationId;
    REQUIRE(source < out.textureAnimations.size());
    REQUIRE(copied < out.textureAnimations.size());
    CHECK(source != copied);
    CHECK(out.textureAnimations[copied].translationTracks.keys_data ==
          out.textureAnimations[source].translationTracks.keys_data);
    CHECK(out.materials[4].layers[0].alphaTracks.keys_data ==
          out.materials[0].layers[0].alphaTracks.keys_data);
}

TEST_CASE("Rename refuses an empty or a taken name and mirrors onto the materials",
          "[material_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    CHECK(edit::CheckMaterialName(f.Model(), 2, "") == edit::NameProblem::Empty);
    CHECK(edit::CheckMaterialName(f.Model(), 2, "material_0") == edit::NameProblem::Taken);
    CHECK(edit::RenameMaterial(f.Doc(), 0, 2, "material_0").empty());
    CHECK(edit::RenameMaterial(f.Doc(), 0, 2, "material_2").empty()); // unchanged
    CHECK(wem::SameReflected(f.Doc(), original));

    REQUIRE(f.session.Commit(edit::RenameMaterial(f.Doc(), 0, 2, "Glow")));
    CHECK(f.Model().materialSlots[2] == "Glow");
    const wem::ProfileMaterialSet& classic = f.Set(wem::ProfileId::Wc3Classic);
    const wem::ProfileMaterialSet& hd = f.Set(wem::ProfileId::Wc3Reforged);
    CHECK(classic.materials[Bound(classic, 2)].name == "Glow");
    CHECK(hd.materials[Bound(hd, 2)].name == "Glow");
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("Delete: an unused slot at once, a used one only with a replacement",
          "[material_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();

    SECTION("unused") {
        f.session.MaterialPicks().slot = 3;
        REQUIRE(f.session.Commit(edit::RemoveMaterialSlots(f.Doc(), 0, {3}, wem::kInvalidIndex)));
        CHECK(f.Model().materialSlots.size() == 3u);
        CHECK(f.session.MaterialPicks().slot == 2u); // the one above: it was last
        REQUIRE(f.session.Undo());
        CHECK(wem::SameReflected(f.Doc(), original));
        CHECK(f.session.MaterialPicks().slot == 3u);
    }
    SECTION("used, and nothing named for its users: refused, untouched") {
        std::string why;
        CHECK(edit::RemoveMaterialSlots(f.Doc(), 0, {0}, wem::kInvalidIndex, &why).empty());
        CHECK_FALSE(why.empty());
        CHECK(wem::SameReflected(f.Doc(), original));
        // Slot 1 is Reforged-only, and slot 0's geoset draws in Classic.
        CHECK(edit::RemoveMaterialSlots(f.Doc(), 0, {0}, 1).empty());
        CHECK(wem::SameReflected(f.Doc(), original));
        const std::vector<u32> offered = edit::ReplacementSlots(f.Model(), 0);
        CHECK(std::find(offered.begin(), offered.end(), 1u) == offered.end());
        CHECK(std::find(offered.begin(), offered.end(), 2u) != offered.end());
    }
    SECTION("used, with a replacement: users repointed, channels invalidated") {
        const usize onSlot = ChannelsOnSlot(f.Model(), 0);
        f.session.MaterialPicks().slot = 0;
        edit::MaterialRemoveEdit remove = edit::RemoveMaterialSlots(f.Doc(), 0, {0}, 2);
        REQUIRE_FALSE(remove.empty());
        CHECK(remove.invalidatedChannels == onSlot);
        CHECK(remove.remap == std::vector<u32>{wem::kInvalidIndex, 0, 1, 2});
        REQUIRE(f.session.Commit(std::move(remove)));
        const wem::Document removed = f.Doc();

        // Geoset 0 took slot 2, which is slot 1 now; so did the ribbon.
        CHECK(f.Model().meshes[0].sections[0].materialSlot == 1u);
        CHECK(edit::UsersOfSlot(f.Model(), 1).nodes.size() == 1u);
        CHECK(f.session.MaterialPicks().slot == 0u);
        CHECK(ErrorsOf(f.Doc()) == 0u);
        // Exported, the ribbon names the replacement's material.
        const mdx::Model out = f.Export(wem::ProfileId::Wc3Classic);
        REQUIRE(out.ribbonEmitters.size() == 1u);
        CHECK(out.ribbonEmitters[0].materialId == 1u);

        REQUIRE(f.session.Undo());
        CHECK(wem::SameReflected(f.Doc(), original));
        CHECK(f.session.MaterialPicks().slot == 0u);
        REQUIRE(f.session.Redo());
        CHECK(wem::SameReflected(f.Doc(), removed));
    }
}

TEST_CASE("Purge removes every slot nothing uses, as one entry", "[material_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    REQUIRE(f.session.Commit(edit::AddMaterial(f.Doc(), 0, 0)));
    const std::vector<u32> unused = edit::UnusedSlots(f.Model());
    CHECK(unused == std::vector<u32>{3, 4});
    REQUIRE(f.session.Commit(edit::RemoveMaterialSlots(f.Doc(), 0, unused, wem::kInvalidIndex)));
    CHECK(f.Model().materialSlots.size() == 3u);
    CHECK(edit::UnusedSlots(f.Model()).empty());
    REQUIRE(f.session.Undo());
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("Add to a profile binds the slot there over the other set's map", "[material_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    CHECK(edit::AddMaterialToProfile(f.Doc(), 0, 0, wem::ProfileId::Wc3Classic).empty());
    // The HD-only slot, into the classic set: an SD default over its map.
    REQUIRE(f.session.Commit(edit::AddMaterialToProfile(f.Doc(), 0, 1, wem::ProfileId::Wc3Classic)));
    const wem::ProfileMaterialSet& classic = f.Set(wem::ProfileId::Wc3Classic);
    REQUIRE(Bound(classic, 1) < classic.materials.size());
    const wem::Material& added = classic.materials[Bound(classic, 1)];
    CHECK(added.name == "material_1");
    CHECK(edit::ColourMapOf(added) == 0u); // the HD material's colour map
    const auto* block = std::get_if<wem::native::MdxMaterial>(&added.Native());
    REQUIRE(block != nullptr);
    REQUIRE(block->layers.size() == 1u);
    CHECK(block->layers[0].shaderType == wem::native::MdxShaderType::SD);
    CHECK(ErrorsOf(f.Doc()) == 0u);
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("Geoset materials: the coverage rule, and undo", "[material_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    // Geoset 0 draws in Classic; slot 1 is Reforged-only.
    CHECK(edit::SetSectionMaterials(f.Doc(), 0, {{0, 0}}, 1).empty());
    REQUIRE(f.session.Commit(edit::SetSectionMaterials(f.Doc(), 0, {{0, 0}}, 3)));
    CHECK(f.Model().meshes[0].sections[0].materialSlot == 3u);
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("A value edit writes the block, keeps the material in sync, and undoes",
          "[material_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const wem::ProfileMaterialSet& classic = f.Set(wem::ProfileId::Wc3Classic);
    const u32 material = Bound(classic, 0);
    wem::native::MdxMaterial block =
        std::get<wem::native::MdxMaterial>(classic.materials[material].Native());
    block.layers[0].subTextures[0].textureId = 2;
    REQUIRE(f.session.Commit(edit::SetMaterialBlock(f.Doc(), 0, wem::ProfileId::Wc3Classic,
                                                    material, block)));
    CHECK(f.Set(wem::ProfileId::Wc3Classic).materials[material].sync() == wem::NativeSync::InSync);
    CHECK(f.Export(wem::ProfileId::Wc3Classic).materials[0].layers[0].subTextures[0].textureId == 2u);
    // The same block again changes nothing and journals nothing.
    CHECK(edit::SetMaterialBlock(f.Doc(), 0, wem::ProfileId::Wc3Classic, material, block).empty());
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("Textures: New finds a duplicate, Copy adds one, Delete repoints and undoes",
          "[material_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();

    wem::TextureRef duplicate;
    duplicate.path = "Textures\\T3.BLP";
    CHECK(edit::FindTexture(f.Doc(), duplicate) == 3u);
    CHECK(edit::AddTexture(f.Doc(), duplicate).empty());

    REQUIRE(f.session.Commit(edit::CopyTexture(f.Doc(), 3)));
    CHECK(f.Doc().textures.size() == 8u);
    CHECK(f.session.MaterialPicks().texture == 7u);
    CHECK(edit::UnusedTextures(f.Doc()) == std::vector<u32>{7});

    // Texture 6: the flipbook's second frame, the SD layer of slot 2 and the
    // particle emitter. It goes to texture 5.
    const wem::TextureReferencerCount users = wem::CountTextureReferencers(f.Doc(), 6);
    CHECK(users.materialLayers >= 1u);
    CHECK(users.payloadLinks == 1u);
    CHECK(users.flipbookKeys >= 1u);
    // The same, as what they are: each once.
    const edit::TextureUsers named = edit::UsersOfTexture(f.Doc(), 0, 6);
    CHECK(std::find(named.slots.begin(), named.slots.end(), 2u) != named.slots.end());
    CHECK(named.nodes.size() == 1u);
    CHECK(named.sets.size() == 1u);
    CHECK(edit::UsersOfTexture(f.Doc(), 0, 7).empty());
    CHECK(edit::RemoveTextures(f.Doc(), {6}, wem::kInvalidIndex).empty());
    const mdx::Model before = f.Export(wem::ProfileId::Wc3Classic);
    REQUIRE(f.session.Commit(edit::RemoveTextures(f.Doc(), {6}, 5)));
    const mdx::Model after = f.Export(wem::ProfileId::Wc3Classic);
    REQUIRE(after.particleEmitters2.size() == 1u);
    CHECK(after.textures[after.particleEmitters2[0].textureId].fileName == "textures/t5.blp");
    // The ribbon's KRTX keys are cells of its grid, not textures: they stay.
    CHECK(after.ribbonEmitters[0].textureSlotTracks.keys_data ==
          before.ribbonEmitters[0].textureSlotTracks.keys_data);
    CHECK(ErrorsOf(f.Doc()) == 0u);

    REQUIRE(f.session.Undo());
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("A texture's wrap word re-derives the materials that sample it, in one entry",
          "[material_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    wem::TextureRef clamped = f.Doc().textures[0];
    clamped.flags = 0;
    edit::TextureValueEdit change = edit::SetTexture(f.Doc(), 0, clamped);
    REQUIRE_FALSE(change.empty());
    CHECK_FALSE(change.materials.empty());
    for (const auto& entry : change.materials)
        CHECK_FALSE(wem::SameReflected(entry.before, entry.after));
    REQUIRE(f.session.Commit(std::move(change)));
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("A mixed history undoes to the start and redoes to the end", "[material_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    REQUIRE(f.session.Commit(edit::AddMaterial(f.Doc(), 0, 0)));
    REQUIRE(f.session.Commit(edit::RenameMaterial(f.Doc(), 0, 4, "Fresh")));
    REQUIRE(f.session.Commit(edit::RemoveMaterialSlots(f.Doc(), 0, {3}, wem::kInvalidIndex)));
    const wem::ProfileMaterialSet& classic = f.Set(wem::ProfileId::Wc3Classic);
    const u32 material = Bound(classic, 3); // "Fresh", renumbered from 4
    REQUIRE(material < classic.materials.size());
    wem::native::MdxMaterial block =
        std::get<wem::native::MdxMaterial>(classic.materials[material].Native());
    block.layers[0].alpha = 0.5f;
    REQUIRE(f.session.Commit(edit::SetMaterialBlock(f.Doc(), 0, wem::ProfileId::Wc3Classic,
                                                    material, block)));
    REQUIRE(f.session.Commit(edit::CopyMaterial(f.Doc(), 0, 3)));
    CHECK(f.Model().materialSlots.back() == "Fresh copy");
    const wem::Document end = f.Doc();
    const u32 numbering = f.session.MaterialNumbering();

    while (f.session.CanUndo())
        REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    while (f.session.CanRedo())
        REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), end));
    CHECK(f.session.MaterialNumbering() > numbering);
}

// ============================================================================
// G11 values and stack arms: the form's own arithmetic, through the session,
// read back where the exporter writes it (§14).
// ============================================================================

namespace {

/// A small model of @p version with @p material as its only material.
mdx::Model OneMaterial(u32 version, const mdx::Material& material, u32 textures = 6) {
    mdx::Model model;
    model.version = version;
    model.modelName = "stack";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    for (u32 t = 0; t < textures; ++t) {
        mdx::Texture texture;
        texture.fileName = "textures/s" + std::to_string(t) + ".blp";
        texture.flags = mdx::Texture::Flag::WrapWidth | mdx::Texture::Flag::WrapHeight;
        model.textures.push_back(texture);
    }
    model.materials.push_back(material);
    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    model.bones.push_back(root);
    model.pivotPoints = {Vector3f{0, 0, 0}};
    model.geosets.push_back(GeosetOn(0));
    return model;
}

struct Small {
    edit::EditSession session;
    wem::ProfileId profile;

    Small(const mdx::Model& model, wem::ProfileId edited)
        : session(Convert(model), edited), profile(edited) {}

    static wem::Document Convert(const mdx::Model& model) {
        const wem::MdxConverter converter;
        wem::Result<wem::Document> result = converter.fromMdx(model);
        REQUIRE(result.ok());
        return std::move(*result.value);
    }
    wem::Document& Doc() {
        return session.Document();
    }
    wem::native::MdxMaterial Block() {
        const wem::ProfileMaterialSet* set = Doc().models[0].setFor(profile);
        REQUIRE(set != nullptr);
        return std::get<wem::native::MdxMaterial>(set->materials[0].Native());
    }
    const wem::Material& Material() {
        return Doc().models[0].setFor(profile)->materials[0];
    }
    bool Write(const wem::native::MdxMaterial& block, const std::vector<u32>& remap = {}) {
        return session.Commit(edit::SetMaterialBlock(Doc(), 0, profile, 0, block, remap));
    }
    mdx::Model Export(u32 version) {
        const wem::MdxConverter converter;
        wem::Result<mdx::Model> out = converter.toMdx(Doc(), profile, version);
        REQUIRE(out.ok());
        return std::move(*out.value);
    }
    const wem::AnimChannel* Alpha() {
        for (const wem::AnimChannel& channel : Doc().models[0].animChannels.channels)
            if (channel.target.kind == wem::TrackTarget::Kind::MaterialLayer &&
                channel.target.channel == wem::Channel::Alpha)
                return &channel;
        return nullptr;
    }
};

mdx::Layer V800Layer(u32 texture, mdx::Layer::FilterMode filter = mdx::Layer::FilterMode::None) {
    mdx::Layer layer;
    layer.filterMode = filter;
    layer.textureId = texture;
    layer.textureAnimationId = 0xFFFFFFFF;
    return layer;
}

} // namespace

TEST_CASE("A colour map is written where the renderer reads it", "[material_edits][values]") {
    SECTION("v1100: the first sub-texture") {
        mdx::Material material;
        material.layers.push_back(SdLayer(0));
        Small s(OneMaterial(1100, material), wem::ProfileId::Wc3Classic);
        wem::native::MdxMaterial block = s.Block();
        edit::SetColourMap(block.layers[0], 3);
        REQUIRE(s.Write(block));
        CHECK(s.Material().sync() == wem::NativeSync::InSync);
        CHECK(s.Material().Common().inputAt(0)->texture == 3u);
        CHECK(edit::ColourMapOfLayer(s.Block().layers[0]) == 3u);
        const mdx::Model out = s.Export(1100);
        REQUIRE_FALSE(out.materials[0].layers[0].subTextures.empty());
        CHECK(out.materials[0].layers[0].subTextures[0].textureId == 3u);
    }
    SECTION("v800: textureId") {
        mdx::Material material;
        material.layers.push_back(V800Layer(0));
        Small s(OneMaterial(800, material), wem::ProfileId::Wc3Classic);
        wem::native::MdxMaterial block = s.Block();
        edit::SetColourMap(block.layers[0], 2);
        REQUIRE(s.Write(block));
        CHECK(s.Material().Common().inputAt(0)->texture == 2u);
        CHECK(s.Export(800).materials[0].layers[0].textureId == 2u);
    }
}

TEST_CASE("The stack: a swap moves the alpha track, a removal invalidates it, the last stays",
          "[material_edits][stack]") {
    mdx::Material material;
    material.layers.push_back(V800Layer(0));
    material.layers.push_back(V800Layer(1, mdx::Layer::FilterMode::Blend));
    material.layers[1].alphaTracks = MakeTrack<f32>({0, 1000}, {1.0f, 0.25f});
    Small s(OneMaterial(800, material), wem::ProfileId::Wc3Classic);
    const wem::Document original = s.Doc();
    REQUIRE(s.Alpha() != nullptr);
    REQUIRE(s.Alpha()->target.sub == 1u);

    const edit::LayerEdit up = edit::MoveLayer(s.Block(), 1, true);
    REQUIRE(up.ok);
    REQUIRE(s.Write(up.block, up.remap));
    CHECK(s.Alpha()->target.sub == 0u);
    mdx::Model out = s.Export(800);
    CHECK(out.materials[0].layers[0].textureId == 1u);
    CHECK(out.materials[0].layers[0].alphaTracks.isUsed);
    CHECK_FALSE(out.materials[0].layers[1].alphaTracks.isUsed);

    const edit::LayerEdit remove = edit::RemoveLayer(s.Block(), 0);
    REQUIRE(remove.ok);
    REQUIRE(s.Write(remove.block, remove.remap));
    CHECK(s.Alpha()->target.material.slot == wem::kInvalidIndex);
    out = s.Export(800);
    REQUIRE(out.materials[0].layers.size() == 1u);
    CHECK_FALSE(out.materials[0].layers[0].alphaTracks.isUsed);

    // The last layer is refused: an empty stack draws untextured white.
    CHECK_FALSE(edit::RemoveLayer(s.Block(), 0).ok);

    while (s.session.CanUndo())
        REQUIRE(s.session.Undo());
    CHECK(wem::SameReflected(s.Doc(), original));
}

TEST_CASE("The stack: several layers copied and taken out are one edit", "[material_edits][stack]") {
    mdx::Material material;
    material.layers.push_back(V800Layer(0));
    material.layers.push_back(V800Layer(1, mdx::Layer::FilterMode::Additive));
    material.layers.push_back(V800Layer(2, mdx::Layer::FilterMode::Blend));
    material.layers[2].alphaTracks = MakeTrack<f32>({0, 1000}, {1.0f, 0.4f});
    Small s(OneMaterial(800, material), wem::ProfileId::Wc3Classic);
    const wem::Document original = s.Doc();
    const auto textures = [&] {
        const mdx::Model model = s.Export(800);
        std::vector<u32> ids;
        for (const mdx::Layer& layer : model.materials[0].layers)
            ids.push_back(layer.textureId);
        return ids;
    };

    const u32 outer[] = {0, 2};
    const edit::LayerEdit copies = edit::DuplicateLayers(s.Block(), outer);
    REQUIRE(copies.ok);
    REQUIRE(s.Write(copies.block, copies.remap));
    CHECK(textures() == std::vector<u32>{0, 0, 1, 2, 2});
    // The keys stay with the layer that had them.
    CHECK(s.Alpha()->target.sub == 3u);

    const u32 most[] = {0, 1, 4};
    const edit::LayerEdit remove = edit::RemoveLayers(s.Block(), most);
    REQUIRE(remove.ok);
    REQUIRE(s.Write(remove.block, remove.remap));
    CHECK(textures() == std::vector<u32>{1, 2});
    CHECK(s.Alpha()->target.sub == 1u);

    // Refused when none would be left, as the last one is.
    const u32 all[] = {0, 1};
    CHECK_FALSE(edit::RemoveLayers(s.Block(), all).ok);

    while (s.session.CanUndo())
        REQUIRE(s.session.Undo());
    CHECK(wem::SameReflected(s.Doc(), original));
}

TEST_CASE("The stack: layers dragged to another place keep their order and their keys", "[material_edits][stack]") {
    mdx::Material material;
    for (u32 i = 0; i < 4; ++i)
        material.layers.push_back(V800Layer(i));
    material.layers[2].alphaTracks = MakeTrack<f32>({0, 1000}, {1.0f, 0.4f});
    Small s(OneMaterial(800, material), wem::ProfileId::Wc3Classic);
    const auto textures = [&] {
        const mdx::Model model = s.Export(800);
        std::vector<u32> ids;
        for (const mdx::Layer& layer : model.materials[0].layers)
            ids.push_back(layer.textureId);
        return ids;
    };

    const u32 pair[] = {0, 2};
    const edit::LayerEdit last = edit::MoveLayers(s.Block(), pair, 4);
    REQUIRE(last.ok);
    CHECK(last.remap == std::vector<u32>{2, 0, 3, 1});
    REQUIRE(s.Write(last.block, last.remap));
    CHECK(textures() == std::vector<u32>{1, 3, 0, 2});
    CHECK(s.Alpha()->target.sub == 3u);

    // Between two others, and back before the first.
    const u32 end[] = {3};
    const edit::LayerEdit middle = edit::MoveLayers(s.Block(), end, 1);
    REQUIRE(middle.ok);
    REQUIRE(s.Write(middle.block, middle.remap));
    CHECK(textures() == std::vector<u32>{1, 2, 3, 0});
    CHECK(s.Alpha()->target.sub == 1u);

    // Dropped where they are, past the end, or none at all: nothing to write.
    const u32 one[] = {1};
    CHECK_FALSE(edit::MoveLayers(s.Block(), one, 1).ok);
    CHECK_FALSE(edit::MoveLayers(s.Block(), one, 2).ok);
    CHECK_FALSE(edit::MoveLayers(s.Block(), one, 9).ok);
    CHECK_FALSE(edit::MoveLayers(s.Block(), {}, 0).ok);
}

TEST_CASE("The stack: a keyed HD layer duplicated and moved second keeps its track",
          "[material_edits][stack]") {
    // WhiteoutLib pins the import half (a second HD layer's ordinal); this is
    // the same case arrived at through the workspace.
    mdx::Material material;
    material.layers.push_back(HdLayer());
    material.layers[0].alphaTracks = MakeTrack<f32>({0, 1000}, {1.0f, 0.4f});
    Small s(OneMaterial(1200, material), wem::ProfileId::Wc3Reforged);

    const edit::LayerEdit duplicate = edit::DuplicateLayer(s.Block(), 0);
    REQUIRE(duplicate.ok);
    REQUIRE(s.Write(duplicate.block, duplicate.remap));
    const edit::LayerEdit down = edit::MoveLayer(s.Block(), 0, false);
    REQUIRE(down.ok);
    REQUIRE(s.Write(down.block, down.remap));
    CHECK(s.Alpha()->target.sub == 1u);
    CHECK(wem::Validate(s.Doc(), wem::ValidateLevel::Profile).countOf(wem::DiagCode::IndexOutOfRange) == 0u);
    const mdx::Model out = s.Export(1200);
    REQUIRE(out.materials[0].layers.size() == 2u);
    CHECK_FALSE(out.materials[0].layers[0].alphaTracks.isUsed);
    REQUIRE(out.materials[0].layers[1].alphaTracks.isUsed);
    CHECK(out.materials[0].layers[1].alphaTracks.keys_data.back() == Catch::Approx(0.4f));
}

TEST_CASE("The stack: two scrolling layers swapped each keep their own scroll",
          "[material_edits][stack][uv]") {
    mdx::Material material;
    material.layers.push_back(V800Layer(0));
    material.layers.push_back(V800Layer(1, mdx::Layer::FilterMode::Additive));
    material.layers[0].textureAnimationId = 0;
    material.layers[1].textureAnimationId = 1;
    mdx::Model model = OneMaterial(800, material);
    const auto scroll = [](Vector3f to) {
        mdx::TextureAnimation animation;
        animation.translationTracks = MakeTrack<Vector3f>({0, 1000}, {Vector3f{0, 0, 0}, to});
        return animation;
    };
    model.textureAnimations = {scroll(Vector3f{1, 0, 0}), scroll(Vector3f{0, 3, 0})};
    Small s(model, wem::ProfileId::Wc3Classic);

    const edit::LayerEdit swap = edit::MoveLayer(s.Block(), 0, false);
    REQUIRE(swap.ok);
    REQUIRE(s.Write(swap.block, swap.remap));
    const mdx::Model out = s.Export(800);
    REQUIRE(out.materials[0].layers.size() == 2u);
    const auto scrollOf = [&](u32 layer) {
        const u32 id = out.materials[0].layers[layer].textureAnimationId;
        REQUIRE(id < out.textureAnimations.size());
        return out.textureAnimations[id].translationTracks.keys_data.back();
    };
    CHECK(out.materials[0].layers[0].textureId == 1u);
    CHECK(scrollOf(0).y == Catch::Approx(3.0f));
    CHECK(scrollOf(1).x == Catch::Approx(1.0f));
}

TEST_CASE("A keyed fresnel typed to zero keeps its feature and its track", "[material_edits][values]") {
    Fixture f;
    const wem::ProfileMaterialSet& hd = f.Set(wem::ProfileId::Wc3Reforged);
    const u32 material = Bound(hd, 1);
    wem::native::MdxMaterial block =
        std::get<wem::native::MdxMaterial>(hd.materials[material].Native());
    block.layers[0].fresnelOpacity = 0.0f;
    REQUIRE(f.session.Commit(edit::SetMaterialBlock(f.Doc(), 0, wem::ProfileId::Wc3Reforged,
                                                    material, block)));
    CHECK(ChannelsOnSlot(f.Model(), 1) == 1u);
    CHECK(f.Export(wem::ProfileId::Wc3Reforged).materials[1].layers[0].fresnelAlphaTracks.isUsed);
}

TEST_CASE("A fresnel is added on a Reforged layer alone, one a layer, and undoes", "[material_edits][values]") {
    mdx::Material material;
    material.layers.push_back(HdLayer());
    material.layers.push_back(SdLayer(0));
    Small s(OneMaterial(1200, material), wem::ProfileId::Wc3Reforged);
    const auto fresnels = [&] {
        std::vector<u32> layers;
        for (const wem::MaterialFeature& feature : s.Material().Common().features)
            if (feature.kind() == wem::FeatureKind::Fresnel)
                layers.push_back(feature.layer);
        return layers;
    };
    REQUIRE(fresnels().empty());
    const wem::Document before = s.Doc();
    // A classic SD layer's shader reads none, and there is no third layer.
    CHECK(edit::AddFresnel(s.Doc(), 0, s.profile, 0, 1).empty());
    CHECK(edit::AddFresnel(s.Doc(), 0, s.profile, 0, 2).empty());
    REQUIRE(s.session.Commit(edit::AddFresnel(s.Doc(), 0, s.profile, 0, 0)));
    CHECK(fresnels() == std::vector<u32>{0u});
    CHECK(edit::AddFresnel(s.Doc(), 0, s.profile, 0, 0).empty());
    // At zero strength it draws nothing: the export keeps the layer's statics.
    CHECK(s.Export(1200).materials[0].layers[0].fresnelOpacity == 0.0f);
    REQUIRE(s.session.Undo());
    CHECK(wem::SameReflected(s.Doc(), before));
}

TEST_CASE("Stock puts back a slot's neutral in one entry, interning it when new",
          "[material_edits][values]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const wem::ProfileMaterialSet& hd = f.Set(wem::ProfileId::Wc3Reforged);
    const u32 material = Bound(hd, 1);
    edit::MaterialValueEdit stock =
        edit::SetSlotToStock(f.Doc(), 0, wem::ProfileId::Wc3Reforged, material, 0, 1);
    REQUIRE_FALSE(stock.empty());
    CHECK(stock.textures.size() == 1u); // normal.dds was not in the document
    REQUIRE(f.session.Commit(std::move(stock)));
    const wem::native::MdxMaterial& block = std::get<wem::native::MdxMaterial>(
        f.Set(wem::ProfileId::Wc3Reforged).materials[material].Native());
    CHECK(f.Doc().textures[block.layers[0].subTextures[1].textureId].path == "Textures/normal.dds");
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("Shader: a Reforged layer takes all four, reshaped where it is read; a classic one SD alone",
          "[material_edits][values]") {
    using Shader = wem::native::MdxShaderType;
    mdx::Material material;
    material.layers.push_back(HdLayer());
    Small s(OneMaterial(1200, material), wem::ProfileId::Wc3Reforged);
    const wem::Document original = s.Doc();
    const usize textures = s.Doc().textures.size();

    // HD -> SD: the colour map alone, and the layer reads back SD.
    REQUIRE(s.session.Commit(edit::SetLayerShader(s.Doc(), 0, s.profile, 0, 0, Shader::SD)));
    {
        const wem::native::MdxMaterial block = s.Block();
        REQUIRE(block.layers.size() == 1u);
        CHECK(block.layers[0].shaderType == Shader::SD);
        CHECK_FALSE(block.layers[0].isHd);
        REQUIRE(block.layers[0].subTextures.size() == 1u);
        CHECK(block.layers[0].subTextures[0].textureId == 0u);
        const mdx::Model out = s.Export(1200);
        CHECK(out.materials[0].layers[0].shader == mdx::Layer::ShaderType::SD);
        CHECK(out.materials[0].layers[0].subTextures.size() == 1u);
        CHECK(ErrorsOf(s.Doc()) == 0u);
    }
    // SD -> SD on HD: the shader alone.
    REQUIRE(s.session.Commit(edit::SetLayerShader(s.Doc(), 0, s.profile, 0, 0, Shader::SDOnHD)));
    CHECK(s.Block().layers[0].shaderType == Shader::SDOnHD);
    CHECK(s.Block().layers[0].subTextures.size() == 1u);
    // -> Crystal: six slots, the map first and the neutrals interned after.
    edit::MaterialValueEdit crystal = edit::SetLayerShader(s.Doc(), 0, s.profile, 0, 0, Shader::Crystal);
    REQUIRE_FALSE(crystal.empty());
    CHECK(crystal.textures.size() == 5u); // four stock paths and the team colour
    REQUIRE(s.session.Commit(std::move(crystal)));
    {
        const wem::native::MdxMaterial block = s.Block();
        CHECK(block.layers[0].shaderType == Shader::Crystal);
        CHECK(block.layers[0].isHd);
        REQUIRE(block.layers[0].subTextures.size() == 6u);
        CHECK(block.layers[0].subTextures[0].textureId == 0u);
        CHECK(s.Doc().textures[block.layers[0].subTextures[1].textureId].path == "Textures/normal.dds");
        CHECK(s.Doc().textures.size() == textures + 5u);
        CHECK(ErrorsOf(s.Doc()) == 0u);
    }
    // Choosing the shader it has is no entry.
    CHECK(edit::SetLayerShader(s.Doc(), 0, s.profile, 0, 0, Shader::Crystal).empty());

    for (int i = 0; i < 3; ++i)
        REQUIRE(s.session.Undo());
    CHECK(wem::SameReflected(s.Doc(), original));

    // A classic model draws SD alone.
    mdx::Material sd;
    sd.layers.push_back(SdLayer(0));
    Small c(OneMaterial(1200, sd), wem::ProfileId::Wc3Classic);
    const wem::Document before = c.Doc();
    CHECK(edit::ShaderAllowed(c.Block(), c.profile, Shader::SD));
    for (const Shader other : {Shader::HD, Shader::Crystal, Shader::SDOnHD}) {
        CHECK_FALSE(edit::ShaderAllowed(c.Block(), c.profile, other));
        CHECK(edit::SetLayerShader(c.Doc(), 0, c.profile, 0, 0, other).empty());
    }
    CHECK(wem::SameReflected(c.Doc(), before));
}

TEST_CASE("Shader below v1100 is the material's, and an HD material there is one layer",
          "[material_edits][values]") {
    using Shader = wem::native::MdxShaderType;
    mdx::Material material;
    material.layers.push_back(SdLayer(0));
    material.layers.push_back(SdLayer(1, mdx::Layer::FilterMode::Additive));
    Small s(OneMaterial(1000, material), wem::ProfileId::Wc3Reforged);
    // Two layers cannot become one positional HD stack.
    CHECK_FALSE(edit::ShaderAllowed(s.Block(), s.profile, Shader::HD));
    CHECK(edit::SetLayerShader(s.Doc(), 0, s.profile, 0, 0, Shader::HD).empty());
    // SD on HD is the material's name, and every layer's.
    REQUIRE(s.session.Commit(edit::SetLayerShader(s.Doc(), 0, s.profile, 0, 1, Shader::SDOnHD)));
    const wem::native::MdxMaterial block = s.Block();
    CHECK(block.shader == "Shader_SD_FixedFunction");
    CHECK(block.layers[0].shaderType == Shader::SDOnHD);
    CHECK(block.layers[1].shaderType == Shader::SDOnHD);
    CHECK(ErrorsOf(s.Doc()) == 0u);
}

TEST_CASE("G12 session half: a texture delete re-derives its materials and steps both ways",
          "[material_edits][textures]") {
    Fixture f;
    const wem::Document original = f.Doc();
    // The replacement clamps, so the re-derived commons must read ITS word.
    wem::TextureRef clamped = f.Doc().textures[5];
    clamped.flags = 0;
    REQUIRE(f.session.Commit(edit::SetTexture(f.Doc(), 5, clamped)));
    REQUIRE(f.session.Commit(edit::RemoveTextures(f.Doc(), {6}, 5)));
    const wem::Document removed = f.Doc();
    const wem::ProfileMaterialSet& classic = f.Set(wem::ProfileId::Wc3Classic);
    const wem::Material& both = classic.materials[Bound(classic, 2)];
    CHECK(both.sync() == wem::NativeSync::InSync);
    CHECK(both.Common().inputAt(0)->texture == 5u);
    // Re-deriving the removed state's material from its own block changes
    // nothing: the entry holds exactly what a re-import would.
    {
        wem::Document probe = f.Doc();
        const wem::native::MdxMaterial block = std::get<wem::native::MdxMaterial>(both.Native());
        CHECK(edit::SetMaterialBlock(probe, 0, wem::ProfileId::Wc3Classic, Bound(classic, 2), block).empty());
    }
    REQUIRE(f.session.Undo());
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    REQUIRE(f.session.Redo());
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), removed));
}

TEST_CASE("A texture animation is added on an ordinal, with a block or without", "[material_edits]") {
    // EDIT_MODE_TVANIM_DESIGN.md §1.5: the ordinal is the block's layer on a
    // material with an MDX block, and a layer, a map or a stage of the common
    // view on one a derive made, which has none.
    Fixture f;
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const auto uvFeatures = [&](u32 slot) {
        const wem::Material& material = f.Set(profile).materials[Bound(f.Set(profile), slot)];
        std::vector<u32> ordinals;
        for (const wem::MaterialFeature& feature : material.Common().features)
            if (feature.kind() == wem::FeatureKind::UvAnimation)
                ordinals.push_back(feature.layer);
        return ordinals;
    };

    SECTION("with a block") {
        const wem::Document before = f.Doc();
        REQUIRE(uvFeatures(3).empty());
        REQUIRE(f.session.Commit(edit::AddTextureAnimation(f.Doc(), 0, profile, 3, 0)));
        CHECK(uvFeatures(3) == std::vector<u32>{0u});
        // The block says nothing about UV motion, so it did not go stale.
        CHECK(f.Set(profile).materials[Bound(f.Set(profile), 3)].sync() == wem::NativeSync::InSync);
        // One per ordinal, and none past the block's layers.
        CHECK(edit::AddTextureAnimation(f.Doc(), 0, profile, 3, 0).empty());
        CHECK(edit::AddTextureAnimation(f.Doc(), 0, profile, 3, 1).empty());
        REQUIRE(f.session.Undo());
        CHECK(wem::SameReflected(f.Doc(), before));
    }
    SECTION("without one") {
        wem::Material& bare = f.Model().setFor(profile)->materials[Bound(f.Set(profile), 2)];
        bare.ClearNative();
        const u32 ordinals = bare.Common().ordinalCount();
        REQUIRE(ordinals >= 2u);
        const wem::Document before = f.Doc();
        REQUIRE(f.session.Commit(edit::AddTextureAnimation(f.Doc(), 0, profile, 2, ordinals - 1)));
        CHECK(uvFeatures(2) == std::vector<u32>{ordinals - 1});
        CHECK(edit::AddTextureAnimation(f.Doc(), 0, profile, 2, ordinals - 1).empty());
        CHECK(edit::AddTextureAnimation(f.Doc(), 0, profile, 2, ordinals).empty());
        REQUIRE(f.session.Undo());
        CHECK(wem::SameReflected(f.Doc(), before));
    }
}

TEST_CASE("A block taken from another material brings its keys, and undoes exactly", "[material_edits]") {
    const wem::ProfileId classic = wem::ProfileId::Wc3Classic;
    Fixture f;
    const wem::Document original = f.Doc();
    // Slot 3 is a plain SD layer, slot 0 a keyed and scrolling one.
    REQUIRE_FALSE(edit::SameMaterialIn(f.Doc(), 0, classic, 3, 0));
    REQUIRE(f.session.Commit(edit::ReplaceMaterialFrom(f.Doc(), 0, classic, 3, 0)));
    CHECK(edit::SameMaterialIn(f.Doc(), 0, classic, 3, 0));
    // The slot's name stays its material's, and the other profile's block is not touched.
    CHECK(f.Set(classic).materials[Bound(f.Set(classic), 3)].name == "material_3");
    CHECK_FALSE(edit::SameMaterialIn(f.Doc(), 0, wem::ProfileId::Wc3Reforged, 3, 0));
    CHECK(ErrorsOf(f.Doc()) == 0u);

    // What matters: the exported material fades and scrolls as its source does.
    const mdx::Model out = f.Export(classic);
    CHECK(out.materials[3].layers[0].alphaTracks.keys_data == out.materials[0].layers[0].alphaTracks.keys_data);
    const u32 source = out.materials[0].layers[0].textureAnimationId;
    const u32 copied = out.materials[3].layers[0].textureAnimationId;
    REQUIRE(source < out.textureAnimations.size());
    REQUIRE(copied < out.textureAnimations.size());
    CHECK(out.textureAnimations[copied].translationTracks.keys_data ==
          out.textureAnimations[source].translationTracks.keys_data);

    // Alike already: nothing to write.
    CHECK(edit::ReplaceMaterialFrom(f.Doc(), 0, classic, 3, 0).empty());
    // Slot 1 has no classic block to take, nor one to replace.
    CHECK(edit::ReplaceMaterialFrom(f.Doc(), 0, classic, 3, 1).empty());
    CHECK(edit::ReplaceMaterialFrom(f.Doc(), 0, classic, 1, 3).empty());

    const wem::Document replaced = f.Doc();
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), replaced));

    SECTION("the keys of the block that went die with it") {
        Fixture g;
        const usize keyed = ChannelsOnSlot(g.Model(), 0);
        REQUIRE(g.session.Commit(edit::ReplaceMaterialFrom(g.Doc(), 0, classic, 0, 3)));
        CHECK(ChannelsOnSlot(g.Model(), 0) < keyed);
        CHECK_FALSE(g.Export(classic).materials[0].layers[0].alphaTracks.isUsed);
        CHECK(ErrorsOf(g.Doc()) == 0u);
    }
}

TEST_CASE("A material in one profile: a slot that answers, the sections' own, or a copy", "[material_edits]") {
    const wem::ProfileId classic = wem::ProfileId::Wc3Classic;
    const wem::ProfileId reforged = wem::ProfileId::Wc3Reforged;
    Fixture f;
    const wem::Document original = f.Doc();
    // As the Mesh form commits a pick: its entries in order, one step.
    const auto commit = [&](std::vector<edit::ProfileMaterialEdit> edits) {
        f.session.BeginGroup("material in one profile");
        for (edit::ProfileMaterialEdit& one : edits) {
            f.session.Commit(std::move(one.own));
            f.session.Commit(std::move(one.block));
            f.session.Commit(std::move(one.sections));
        }
        f.session.EndGroup();
    };
    const auto worn = [&](u32 mesh) { return f.Model().meshes[mesh].sections[0].materialSlot; };
    const std::vector<edit::SectionRef> first = {{0, 0}};

    // Geoset 0 shares slot 0 with the ribbon: it takes a copy, whose classic
    // block is slot 3's.
    std::vector<edit::ProfileMaterialEdit> edits = edit::SetSectionMaterialsIn(f.Doc(), 0, first, classic, 3);
    REQUIRE(edits.size() == 1u);
    CHECK_FALSE(edits[0].own.empty());
    CHECK_FALSE(edits[0].block.empty());
    commit(std::move(edits));
    REQUIRE(f.Model().materialSlots.size() == 5u);
    CHECK(worn(0) == 4u);
    CHECK(edit::SameMaterialIn(f.Doc(), 0, classic, 4, 3));
    CHECK(edit::SameMaterialIn(f.Doc(), 0, reforged, 4, 0));
    // The form's rows read what was picked, not the copy's name.
    CHECK(edit::SlotsShownIn(f.Doc(), 0, first, classic) == std::vector<u32>{3});
    CHECK(edit::SlotsShownIn(f.Doc(), 0, first, reforged) == std::vector<u32>{0});
    CHECK(ErrorsOf(f.Doc()) == 0u);
    CHECK(f.Export(classic).geosets[0].materialId == 4u);
    // Picked again, it is so already.
    CHECK(edit::SetSectionMaterialsIn(f.Doc(), 0, first, classic, 3).empty());

    // The copy is the geoset's alone and made of copies: the next pick
    // replaces its block where it stands, and nothing is lost.
    edits = edit::SetSectionMaterialsIn(f.Doc(), 0, first, classic, 2);
    REQUIRE(edits.size() == 1u);
    CHECK(edits[0].own.empty());
    CHECK(edits[0].sections.empty());
    commit(std::move(edits));
    CHECK(f.Model().materialSlots.size() == 5u);
    CHECK(worn(0) == 4u);
    CHECK(edit::SameMaterialIn(f.Doc(), 0, classic, 4, 2));
    CHECK(edit::SlotsShownIn(f.Doc(), 0, first, classic) == std::vector<u32>{2});

    // Back to what the other profile wears: slot 0 is that everywhere, so the
    // geoset wears slot 0 itself again.
    edits = edit::SetSectionMaterialsIn(f.Doc(), 0, first, classic, 0);
    REQUIRE(edits.size() == 1u);
    CHECK(edits[0].own.empty());
    CHECK(edits[0].block.empty());
    commit(std::move(edits));
    CHECK(worn(0) == 0u);

    // And the combination made before is found, not made again.
    edits = edit::SetSectionMaterialsIn(f.Doc(), 0, first, classic, 2);
    REQUIRE(edits.size() == 1u);
    CHECK(edits[0].own.empty());
    CHECK(edits[0].block.empty());
    commit(std::move(edits));
    CHECK(worn(0) == 4u);
    CHECK(f.Model().materialSlots.size() == 5u);
    CHECK(ErrorsOf(f.Doc()) == 0u);

    // Geoset 1 wears a Reforged-only material: classic does not draw it.
    CHECK(edit::SlotsShownIn(f.Doc(), 0, {{1, 0}}, classic).empty());
    CHECK(edit::SetSectionMaterialsIn(f.Doc(), 0, {{1, 0}}, classic, 3).empty());

    const wem::Document picked = f.Doc();
    for (u32 step = 0; step < 4; ++step)
        REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    for (u32 step = 0; step < 4; ++step)
        REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), picked));
}

TEST_CASE("A material in one profile, over meshes that wear different ones", "[material_edits]") {
    const wem::ProfileId classic = wem::ProfileId::Wc3Classic;
    Fixture f;
    const wem::Document original = f.Doc();
    const std::vector<edit::SectionRef> both = {{0, 0}, {2, 0}};
    std::vector<edit::ProfileMaterialEdit> edits = edit::SetSectionMaterialsIn(f.Doc(), 0, both, classic, 3);
    REQUIRE(edits.size() == 2u);
    f.session.BeginGroup("material in one profile");
    for (edit::ProfileMaterialEdit& one : edits) {
        f.session.Commit(std::move(one.own));
        f.session.Commit(std::move(one.block));
        f.session.Commit(std::move(one.sections));
    }
    f.session.EndGroup();
    // Slot 0 is the ribbon's too, so geoset 0 takes a copy. Slot 2 is geoset
    // 2's alone, but its blocks exist nowhere else: a copy too, and slot 2 is
    // left as it was.
    CHECK(f.Model().materialSlots.size() == 6u);
    CHECK(f.Model().meshes[0].sections[0].materialSlot == 4u);
    CHECK(f.Model().meshes[2].sections[0].materialSlot == 5u);
    CHECK(edit::SameMaterialIn(f.Doc(), 0, classic, 2, 2));
    CHECK(wem::SameReflected(f.Set(classic).materials[Bound(f.Set(classic), 2)],
                             original.models[0].setFor(classic)->materials[Bound(f.Set(classic), 2)]));
    // A material worn as it is reads as itself, whatever copies it.
    CHECK(edit::SlotsShownIn(f.Doc(), 0, {{1, 0}}, wem::ProfileId::Wc3Reforged) == std::vector<u32>{1});
    CHECK(edit::SlotsShownIn(f.Doc(), 0, both, classic) == std::vector<u32>{3});
    CHECK(edit::SlotsShownIn(f.Doc(), 0, both, wem::ProfileId::Wc3Reforged) == std::vector<u32>{0, 2});
    CHECK(ErrorsOf(f.Doc()) == 0u);
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

// ---- StarCraft II (EDIT_MODE_SC2_PROFILE_PLAN.md S4) --------------------------------

namespace {

/// A shipped-shape `.m3` document: one Standard material, a diffuse and a
/// specular over two textures.
wem::Document ConvertM3() {
    ::whiteout::m3::Model model;
    model.name = "sc2";
    ::whiteout::m3::StandardMaterial standard;
    standard.name = "painted";
    standard.flags = ::whiteout::m3::MaterialFlag::GeometryVisible;
    for (auto [layer, path] : {std::pair{&::whiteout::m3::StandardMaterial::diffuseLayer, "diffuse.dds"},
                               std::pair{&::whiteout::m3::StandardMaterial::specularLayer, "spec.dds"}}) {
        ::whiteout::m3::TextureLayer made;
        made.texturePath = path;
        made.mapAlpha.initValue = 1.0f;
        made.rgbMultiply.initValue = 1.0f;
        standard.*layer = made;
    }
    model.standardMaterials.push_back(standard);
    ::whiteout::m3::MaterialMap entry;
    entry.materialType = ::whiteout::m3::MaterialType::Standard;
    entry.materialIndex = 0;
    model.materialMaps.push_back(entry);
    wem::Result<wem::Document> result = wem::M3Converter{}.fromM3(model, wem::ProfileId::Sc2);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

const wem::native::M3Standard& StandardOf(const wem::Document& document, u32 material) {
    const auto& block =
        std::get<wem::native::M3Material>(document.models[0].setFor(wem::ProfileId::Sc2)->materials[material].Native());
    return std::get<wem::native::M3Standard>(block.body);
}

} // namespace

TEST_CASE("an SC2 block edit is one entry, its new path with it", "[material_edits][sc2]") {
    wem::Document document = ConvertM3();
    CHECK(edit::IsMaterialProfile(wem::ProfileId::Sc2));
    CHECK(edit::IsMaterialProfile(wem::ProfileId::Heroes));
    const wem::Document was = document;
    wem::native::M3Material block =
        std::get<wem::native::M3Material>(document.models[0].setFor(wem::ProfileId::Sc2)->materials[0].Native());
    auto& standard = std::get<wem::native::M3Standard>(block.body);
    standard.priority = 4;
    standard.decalLayer = standard.diffuseLayer;
    standard.decalLayer->texturePath = "decal.dds";

    const edit::MaterialValueEdit made = edit::SetM3MaterialBlock(document, 0, wem::ProfileId::Sc2, 0, block);
    REQUIRE_FALSE(made.empty());
    CHECK(StandardOf(document, 0).priority == 4);
    REQUIRE(made.textures.size() == 1u);
    CHECK(document.textures.back().path == "decal.dds");
    edit::Undo(document, made, 0);
    CHECK(wem::ReflectBytes(document) == wem::ReflectBytes(was));
    edit::Redo(document, made, 0);
    CHECK(StandardOf(document, 0).decalLayer.has_value());
    // The same block again changes nothing.
    CHECK(edit::SetM3MaterialBlock(document, 0, wem::ProfileId::Sc2, 0, block).empty());
}

TEST_CASE("an SC2 layer is a texture or a colour, as the Art Tools' two maps are", "[material_edits][sc2]") {
    using Flag = wem::native::M3TextureLayerFlag;
    const auto has = [](const wem::native::M3TextureLayer& layer, Flag flag) {
        return (static_cast<u32>(layer.flags) & static_cast<u32>(flag)) != 0;
    };
    wem::Document document = ConvertM3();
    const usize textures = document.textures.size();
    wem::native::M3Material block =
        std::get<wem::native::M3Material>(document.models[0].setFor(wem::ProfileId::Sc2)->materials[0].Native());
    wem::native::M3TextureLayer& diffuse = *std::get<wem::native::M3Standard>(block.body).diffuseLayer;
    REQUIRE_FALSE(edit::IsM3ColourLayer(diffuse));
    const u32 ordinal = edit::M3LayerOrdinal(block, 0);
    REQUIRE(ordinal != wem::kInvalidIndex);

    // A colour drops the path, and keeps the layer's place: its tracks with it.
    edit::SetM3LayerColour(diffuse);
    CHECK(edit::IsM3ColourLayer(diffuse));
    CHECK(diffuse.texturePath.empty());
    REQUIRE_FALSE(edit::SetM3MaterialBlock(document, 0, wem::ProfileId::Sc2, 0, block).empty());
    CHECK(document.textures.size() == textures);
    const auto& written =
        std::get<wem::native::M3Material>(document.models[0].setFor(wem::ProfileId::Sc2)->materials[0].Native());
    CHECK(edit::IsM3ColourLayer(*std::get<wem::native::M3Standard>(written.body).diffuseLayer));
    CHECK(edit::M3LayerOrdinal(written, 0) == ordinal);

    // A texture clears the flag; a video is told by its name, and goes with it.
    edit::SetM3LayerTexture(diffuse, "Assets/Textures/Clip.OGV");
    CHECK_FALSE(edit::IsM3ColourLayer(diffuse));
    CHECK(has(diffuse, Flag::Video));
    edit::SetM3LayerColour(diffuse);
    CHECK_FALSE(has(diffuse, Flag::Video));

    // The game's noise (the Art Tools' procedural texture): a Bitmap with no
    // path, the Perlin volume a new Volume Noise's maps get where it had none.
    // A file's 1 stays.
    edit::SetM3LayerTexture(diffuse, "Assets/Textures/Clip.OGV");
    diffuse.noiseAmplitude = diffuse.noiseFrequency = 0.0f;
    edit::SetM3LayerNoise(diffuse);
    CHECK(edit::IsM3NoiseLayer(diffuse));
    CHECK_FALSE(edit::IsM3ColourLayer(diffuse));
    CHECK_FALSE(has(diffuse, Flag::Video));
    CHECK(diffuse.texturePath.empty());
    CHECK(diffuse.pocTexture == 2u);
    CHECK(diffuse.noiseAmplitude == Catch::Approx(0.9f));
    CHECK(diffuse.noiseFrequency == Catch::Approx(0.5f));
    diffuse.pocTexture = 1u;
    edit::SetM3LayerNoise(diffuse);
    CHECK(diffuse.pocTexture == 1u);
    // Only a Volume Noise's two noise maps draw it.
    CHECK_FALSE(edit::M3SlotTakesNoise(block, 0));
    edit::SetM3LayerColour(diffuse);
    CHECK_FALSE(edit::IsM3NoiseLayer(diffuse));
    CHECK(diffuse.pocTexture == 0u);

    // A new slot layer: an opaque white colour, or over the texture named.
    const edit::M3SlotInfo& slot = edit::M3SlotsOf(block)[1];
    const wem::native::M3TextureLayer colour =
        edit::NewM3SlotLayer(document, 0, wem::ProfileId::Sc2, slot, wem::kInvalidIndex);
    CHECK(edit::IsM3ColourLayer(colour));
    CHECK(colour.texturePath.empty());
    CHECK((colour.color.initValue.r == 255 && colour.color.initValue.a == 255));
    CHECK(colour.colorType == slot.channels);
    const wem::native::M3TextureLayer bitmap = edit::NewM3SlotLayer(document, 0, wem::ProfileId::Sc2, slot, 0);
    CHECK_FALSE(edit::IsM3ColourLayer(bitmap));
    CHECK(bitmap.texturePath == document.textures[0].path);
    CHECK(bitmap.uvMapping == slot.mapping);
}

TEST_CASE("New on an SC2 model is drawn at the Art Tools' defaults over its colour map", "[material_edits][sc2]") {
    wem::Document document = ConvertM3();
    {
        // The model's first material hidden and blended: New takes neither.
        wem::native::M3Material block =
            std::get<wem::native::M3Material>(document.models[0].setFor(wem::ProfileId::Sc2)->materials[0].Native());
        auto& first = std::get<wem::native::M3Standard>(block.body);
        first.flags = wem::native::M3MaterialFlag::TwoSided;
        first.blendMode = wem::native::M3BlendMode::AlphaBlend;
        REQUIRE_FALSE(edit::SetM3MaterialBlock(document, 0, wem::ProfileId::Sc2, 0, block).empty());
    }
    const wem::Document was = document;
    const edit::MaterialAddEdit made = edit::AddMaterial(document, 0, 1);
    REQUIRE_FALSE(made.empty());
    const wem::ProfileMaterialSet& set = *document.models[0].setFor(wem::ProfileId::Sc2);
    REQUIRE(set.materials.size() == 2u);
    const wem::native::M3Standard& fresh = StandardOf(document, 1);
    REQUIRE(fresh.diffuseLayer.has_value());
    CHECK(fresh.diffuseLayer->texturePath == document.textures[1].path);
    CHECK(fresh.flags == wem::native::M3MaterialFlag::GeometryVisible);
    CHECK(fresh.blendMode == wem::native::M3BlendMode::Opaque);
    CHECK(fresh.specularExponent == 20.0f);
    CHECK(fresh.hdrEmissiveMultiplier == 1.0f);
    CHECK_FALSE(fresh.specularLayer.has_value());
    edit::Undo(document, made, 0);
    CHECK(wem::ReflectBytes(document) == wem::ReflectBytes(was));
}

TEST_CASE("Create on an SC2 model: a system with a material of its own, a spline ribbon with its end, one entry each",
          "[material_edits][sc2]") {
    edit::EditSession session{ConvertM3(), wem::ProfileId::Sc2};
    const usize slots = session.Document().models[0].materialSlots.size();
    const usize nodes = session.Nodes()->size();

    // A particle system as the Art Tools start one, drawing with a new
    // additive, unlit material that is a colour layer until it has a texture.
    const u32 system = edit::CommitCreated(
        session, edit::EffectDraft(*session.Nodes(), edit::CreateTool::Sc2Particle, wem::kInvalidNode), "system");
    REQUIRE(system != wem::kInvalidNode);
    {
        const auto& made = std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[system].payload);
        CHECK(made.materialSlot == slots);
        CHECK(made.emissionRate.initValue == 25.0f);
        CHECK(made.lifetime.initValue == 5.0f);
        CHECK(made.maxParticles == 125u);
        CHECK(made.additionalFlags == 0x8u);
        const wem::native::M3Standard& material = StandardOf(session.Document(), 1);
        CHECK(material.blendMode == wem::native::M3BlendMode::Add);
        CHECK((static_cast<u32>(material.flags) & static_cast<u32>(::whiteout::m3::MaterialFlag::Unshaded)) != 0);
        REQUIRE(material.diffuseLayer.has_value());
        CHECK((static_cast<u32>(material.diffuseLayer->flags) &
               static_cast<u32>(::whiteout::m3::TextureLayerFlag::Color)) != 0);
    }
    REQUIRE(session.Undo());
    CHECK(session.Nodes()->size() == nodes);
    CHECK(session.Document().models[0].materialSlots.size() == slots);

    // A spline ribbon rides a helper made where its end was put.
    const u32 ribbon = edit::CommitCreated(
        session, edit::EffectDraft(*session.Nodes(), edit::CreateTool::Sc2SplineRibbon, wem::kInvalidNode), "spline");
    REQUIRE(ribbon != wem::kInvalidNode);
    const auto& made = std::get<wem::Sc2RibbonEmitterPayload>(session.Nodes()->nodes[ribbon].payload);
    REQUIRE(made.splinePoints.size() == 1u);
    const u32 end = made.splinePoints.front().node;
    REQUIRE(end < session.Nodes()->size());
    CHECK(session.Nodes()->nodes[end].kind == wem::NodeKind::Helper);
    CHECK(session.Nodes()->worldBind(end).translation.y == 1.0f);
    CHECK(made.splinePoints.front().velocityEndFactor.initValue == 100.0f * 0.01f);
    CHECK(made.materialSlot == slots);
    REQUIRE(session.Undo());
    CHECK(session.Nodes()->size() == nodes);
    CHECK(session.Document().models[0].materialSlots.size() == slots);
}

TEST_CASE("a texture's new path is followed by every SC2 layer that named it", "[material_edits][sc2]") {
    wem::Document document = ConvertM3();
    REQUIRE(document.textures[0].path == "diffuse.dds");
    wem::TextureRef renamed = document.textures[0];
    renamed.path = "diffuse_2.dds";
    const edit::TextureValueEdit made = edit::SetTexture(document, 0, renamed);
    REQUIRE_FALSE(made.empty());
    CHECK(StandardOf(document, 0).diffuseLayer->texturePath == "diffuse_2.dds");
    CHECK(StandardOf(document, 0).specularLayer->texturePath == "spec.dds");
    // Still one texture each: the path moved, nothing was interned.
    CHECK(document.textures.size() == 2u);
    edit::Undo(document, made, 0);
    CHECK(StandardOf(document, 0).diffuseLayer->texturePath == "diffuse.dds");
}

TEST_CASE("an SC2 fresnel reads back as the Art Tools wrote it", "[material_edits][sc2]") {
    using Mode = edit::M3Fresnel::Mode;
    const auto roundTrip = [](const edit::M3Fresnel& in) {
        wem::native::M3TextureLayer layer;
        edit::WriteM3Fresnel(in, layer);
        return std::pair{layer, edit::ReadM3Fresnel(layer, in.clampPosition)};
    };

    SECTION("spanned: min is the bias, max - min the scale") {
        edit::M3Fresnel in;
        in.mode = Mode::Standard;
        in.exponent = 2.0f;
        in.min = 0.2f;
        in.max = 0.8f;
        const auto [layer, out] = roundTrip(in);
        CHECK(layer.fresnelMode == wem::native::M3FresnelMode::Standard);
        CHECK(layer.fresnelMin == Catch::Approx(0.2f));
        CHECK(layer.fresnelMax == Catch::Approx(0.6f));
        CHECK(out.mode == Mode::Standard);
        CHECK_FALSE(out.clampPosition);
        CHECK(out.min == Catch::Approx(0.2f));
        CHECK(out.max == Catch::Approx(0.8f));
        // Nothing turned or masked: the transform stays off.
        CHECK((static_cast<u32>(layer.flags) & 0xC000u) == 0u);
    }
    SECTION("clamped: solved through the curve, and found again from the pair alone") {
        edit::M3Fresnel in;
        in.mode = Mode::Inverted;
        in.exponent = 3.0f;
        in.min = 0.25f;
        in.max = 0.75f;
        in.clampPosition = true;
        const auto [layer, out] = roundTrip(in);
        const f32 x = 1.0f - std::pow(0.75f, 3.0f);
        const f32 y = 1.0f - std::pow(0.25f, 3.0f);
        CHECK(layer.fresnelMin == Catch::Approx(x / (x - y)));
        CHECK(layer.fresnelMax == Catch::Approx(1.0f / (y - x)));
        const edit::M3Fresnel unhinted = edit::ReadM3Fresnel(layer);
        CHECK(unhinted.clampPosition);
        CHECK(unhinted.min == Catch::Approx(0.25f).margin(1e-4));
        CHECK(unhinted.max == Catch::Approx(0.75f).margin(1e-4));
        CHECK(out.mode == Mode::Inverted);
    }
    SECTION("a constant mode is a direction, and its rotation comes back") {
        edit::M3Fresnel in;
        in.mode = Mode::ConstantStandard;
        in.rotation = Vector2f(30.0f, -20.0f);
        in.mask = Vector3f(0.5f, 0.5f, 0.5f);
        const auto [layer, out] = roundTrip(in);
        CHECK(layer.fresnelMode == wem::native::M3FresnelMode::Standard);
        CHECK(layer.fresnelMask.x == 0.0f);
        CHECK(layer.fresnelRotation.x == 0.0f);
        // Moved, the mask zero: transformed, the direction normalised, not renormalised.
        CHECK((static_cast<u32>(layer.flags) & 0x4000u) != 0u);
        CHECK((static_cast<u32>(layer.flags) & 0x8000u) == 0u);
        CHECK(out.mode == Mode::ConstantStandard);
        CHECK(out.rotation.x == Catch::Approx(30.0f).margin(1e-3));
        CHECK(out.rotation.y == Catch::Approx(-20.0f).margin(1e-3));
    }
    SECTION("a layer with no transform is unmasked, whatever its mask says") {
        // An old record's, which an earlier import left at zero.
        wem::native::M3TextureLayer layer;
        layer.fresnelMode = wem::native::M3FresnelMode::Standard;
        layer.fresnelMask = Vector3f(0.0f, 0.0f, 0.0f);
        edit::M3Fresnel terms = edit::ReadM3Fresnel(layer);
        CHECK(terms.mode == Mode::Standard);
        CHECK(terms.mask.x == 0.0f);
        terms.exponent = 3.0f;
        edit::WriteM3Fresnel(terms, layer);
        CHECK(layer.fresnelMask.x == 1.0f);
        CHECK((static_cast<u32>(layer.flags) & 0xC000u) == 0u);
    }
    SECTION("a masked view: one minus the mask, transformed and renormalised; the two bits ride") {
        edit::M3Fresnel in;
        in.mode = Mode::Standard;
        in.mask = Vector3f(0.0f, 0.0f, 1.0f);
        in.rotation = Vector2f(10.0f, 0.0f);
        in.noMirror = true;
        in.localSpace = true;
        const auto [layer, out] = roundTrip(in);
        CHECK(layer.fresnelMask.z == 0.0f);
        CHECK(layer.fresnelMask.x == 1.0f);
        const u32 flags = static_cast<u32>(layer.flags);
        CHECK((flags & 0x4000u) != 0u);
        CHECK((flags & 0x8000u) != 0u);
        CHECK((flags & 0x30000u) == 0x30000u);
        CHECK(out.noMirror);
        CHECK(out.localSpace);
        CHECK(out.mask.z == Catch::Approx(1.0f));
        CHECK(out.rotation.x == Catch::Approx(10.0f));
    }
}

TEST_CASE("SC2 normal blending is switched with its factors", "[material_edits][sc2]") {
    wem::native::M3Standard standard;
    edit::SetM3NormalBlend(standard, 2);
    CHECK((static_cast<u32>(standard.flags) & 0x08000004u) == 0x08000004u);
    REQUIRE(standard.normalBlendFactors.size() == 8u);
    CHECK(standard.normalBlendFactors[0].initValue == 1.0f);
    CHECK(standard.normalBlendFactors[1].initValue == 0.0f);
    CHECK(standard.normalBlendFactors[4].initValue == 1.0f);
    standard.normalBlendFactors[1].initValue = 0.5f;
    edit::SetM3NormalBlend(standard, 1);
    CHECK((static_cast<u32>(standard.flags) & 0x08000004u) == 0x4u);
    REQUIRE(standard.normalBlendFactors.size() == 4u);
    CHECK(standard.normalBlendFactors[1].initValue == 0.5f);
    edit::SetM3NormalBlend(standard, 0);
    CHECK((static_cast<u32>(standard.flags) & 0x08000004u) == 0u);
    CHECK(standard.normalBlendFactors.empty());
}

namespace {

const wem::native::M3Material& BlockOf(const wem::Document& document, u32 material) {
    return std::get<wem::native::M3Material>(document.models[0].setFor(wem::ProfileId::Sc2)->materials[material].Native());
}

} // namespace

TEST_CASE("New on an SC2 model makes each Art Tools kind as they do, in the StarCraft sets alone",
          "[material_edits][sc2]") {
    using Kind = wem::native::M3MaterialKind;
    wem::Document document = ConvertM3();

    // A displacement over the selected texture: its normal map, strength 1,
    // the strength map left for the user.
    const edit::MaterialAddEdit displacement = edit::AddM3Material(document, 0, Kind::Displacement, 1);
    REQUIRE_FALSE(displacement.empty());
    CHECK(document.models[0].materialSlots[displacement.slot] == "Displacement 1");
    {
        const wem::native::M3Material& block = BlockOf(document, 1);
        CHECK(block.kind == Kind::Displacement);
        const auto& dis = std::get<wem::native::M3Displacement>(block.body);
        CHECK(dis.name == "Displacement 1");
        CHECK(dis.strength.initValue == 1.0f);
        REQUIRE(dis.normalMap.has_value());
        CHECK(dis.normalMap->texturePath == document.textures[1].path);
        CHECK_FALSE(dis.strengthMap.has_value());
        CHECK(edit::M3SlotsOf(block).size() == 2u);
        CHECK(edit::M3SectionAllowed(document.models[0], wem::ProfileId::Sc2, displacement.slot));
    }

    // A composite drawing the first material; a volume noise as the exporter
    // writes its defaults (`CStar2VolumeNoisyMaterial::Star2_ExportMaterial`).
    const u32 sections[] = {0u};
    const edit::MaterialAddEdit composite =
        edit::AddM3Material(document, 0, Kind::Composite, wem::kInvalidIndex, sections);
    REQUIRE_FALSE(composite.empty());
    {
        const auto& c = std::get<wem::native::M3Composite>(BlockOf(document, 2).body);
        REQUIRE(c.sections.size() == 1u);
        CHECK(c.sections[0].materialIndex == 0u);
        CHECK(c.sections[0].mapMultiplier.initValue == 1.0f);
        // A composite never draws another.
        CHECK_FALSE(edit::M3SectionAllowed(document.models[0], wem::ProfileId::Sc2, composite.slot));
    }
    const edit::MaterialAddEdit noise = edit::AddM3Material(document, 0, Kind::VolumeNoise, wem::kInvalidIndex);
    REQUIRE_FALSE(noise.empty());
    {
        const wem::native::M3Material& block = BlockOf(document, 3);
        const auto& v = std::get<wem::native::M3VolumeNoise>(block.body);
        CHECK(v.density.initValue == Catch::Approx(0.3f));
        CHECK(v.falloff.initValue == Catch::Approx(0.9f));
        CHECK(v.scale.initValue.x == 2.0f);
        CHECK(v.scale.initValue.z == 1.0f);
        CHECK(v.scrollRate.initValue.z == Catch::Approx(0.08f));
        CHECK(v.drawTransparency == wem::native::M3VolumeNoiseCameraMode::Inside);
        CHECK(static_cast<u32>(v.flags) == 0x20u);
        REQUIRE(v.colorMap.has_value());
        CHECK((static_cast<u32>(v.colorMap->flags) & static_cast<u32>(::whiteout::m3::TextureLayerFlag::Color)) != 0);
        for (const auto* map : {&v.noiseMap1, &v.noiseMap2}) {
            REQUIRE(map->has_value());
            CHECK((*map)->pocTexture == 2u);
            CHECK((*map)->noiseFrequency == Catch::Approx(0.5f));
            CHECK((*map)->noiseAmplitude == Catch::Approx(0.9f));
        }
        // The form shows the colour and the two noise maps, which alone take noise.
        CHECK(edit::M3SlotsOf(block).size() == 3u);
        CHECK(std::string(edit::M3SlotsOf(block)[2].command) == "noise2");
        CHECK(edit::M3LayerAt(block, 2) != nullptr);
        CHECK(edit::M3LayerAt(block, 3) == nullptr);
        CHECK_FALSE(edit::M3SlotTakesNoise(block, 0));
        CHECK(edit::M3SlotTakesNoise(block, 1));
        CHECK(edit::M3SlotTakesNoise(block, 2));
    }
    for (const Kind kind : {Kind::Terrain, Kind::Creep, Kind::Volume, Kind::SplatTerrainBake})
        REQUIRE_FALSE(edit::AddM3Material(document, 0, kind, wem::kInvalidIndex).empty());
    CHECK(document.models[0].materialSlots.size() == 8u);
    CHECK(std::get<wem::native::M3Volume>(BlockOf(document, 6).body).flags == 0x20u);
    // A standard needs its texture; a MADD is not a kind the Art Tools make.
    CHECK(edit::AddM3Material(document, 0, Kind::Standard, wem::kInvalidIndex).empty());
    CHECK(edit::AddM3Material(document, 0, Kind::DataDriven, wem::kInvalidIndex).empty());
    CHECK(document.models[0].materialSlots.size() == 8u);
}

TEST_CASE("New makes a Reflection and a Lens flare as the Art Tools do, and both write every layer",
          "[material_edits][sc2]") {
    using Kind = wem::native::M3MaterialKind;
    wem::Document document = ConvertM3();

    // `CStar2ReflectionMaterial`: full strength, blur at its spinner's floor,
    // every switch off, and no MADD named for a Heroes v3 record.
    REQUIRE_FALSE(edit::AddM3Material(document, 0, Kind::Reflection, wem::kInvalidIndex).empty());
    {
        const wem::native::M3Material& block = BlockOf(document, 1);
        const auto& ref = std::get<wem::native::M3Reflection>(block.body);
        CHECK(ref.reflectionStrength.initValue == 1.0f);
        CHECK(ref.displacementStrength.initValue == 1.0f);
        CHECK(ref.reflectionOffset.initValue == 0.0f);
        CHECK(ref.blurAngle.initValue == Catch::Approx(0.1f));
        CHECK(ref.blurDistanceMax.initValue == 2.0f);
        CHECK(static_cast<u32>(ref.flags) == 0u);
        CHECK(ref.unknown2 == 0xFFFFFFFFu);
        const auto slots = edit::M3SlotsOf(block);
        REQUIRE(slots.size() == 3u);
        CHECK(std::string(slots[0].command) == "normal");
        CHECK(std::string(slots[1].command) == "strength");
        CHECK(std::string(slots[2].command) == "blur_mask");
    }

    // A lens flare over texture 1, its atlas, with one sprite at the rollup's
    // defaults where the Art Tools start with none.
    REQUIRE_FALSE(edit::AddM3Material(document, 0, Kind::LensFlare, 1).empty());
    {
        const auto& flare = std::get<wem::native::M3LensFlare>(BlockOf(document, 2).body);
        REQUIRE(flare.flareMap.has_value());
        CHECK(flare.flareMap->texturePath == document.textures[1].path);
        CHECK_FALSE(flare.maskMap.has_value());
        CHECK(flare.columns == 1u);
        CHECK(flare.rows == 1u);
        CHECK(flare.hdrScale.initValue == 1.0f);
        CHECK(flare.intensity.nullValue == 1.0f);
        CHECK(flare.size.initValue == 1.0f);
        CHECK(flare.color.initValue.r == 255);
        REQUIRE(flare.subFlares.size() == 1u);
        const wem::native::M3SubFlare& sprite = flare.subFlares[0];
        CHECK(sprite.position == 1.0f);
        CHECK(sprite.sizeXY.x == 100.0f);
        CHECK(sprite.scaleXY.y == 100.0f);
        CHECK(sprite.fadeIn.y == 0.0f);
        CHECK(sprite.fadeOut.x == 0.0f);
        CHECK(sprite.fadeOut.y == 1.0f);
        CHECK(sprite.colorAlpha.a == 255);
    }

    // Star2Exporter gives every slot a layer, and every shipped LFLR holds
    // both: the empty ones are written, not left null.
    wem::Result<::whiteout::m3::Model> exported = wem::M3Converter{}.toM3(document, wem::ProfileId::Sc2);
    REQUIRE(exported.ok());
    const std::vector<u8> written = ::whiteout::m3::Writer().write(*exported.value);
    ::whiteout::m3::Parser parser;
    const ::whiteout::m3::Model back = parser.parse(std::span<const u8>(written.data(), written.size()));
    REQUIRE(back.reflectionMaterials.size() == 1u);
    for (const auto* layer : {&back.reflectionMaterials[0].normalMap, &back.reflectionMaterials[0].strengthMap,
                              &back.reflectionMaterials[0].blurMask}) {
        REQUIRE(layer->has_value());
        CHECK((*layer)->texturePath.empty());
    }
    REQUIRE(back.lensFlareMaterials.size() == 1u);
    REQUIRE(back.lensFlareMaterials[0].maskMap.has_value());
    CHECK(back.lensFlareMaterials[0].maskMap->texturePath.empty());
    CHECK(back.lensFlareMaterials[0].subFlares.size() == 1u);
}

TEST_CASE("a lens flare sprite's fades and offset read back as the Art Tools show them", "[material_edits][sc2]") {
    // A fade is its start and one over its span; no span never fades.
    const Vector2f rate = edit::M3FlareFadeRate(Vector2f(0.2f, 0.7f));
    CHECK(rate.x == Catch::Approx(0.2f));
    CHECK(rate.y == Catch::Approx(2.0f));
    const Vector2f back = edit::M3FlareFade(rate);
    CHECK(back.y == Catch::Approx(0.7f));
    CHECK(edit::M3FlareFadeRate(Vector2f(0.5f, 0.4f)).y == 0.0f);
    CHECK(edit::M3FlareFade(Vector2f(0.5f, 0.0f)).y == 0.5f);

    // The offset is the vector its angle and distance make, angles 0 to 360.
    const Vector2f up = edit::M3FlareOffsetVector(Vector2f(90.0f, 2.0f));
    CHECK(up.x == Catch::Approx(0.0f).margin(1e-5));
    CHECK(up.y == Catch::Approx(2.0f));
    const Vector2f down = edit::M3FlareOffset(Vector2f(0.0f, -1.5f));
    CHECK(down.x == Catch::Approx(270.0f));
    CHECK(down.y == Catch::Approx(1.5f));
    CHECK(edit::M3FlareOffset(Vector2f(0.0f, 0.0f)).y == 0.0f);
}

TEST_CASE("an SC2 kind's New undoes exactly, and a Warcraft III model has no StarCraft kinds",
          "[material_edits][sc2]") {
    wem::Document document = ConvertM3();
    const wem::Document was = document;
    const edit::MaterialAddEdit made = edit::AddM3Material(document, 0, wem::native::M3MaterialKind::Displacement, 0);
    REQUIRE_FALSE(made.empty());
    edit::Undo(document, made, 0);
    CHECK(wem::ReflectBytes(document) == wem::ReflectBytes(was));
    edit::Redo(document, made, 0);
    CHECK(std::holds_alternative<wem::native::M3Displacement>(BlockOf(document, 1).body));

    wem::Document warcraft = Convert();
    const wem::Document before = warcraft;
    CHECK(edit::AddM3Material(warcraft, 0, wem::native::M3MaterialKind::Displacement, 0).empty());
    CHECK(wem::ReflectBytes(warcraft) == wem::ReflectBytes(before));
}

TEST_CASE("an SC2 kind's layers follow a texture's path, and are written whole", "[material_edits][sc2]") {
    wem::Document document = ConvertM3();
    REQUIRE_FALSE(edit::AddM3Material(document, 0, wem::native::M3MaterialKind::Displacement, 1).empty());
    wem::TextureRef renamed = document.textures[1];
    renamed.path = "spec_2.dds";
    REQUIRE_FALSE(edit::SetTexture(document, 1, renamed).empty());
    CHECK(std::get<wem::native::M3Displacement>(BlockOf(document, 1).body).normalMap->texturePath == "spec_2.dds");

    // The strength map the block leaves empty is written as an empty layer,
    // as Star2Exporter writes every slot: the file names no null one.
    wem::Result<::whiteout::m3::Model> exported = wem::M3Converter{}.toM3(document, wem::ProfileId::Sc2);
    REQUIRE(exported.ok());
    const std::vector<u8> written = ::whiteout::m3::Writer().write(*exported.value);
    ::whiteout::m3::Parser parser;
    const ::whiteout::m3::Model back = parser.parse(std::span<const u8>(written.data(), written.size()));
    REQUIRE(back.displacementMaterials.size() == 1u);
    CHECK(back.displacementMaterials[0].normalMap.has_value());
    REQUIRE(back.displacementMaterials[0].strengthMap.has_value());
    CHECK(back.displacementMaterials[0].strengthMap->texturePath.empty());
    CHECK(back.displacementMaterials[0].strength.initValue == 1.0f);
}
