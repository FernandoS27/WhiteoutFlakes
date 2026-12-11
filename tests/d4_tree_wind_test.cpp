// ============================================================================
// SpeedTree's wind against the game (D4_EXACT_SHADERS_PLAN.md P27).
//
// `tests/data/d4/wind_golden.json` holds Diablo IV.exe 3.3.0's own rows,
// recorded under Unicorn by `tools/d4_oracle/record_wind.py` (git-ignored,
// with the image): synthetic SpeedTree 8 and 9 trees, each stepped over a run
// of frames on one random stream. D4TreeWind must give the same bits.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "oracle_golden.h"
#include "renderer/profiles/diablo4/d4_tree_wind.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace ::whiteout;
namespace d4 = ::whiteout::flakes::renderer::profiles::diablo4;
namespace sd4 = ::whiteout::sno::d4;
using wdx_golden::Value;

namespace {

std::vector<u8> Bytes(const std::string& hex) {
    std::vector<u8> out(hex.size() / 2);
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = static_cast<u8>(std::strtoul(hex.substr(2 * i, 2).c_str(), nullptr, 16));
    return out;
}

// The registry's layout, as SpeedTreeWind8Params and SpeedTreeWind9Params lay it.
struct Blob {
    const std::vector<u8>& b;
    f32 F(size_t off) const {
        f32 v;
        std::memcpy(&v, b.data() + off, 4);
        return v;
    }
    i32 I(size_t off) const {
        i32 v;
        std::memcpy(&v, b.data() + off, 4);
        return v;
    }
    Vector3f V(size_t off) const { return {F(off), F(off + 4), F(off + 8)}; }
    void Curve(size_t off, std::array<f32, 20>& a) const {
        for (size_t i = 0; i < 20; ++i)
            a[i] = F(off + 4 * i);
    }
    sd4::SpeedTreeGust Gust() const {
        return {F(0), F(4), F(8), F(12), F(16), F(20), F(24), F(28), F(32)};
    }
};

sd4::SpeedTreeWind Params(int version, const std::vector<u8>& bytes) {
    Blob const p{bytes};
    if (version == 8) {
        sd4::SpeedTreeWind8 w;
        w.gust = p.Gust();
        w.globalHeight = p.F(36);
        w.fullBranchMove = p.F(40);
        w.fullRipple = p.F(44);
        w.boundsMin = p.V(48);
        w.boundsMax = p.V(60);
        w.refreshSecondary = p.F(72);
        w.unknown76 = p.F(76);
        w.branchStretch = p.F(80);
        w.shimmer = p.F(84);
        for (auto [off, l] : {std::pair{size_t{88}, &w.shared}, std::pair{size_t{412}, &w.branch}}) {
            p.Curve(off, l->frequency);
            p.Curve(off + 80, l->bend);
            p.Curve(off + 160, l->turbulence);
            p.Curve(off + 240, l->flexibility);
            l->turbulenceIndependence = p.F(off + 320);
        }
        p.Curve(736, w.ripple.bend);
        p.Curve(816, w.ripple.turbulenceFrequency);
        p.Curve(896, w.ripple.turbulence);
        w.ripple.turbulenceIndependence = p.F(976);
        w.isGrass = p.F(980);
        return w;
    }
    sd4::SpeedTreeWind9 w;
    w.gust = p.Gust();
    w.boundsMin = p.V(36);
    w.boundsMax = p.V(48);
    w.unknown60 = p.F(60);
    w.unknown64 = p.F(64);
    for (auto [off, l] : {std::pair{size_t{68}, &w.shared}, std::pair{size_t{472}, &w.branch1},
                          std::pair{size_t{876}, &w.branch2}}) {
        p.Curve(off, l->bend);
        p.Curve(off + 80, l->oscillation);
        p.Curve(off + 160, l->speed);
        p.Curve(off + 240, l->turbulence);
        p.Curve(off + 320, l->flexibility);
        l->independence = p.F(off + 400);
    }
    p.Curve(1280, w.ripple.planar);
    p.Curve(1360, w.ripple.directional);
    p.Curve(1440, w.ripple.speed);
    p.Curve(1520, w.ripple.flexibility);
    w.ripple.independence = p.F(1600);
    w.ripple.shimmer = p.F(1604);
    w.unknown1608 = p.F(1608);
    for (size_t i = 0; i < 5; ++i)
        w.enabled[i] = p.I(1612 + 4 * i);
    w.unknown1632 = p.I(1632);
    w.windIndependence = p.F(1636);
    return w;
}

f32 FromBits(const Value& v) {
    u32 const b = v.U();
    f32 f;
    std::memcpy(&f, &b, 4);
    return f;
}

} // namespace

TEST_CASE("d4 SpeedTree wind matches the game's rows", "[d4][oracle]") {
    const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_WIND_GOLDEN);
    d4::ResetTree9WindSpeed();
    d4::D4WindRandom random{(*doc)["random"][0].U(), (*doc)["random"][1].U()};
    int const show = std::getenv("WDX_ORACLE_SHOW") ? std::atoi(std::getenv("WDX_ORACLE_SHOW")) : 6;
    int frames = 0, bad = 0;
    for (const auto& tp : (*doc)["trees"].A()) {
        const Value& t = *tp;
        int const version = t["version"].I();
        d4::D4TreeWind wind(Params(version, Bytes(t["params"].S())));
        REQUIRE(wind.Version() == version);
        size_t const rows = version == 8 ? 26 : 24;
        for (const auto& fp : t["frames"].A()) {
            const Value& f = *fp;
            d4::D4WindInput in;
            in.strength = FromBits(f["strength"]);
            in.rowZeroW = FromBits(f["rowZeroW"]);
            in.direction = {FromBits(f["direction"][0]), FromBits(f["direction"][1]), FromBits(f["direction"][2])};
            in.reset = f["reset"].B();
            wind.Input(in);
            wind.Advance(FromBits(f["time"]), f["frame"].U(), random);

            std::vector<u8> const want = Bytes(f["rows"].S());
            auto const got = wind.Constants();
            ++frames;
            bool same = random.lo == f["random"][0].U() && random.carry == f["random"][1].U();
            std::string detail;
            for (size_t i = 0; i < rows * 4; ++i) {
                u32 g, w;
                std::memcpy(&g, reinterpret_cast<const u8*>(got.data()) + 4 * i, 4);
                std::memcpy(&w, want.data() + 4 * i, 4);
                if (g != w && detail.empty()) {
                    char b[96];
                    std::snprintf(b, sizeof b, "row %zu.%zu %08x, the game's %08x", i / 4, i % 4, g, w);
                    detail = b;
                }
                same = same && g == w;
            }
            if (!same && bad++ < show)
                std::printf("ST%d frame %u: %s\n", version, f["frame"].U(),
                            detail.empty() ? "the random stream differs" : detail.c_str());
        }
    }
    std::printf("wind: %d of %d frames differ\n", bad, frames);
    CHECK(bad == 0);
}
