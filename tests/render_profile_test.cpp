// The profile's startup validation, and the two identity claims WC3 makes.
//
// Device-free by construction: a profile is a declaration, so the check that a
// pass only reads what an earlier pass wrote is arithmetic on bitmasks. That
// makes it the one part of the frame chain that can be a CI gate.

#include <catch2/catch_test_macros.hpp>

#include "core/render_profile.h"
#include "profiles/wc3/wc3_profile.h"
#include "renderer/render_settings.h"
#if WDX_ENABLE_M2
#include "profiles/wow/wow_profile.h"
#endif
#if WDX_ENABLE_M3
#include "profiles/sc2_heroes/sc2_heroes_profile.h"
#endif
#if WDX_ENABLE_D3
#include "profiles/diablo3/diablo3_profile.h"
#endif
#if WDX_ENABLE_D2R
#include "profiles/diablo2r/diablo2r_profile.h"
#endif

using namespace whiteout::flakes::renderer::core;
namespace gfx = whiteout::flakes::gfx;
namespace wfr = whiteout::flakes::renderer;
using whiteout::flakes::renderer::RenderSettings;
using whiteout::flakes::renderer::profiles::wc3::Wc3HdProfile;
using whiteout::flakes::renderer::profiles::wc3::Wc3SdProfile;

namespace {

// A profile assembled field by field, so a test can build an invalid chain
// without a real product having to contain one.
class FakeProfile final : public IRenderProfile {
public:
    std::vector<PassEntry> passes;
    std::vector<TargetDesc> targets;

    const char* Name() const override { return "Fake"; }
    std::span<const PassEntry> Passes() const override { return passes; }
    std::span<const TargetDesc> TargetSet() const override { return targets; }
    gfx::Format SceneColorFormat() const override { return gfx::Format::R8G8B8A8_UNORM; }
    bool LinearShading() const override { return false; }
    float WorldScale() const override { return 1.0f; }
    wfr::CoordSpace SourceSpace() const override {
        return wfr::kDefaultCoordSpace;
    }
    std::span<wfr::shading::IShadingModel* const> ShadingModels()
        const override {
        return {};
    }
};

TargetDesc Target(TargetSlot s) {
    return TargetDesc{s, gfx::Format::R8G8B8A8_UNORM, 1.0f};
}

} // namespace

TEST_CASE("Both WC3 profiles declare a coherent chain") {
    RenderSettings settings;
    Wc3SdProfile sd(settings);
    Wc3HdProfile hd(settings);

    auto sdResult = ValidateProfile(sd);
    INFO(sdResult.error);
    REQUIRE(sdResult.ok);

    auto hdResult = ValidateProfile(hd);
    INFO(hdResult.error);
    REQUIRE(hdResult.ok);
}

TEST_CASE("WC3 HD runs bloom before depth of field, as 3.0.0 does") {
    // 3.0.0's post order is Bloom -> Distortion -> DoF: the bloom composite
    // lands in the scene colour and depth of field blurs the result. The 2.0.0
    // order ran DoF first and left bloom crisp over a blurred scene.
    RenderSettings settings;
    Wc3HdProfile hd(settings);
    int bloom = -1, dof = -1, i = 0;
    for (const auto& p : hd.Passes()) {
        if (p.slot == PassSlot::Bloom)
            bloom = i;
        if (p.slot == PassSlot::Dof)
            dof = i;
        ++i;
    }
    REQUIRE(bloom >= 0);
    REQUIRE(dof >= 0);
    REQUIRE(bloom < dof);
}

TEST_CASE("A pass reading a target nothing has written is rejected") {
    FakeProfile p;
    p.targets = {Target(TargetSlot::SceneColor), Target(TargetSlot::AmbientOcclusion)};
    p.passes.push_back({PassSlot::OpaqueColor, nullptr, TargetBit(TargetSlot::AmbientOcclusion), 0,
                        TargetBit(TargetSlot::SceneColor)});

    const auto r = ValidateProfile(p);
    REQUIRE_FALSE(r.ok);
    REQUIRE(r.error.find("AmbientOcclusion") != std::string::npos);
}

