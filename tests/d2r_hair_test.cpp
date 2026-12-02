// ============================================================================
// Diablo II Resurrected hair tables (io/d2r/d2r_hair_table.h): the mips the
// game's `cs_generate_hair_mips_c` builds below a baked table, the layers the
// viewer uploads in place of a volume, and a shipped hair material reaching
// its table through the adapter.
//
// `[install]`: reads the install through CASC. Without one it skips, and
// skipped is not passed.
// ============================================================================

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "io/d2r/d2r_asset_cache.h"
#include "io/d2r/d2r_hair_table.h"
#include "io/d2r/d2r_model_adapter.h"
#include "io/file_content_provider.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/models/d2r/model.h>

#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

using ::whiteout::f16;
using ::whiteout::flakes::ContentRef;
using ::whiteout::flakes::f32;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::u16;
using ::whiteout::flakes::u32;
using ::whiteout::flakes::u8;
using ::whiteout::flakes::usize;
using ::whiteout::flakes::io::D2rAssetCache;
using ::whiteout::flakes::io::D2rHairTable;
using ::whiteout::flakes::io::D2rModelAdapter;
using ::whiteout::flakes::io::FileContentProvider;
using Catch::Matchers::WithinAbs;

namespace {

using Texel = std::array<f32, 4>;

// A 64^3 A16B16G16R16F volume with the header the shipped tables carry.
std::vector<u8> Volume(const std::function<Texel(u32, u32, u32)>& texel, u32 fourCc = 113) {
    constexpr u32 n = D2rHairTable::kSize;
    std::vector<u8> out(128 + static_cast<usize>(n) * n * n * 8, 0);
    auto put = [&](usize at, u32 v) { std::memcpy(out.data() + at, &v, sizeof(v)); };
    std::memcpy(out.data(), "DDS ", 4);
    put(4, 124);
    put(8, 0x801007);
    put(12, n);
    put(16, n);
    put(24, n);
    put(76, 32);
    put(80, 4);
    put(84, fourCc);
    put(108, 0x1000);
    usize at = 128;
    for (u32 z = 0; z < n; ++z)
        for (u32 y = 0; y < n; ++y)
            for (u32 x = 0; x < n; ++x)
                for (f32 c : texel(x, y, z)) {
                    const u16 h = f16::from_float(c).raw;
                    std::memcpy(out.data() + at, &h, sizeof(h));
                    at += 2;
                }
    return out;
}

Texel At(const D2rHairTable& t, u32 mip, u32 x, u32 y, u32 z) {
    const u32 n = D2rHairTable::SizeOf(mip);
    const f32* p = &t.mips[mip][((static_cast<usize>(z) * n + y) * n + x) * 4];
    return {p[0], p[1], p[2], p[3]};
}

} // namespace

TEST_CASE("A hair table's mips scatter once more each, eased back toward mip 0", "[d2r][hair]") {
    const Texel c = {0.2f, 0.3f, 0.4f, 0.1f};
    const f32 selfShadowing = 2.0f;
    const auto table = ::whiteout::flakes::io::BuildD2rHairTable(Volume([&](u32, u32, u32) { return c; }),
                                                                   selfShadowing);
    REQUIRE(table);
    const Texel top = At(*table, 0, 0, 0, 0); // c as the half floats hold it
    const f32 keep = std::exp(-0.5f * selfShadowing);
    // Over a constant volume every sample is the texel, so mip m + 1 is
    // (above.rgb + above.a) * top.rgb, above.a * top.a, eased by keep.
    Texel above = top;
    for (u32 m = 1; m < D2rHairTable::kMips; ++m) {
        const u32 n = D2rHairTable::SizeOf(m);
        REQUIRE(table->mips[m].size() == static_cast<usize>(n) * n * n * 4);
        Texel want;
        for (int ch = 0; ch < 4; ++ch) {
            const f32 scattered = ch < 3 ? (above[ch] + above[3]) * top[ch] : above[3] * top[3];
            want[ch] = scattered + keep * (top[ch] - scattered);
        }
        for (const auto& [x, y, z] : {std::array<u32, 3>{0, 0, 0}, {n - 1, 0, n / 2}, {n / 2, n - 1, n - 1}}) {
            const Texel got = At(*table, m, x, y, z);
            for (int ch = 0; ch < 4; ++ch)
                CHECK_THAT(got[ch], WithinAbs(want[ch], 1e-5));
        }
        above = want;
    }
}

