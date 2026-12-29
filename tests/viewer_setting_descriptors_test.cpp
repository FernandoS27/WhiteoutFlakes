// ============================================================================
// The viewer's scalar setting descriptors
// (tools/editor/settings/setting_descriptors.h) against the `[Display]`
// keys and value spellings WhiteoutFlakes.ini has always used.
//
// tests/data/viewer_settings_display.ini holds every descriptor-driven key under
// the name and in the format the hand-written loader and saver used (floats at
// three decimals, bools as 1/0). Loading it must set each value; saving must
// write each key back byte for byte.
// ============================================================================

#include "settings/setting_descriptors.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <string>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::settings;
using Catch::Matchers::WithinAbs;

namespace {

ini::IniMap LoadFixture() {
    ini::IniMap map;
    map.Load(WDX_VIEWER_SETTINGS_FIXTURE);
    REQUIRE(!map.values.empty());
    return map;
}

void LoadAll(RenderSettings& s, const ini::IniMap& map) {
    Load(s, map, kPhysicsOverlays);
    Load(s, map, kClothDeform);
    Load(s, map, kPhysicsSubstepping);
    Load(s, map, kExposure);
    Load(s, map, kGraphicsDebug);
    Load(s, map, kWowPage);
    Load(s, map, kAoEnabled);
    Load(s, map, kAoBentBoost);
    Load(s, map, kBloomEnabled);
    Load(s, map, kBloomLevels);
    Load(s, map, kDofEnabled);
    Load(s, map, kDofLevels);
    Load(s, map, kDofFarFieldOnly);
}

void SaveAll(const RenderSettings& s, ini::IniMap& map) {
    Save(s, map, kPhysicsOverlays);
    Save(s, map, kClothDeform);
    Save(s, map, kPhysicsSubstepping);
    Save(s, map, kExposure);
    Save(s, map, kGraphicsDebug);
    Save(s, map, kWowPage);
    Save(s, map, kAoEnabled);
    Save(s, map, kAoBentBoost);
    Save(s, map, kBloomEnabled);
    Save(s, map, kBloomLevels);
    Save(s, map, kDofEnabled);
    Save(s, map, kDofLevels);
    Save(s, map, kDofFarFieldOnly);
    // Not persisted, so never written.
    Save(s, map, kD3LazyAnimations);
}

} // namespace

TEST_CASE("Descriptor settings load the recorded [Display] values", "[viewer][settings]") {
    const ini::IniMap fixture = LoadFixture();
    RenderSettings s;
    LoadAll(s, fixture);

    CHECK(s.ShowPhysicsDynamic());
    CHECK_FALSE(s.ShowPhysicsKinematic());
    CHECK(s.ShowPhysicsStatic());
    CHECK(s.ShowPhysicsCloth());
    CHECK_FALSE(s.ClothDeform());
    CHECK_FALSE(s.PhysicsSubstepping());
    CHECK_THAT(s.GetTonemapExposure(), WithinAbs(1.75, 1e-6));
    CHECK(s.GraphicsDebug());
    CHECK(s.M2LazyAnimations());
    CHECK_FALSE(s.M2ModelLights());
    CHECK_FALSE(s.WowDepthEffects());
    CHECK_FALSE(s.WowZoneFog());
    CHECK_FALSE(s.AoEnabled());
    CHECK_THAT(s.AoBentBoost(), WithinAbs(0.125, 1e-6));
    CHECK(s.BloomEnabled());
    CHECK_THAT(s.BloomThreshold(), WithinAbs(1.5, 1e-6));
    CHECK_THAT(s.BloomIntensity(), WithinAbs(2.5, 1e-6));
    CHECK_THAT(s.BloomSaturation(), WithinAbs(0.75, 1e-6));
    CHECK(s.DofEnabled());
    CHECK_THAT(s.DofFocusDistance(), WithinAbs(812.0, 1e-4));
    CHECK_THAT(s.DofFocusScale(), WithinAbs(64.5, 1e-6));
    CHECK_THAT(s.DofMaxBlurSize(), WithinAbs(12.0, 1e-6));
    CHECK_THAT(s.DofRadiusScale(), WithinAbs(2.25, 1e-6));
    CHECK(s.DofFarFieldOnly());
}

