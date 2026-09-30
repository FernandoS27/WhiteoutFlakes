// World of Warcraft 12.1's shadow casters (M2_FLAGS_RE.md §5.1h): the rules a
// shadow batch casts, tests and culls by, and the lists a real model's skins
// carry into its surface table. The model comes from the install's CASC by
// fileDataID; that case skips without an install.

#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"
#include "io/m2/m2_model_adapter.h"
#include "renderer/profiles/wow/m2_surface_table.h"
#include "renderer/profiles/wow/wow_shadow.h"
#include "whiteout/flakes/content_ref.h"

#include <span>

using whiteout::flakes::ContentRef;
using whiteout::flakes::usize;
namespace gfx = whiteout::flakes::gfx;
namespace io = whiteout::flakes::io;
namespace wow = whiteout::flakes::renderer::profiles::wow;
namespace wm2 = whiteout::m2;

TEST_CASE("a shadow batch casts, tests and culls by 12.1's rules", "[wow][shadow]") {
    // Strictly above 0.55, or above 1/255 under flags2 & 4.
    CHECK_FALSE(wow::WowCasterCasts(0.55f, 0));
    CHECK(wow::WowCasterCasts(0.56f, 0));
    CHECK(wow::WowCasterCasts(0.01f, 4));
    CHECK_FALSE(wow::WowCasterCasts(1.0f / 255.0f, 4));
    CHECK(wow::WowCasterFading(0.998f));
    CHECK_FALSE(wow::WowCasterFading(0.999f));
    CHECK(wow::WowCasterAlphaTest(0));
    CHECK_FALSE(wow::WowCasterAlphaTest(2));

    CHECK(wow::WowCasterCull(0, false) == gfx::CullMode::Front);
    CHECK(wow::WowCasterCull(1, false) == gfx::CullMode::None);
    CHECK(wow::WowCasterCull(0, true) == gfx::CullMode::Back);
    // The quirk: a mirrored model's "cull none" batch still culls.
    CHECK(wow::WowCasterCull(1, true) == gfx::CullMode::Front);
}

TEST_CASE("a model's skins carry the casters 12.1 draws", "[wow][shadow][install]") {
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    const ContentRef ref = ContentRef::FromFileId(124779); // creature/lich/lich.m2
    auto bytes = provider.ReadFile(ref);
    REQUIRE(bytes);
    auto model = io::M2ModelAdapter::Load(ref, std::span<const whiteout::u8>(bytes->data(), bytes->size()),
                                          &provider, false);
    REQUIRE(model);
    const wm2::Model& src = model->SourceModel();
    const auto table = wow::BuildM2SurfaceTable(src, 0);
    CHECK(table->CastsShadows()); // global 0x80

    const auto skins = wow::M2LodSkins(src, 0);
    usize expected = 0;
    for (const auto* skin : skins)
        expected += skin->shadowBatches.size();
    REQUIRE(expected > 0);
    REQUIRE(table->ShadowCasters().size() == expected);

    // In the skins' order, each is its record's section, and a matched one is a
    // layer-0 colour batch of that section with its colour and weight.
    usize matched = 0;
    usize i = 0;
    for (usize lod = 0; lod < skins.size(); ++lod) {
        for (const wm2::ShadowBatch& b : skins[lod]->shadowBatches) {
            const wow::M2ShadowCaster& c = table->ShadowCasters()[i++];
            CHECK(c.lod == lod);
            CHECK(c.section == b.submeshId);
            CHECK(c.flags2 == b.flags2);
            if (c.surface < 0)
                continue;
            const wow::M2Surface* s = table->Surface(static_cast<whiteout::flakes::u32>(c.surface));
            REQUIRE(s);
            CHECK(s->lod == c.lod);
            CHECK(s->skinSectionIndex == c.section);
            CHECK(s->batchLayer == 0);
            CHECK(s->colorIndex == (b.colorId < src.colors.size() ? static_cast<int>(b.colorId) : -1));
            CHECK(s->weightId[0] ==
                  (b.transparencyId < src.textureWeights.size() ? static_cast<int>(b.transparencyId) : -1));
            ++matched;
        }
    }
    CHECK(matched > 0);

    // A record whose colour none of its section's batches shares matches none.
    REQUIRE_FALSE(src.colors.empty());
    wm2::Model recoloured = src;
    for (auto& b : recoloured.skinProfiles[0].batches)
        b.colorIndex = -1;
    recoloured.skinProfiles[0].shadowBatches.front().colorId = 0;
    CHECK(wow::BuildM2SurfaceTable(recoloured, 0)->ShadowCasters().front().surface == -1);

    // A skin whose list is empty casts nothing.
    wm2::Model patched = src;
    patched.skinProfiles[0].shadowBatches.clear();
    const auto none = wow::BuildM2SurfaceTable(patched, 0);
    for (const wow::M2ShadowCaster& c : none->ShadowCasters())
        CHECK(c.lod != 0);
}
