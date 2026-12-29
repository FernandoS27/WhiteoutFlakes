// ============================================================================
// The display half of WhiteoutFlakes.ini — everything that lives on
// RenderService. The content-provider half is in settings_io.cpp, kept apart
// so that reading it does not link the renderer.
// ============================================================================

#include "settings_ini.h"

#include "backend_names.h"
#include "color_pack.h"
#include "ini_file.h"
#include "renderer/assets/replaceable_texture_manager.h"
#include "renderer/render_service.h"
#include "settings/setting_descriptors.h"
#include "whiteout/flakes/types.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace whiteout::flakes {

using namespace whiteout::flakes::renderer;
using namespace whiteout::flakes::renderer::assets;

using ini::FloatToString;
using ini::IniMap;
using ini::ParseBool;
using ini::ParseFloat;
using ini::ParseInt;
using ini::ToString;

namespace {

namespace fs = std::filesystem;

constexpr const char* kSection = "Display";

std::string KeyOf(const char* k) {
    return std::string(kSection) + "." + k;
}

} // namespace

void LoadStartupSettingsFromIni(RenderService& service) {
    IniMap ini;
    ini.Load(SettingsIniPath());

    settings::Load(service.Settings(), ini, settings::kGraphicsDebug);
    // A name this platform does not build (Metal off Apple) is ignored rather
    // than selecting a backend that cannot start.
    if (auto* s = ini.Get(KeyOf("DefaultBackend"))) {
        if (const auto api = tools::BackendFromIniName(*s))
            service.Settings().SetDefaultBackend(*api);
    }
    if (auto* s = ini.Get(KeyOf("PreferredDevice")); s && !s->empty()) {
        service.Settings().SetPreferredDevice(*s);
    }
}

void SetViewerDefaults(RenderService& service) {
    RenderSettings& render = service.Settings();
    render.SetAoEnabled(true);
    render.SetWc3BloomEnabled(true);
    render.SetWc3ToneCurve(true);
    render.SetWc3Antialiasing(true);
    if (auto* shadow = service.GetShadowService()) {
        shadow::ShadowParams p = shadow->Params();
        p.enabled = true;
        p.cascadeCount = shadow::kMaxCascades;
        shadow->SetParams(p);
    }
}

