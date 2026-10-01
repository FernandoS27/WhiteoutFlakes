// A WMO batch's material, device-free: 12.1's state word and the constants
// its uber program reads (WMO_RE.md B §3-§5).
//
// The state words are worked by hand from `CMapObjGroup_CreateBatchMaterials`
// (0x141B18810) as B §3.1 tabulates it, not read back from our builder. The
// blend rows are checked against the `.m2` path, which reaches the same
// EGxBlend table through `s_gxBlend`.

#include "renderer/profiles/wow/m2_material.h"
#include "renderer/profiles/wow/wmo_material.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <utility>

using namespace whiteout::flakes::renderer::profiles::wow;
using Catch::Approx;
using whiteout::u32;

namespace {

constexpr u32 kUnlit = 0x1, kUnfogged = 0x2, kUnculled = 0x4, kWindow = 0x20;
constexpr u32 kExterior = 0x8;

WmoBatchStates Batch(u32 flags, u32 blend, u32 shader, bool trans, u32 groupFlags, bool mocv = true,
                     bool unlitList = false) {
    return WmoBatchStateFor(flags, blend, shader, trans, groupFlags, mocv, unlitList);
}

} // namespace

TEST_CASE("an exterior opaque batch lights by the zone and fogs by its exterior id",
          "[wow][wmo][material]") {
    const WmoBatchStates s = Batch(0, 0, 0, false, kExterior);
    // class 1 | cull | mode 2 << 13 | fog bit 18 | bit 20.
    CHECK(s.slot1 == 0x00145001u);
    CHECK(s.slot0 == s.slot1);
    CHECK(WmoStateClass(s.slot1) == 1);
    CHECK(WmoStateCull(s.slot1));
    CHECK(WmoStateLight(s.slot1) == WmoLightMode::Exterior);
    CHECK(WmoStateFog(s.slot1) == 2);
    CHECK_FALSE(WmoStateDual(s.slot1));

    // EXTERIOR_LIT (0x40) is an exterior too.
    CHECK(Batch(0, 0, 0, false, 0x40).slot1 == s.slot1);
}

TEST_CASE("an exterior batch reads F_UNLIT and F_UNCULLED, and not F_UNFOGGED",
          "[wow][wmo][material]") {
    CHECK(WmoStateLight(Batch(kUnlit, 0, 0, false, kExterior).slot1) ==
          WmoLightMode::UnlitVertexColor);
    CHECK(WmoStateLight(Batch(kUnlit, 0, 0, false, kExterior, false).slot1) == WmoLightMode::Unlit);
    CHECK_FALSE(WmoStateCull(Batch(kUnculled, 0, 0, false, kExterior).slot1));
    // Only a transition batch's fog bits look at F_UNFOGGED.
    CHECK(WmoStateFog(Batch(kUnfogged, 0, 0, false, kExterior).slot1) == 2);
}

TEST_CASE("a listed root's exterior batch takes the interior ambient and fog",
          "[wow][wmo][material]") {
    const u32 lit = Batch(0, 0, 0, false, kExterior, true, true).slot1;
    CHECK(WmoStateLight(lit) == WmoLightMode::Interior);
    CHECK(WmoStateInteriorFlag(lit));
    CHECK(WmoStateFog(lit) == 1);
    CHECK(WmoStateLight(Batch(0, 0, 0, false, kExterior, false, true).slot1) ==
          WmoLightMode::Unlit);
    CHECK(WmoUnlitListed(454431));
    CHECK_FALSE(WmoUnlitListed(454430));
}

TEST_CASE("an interior batch takes the ambient triple, and its slot 0 the interior fog",
          "[wow][wmo][material]") {
    const WmoBatchStates s = Batch(kUnlit, 1, 1, false, 0x2000);
    // AlphaKey stays in the opaque class; F_UNLIT is not read indoors.
    CHECK(WmoStateClass(s.slot1) == 1);
    CHECK(WmoStateBlend(s.slot1) == 1);
    CHECK(WmoStateShader(s.slot1) == 1);
    CHECK(WmoStateLight(s.slot1) == WmoLightMode::Interior);
    CHECK(WmoStateInteriorFlag(s.slot1));
    CHECK(WmoStateFog(s.slot1) == 2);
    CHECK(WmoStateFog(s.slot0) == 1);
    CHECK(s.slot0 == ((s.slot1 & ~0x40000u) | 0x20000u));

    CHECK(WmoStateLight(Batch(kWindow, 0, 0, false, 0).slot1) == WmoLightMode::Window);
}