TEST_CASE("A pass using a target outside the declared set is rejected") {
    FakeProfile p;
    p.targets = {Target(TargetSlot::SceneColor)};
    p.passes.push_back({PassSlot::OpaqueColor, nullptr, 0, 0,
                        TargetBits({TargetSlot::SceneColor, TargetSlot::Normal})});

    const auto r = ValidateProfile(p);
    REQUIRE_FALSE(r.ok);
    REQUIRE(r.error.find("Normal") != std::string::npos);
}

TEST_CASE("An unconditional pass may not depend on a switchable producer") {
    // The rule that earns its keep: this chain works until someone turns the
    // conditional pass off, and then the consumer reads a target nobody wrote.
    FakeProfile p;
    p.targets = {Target(TargetSlot::SceneColor), Target(TargetSlot::AmbientOcclusion),
                 Target(TargetSlot::Backbuffer)};
    p.passes.push_back({PassSlot::Gtao, [] { return false; }, 0, 0,
                        TargetBit(TargetSlot::AmbientOcclusion)});
    p.passes.push_back({PassSlot::Tonemap, nullptr, TargetBit(TargetSlot::AmbientOcclusion), 0,
                        TargetBit(TargetSlot::Backbuffer)});

    const auto r = ValidateProfile(p);
    REQUIRE_FALSE(r.ok);
    REQUIRE(r.error.find("conditional") != std::string::npos);
}

TEST_CASE("A conditional consumer of a conditional producer is fine") {
    FakeProfile p;
    p.targets = {Target(TargetSlot::SceneColor), Target(TargetSlot::AmbientOcclusion)};
    p.passes.push_back({PassSlot::Gtao, [] { return false; }, 0, 0,
                        TargetBit(TargetSlot::AmbientOcclusion)});
    p.passes.push_back({PassSlot::Dof, [] { return false; },
                        TargetBit(TargetSlot::AmbientOcclusion), 0,
                        TargetBit(TargetSlot::SceneColor)});

    REQUIRE(ValidateProfile(p).ok);
}

TEST_CASE("WorldScale and SourceSpace are exactly identity for WC3") {
    // Plumbed but inert. Pinning them here is what stops them drifting before
    // a format that needs them arrives — a WoW creature is 2-5 yards against
    // WC3 camera constants sized in the hundreds, so a WorldScale that silently
    // became non-identity would move every WC3 model.
    RenderSettings settings;
    Wc3SdProfile sd(settings);
    Wc3HdProfile hd(settings);

    REQUIRE(sd.WorldScale() == 1.0f);
    REQUIRE(hd.WorldScale() == 1.0f);
    REQUIRE(sd.SourceSpace() == wfr::kDefaultCoordSpace);
    REQUIRE(hd.SourceSpace() == wfr::kDefaultCoordSpace);
}

#if WDX_ENABLE_M2 || WDX_ENABLE_M3
TEST_CASE("The non-WC3 profiles agree on units and disagree on axes") {
    RenderSettings settings;
#if WDX_ENABLE_M2
    whiteout::flakes::renderer::profiles::wow::WowProfile wow(settings);
    // One game unit is 100 Warcraft III units. Both products, same ratio —
    // asserted rather than assumed, because these used to be two independently
    // fitted framing constants (20 and 30) and the equality is the claim.
    REQUIRE(wow.WorldScale() == 100.0f);
    // WoW shares WC3's axes; only SC2 diverges.
    REQUIRE(wow.SourceSpace() == wfr::CoordSpace::Blizzard);
    REQUIRE(wow.SourceSpace() == wfr::kDefaultCoordSpace);
#endif
#if WDX_ENABLE_M3
    whiteout::flakes::renderer::profiles::sc2_heroes::Sc2HeroesProfile sc2(settings);
    REQUIRE(sc2.WorldScale() == 100.0f);
    REQUIRE(sc2.SourceSpace() == wfr::CoordSpace::Sc2);
    // The whole point of the field: SC2 is the one profile that is not
    // renderer-native, so a change that quietly made it identity would put
    // every `.m3` back to facing 90° wrong with nothing to catch it.
    REQUIRE(sc2.SourceSpace() != wfr::kDefaultCoordSpace);
#endif
#if WDX_ENABLE_M2 && WDX_ENABLE_M3
    REQUIRE(wow.WorldScale() == sc2.WorldScale());
#endif
}
#endif

