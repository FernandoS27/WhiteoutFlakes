// ============================================================================
// Several materials edited through one's form (EDIT_MODE_REFINEMENT_PLAN.md
// §11.2, 8.4): which materials go together, which values are marked as not
// shared, and that a change goes to every other one's block and nothing else
// of theirs moves.
//
// Device-free. What a form does is done here by hand: a copy of the shown
// block, asked about and written, and given to `After`.
// ============================================================================

#include "edit/material_edits.h"
#include "edit/material_spread.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace native = wem::native;
using Catch::Approx;

namespace {

constexpr wem::ProfileId kWc3 = wem::ProfileId::Wc3Reforged;
constexpr wem::ProfileId kSc2 = wem::ProfileId::Sc2;

wem::Document Holding(wem::ProfileId profile, std::vector<wem::NativeMaterial> blocks) {
    wem::Document document;
    wem::Model& model = document.models.emplace_back();
    wem::ProfileMaterialSet& set = model.profileSets.emplace_back();
    set.profile = profile;
    for (usize i = 0; i < blocks.size(); ++i) {
        model.materialSlots.push_back("m" + std::to_string(i));
        set.materials.emplace_back().SetNativeAuthoritative(std::move(blocks[i]));
        set.slotBindings.emplace_back().byLook = {static_cast<u32>(i)};
    }
    return document;
}

native::MdxLayer Layer(f32 alpha, bool hd = false) {
    native::MdxLayer layer;
    layer.alpha = alpha;
    layer.isHd = hd;
    layer.shaderType = hd ? native::MdxShaderType::HD : native::MdxShaderType::SD;
    layer.emissiveGain = 1.0f;
    layer.fresnelColor = {1.0f, 1.0f, 1.0f};
    layer.subTextures.push_back({});
    return layer;
}

native::MdxMaterial Mdx(i32 plane, std::vector<native::MdxLayer> layers) {
    native::MdxMaterial block;
    block.sourceVersion = 1100;
    block.priorityPlane = plane;
    block.layers = std::move(layers);
    return block;
}

native::M3Material Standard(const char* name, f32 exponent) {
    native::M3Material block;
    native::M3Standard standard;
    standard.name = name;
    standard.specularExponent = exponent;
    standard.diffuseLayer.emplace().texturePath = std::string(name) + ".dds";
    block.body = std::move(standard);
    return block;
}

template <class Block>
const Block& BlockOf(const wem::Document& document, u32 material) {
    return std::get<Block>(document.models[0].profileSets[0].materials[material].Native());
}

const native::M3Standard& Body(const native::M3Material& block) {
    return std::get<native::M3Standard>(block.body);
}

} // namespace

TEST_CASE("Materials go together by game and by StarCraft II kind", "[material_spread]") {
    native::M3Material flare;
    flare.body = native::M3LensFlare{};
    wem::Document document = Holding(kSc2, {Standard("a", 1), Standard("b", 2), flare, Standard("c", 3)});
    wem::ProfileMaterialSet& set = document.models[0].profileSets[0];
    // A slot of a second name for `b`, and one bound to nothing.
    document.models[0].materialSlots = {"a", "b", "flare", "c", "b again", "unbound"};
    set.slotBindings.resize(6);
    set.slotBindings[4].byLook = {1};
    set.slotBindings[5].byLook = {wem::kInvalidIndex};

    using Ids = std::vector<u32>;
    CHECK(edit::MaterialsLike(document, 0, kSc2, 0, Ids{0, 1, 2, 3, 4, 5}) == Ids{1, 3});
    CHECK(edit::MaterialsLike(document, 0, kSc2, 2, Ids{0, 1, 2}).empty());
    CHECK(edit::MaterialsLike(document, 0, kSc2, 0, Ids{0}).empty());
    // The form's own material is not among the picked.
    CHECK(edit::MaterialsLike(document, 0, kSc2, 0, Ids{1, 3}).empty());
}