void LoadSettingsIni(RenderService& service, bool& loopNonLoopingPolicy, bool& forceHd,
                     std::string& languageCode, ViewKeys view) {
    IniMap ini;
    ini.Load(SettingsIniPath());

    if (auto* s = ini.Get(KeyOf("BackgroundColor"))) {
        i32 v = 0;
        if (ParseInt(*s, v)) {
            const tools::Rgb8 c = tools::UnpackBgr(static_cast<u32>(v));
            service.Settings().SetBackgroundColor(c.r, c.g, c.b);
        }
    }
    settings::Load(service.Settings(), ini, settings::kExposure);
    if (auto* s = ini.Get(KeyOf("SoundVolume"))) {
        f32 v = 0;
        if (ParseFloat(*s, v))
            service.Sound().SetVolume(std::clamp(v, 0.0f, 1.0f));
    }
    if (auto* s = ini.Get(KeyOf("LoopNonLooping"))) {
        bool v = false;
        if (ParseBool(*s, v))
            loopNonLoopingPolicy = v;
    }
    if (auto* s = ini.Get(KeyOf("Language")); s && !s->empty())
        languageCode = *s;
    if (auto* s = ini.Get(KeyOf("ReforgedGraphics"))) {
        bool v = false;
        if (ParseBool(*s, v))
            forceHd = v;
    }
    // Warcraft III's art tier, spelled the way the game's own launch flag
    // does: 0 Classic, 1 Reforged, 2 Definitive. Absent or out of range means
    // "follow the render mode", which is both the default and what every
    // settings file written before 3.0.0 says by omission.
    if (auto* s = ini.Get(KeyOf("Wc3ArtTier")); s && !s->empty()) {
        const int v = std::atoi(s->c_str());
        if (v >= 0 && v <= static_cast<int>(Wc3ArtTier::Definitive))
            service.Settings().SetArtTier(static_cast<Wc3ArtTier>(v));
    }

    if (view == ViewKeys::Renderer) {
        DisplayFlags df = service.Settings().GetDisplayFlags();
        bool dirty = false;
        auto loadFlag = [&](const char* key, bool& field) {
            if (auto* s = ini.Get(KeyOf(key))) {
                bool v = false;
                if (ParseBool(*s, v)) {
                    field = v;
                    dirty = true;
                }
            }
        };
        loadFlag("ShowGrid", df.showGrid);
        loadFlag("ShowParticles", df.showParticles);
        loadFlag("ShowRibbons", df.showRibbons);
        loadFlag("ShowEvents", df.showEvents);
        loadFlag("ShowCollisions", df.showCollisions);
        loadFlag("ShowLights", df.showLights);
        if (dirty)
            service.Settings().SetDisplayFlags(df);
    }

    if (view == ViewKeys::Renderer)
        settings::Load(service.Settings(), ini, settings::kPhysicsOverlays);
    settings::Load(service.Settings(), ini, settings::kClothDeform);
    settings::Load(service.Settings(), ini, settings::kPhysicsSubstepping);

    if (auto* s = ini.Get(KeyOf("LightingMode"))) {
        i32 v = 0;
        if (ParseInt(*s, v) && v >= 0 && v <= 2)
            service.Settings().SetLightingMode(static_cast<LightingMode>(v));
    }
    if (auto* s = ini.Get(KeyOf("Sc2TilesetLight")))
        service.Settings().SetSc2TilesetLight(false, *s);
    if (auto* s = ini.Get(KeyOf("HeroesTilesetLight")))
        service.Settings().SetSc2TilesetLight(true, *s);
    if (auto* s = ini.Get(KeyOf("Sc2TimeOfDay"))) {
        i32 v = 0;
        if (ParseInt(*s, v) && v >= 0)
            service.Settings().SetSc2TimeOfDayMinutes(static_cast<u32>(v));
    }
    if (auto* s = ini.Get(KeyOf("D3Weather")))
        service.Settings().SetD3Weather(*s);
    if (auto* s = ini.Get(KeyOf("D4Weather")))
        service.Settings().SetD4Weather(*s);
    if (auto* s = ini.Get(KeyOf("D4TimeOfDay"))) {
        i32 v = 0;
        if (ParseInt(*s, v) && v >= 0)
            service.Settings().SetD4TimeOfDayMinutes(static_cast<u32>(v));
    }
    // The key predates DebugView and keeps its name: the values are the same
    // integers, and one that is not a view turns the debug view off.
    if (auto* s = ini.Get(KeyOf("HdDebugMode")); s && view == ViewKeys::Renderer) {
        i32 v = 0;
        if (ParseInt(*s, v))
            service.Settings().SetHdDebugMode(v);
        // A file the viewer saved while its UV workspace was up may hold a
        // checker, which nobody picked.
        const DebugView debugView = service.Settings().GetDebugView();
        if (debugView == DebugView::UvChecker || debugView == DebugView::UvChecker2)
            service.Settings().SetDebugView(DebugView::Off);
    }
    if (auto* s = ini.Get(KeyOf("LodOverride")); s && view == ViewKeys::Renderer) {
        i32 v = 0;
        if (ParseInt(*s, v) && v >= -1 && v <= 3)
            service.Settings().SetLodOverride(v);
    }
    if (auto* s = ini.Get(KeyOf("Tileset"))) {
        i32 v = 0;
        const i32 n = static_cast<i32>(io::Tileset::Count);
        if (ParseInt(*s, v) && v >= 0 && v < n)
            service.SetTileset(static_cast<io::Tileset>(v));
    }
    if (auto* s = ini.Get(KeyOf("IblMode"))) {
        i32 v = 0;
        if (ParseInt(*s, v) && v >= 0 && v <= static_cast<i32>(IblMode::Sunset) &&
            static_cast<IblMode>(v) != service.Settings().GetIblMode()) {
            service.Settings().SetIblMode(static_cast<IblMode>(v));
        }
    }
    if (auto* s = ini.Get(KeyOf("ShadowCascades"))) {
        i32 v = 0;
        if (ParseInt(*s, v) && v >= 0 && v <= 3) {
            if (auto* shadow = service.GetShadowService()) {
                shadow::ShadowParams p = shadow->Params();
                p.enabled = (v > 0);
                p.cascadeCount = (v > 0) ? v : 1;
                shadow->SetParams(p);
            }
        }
    }
    {
        RenderSettings::WorldFog fog = service.Settings().GetWorldFog();
        if (auto* s = ini.Get(KeyOf("FogMode"))) {
            i32 v = 0;
            if (ParseInt(*s, v) && v >= 0 && v <= 6)
                fog.mode = v;
        }
        if (auto* s = ini.Get(KeyOf("FogColor"))) {
            i32 v = 0;
            if (ParseInt(*s, v) && v >= 0 && v <= 0xFFFFFF) {
                const tools::Rgb8 c = tools::UnpackRgb(static_cast<u32>(v));
                fog.color[0] = c.r;
                fog.color[1] = c.g;
                fog.color[2] = c.b;
            }
        }
        auto loadFogFloat = [&](const char* key, f32& out) {
            if (auto* s = ini.Get(KeyOf(key))) {
                f32 v = 0.0f;
                if (ParseFloat(*s, v))
                    out = v;
            }
        };
        loadFogFloat("FogStart", fog.start);
        loadFogFloat("FogEnd", fog.end);
        loadFogFloat("FogDensity", fog.density);
        loadFogFloat("FogHeightTop", fog.heightTop);
        loadFogFloat("FogHeightBottom", fog.heightBottom);
        loadFogFloat("FogRadialInner", fog.radialInner);
        loadFogFloat("FogRadialOuter", fog.radialOuter);
        loadFogFloat("FogRadialStrength", fog.radialStrength);
        if (auto* s = ini.Get(KeyOf("FogEverywhere"))) {
            bool v = false;
            if (ParseBool(*s, v))
                fog.everywhere = v;
        }
        service.Settings().SetWorldFog(fog);
    }
    settings::Load(service.Settings(), ini, settings::kWowPage);
    if (auto* s = ini.Get(KeyOf("WowWindSettingsId"))) {
        const i32 v = std::atoi(s->c_str());
        if (v >= 0)
            service.Settings().SetWowWindSettingsId(static_cast<u32>(v));
    }
    if (auto* s = ini.Get(KeyOf("WowPhysicsLevel"))) {
        const i32 v = std::atoi(s->c_str());
        if (v >= 0)
            service.Settings().SetWowPhysicsLevel(static_cast<u32>(v));
    }
    if (auto* s = ini.Get(KeyOf("WowLightId"))) {
        const i32 v = std::atoi(s->c_str());
        if (v >= 0)
            service.Settings().SetWowLightId(static_cast<u32>(v));
    }
    if (auto* s = ini.Get(KeyOf("WowTimeOfDay"))) {
        const i32 v = std::atoi(s->c_str());
        if (v >= 0)
            service.Settings().SetWowTimeOfDayMinutes(static_cast<u32>(v));
    }
    settings::LoadWowShadows(service.Settings(), ini);
    settings::LoadWowZonePlace(service.Settings(), ini);
    settings::LoadWowPlayerState(service.Settings(), ini);
    settings::Load(service.Settings(), ini, settings::kAoEnabled);
    if (auto* s = ini.Get(KeyOf("AoQuality"))) {
        const i32 v = std::atoi(s->c_str());
        if (v >= 0 && v <= 2)
            service.Settings().SetAoQuality(static_cast<u32>(v));
    }
    if (auto* s = ini.Get(KeyOf("AoMethod"))) {
        const i32 v = std::atoi(s->c_str());
        if (v >= 0 && v <= static_cast<i32>(AoMethod::Assao))
            service.Settings().SetAoMethod(static_cast<AoMethod>(v));
    }
    settings::Load(service.Settings(), ini, settings::kAoFullUpClose);
    settings::Load(service.Settings(), ini, settings::kAoBentBoost);
    settings::Load(service.Settings(), ini, settings::kBloomEnabled);
    settings::Load(service.Settings(), ini, settings::kBloomLevels);
    settings::Load(service.Settings(), ini, settings::kWc3BloomEnabled);
    settings::LoadWc3Bloom(service.Settings(), ini);
    settings::Load(service.Settings(), ini, settings::kWc3ToneMapping);
    settings::Load(service.Settings(), ini, settings::kWc3Antialiasing);
    if (auto* s = ini.Get(KeyOf("Wc3Supersampling")))
        service.Settings().SetWc3Supersampling(std::atoi(s->c_str()));
    settings::Load(service.Settings(), ini, settings::kD3Bloom);
    settings::Load(service.Settings(), ini, settings::kSc2Shadows);
    settings::Load(service.Settings(), ini, settings::kSc2Ground);
    settings::Load(service.Settings(), ini, settings::kSc2Creep);
    settings::Load(service.Settings(), ini, settings::kSc2Fog);
    settings::Load(service.Settings(), ini, settings::kSc2Antialiasing);
    settings::Load(service.Settings(), ini, settings::kSc2Bloom);
    settings::Load(service.Settings(), ini, settings::kD4RouteB);
    settings::Load(service.Settings(), ini, settings::kOwRouteB);
    if (auto* s = ini.Get(KeyOf("D2rAntialiasing"))) {
        using Mode = RenderSettings::D2rAntialiasing;
        i32 v = 0;
        if (ParseInt(*s, v) && (v == static_cast<i32>(Mode::Off) || v == static_cast<i32>(Mode::Smaa) ||
                                v == static_cast<i32>(Mode::SmaaT2x)))
            service.Settings().SetD2rAntialiasing(static_cast<Mode>(v));
    }
    if (auto* s = ini.Get(KeyOf("D4Antialiasing"))) {
        using Mode = RenderSettings::D4Antialiasing;
        i32 v = 0;
        if (ParseInt(*s, v) && v >= static_cast<i32>(Mode::Off) && v <= static_cast<i32>(Mode::High))
            service.Settings().SetD4Antialiasing(static_cast<Mode>(v));
    }
    settings::Load(service.Settings(), ini, settings::kDofEnabled);
    settings::Load(service.Settings(), ini, settings::kDofLevels);
    settings::Load(service.Settings(), ini, settings::kDofFarFieldOnly);
    settings::Load(service.Settings(), ini, settings::kDofFromCamera);
    if (auto* dnc = service.GetDncService()) {
        if (auto* s = ini.Get(KeyOf("TimeOfDay"))) {
            f32 v = 0;
            if (ParseFloat(*s, v))
                dnc->SetTimeOfDay(v);
        }
        if (auto* s = ini.Get(KeyOf("AnimateTod"))) {
            bool v = false;
            if (ParseBool(*s, v))
                dnc->SetTodScale(v ? 1.0f : 0.0f);
        }
        // `DncModel` is the key's old name, from when there always was a rig by
        // name: the one it was saved with untouched means none was picked.
        constexpr std::string_view kOldDefault = "Environment/DNC/DNCLordaeron/DNCLordaeronUnit/DNCLordaeronUnit.mdl";
        if (const auto* s = ini.Get(KeyOf("DncRig")))
            dnc->SetUnitMdl(*s);
        else if (const auto* old = ini.Get(KeyOf("DncModel")); old && *old != kOldDefault)
            dnc->SetUnitMdl(*old);
    }
}