#if WDX_ENABLE_M2
TEST_CASE("WoW runs its prepass, copy and light buffer ahead of the opaque lists while asked to") {
    // 12.1's order: the prepass, its copy (while DepthBasedOpacity is on,
    // M2_FLAGS_RE.md §5.2) and the light buffer, then the opaque lists, the
    // decals and the transparent lists. Everything reading them only samples
    // them, so the chain is valid either way.
    RenderSettings settings;
    whiteout::flakes::renderer::profiles::wow::WowProfile wow(settings);
    int opaque = -1, copy = -1, normals = -1, lights = -1, decals = -1, transparent = -1, i = 0;
    const PassEntry* entry = nullptr;
    const PassEntry* normalsEntry = nullptr;
    const PassEntry* lightsEntry = nullptr;
    const PassEntry* decalEntry = nullptr;
    for (const auto& p : wow.Passes()) {
        if (p.slot == PassSlot::OpaqueColor)
            opaque = i;
        if (p.slot == PassSlot::DepthCopy) {
            copy = i;
            entry = &p;
        }
        // The prepass, which lays the depth and the normals first.
        if (p.slot == PassSlot::Normals) {
            normals = i;
            normalsEntry = &p;
        }
        // The light buffer from the copy and the normals, which the decals read.
        if (p.slot == PassSlot::LightBuffer) {
            lights = i;
            lightsEntry = &p;
        }
        // The M2 decals project through the copy, before the transparent lists.
        if (p.slot == PassSlot::Decals) {
            decals = i;
            decalEntry = &p;
        }
        if (p.slot == PassSlot::TransparentScene)
            transparent = i;
        ++i;
    }
    REQUIRE(entry != nullptr);
    REQUIRE(decalEntry != nullptr);
    REQUIRE(normalsEntry != nullptr);
    REQUIRE(lightsEntry != nullptr);
    CHECK(normals < copy);
    CHECK(copy < lights);
    CHECK(lights < opaque);
    CHECK(opaque < decals);
    CHECK(decals < transparent);

    CHECK(entry->Enabled());
    CHECK(normalsEntry->Enabled());
    CHECK(lightsEntry->Enabled());
    CHECK(decalEntry->Enabled());
    auto on = ValidateProfile(wow);
    INFO(on.error);
    CHECK(on.ok);

    settings.SetWowDepthEffects(false);
    CHECK_FALSE(entry->Enabled());
    CHECK_FALSE(normalsEntry->Enabled());
    CHECK_FALSE(lightsEntry->Enabled());
    CHECK_FALSE(decalEntry->Enabled());
    auto off = ValidateProfile(wow);
    INFO(off.error);
    CHECK(off.ok);
}

TEST_CASE("WoW draws 12.1's shadow map first, while its CVars and the prepass allow") {
    // CWorld_UpdateLighting: the prepass, shadowMode > 0 and useShadowMapping
    // (M2_FLAGS_RE.md §5.1h).
    RenderSettings settings;
    whiteout::flakes::renderer::profiles::wow::WowProfile wow(settings);
    CHECK(wow.Shadows() == whiteout::flakes::renderer::core::ShadowRule::Wow);
    REQUIRE_FALSE(wow.Passes().empty());
    const PassEntry& shadow = wow.Passes().front();
    CHECK(shadow.slot == PassSlot::ShadowMap);
    CHECK(shadow.Enabled());

    RenderSettings::WowShadows s = settings.GetWowShadows();
    s.mode = 0;
    settings.SetWowShadows(s);
    CHECK_FALSE(shadow.Enabled());
    s.mode = 1;
    s.useShadowMapping = false;
    settings.SetWowShadows(s);
    CHECK_FALSE(shadow.Enabled());
    s.useShadowMapping = true;
    settings.SetWowShadows(s);
    CHECK(shadow.Enabled());
    settings.SetWowDepthEffects(false);
    CHECK_FALSE(shadow.Enabled());
    auto v = ValidateProfile(wow);
    INFO(v.error);
    CHECK(v.ok);
}