TEST_CASE("a transition batch lights and fogs both sides by the vertex's interior weight",
          "[wow][wmo][material]") {
    const WmoBatchStates s = Batch(0, 2, 6, true, kExterior);
    CHECK(WmoStateClass(s.slot1) == 2);
    CHECK(WmoStateBlend(s.slot1) == 2);
    CHECK(WmoStateDual(s.slot1));
    CHECK(WmoStateLight(s.slot1) == WmoLightMode::Exterior);
    CHECK(WmoStateLight2(s.slot1) == WmoLightMode::Interior);
    CHECK(WmoStateFog(s.slot1) == 2);
    CHECK(WmoStateFog2(s.slot1) == 2);
    // Slot 0 swaps the second fog for the interior id: bit 25, !F_UNFOGGED.
    CHECK(WmoStateFog2(s.slot0) == 1);
    CHECK((s.slot0 & ~0x0E000000u) == (s.slot1 & ~0x0E000000u));

    const WmoBatchStates dry = Batch(kUnfogged, 2, 6, true, kExterior);
    CHECK(WmoStateFog(dry.slot1) == 0);
    CHECK(WmoStateFog2(dry.slot1) == 0);
    CHECK(WmoStateFog2(dry.slot0) == 0);

    CHECK(WmoStateLight(Batch(kWindow, 2, 6, true, 0).slot1) == WmoLightMode::Window);
    CHECK(WmoStateLight(Batch(kUnlit, 2, 6, true, 0).slot1) == WmoLightMode::UnlitVertexColor);
    CHECK(WmoStateLight(Batch(kUnlit, 2, 6, true, 0, false).slot1) == WmoLightMode::Unlit);
}

TEST_CASE("the uber constants per MOMT shader", "[wow][wmo][material]") {
    const auto gens = [](u32 shader) {
        const WmoUvGenerators g = WmoUvGeneratorsFor(shader);
        return std::array<int, 3>{g.uv[0], g.uv[1], g.uv[2]};
    };
    CHECK(gens(0) == std::array<int, 3>{0, 0, 0});
    CHECK(gens(3) == std::array<int, 3>{0, 3, 0});
    CHECK(gens(7) == std::array<int, 3>{0, 1, 3});
    CHECK(gens(8) == std::array<int, 3>{0, 5, 0});
    CHECK(gens(11) == std::array<int, 3>{0, 99, 1});
    CHECK(gens(18) == std::array<int, 3>{0, 1, 6});
    CHECK(gens(22) == std::array<int, 3>{7, 1, 8});
    CHECK(gens(23) == std::array<int, 3>{0, 0, 0});

    CHECK(WmoEnvUvMode(11) == 2.0f);
    CHECK(WmoEnvUvMode(12) == 2.0f);
    CHECK(WmoEnvUvMode(17) == 2.0f);
    CHECK(WmoEnvUvMode(3) == 0.0f);

    CHECK(WmoPixelLightMode(WmoLightMode::Unlit) == 0.0f);
    CHECK(WmoPixelLightMode(WmoLightMode::UnlitVertexColor) == 0.0f);
    CHECK(WmoPixelLightMode(WmoLightMode::Exterior) == 2.0f);
    CHECK(WmoPixelLightMode(WmoLightMode::Interior) == 2.0f);
    CHECK(WmoPixelLightMode(WmoLightMode::Window) == 2.0f);
}

TEST_CASE("a WMO blend is the EGxBlend an M2 blend reaches", "[wow][wmo][material]") {
    // s_gxBlend: M2 blend -> EGxBlend.
    const std::pair<M2Blend, u32> rows[] = {
        {M2Blend::Opaque, 0},      {M2Blend::AlphaKey, 1},  {M2Blend::Alpha, 2},
        {M2Blend::NoAlphaAdd, 10}, {M2Blend::Add, 3},       {M2Blend::Mod, 4},
        {M2Blend::Mod2x, 5},       {M2Blend::BlendAdd, 13},
    };
    for (const auto& [m2, gx] : rows) {
        INFO("EGxBlend " << gx);
        const auto a = M2BlendDesc(m2);
        const auto b = WmoBlendDesc(gx);
        CHECK(a.enable == b.enable);
        if (a.enable) {
            CHECK(a.srcColor == b.srcColor);
            CHECK(a.dstColor == b.dstColor);
            CHECK(a.srcAlpha == b.srcAlpha);
            CHECK(a.dstAlpha == b.dstAlpha);
        }
        CHECK(M2ShaderBlend(m2) == WmoAlphaMode(gx));
    }
    CHECK_FALSE(WmoTransparentBlend(1));
    CHECK(WmoTransparentBlend(2));
}

TEST_CASE("SIDN glows by night on DayNight's table", "[wow][wmo][material]") {
    // Keys 06:00 -> 1, 07:00 -> 0, 18:00 -> 0, 19:00 -> 1.
    CHECK(WmoSidnWeight(0.0f) == Approx(1.0f));
    CHECK(WmoSidnWeight(6.5f / 24.0f) == Approx(0.5f).margin(1e-3));
    CHECK(WmoSidnWeight(0.5f) == Approx(0.0f));
    CHECK(WmoSidnWeight(18.5f / 24.0f) == Approx(0.5f).margin(1e-3));
    CHECK(WmoSidnWeight(20.0f / 24.0f) == Approx(1.0f));
}