TEST_CASE("A hair table's mip keeps x, y and z apart and filters them as the game's sampler", "[d2r][hair]") {
    // SelfShadowing 0 keeps mip 0 whole: mip 1 is then mip 0 sampled at its
    // texel centres, each the mean of two neighbours on every axis.
    const auto table = ::whiteout::flakes::io::BuildD2rHairTable(
        Volume([](u32 x, u32 y, u32 z) { return Texel{z / 63.0f, y / 63.0f, x / 63.0f, 0.0f}; }), 0.0f);
    REQUIRE(table);
    for (const auto& [x, y, z] : {std::array<u32, 3>{0, 5, 31}, {17, 0, 2}, {31, 31, 0}}) {
        const Texel got = At(*table, 1, x, y, z);
        CHECK_THAT(got[0], WithinAbs((2 * z + 0.5f) / 63.0f, 2e-3));
        CHECK_THAT(got[1], WithinAbs((2 * y + 0.5f) / 63.0f, 2e-3));
        CHECK_THAT(got[2], WithinAbs((2 * x + 0.5f) / 63.0f, 2e-3));
    }

    // Uploaded as 64 layers: layer z's mip m is the volume's mip m slice z.
    const std::vector<u16> layers = ::whiteout::flakes::io::D2rHairTableLayers(*table);
    usize perLayer = 0;
    for (u32 m = 0; m < D2rHairTable::kMips; ++m)
        perLayer += static_cast<usize>(D2rHairTable::SizeOf(m)) * D2rHairTable::SizeOf(m) * 4;
    REQUIRE(layers.size() == perLayer * D2rHairTable::kSize);
    const usize mip1 = 64 * 64 * 4; // after mip 0 in each layer
    const f32 inLayer = f16::from_raw(layers[3 * perLayer + mip1 + (5 * 32 + 7) * 4]).to_float();
    CHECK_THAT(inLayer, WithinAbs(At(*table, 1, 7, 5, 3)[0], 1e-3));
    CHECK(layers[40 * perLayer + mip1] == 0); // mip 1 has 32 slices
}

TEST_CASE("Only a 64^3 half-float volume is a hair table", "[d2r][hair]") {
    std::string error;
    const auto bad = ::whiteout::flakes::io::BuildD2rHairTable(Volume([](u32, u32, u32) { return Texel{}; }, 116),
                                                               1.0f, &error);
    CHECK_FALSE(bad);
    CHECK_FALSE(error.empty());
    CHECK_FALSE(::whiteout::flakes::io::BuildD2rHairTable(std::vector<u8>(64, 0), 1.0f));
}

TEST_CASE("A shipped hair material reaches its maps and its table", "[d2r][hair][install]") {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D2r);
    if (root.empty())
        SKIP("no Diablo II Resurrected install found");
    FileContentProvider reader;
    reader.SetGame(ProductId::D2r);
    reader.SetInstallPath(root);
    D2rAssetCache cache(&reader);

    const std::string path = "data:data/hd/character/npc/ormus/torso_lod0.model";
    const auto bytes = reader.ReadFile(path);
    REQUIRE(bytes);
    const auto adapter = D2rModelAdapter::LoadModel(ContentRef::FromPath(path), *bytes, cache);
    REQUIRE(adapter);
    usize hair = 0;
    for (usize g = 0; g < adapter->Geosets().size(); ++g) {
        const auto* material = adapter->MaterialOf(g);
        if (!material || material->technique != ::whiteout::models::d2r::Technique::StandardHair)
            continue;
        ++hair;
        const std::string* table = material->string("ReflectanceTexture");
        REQUIRE(table);
        CHECK(*table == "data/hd/global/textures/hair/hair_2878666004576893400.dds");
        const auto maps = adapter->MapsOf(g);
        CHECK(maps.albedo >= 0);
        CHECK(maps.hrt >= 0);
        CHECK(maps.flow >= 0);
        REQUIRE(maps.hairTable);
        // The baked table's white lobe peaks past 1; its colour lobes are grey.
        f32 peak = 0.0f;
        for (usize i = 0; i < maps.hairTable->mips[0].size(); i += 4) {
            peak = std::max(peak, maps.hairTable->mips[0][i + 3]);
            CHECK(maps.hairTable->mips[0][i] == maps.hairTable->mips[0][i + 2]);
        }
        CHECK_THAT(peak, WithinAbs(1.1855, 1e-3));
    }
    CHECK(hair >= 1); // the brows
}