TEST_CASE("WoW's shadow mask runs after the light buffer and before the opaque lists") {
    RenderSettings settings;
    whiteout::flakes::renderer::profiles::wow::WowProfile wow(settings);
    int lights = -1, mask = -1, opaque = -1, i = 0;
    const PassEntry* maskEntry = nullptr;
    for (const auto& p : wow.Passes()) {
        if (p.slot == PassSlot::LightBuffer)
            lights = i;
        if (p.slot == PassSlot::ShadowMask) {
            mask = i;
            maskEntry = &p;
        }
        if (p.slot == PassSlot::OpaqueColor)
            opaque = i;
        ++i;
    }
    REQUIRE(maskEntry != nullptr);
    CHECK(lights < mask);
    CHECK(mask < opaque);
    // It exists with the shadow map.
    CHECK(maskEntry->Enabled());
    RenderSettings::WowShadows s = settings.GetWowShadows();
    s.mode = 0;
    settings.SetWowShadows(s);
    CHECK_FALSE(maskEntry->Enabled());
    auto v = ValidateProfile(wow);
    INFO(v.error);
    CHECK(v.ok);
}

TEST_CASE("WoW runs 12.1's ASSAO after the depth copy, only with its shadows and SSAO") {
    // `WorldRender_Setup`: the prepass, then SSAO_Render, the light buffer and
    // the mask that carries the AO.
    RenderSettings settings;
    whiteout::flakes::renderer::profiles::wow::WowProfile wow(settings);
    int copy = -1, ssao = -1, lights = -1, mask = -1, i = 0;
    const PassEntry* ssaoEntry = nullptr;
    const PassEntry* maskEntry = nullptr;
    for (const auto& p : wow.Passes()) {
        if (p.slot == PassSlot::DepthCopy)
            copy = i;
        if (p.slot == PassSlot::Ssao) {
            ssao = i;
            ssaoEntry = &p;
        }
        if (p.slot == PassSlot::LightBuffer)
            lights = i;
        if (p.slot == PassSlot::ShadowMask) {
            mask = i;
            maskEntry = &p;
        }
        ++i;
    }
    REQUIRE(ssaoEntry != nullptr);
    REQUIRE(maskEntry != nullptr);
    CHECK(copy < ssao);
    CHECK(ssao < lights);
    CHECK(lights < mask);
    CHECK((maskEntry->optionalReads & TargetBit(TargetSlot::AmbientOcclusion)) != 0);

    CHECK(ssaoEntry->Enabled());
    settings.SetWowSsao(0);
    CHECK_FALSE(ssaoEntry->Enabled());
    settings.SetWowSsao(1);
    CHECK(ssaoEntry->Enabled());
    RenderSettings::WowShadows s = settings.GetWowShadows();
    s.mode = 0;
    settings.SetWowShadows(s);
    CHECK_FALSE(ssaoEntry->Enabled());
    s.mode = 3;
    settings.SetWowShadows(s);
    CHECK(ssaoEntry->Enabled());
    settings.SetWowDepthEffects(false);
    CHECK_FALSE(ssaoEntry->Enabled());
    auto v = ValidateProfile(wow);
    INFO(v.error);
    CHECK(v.ok);
}
#endif

#if WDX_ENABLE_M3
TEST_CASE("SC2 lays its AO and key shadow into a mask ahead of the scene pass") {
    // SC2_RENDER_PLAN.md D7: the game computes both before its forward pass,
    // where they scale the ambient, fill and key light alone.
    RenderSettings settings;
    whiteout::flakes::renderer::profiles::sc2_heroes::Sc2HeroesProfile sc2(settings);
    int prepass = -1, gtao = -1, shadow = -1, mask = -1, gbuffer = -1, i = 0;
    for (const auto& p : sc2.Passes()) {
        if (p.slot == PassSlot::Normals)
            prepass = i;
        if (p.slot == PassSlot::Gtao)
            gtao = i;
        if (p.slot == PassSlot::ShadowMap)
            shadow = i;
        if (p.slot == PassSlot::ShadowMask)
            mask = i;
        if (p.slot == PassSlot::GBuffer)
            gbuffer = i;
        ++i;
    }
    CHECK(prepass >= 0);
    CHECK(prepass < gtao);
    CHECK(gtao < mask);
    CHECK(shadow < mask);
    CHECK(mask < gbuffer);
    CHECK(sc2.Shadows() == ShadowRule::Sc2);
    // Every predicate on: the chain is still coherent.
    for (const PassSlot s : {PassSlot::Normals, PassSlot::Gtao, PassSlot::ShadowMap, PassSlot::ShadowMask})
        sc2.SetPassPredicate(s, [] { return true; });
    auto v = ValidateProfile(sc2);
    INFO(v.error);
    CHECK(v.ok);
}
#endif