TEST_CASE("Descriptor settings save every key back as recorded", "[viewer][settings]") {
    const ini::IniMap fixture = LoadFixture();
    RenderSettings s;
    LoadAll(s, fixture);

    ini::IniMap saved;
    SaveAll(s, saved);
    // Same keys, same spellings, and nothing else.
    CHECK(saved.values.size() == fixture.values.size());
    for (const auto& [key, value] : fixture.values) {
        INFO(key);
        const std::string* written = saved.Get(key);
        REQUIRE(written);
        CHECK(*written == value);
    }
}

TEST_CASE("Descriptor settings keep each key's own read rules", "[viewer][settings]") {
    RenderSettings s;
    ini::IniMap map;

    // The physics toggles only ever took "1"; the other flags take ParseBool's words.
    map.Set("Display.ShowPhysicsDynamic", "true");
    map.Set("Display.M2LazyAnimations", "true");
    Load(s, map, kPhysicsOverlays);
    Load(s, map, kWowPage);
    CHECK_FALSE(s.ShowPhysicsDynamic());
    CHECK(s.M2LazyAnimations());

    // A word ParseBool does not know leaves the setting where it was.
    s.SetAoEnabled(true);
    map.Set("Display.AoEnabled", "yes");
    Load(s, map, kAoEnabled);
    CHECK(s.AoEnabled());

    // Exposure clamps on load; the others store what they read.
    map.Set("Display.Exposure", "9.000");
    map.Set("Display.BloomIntensity", "9.000");
    Load(s, map, kExposure);
    Load(s, map, kBloomLevels);
    CHECK_THAT(s.GetTonemapExposure(), WithinAbs(3.0, 1e-6));
    CHECK_THAT(s.BloomIntensity(), WithinAbs(9.0, 1e-6));

    // Reset puts the page's value back.
    Reset(s, kBloomIntensity);
    CHECK_THAT(s.BloomIntensity(), WithinAbs(1.25, 1e-6));
}

TEST_CASE("Warcraft III's bloom keeps the game's values until it is moved", "[viewer][settings]") {
    constexpr f32 kUnset = RenderSettings::kWc3BloomFromGame;
    RenderSettings s;
    CHECK(s.Wc3BloomThreshold() == kUnset);

    // An ini from before: a level moved off the shared default is carried over.
    ini::IniMap old;
    old.Set("Display.BloomThreshold", "1.000");
    old.Set("Display.BloomIntensity", "2.500");
    LoadWc3Bloom(s, old);
    CHECK(s.Wc3BloomThreshold() == kUnset);
    CHECK_THAT(s.Wc3BloomIntensity(), WithinAbs(2.5, 1e-6));
    CHECK(s.Wc3BloomSaturation() == kUnset);

    // Its own key wins from then on, at the game's value too.
    ini::IniMap own;
    Save(s, own, kWc3BloomLevels);
    own.Set("Display.BloomThreshold", "3.000");
    RenderSettings back;
    LoadWc3Bloom(back, own);
    CHECK(back.Wc3BloomThreshold() == kUnset);
    CHECK_THAT(back.Wc3BloomIntensity(), WithinAbs(2.5, 1e-6));

    Reset(s, kWc3BloomIntensity);
    CHECK(s.Wc3BloomIntensity() == kUnset);
}

TEST_CASE("Warcraft III's bloom switch follows the shared one until it is set", "[viewer][settings]") {
    RenderSettings s;
    CHECK_FALSE(s.Wc3BloomEnabled());
    s.SetBloomEnabled(true);
    CHECK(s.Wc3BloomEnabled());
    s.SetBloomEnabled(false);
    s.SetWc3BloomEnabled(true);
    CHECK(s.Wc3BloomEnabled());
    CHECK_FALSE(s.BloomEnabled());

    ini::IniMap map;
    Save(s, map, kWc3BloomEnabled);
    CHECK(*map.Get("Display.Wc3BloomEnabled") == "1");
}