TEST_CASE("One change goes to every picked Warcraft III material, and nothing beside it", "[material_spread]") {
    const wem::Document document =
        Holding(kWc3, {Mdx(1, {Layer(0.5f), Layer(0.75f)}), Mdx(2, {Layer(0.25f), Layer(0.75f)}), Mdx(1, {Layer(0.5f)})});
    const auto& shown = BlockOf<native::MdxMaterial>(document, 0);
    edit::MaterialSpread spread;
    spread.Open(document, 0, kWc3, 0, {1, 2});
    REQUIRE(spread.Several());

    native::MdxMaterial edited = shown;
    CHECK(spread.Ask(edited, edited.priorityPlane) == 1u);
    CHECK(spread.Ask(edited, edited.layers[0].alpha) == 1u);
    // The third has no second layer, which says nothing against the two.
    CHECK(spread.Ask(edited, edited.layers[1].alpha) == 0u);
    CHECK(spread.Ask(edited, edited.layers[0].emissiveGain) == 0u);

    spread.Ask(edited, edited.layers[1].alpha);
    edited.layers[1].alpha = 0.1f;
    const auto written = spread.After(edited);
    REQUIRE(written.size() == 1);
    CHECK(written[0].first == 1);
    native::MdxMaterial expected = BlockOf<native::MdxMaterial>(document, 1);
    expected.layers[1].alpha = 0.1f;
    CHECK(wem::SameReflected(written[0].second, expected));

    // Typed to what the shown one holds: the others still take it.
    spread.Ask(edited, edited.priorityPlane);
    const auto agreed = spread.After(edited);
    REQUIRE(agreed.size() == 1);
    CHECK(agreed[0].first == 1);
    CHECK(agreed[0].second.priorityPlane == 1);
    CHECK(agreed[0].second.layers[1].alpha == Approx(0.1f));
    CHECK(spread.Ask(edited, edited.priorityPlane) == 0u);
}

TEST_CASE("One number of a colour, and one bit of a flag word, go on their own", "[material_spread]") {
    wem::Document document = Holding(kWc3, {Mdx(0, {Layer(1.0f)}), Mdx(0, {Layer(1.0f)})});
    {
        auto other = BlockOf<native::MdxMaterial>(document, 1);
        other.layers[0].fresnelColor = {0.2f, 0.4f, 1.0f};
        other.layers[0].shadingFlags = static_cast<native::MdxShadingFlag>(0x30u);
        document.models[0].profileSets[0].materials[1].SetNativeAuthoritative(std::move(other));
    }
    edit::MaterialSpread spread;
    spread.Open(document, 0, kWc3, 0, {1});
    native::MdxMaterial edited = BlockOf<native::MdxMaterial>(document, 0);

    CHECK(spread.Ask(edited, edited.layers[0].fresnelColor) == 3u);
    edited.layers[0].fresnelColor.data[1] = 0.9f;
    *spread.Wrote() = 2u;
    auto written = spread.After(edited);
    REQUIRE(written.size() == 1);
    CHECK(written[0].second.layers[0].fresnelColor.x == Approx(0.2f));
    CHECK(written[0].second.layers[0].fresnelColor.y == Approx(0.9f));
    CHECK(written[0].second.layers[0].fresnelColor.z == Approx(1.0f));

    CHECK(spread.AskBits(edited, edited.layers[0].shadingFlags) == 0x30u);
    edited.layers[0].shadingFlags = static_cast<native::MdxShadingFlag>(0x10u);
    spread.Set(0x10u);
    written = spread.After(edited);
    CHECK(written.empty()); // It had that bit.
    CHECK(spread.AskBits(edited, edited.layers[0].shadingFlags) == 0x20u);
    edited.layers[0].shadingFlags = static_cast<native::MdxShadingFlag>(0x11u);
    spread.Set(0x1u);
    written = spread.After(edited);
    REQUIRE(written.size() == 1);
    CHECK(static_cast<u32>(written[0].second.layers[0].shadingFlags) == 0x31u);
}