void SaveSettingsIni(const RenderService& service, bool loopNonLoopingPolicy, bool forceHd,
                     const std::string& languageCode, const HeldSettings& held, ViewKeys view) {
    const fs::path path = SettingsIniPath();
    // Round-trip: load existing values first so unrelated keys (older
    // settings, future additions) don't get nuked when a single setting
    // changes.
    IniMap ini;
    ini.Load(path);

    {
        // BackgroundColor stays in `0xRRGGBB` hex via snprintf — printf's
        // %x is locale-neutral (no decimals involved).
        char buf[16];
        std::snprintf(buf, sizeof(buf), "0x%08X",
                      static_cast<u32>(service.Settings().BackgroundColorRaw()));
        ini.Set(KeyOf("BackgroundColor"), buf);
    }
    settings::Save(service.Settings(), ini, settings::kExposure);
    ini.Set(KeyOf("SoundVolume"), FloatToString(service.Sound().GetVolume()));
    ini.Set(KeyOf("LoopNonLooping"), loopNonLoopingPolicy ? "1" : "0");
    ini.Set(KeyOf("ReforgedGraphics"), forceHd ? "1" : "0");
    // Written only when pinned: an absent key is the honest spelling of
    // "follow the render mode", and writing a number for it would turn the
    // default into a choice nobody made.
    if (const auto tier = service.Settings().GetArtTier())
        ini.Set(KeyOf("Wc3ArtTier"), std::to_string(static_cast<int>(*tier)));
    else
        ini.Remove(KeyOf("Wc3ArtTier"));
    ini.Set(KeyOf("Language"), languageCode);
    settings::Save(service.Settings(), ini, settings::kGraphicsDebug);

    ini.Set(KeyOf("DefaultBackend"),
            std::string(tools::BackendNameOf(service.Settings().DefaultBackend()).iniName));
    ini.Set(KeyOf("PreferredDevice"), service.Settings().PreferredDevice());

    // What a file already holds of these stays in it, for a build from
    // before the view was the caller's.
    if (view == ViewKeys::Renderer) {
        const DisplayFlags df = service.Settings().GetDisplayFlags();
        auto saveFlag = [&](const char* key, bool v) { ini.Set(KeyOf(key), v ? "1" : "0"); };
        saveFlag("ShowGrid", df.showGrid);
        saveFlag("ShowParticles", df.showParticles);
        saveFlag("ShowRibbons", df.showRibbons);
        saveFlag("ShowEvents", df.showEvents);
        saveFlag("ShowCollisions", df.showCollisions);
        saveFlag("ShowLights", df.showLights);
        settings::Save(service.Settings(), ini, settings::kPhysicsOverlays);
        ini.Set(KeyOf("HdDebugMode"), ToString(service.Settings().HdDebugMode()));
        ini.Set(KeyOf("LodOverride"), ToString(service.Settings().LodOverride()));
    }
    settings::Save(service.Settings(), ini, settings::kClothDeform);
    settings::Save(service.Settings(), ini, settings::kPhysicsSubstepping);
    ini.Set(KeyOf("LightingMode"),
            ToString(static_cast<u32>(held.lighting.value_or(service.Settings().GetLightingMode()))));
    ini.Set(KeyOf("Sc2TilesetLight"), service.Settings().Sc2TilesetLight(false));
    ini.Set(KeyOf("HeroesTilesetLight"), service.Settings().Sc2TilesetLight(true));
    ini.Set(KeyOf("Sc2TimeOfDay"), ToString(static_cast<i32>(service.Settings().Sc2TimeOfDayMinutes())));
    ini.Set(KeyOf("D3Weather"), service.Settings().D3Weather());
    ini.Set(KeyOf("D4Weather"), service.Settings().D4Weather());
    ini.Set(KeyOf("D4TimeOfDay"), ToString(static_cast<i32>(service.Settings().D4TimeOfDayMinutes())));
    ini.Set(KeyOf("Tileset"), ToString(static_cast<u32>(io::GetCurrentTileset())));
    ini.Set(KeyOf("IblMode"), ToString(static_cast<u32>(held.ibl.value_or(service.Settings().GetIblMode()))));
    if (const auto* shadow = service.GetShadowService()) {
        const i32 cascades =
            shadow->IsEnabled() ? std::clamp(shadow->Params().cascadeCount, 1, 3) : 0;
        ini.Set(KeyOf("ShadowCascades"), ToString(cascades));
    }
    {
        const RenderSettings::WorldFog& fog = service.Settings().GetWorldFog();
        ini.Set(KeyOf("FogMode"), ToString(fog.mode));
        ini.Set(KeyOf("FogColor"), ToString(static_cast<i32>(tools::PackRgb(
                                       {fog.color[0], fog.color[1], fog.color[2]}))));
        ini.Set(KeyOf("FogStart"), FloatToString(fog.start));
        ini.Set(KeyOf("FogEnd"), FloatToString(fog.end));
        ini.Set(KeyOf("FogDensity"), FloatToString(fog.density));
        ini.Set(KeyOf("FogHeightTop"), FloatToString(fog.heightTop));
        ini.Set(KeyOf("FogHeightBottom"), FloatToString(fog.heightBottom));
        ini.Set(KeyOf("FogRadialInner"), FloatToString(fog.radialInner));
        ini.Set(KeyOf("FogRadialOuter"), FloatToString(fog.radialOuter));
        ini.Set(KeyOf("FogRadialStrength"), FloatToString(fog.radialStrength));
        ini.Set(KeyOf("FogEverywhere"), fog.everywhere ? "1" : "0");
    }
    settings::Save(service.Settings(), ini, settings::kWowPage);
    ini.Set(KeyOf("WowWindSettingsId"),
            ToString(static_cast<i32>(service.Settings().WowWindSettingsId())));
    ini.Set(KeyOf("WowPhysicsLevel"),
            ToString(static_cast<i32>(service.Settings().WowPhysicsLevel())));
    ini.Set(KeyOf("WowLightId"), ToString(static_cast<i32>(service.Settings().WowLightId())));
    ini.Set(KeyOf("WowTimeOfDay"),
            ToString(static_cast<i32>(service.Settings().WowTimeOfDayMinutes())));
    settings::SaveWowShadows(service.Settings(), ini);
    settings::SaveWowZonePlace(service.Settings(), ini);
    settings::SaveWowPlayerState(service.Settings(), ini);
    settings::Save(service.Settings(), ini, settings::kAoEnabled);
    ini.Set(KeyOf("AoQuality"), ToString(static_cast<i32>(service.Settings().AoQuality())));
    ini.Set(KeyOf("AoMethod"), ToString(static_cast<i32>(service.Settings().GetAoMethod())));
    settings::Save(service.Settings(), ini, settings::kAoFullUpClose);
    settings::Save(service.Settings(), ini, settings::kAoBentBoost);
    settings::Save(service.Settings(), ini, settings::kBloomEnabled);
    settings::Save(service.Settings(), ini, settings::kBloomLevels);
    settings::Save(service.Settings(), ini, settings::kWc3BloomEnabled);
    settings::Save(service.Settings(), ini, settings::kWc3BloomLevels);
    settings::Save(service.Settings(), ini, settings::kWc3ToneMapping);
    settings::Save(service.Settings(), ini, settings::kWc3Antialiasing);
    ini.Set(KeyOf("Wc3Supersampling"), ToString(service.Settings().Wc3Supersampling()));
    settings::Save(service.Settings(), ini, settings::kD3Bloom);
    settings::Save(service.Settings(), ini, settings::kSc2Shadows);
    settings::Save(service.Settings(), ini, settings::kSc2Ground);
    settings::Save(service.Settings(), ini, settings::kSc2Creep);
    settings::Save(service.Settings(), ini, settings::kSc2Fog);
    settings::Save(service.Settings(), ini, settings::kSc2Antialiasing);
    settings::Save(service.Settings(), ini, settings::kSc2Bloom);
    settings::Save(service.Settings(), ini, settings::kD4RouteB);
    settings::Save(service.Settings(), ini, settings::kOwRouteB);
    ini.Set(KeyOf("D2rAntialiasing"), ToString(static_cast<i32>(service.Settings().GetD2rAntialiasing())));
    ini.Set(KeyOf("D4Antialiasing"), ToString(static_cast<i32>(service.Settings().GetD4Antialiasing())));
    settings::Save(service.Settings(), ini, settings::kDofEnabled);
    settings::Save(service.Settings(), ini, settings::kDofLevels);
    settings::Save(service.Settings(), ini, settings::kDofFarFieldOnly);
    settings::Save(service.Settings(), ini, settings::kDofFromCamera);
    if (const auto* dnc = service.GetDncService()) {
        ini.Set(KeyOf("TimeOfDay"), FloatToString(dnc->GetTimeOfDay()));
        ini.Set(KeyOf("AnimateTod"), dnc->GetTodScale() > 0.0f ? "1" : "0");
        ini.Set(KeyOf("DncRig"), held.dncModel.value_or(dnc->UnitMdlPath()));
    }

    ini.Save(path);
}

} // namespace whiteout::flakes