TEST_CASE("World of Warcraft's shadow CVars round-trip one key each", "[viewer][settings]") {
    RenderSettings s;
    const RenderSettings::WowShadows odd{1, 512, false, true, 2, false};
    s.SetWowShadows(odd);
    ini::IniMap map;
    SaveWowShadows(s, map);
    CHECK(*map.Get("Display.WowShadowMode") == "1");
    CHECK(*map.Get("Display.WowShadowTextureSize") == "512");
    CHECK(*map.Get("Display.WowShadowSoft") == "0");
    CHECK(*map.Get("Display.WowShadowBlendCascades") == "1");
    CHECK(*map.Get("Display.WowShadowNumCascades") == "2");
    CHECK(*map.Get("Display.WowUseShadowMapping") == "0");

    // SSAO rides with them.
    s.SetWowSsao(2);
    SaveWowShadows(s, map);
    CHECK(*map.Get("Display.WowSsao") == "2");

    RenderSettings back;
    LoadWowShadows(back, map);
    CHECK(back.GetWowShadows() == odd);
    CHECK(back.WowSsao() == 2);

    // An unreadable key keeps its value; one past the CVar's range takes its limit.
    ini::IniMap partial;
    partial.Set("Display.WowShadowMode", "x");
    partial.Set("Display.WowShadowNumCascades", "7");
    partial.Set("Display.WowSsao", "9");
    RenderSettings kept;
    kept.SetWowSsao(1);
    LoadWowShadows(kept, partial);
    CHECK(kept.GetWowShadows().mode == 3);
    CHECK(kept.GetWowShadows().numCascades == 4);
    CHECK(kept.WowSsao() == 4);
    ini::IniMap unreadable;
    unreadable.Set("Display.WowSsao", "x");
    RenderSettings low;
    low.SetWowSsao(1);
    LoadWowShadows(low, unreadable);
    CHECK(low.WowSsao() == 1);
}

TEST_CASE("where World of Warcraft models stand round-trips its map and position", "[viewer][settings]") {
    RenderSettings s;
    s.SetWowZonePlace({530, 1.5f, -2.25f, 100.125f, 104});
    ini::IniMap map;
    SaveWowZonePlace(s, map);
    CHECK(*map.Get("Display.WowZoneMap") == "530");
    RenderSettings back;
    LoadWowZonePlace(back, map);
    CHECK(back.GetWowZonePlace() == RenderSettings::WowZonePlace{530, 1.5f, -2.25f, 100.125f, 104});

    // An unreadable key keeps its value.
    ini::IniMap partial;
    partial.Set("Display.WowZoneMap", "x");
    partial.Set("Display.WowZoneZ", "7.5");
    RenderSettings kept;
    kept.SetWowZonePlace({1, 2.0f, 3.0f, 4.0f});
    LoadWowZonePlace(kept, partial);
    CHECK(kept.GetWowZonePlace() == RenderSettings::WowZonePlace{1, 2.0f, 3.0f, 7.5f});
}

TEST_CASE("the World of Warcraft player's state round-trips", "[viewer][settings]") {
    RenderSettings s;
    const RenderSettings::WowPlayerState state{true, 0, 0.375f, true, 2, 12.5f, 12};
    s.SetWowPlayerState(state);
    ini::IniMap map;
    SaveWowPlayerState(s, map);
    CHECK(*map.Get("Display.WowGhost") == "1");
    CHECK(*map.Get("Display.WowLiquidType") == "2");
    RenderSettings back;
    LoadWowPlayerState(back, map);
    CHECK(back.GetWowPlayerState() == state);

    // An unreadable or out-of-range key keeps its value.
    ini::IniMap partial;
    partial.Set("Display.WowWeather", "9");
    partial.Set("Display.WowUnderwater", "x");
    partial.Set("Display.WowLiquidDepth", "3.5");
    RenderSettings kept;
    kept.SetWowPlayerState(state);
    LoadWowPlayerState(kept, partial);
    RenderSettings::WowPlayerState expected = state;
    expected.liquidDepth = 3.5f;
    CHECK(kept.GetWowPlayerState() == expected);
}