TEST_CASE("A layer goes with one that shades alike alone", "[material_spread]") {
    const wem::Document document =
        Holding(kWc3, {Mdx(0, {Layer(1.0f, true)}), Mdx(0, {Layer(0.3f)}), Mdx(0, {Layer(0.6f, true)})});
    edit::MaterialSpread spread;
    spread.Open(document, 0, kWc3, 0, {1});
    native::MdxMaterial edited = BlockOf<native::MdxMaterial>(document, 0);
    // A classic layer under a Reforged one: no mark, and no write.
    CHECK(spread.Ask(edited, edited.layers[0].alpha) == 0u);
    edited.layers[0].alpha = 0.9f;
    CHECK(spread.After(edited).empty());

    spread.Open(document, 0, kWc3, 0, {1, 2});
    edited = BlockOf<native::MdxMaterial>(document, 0);
    CHECK(spread.Ask(edited, edited.layers[0].alpha) == 1u);
    edited.layers[0].alpha = 0.9f;
    edited.priorityPlane = 4;
    const auto written = spread.After(edited);
    REQUIRE(written.size() == 2);
    CHECK(written[0].second.priorityPlane == 4); // The material's own goes to both.
    CHECK(written[0].second.layers[0].alpha == Approx(0.3f));
    CHECK(written[1].second.layers[0].alpha == Approx(0.9f));
}

TEST_CASE("A StarCraft II change goes to the same field of every body", "[material_spread]") {
    wem::Document document = Holding(kSc2, {Standard("a", 10), Standard("b", 20), Standard("c", 10)});
    {
        // `c` has no diffuse map: what is written on that map passes it by.
        auto other = BlockOf<native::M3Material>(document, 2);
        std::get<native::M3Standard>(other.body).diffuseLayer.reset();
        document.models[0].profileSets[0].materials[2].SetNativeAuthoritative(std::move(other));
    }
    edit::MaterialSpread spread;
    spread.Open(document, 0, kSc2, 0, {1, 2});
    native::M3Material edited = BlockOf<native::M3Material>(document, 0);
    auto& body = std::get<native::M3Standard>(edited.body);

    CHECK(spread.Ask(edited, body.specularExponent) == 1u);
    body.specularExponent = 30.0f;
    auto written = spread.After(edited);
    REQUIRE(written.size() == 2);
    CHECK(Body(written[0].second).specularExponent == Approx(30.0f));
    CHECK(Body(written[0].second).name == "b");
    CHECK(Body(written[1].second).specularExponent == Approx(30.0f));

    CHECK(spread.Ask(edited, body.diffuseLayer->uvTiling.initValue) == 0u);
    body.diffuseLayer->uvTiling.initValue = {2.0f, 3.0f};
    written = spread.After(edited);
    REQUIRE(written.size() == 1);
    CHECK(written[0].first == 1);
    CHECK(Body(written[0].second).diffuseLayer->uvTiling.initValue.y == Approx(3.0f));
    CHECK(Body(written[0].second).diffuseLayer->texturePath == "b.dds");

    // What a widget over several fields says it wrote, though none changed.
    CHECK(spread.Differs(edited, body.diffuseLayer->texturePath));
    spread.Touch(body.diffuseLayer->texturePath);
    written = spread.After(edited);
    REQUIRE(written.size() == 1);
    CHECK(Body(written[0].second).diffuseLayer->texturePath == "a.dds");
}

TEST_CASE("A verb is run on each material's own block", "[material_spread]") {
    const wem::Document document = Holding(kSc2, {Standard("a", 10), Standard("b", 20)});
    edit::MaterialSpread spread;
    spread.Open(document, 0, kSc2, 0, {1});
    native::M3Material edited = BlockOf<native::M3Material>(document, 0);
    std::get<native::M3Standard>(edited.body).specularExponent = 11.0f;
    const auto written = spread.After<native::M3Material>(edited, [](native::M3Material& other) {
        std::get<native::M3Standard>(other.body).specularExponent += 1.0f;
    });
    REQUIRE(written.size() == 1);
    CHECK(Body(written[0].second).specularExponent == Approx(21.0f));
}