#if WDX_ENABLE_D3
TEST_CASE("Diablo III keeps WC3's on-screen scale, not the other profiles' 100") {
    // D3 shares WC3's and WoW's axes but NOT the 100 unit scale the other
    // non-WC3 profiles use. A D3 character is ~6.4 raw units, so 100 would put
    // it at ~640 (in line with WoW ~960 / SC2 ~400) but ~6x a WC3 hero; 17
    // lands it at ~110, inside the 90-120 band the shared camera is fitted to.
    // Pinned because "match the other profiles -> 100" is the plausible wrong
    // change, and the on-screen size is what disproves it.
    RenderSettings settings;
    whiteout::flakes::renderer::profiles::diablo3::Diablo3Profile d3(settings);
    REQUIRE(d3.WorldScale() == 17.0f);
    REQUIRE(d3.SourceSpace() == wfr::CoordSpace::Blizzard);
}
#endif

#if WDX_ENABLE_D2R
TEST_CASE("Diablo II Resurrected frames its Barbarian as Diablo III frames its own") {
    // The 7.57 ft Barbarian at 14.4 lands at 109, where Diablo III's 6.4-unit
    // one does at 17; the adapter's basis is what makes the space Blizzard's.
    // HD's shape: linear, a float scene and a G-buffer, no shadow map.
    RenderSettings settings;
    whiteout::flakes::renderer::profiles::diablo2r::Diablo2rProfile d2r(settings);
    REQUIRE(d2r.WorldScale() == 14.4f);
    REQUIRE(d2r.SourceSpace() == wfr::CoordSpace::Blizzard);
    REQUIRE(d2r.LinearShading());
    REQUIRE(d2r.SceneColorFormat() == gfx::Format::R11G11B10_FLOAT);
    auto v = ValidateProfile(d2r);
    INFO(v.error);
    CHECK(v.ok);
}
#endif

TEST_CASE("The two WC3 profiles disagree on format and linearity, as they must") {
    // SD and HD are not interchangeable: mixing them in one scene needs
    // SceneHdrInSd, which is a fidelity change rather than a free win.
    RenderSettings settings;
    Wc3SdProfile sd(settings);
    Wc3HdProfile hd(settings);

    REQUIRE(sd.SceneColorFormat() == gfx::Format::R8G8B8A8_UNORM);
    REQUIRE(hd.SceneColorFormat() == gfx::Format::R11G11B10_FLOAT);
    REQUIRE_FALSE(sd.LinearShading());
    REQUIRE(hd.LinearShading());

    settings.SetSceneHdrInSd(true);
    REQUIRE(sd.SceneColorFormat() == gfx::Format::R11G11B10_FLOAT);
}

#if WDX_ENABLE_M3
TEST_CASE("SC2 keeps its float chain and G-buffer but shades in gamma space") {
    // SC2_RENDER_PLAN.md U1: the game never decodes a colour, yet its frame
    // still ends in its own tonemap over a float target.
    RenderSettings settings;
    whiteout::flakes::renderer::profiles::sc2_heroes::Sc2HeroesProfile sc2(settings);
    Wc3HdProfile hd(settings);
    REQUIRE(sc2.LinearShading());
    REQUIRE(sc2.SceneColorFormat() == gfx::Format::R11G11B10_FLOAT);
    REQUIRE_FALSE(sc2.DecodesSrgbColors());
    REQUIRE_FALSE(ShadesLinearLight(sc2));
    REQUIRE(ShadesLinearLight(hd));
}
#endif

TEST_CASE("An optional read of a switchable producer is allowed") {
    // The distinction optionalReads exists for, and the reason WC3's real
    // chain validates: the scene pass samples the shadow map when shadows are
    // on and compiles a permutation without it when they are off.
    FakeProfile p;
    p.targets = {Target(TargetSlot::SceneColor), Target(TargetSlot::ShadowMap)};
    p.passes.push_back({PassSlot::ShadowMap, [] { return false; }, 0, 0,
                        TargetBit(TargetSlot::ShadowMap)});
    p.passes.push_back({PassSlot::OpaqueColor, nullptr, 0, TargetBit(TargetSlot::ShadowMap),
                        TargetBit(TargetSlot::SceneColor)});

    REQUIRE(ValidateProfile(p).ok);
}
