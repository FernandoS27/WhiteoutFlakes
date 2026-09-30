// ============================================================================
// What 12.1's light reads from real models (WOW_LIGHT_PLAN.md): AFRA's fog scale
// (E10) and EDGF's edge fade (E8), taken to the surface table the draw reads, and
// the ribbons it never lights or fogs.
//
// Needs the corpus (`C:/Projects/WhiteoutLib/Corpus/WoW`, override with
// WDX_TEST_WOW_CORPUS) and a World of Warcraft install, whose CASC holds the
// skins the models name by fileDataID. Skips without either.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"
#include "io/m2/m2_model_adapter.h"
#include "renderer/profiles/wow/m2_surface_table.h"
#include "renderer/profiles/wow/wow_zone_light.h"
#include "whiteout/flakes/content_ref.h"

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

using Catch::Approx;
using whiteout::flakes::ContentRef;
namespace io = whiteout::flakes::io;
namespace wow = whiteout::flakes::renderer::profiles::wow;
namespace fs = std::filesystem;

namespace {

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WOW_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/WoW");
}

// A WoW provider for the models' skins; null without an install.
std::unique_ptr<io::FileContentProvider> WowProvider() {
    auto provider = std::make_unique<io::FileContentProvider>();
    provider->SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider->HasCasc())
        return nullptr;
    return provider;
}

std::shared_ptr<io::M2ModelAdapter> Load(io::FileContentProvider& provider, const fs::path& path) {
    provider.SetBasePath(path.parent_path());
    auto bytes = provider.ReadFile(path.string());
    if (!bytes)
        return nullptr;
    return io::M2ModelAdapter::Load(ContentRef::FromPath(path.string()),
                                    std::span<const whiteout::u8>(bytes->data(), bytes->size()),
                                    &provider, false);
}

} // namespace

TEST_CASE("an AFRA model's fog scale reaches its surface table", "[m2][light][corpus]") {
    const fs::path chess = CorpusRoot() / "creature/chessmount/chessmount.m2";
    if (!fs::exists(chess))
        SKIP("no chessmount.m2 under " + CorpusRoot().string());
    auto provider = WowProvider();
    if (!provider)
        SKIP("no World of Warcraft install");
    auto model = Load(*provider, chess);
    REQUIRE(model);
    const auto table = wow::BuildM2SurfaceTable(model->SourceModel(), 0);
    REQUIRE(table->AfraFogScale().has_value());
    const float scale = *table->AfraFogScale();
    CHECK(scale > 0.0f);
    CHECK(scale < 1.0f);

    // The strength the draw hands the shader: the zone's field 43 times it.
    wow::WowZoneFog fog;
    fog.modelFogScale = 0.6f;
    CHECK(wow::WowFogStrength(fog, table->AfraFogScale()) == Approx(0.6f * scale));

    // A model without the chunk keeps the whole fog, whatever the zone says.
    const fs::path plain = CorpusRoot() / "creature/airshipmountgold/airshipmountgold.m2";
    if (fs::exists(plain)) {
        auto other = Load(*provider, plain);
        REQUIRE(other);
        const auto t = wow::BuildM2SurfaceTable(other->SourceModel(), 0);
        CHECK_FALSE(t->AfraFogScale().has_value());
        CHECK(wow::WowFogStrength(fog, t->AfraFogScale()) == 1.0f);
    }
}

TEST_CASE("an edge-faded batch takes its material's EDGF entry under flags2 0x8",
          "[m2][light][corpus]") {
    // `airshipmountgold`'s light cones: row 34, Diffuse_EdgeFade_T1.
    const fs::path ship = CorpusRoot() / "creature/airshipmountgold/airshipmountgold.m2";
    if (!fs::exists(ship))
        SKIP("no airshipmountgold.m2 under " + CorpusRoot().string());
    auto provider = WowProvider();
    if (!provider)
        SKIP("no World of Warcraft install");
    auto model = Load(*provider, ship);
    REQUIRE(model);
    const auto& m = model->SourceModel();
    REQUIRE_FALSE(m.edgeFadeEntries.empty());
    const auto table = wow::BuildM2SurfaceTable(m, 0);
    // The table holds the LOD skins' batches after the first skin's, in order.
    std::vector<const whiteout::m2::Batch*> batches;
    for (const auto* skin : wow::M2LodSkins(m, 0))
        for (const auto& b : skin->batches)
            batches.push_back(&b);
    REQUIRE(batches.size() == table->Count());
    std::size_t faded = 0;
    for (std::size_t i = 0; i < table->Count(); ++i) {
        const wow::M2Surface& s = *table->Surface(static_cast<whiteout::u32>(i));
        const auto& b = *batches[i];
        INFO("batch " << i << " material " << b.materialIndex);
        const whiteout::m2::EdgeFadeData* entry = nullptr;
        if (b.flags2(m.fileVersion) & wow::kM2BatchFlags2EdgeFade) {
            for (const auto& e : m.edgeFadeEntries) {
                if (e.valueC[2] == b.materialIndex) {
                    entry = &e;
                    break;
                }
            }
        }
        if (entry) {
            ++faded;
            CHECK(s.edgeFade.x == entry->value0[0]);
            CHECK(s.edgeFade.y == entry->value0[1]);
            CHECK(s.edgeFade.z == entry->value8);
        } else {
            CHECK(s.edgeFade.x == wow::kM2DefaultEdgeFade.x);
            CHECK(s.edgeFade.y == wow::kM2DefaultEdgeFade.y);
            CHECK(s.edgeFade.z == wow::kM2DefaultEdgeFade.z);
        }
    }
    // The model's entries reach at least one batch.
    CHECK(faded > 0);
}

TEST_CASE("an M2 ribbon is unlit and unfogged whatever its material", "[m2][light][corpus]") {
    // 12.1 draws ribbons through `gpuribbon`, which reads neither.
    const fs::path bolt = CorpusRoot() / "creature/spells/lightningbolt_creature.m2";
    if (!fs::exists(bolt))
        SKIP("no lightningbolt_creature.m2 under " + CorpusRoot().string());
    auto provider = WowProvider();
    if (!provider)
        SKIP("no World of Warcraft install");
    auto model = Load(*provider, bolt);
    REQUIRE(model);
    const auto ribbons = model->GetRibbonConfigs();
    REQUIRE_FALSE(ribbons.empty());
    for (const auto& r : ribbons) {
        REQUIRE_FALSE(r.layers.empty());
        for (const auto& layer : r.layers) {
            CHECK(layer.unshaded);
            CHECK(layer.unfogged);
        }
    }
}
