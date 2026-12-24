// The Settings window's General page and each game's own page.

#include "ui/settings_window.h"

#include "app/orbit_camera_input.h"
#include "app/platform_window.h"
#include "app/viewer_app.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/model_formats.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#if WDX_HAVE_MCP
#include "ui/mcp_approval.h"
#endif
#include "backend_names.h"
#include "color_pack.h"
#include "localization.h"
#include "number_fields.h"
#include "renderer/dnc/dnc_catalog.h"
#include "renderer/dnc/dnc_service.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/model/model_loader.h"
#include "renderer/scene_manager.h"
#include "renderer/shadow/shadow_service.h"
#if WDX_ENABLE_M2
#include "renderer/profiles/wow/wow_shadow.h"
#endif
#if WDX_ENABLE_M3
#include "renderer/profiles/sc2_heroes/sc2_light_rig.h"
#endif
#include "settings_ini.h"
#include "ui/setting_rows.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/update_window.h"
#include "ui/widgets.h"
#include "whiteout/flakes/sound_emitter.h"

#include "gfx/gfx.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <array>
#include <span>

namespace whiteout::flakes {

namespace dnc = renderer::dnc;
namespace shadow = renderer::shadow;

namespace {

using renderer::RenderSettings;

constexpr std::array<const char*, 4> kIblKeys = {"ibl.portrait", "ibl.daynight", "ibl.dungeon", "ibl.sunset"};
/// Off, then one to three cascades.
constexpr std::array<const char*, 4> kShadowKeys = {"shadow.off", "shadow.1", "shadow.2", "shadow.3"};
constexpr i32 kMaxShadowCascades = 3;
/// Indexed by the shader's fog mode (bls::FogParams::mode).
constexpr std::array<const char*, 7> kFogModeKeys = {"fog.off",      "fog.linear",     "fog.exp",
                                                     "fog.exp2",     "fog.volumetric", "fog.exp_banded",
                                                     "fog.exp2_banded"};
constexpr std::array<const char*, 3> kAoQualityKeys = {"aoquality.low", "aoquality.medium", "aoquality.high"};
constexpr i32 kDefaultAoQuality = 1;

} // namespace

void SettingsWindow::BuildProfilePage(ProductId game) {
    struct ProfilePage {
        ProductId product;
        void (SettingsWindow::*build)();
    };
    static constexpr ProfilePage kProfilePages[] = {
        {ProductId::Wc3, &SettingsWindow::BuildWc3Page},
        {ProductId::Wow, &SettingsWindow::BuildWowPage},
        {ProductId::Sc2, &SettingsWindow::BuildSc2Page},
        {ProductId::D3, &SettingsWindow::BuildD3Page},
        {ProductId::D2r, &SettingsWindow::BuildD2rPage},
        {ProductId::D4, &SettingsWindow::BuildD4Page},
    };
    for (const ProfilePage& page : kProfilePages) {
        if (page.product == game) {
            (this->*page.build)();
            return;
        }
    }
    // This page is only what one game's data means, and the settings that hold
    // for all of them are the General row's.
    ImGui::TextDisabled("%s", i18n::tr("settings.general.none_for_profile"));
}

void SettingsWindow::BuildWowPage() {
    RenderSettings& render = ctx_.app.Service().Settings();
    // Lazy `.anim` loading applies to the next model loaded, not to the ones in
    // the scene: the choice is made while parsing.
    for (const settings::BoolSetting* row : settings::kWowPage) {
        if (ui::SettingCheckbox(render, *row))
            ctx_.MarkSettingsDirty();
    }
    BuildWowWindRow();
    BuildWowPhysicsRow();
    BuildWowShadowRow();
    BuildWowSsaoRow();
    BuildWowLightRows();
}

// 12.1's Shadow Quality: each preset sets the shadow mode, the map's size, soft
// shadows and the cascades together. Shadow mapping itself is not part of one.
void SettingsWindow::BuildWowShadowRow() {
#if WDX_ENABLE_M2
    namespace wow = renderer::profiles::wow;
    RenderSettings& render = ctx_.app.Service().Settings();
    static const char* const kQualities[wow::kWowShadowQualityCount] = {
        "settings.general.wow_shadows.0", "settings.general.wow_shadows.1",
        "settings.general.wow_shadows.2", "settings.general.wow_shadows.3",
        "settings.general.wow_shadows.4", "settings.general.wow_shadows.5"};
    const i32 current = wow::WowShadowQualityOf(render.GetWowShadows());
    const char* preview =
        current < 0 ? "settings.general.wow_shadows.custom" : kQualities[current];
    if (ImGui::BeginCombo(i18n::tr("settings.general.wow_shadows"), i18n::tr(preview))) {
        for (u32 q = 0; q < wow::kWowShadowQualityCount; ++q) {
            if (ImGui::Selectable(i18n::tr(kQualities[q]), static_cast<i32>(q) == current)) {
                RenderSettings::WowShadows s = wow::WowShadowQuality(q);
                s.useShadowMapping = render.GetWowShadows().useShadowMapping;
                render.SetWowShadows(s);
                ctx_.MarkSettingsDirty();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_shadows.tip"));
#endif
}

// 12.1's SSAO dropdown, which only means something while the shadows are on.
void SettingsWindow::BuildWowSsaoRow() {
#if WDX_ENABLE_M2
    namespace wow = renderer::profiles::wow;
    RenderSettings& render = ctx_.app.Service().Settings();
    static const char* const kLevels[wow::kWowSsaoLevelCount] = {
        "settings.general.wow_ssao.0", "settings.general.wow_ssao.1", "settings.general.wow_ssao.2",
        "settings.general.wow_ssao.3", "settings.general.wow_ssao.4"};
    const u32 current = render.WowSsao();
    ImGui::BeginDisabled(!wow::WowShadowsEnabled(render.GetWowShadows()));
    if (ImGui::BeginCombo(i18n::tr("settings.general.wow_ssao"), i18n::tr(kLevels[current]))) {
        for (u32 level = 0; level < wow::kWowSsaoLevelCount; ++level) {
            if (ImGui::Selectable(i18n::tr(kLevels[level]), level == current)) {
                render.SetWowSsao(level);
                ctx_.MarkSettingsDirty();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_ssao.tip"));
#endif
}

// The zone light every `.m2` is lit by and its time of day. 12.1 takes the
// `Light` row from the zone and the time from the game clock; the viewer has
// neither, so both are picked here.
void SettingsWindow::BuildWowLightRows() {
#if WDX_ENABLE_M2
    renderer::RenderService& svc = ctx_.app.Service();
    RenderSettings& render = svc.Settings();
    auto& tables = svc.Loader().WowLightTables();
    if (!tables.Loaded()) {
        if (auto* provider = svc.Scene().ActiveContentProvider())
            tables.Load(*provider);
    }

    // A `Light` row is a shortcut to where it stands; the map and the position
    // decide the light, which blends every row that reaches there.
    i32 id = static_cast<i32>(render.WowLightId());
    if (ui::InputInt(i18n::tr("settings.general.wow_light"), &id) && id >= 0) {
        render.SetWowLightId(static_cast<u32>(id));
        if (const io::wow::LightRow* row = tables.FindLight(static_cast<u32>(id)))
            render.SetWowZonePlace({row->continentId, row->gameCoords.x, row->gameCoords.y, row->gameCoords.z});
        ctx_.MarkSettingsDirty();
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_light.tip"));
    if (!tables.Loaded())
        ImGui::TextDisabled("%s", i18n::tr("settings.general.wow_light.unloaded"));
    else if (!tables.FindLight(render.WowLightId()))
        ImGui::TextDisabled("%s", i18n::tr("settings.general.wow_light.missing"));

    RenderSettings::WowZonePlace place = render.GetWowZonePlace();
    bool moved = ui::InputInt(i18n::tr("settings.general.wow_zone_map"), &place.mapId);
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_zone_map.tip"));
    f32 position[3] = {place.x, place.y, place.z};
    if (ui::InputFloat3(i18n::tr("settings.general.wow_zone_position"), position, "%.2f")) {
        place.x = position[0];
        place.y = position[1];
        place.z = position[2];
        moved = true;
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_zone_position.tip"));
    if (moved) {
        render.SetWowZonePlace(place);
        ctx_.MarkSettingsDirty();
    }

    i32 minutes = static_cast<i32>(render.WowTimeOfDayMinutes());
    char clock[16];
    std::snprintf(clock, sizeof(clock), "%02d:%02d", minutes / 60, minutes % 60);
    if (ui::SliderInt(i18n::tr("settings.general.wow_time"), &minutes, 0, 1439, clock, ImGuiSliderFlags_AlwaysClamp)) {
        render.SetWowTimeOfDayMinutes(static_cast<u32>(minutes));
        ctx_.MarkSettingsDirty();
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_time.tip"));

    // The player's state 12.1 also lights by. The storm is the only weather
    // light 12.1's `Weather` rows name.
    RenderSettings::WowPlayerState state = render.GetWowPlayerState();
    bool changed = ImGui::Checkbox(i18n::tr("settings.general.wow_ghost"), &state.ghost);
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_ghost.tip"));
    bool storm = state.weather == 0;
    if (ImGui::Checkbox(i18n::tr("settings.general.wow_storm"), &storm)) {
        state.weather = storm ? 0 : 1;
        changed = true;
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_storm.tip"));
    ImGui::BeginDisabled(!storm);
    changed |= ui::SliderFloat(i18n::tr("settings.general.wow_storm_intensity"), &state.weatherIntensity, 0.0f,
                               1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_storm_intensity.tip"));
    ImGui::EndDisabled();
    changed |= ImGui::Checkbox(i18n::tr("settings.general.wow_underwater"), &state.underwater);
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_underwater.tip"));
    ImGui::BeginDisabled(!state.underwater);
    i32 liquid = static_cast<i32>(state.liquidType);
    if (ui::InputInt(i18n::tr("settings.general.wow_liquid_type"), &liquid) && liquid >= 0) {
        state.liquidType = static_cast<u32>(liquid);
        changed = true;
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_liquid_type.tip"));
    changed |= ui::InputFloat(i18n::tr("settings.general.wow_liquid_depth"), &state.liquidDepth, 1.0f, 10.0f,
                              "%.1f");
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_liquid_depth.tip"));
    ImGui::EndDisabled();
    i32 area = static_cast<i32>(state.areaId);
    if (ui::InputInt(i18n::tr("settings.general.wow_area"), &area) && area >= 0) {
        state.areaId = static_cast<u32>(area);
        changed = true;
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_area.tip"));
    if (changed) {
        render.SetWowPlayerState(state);
        ctx_.MarkSettingsDirty();
    }
#endif
}

// 12.1's `physicsLevel`: which units have the character bodies that push cloth
// and plants. The game's default gives one to the local player alone.
void SettingsWindow::BuildWowPhysicsRow() {
    RenderSettings& render = ctx_.app.Service().Settings();
    static const char* const kLevels[] = {"settings.general.wow_physics_level.0",
                                          "settings.general.wow_physics_level.1",
                                          "settings.general.wow_physics_level.2"};
    const u32 current = render.WowPhysicsLevel();
    if (ImGui::BeginCombo(i18n::tr("settings.general.wow_physics_level"),
                          i18n::tr(kLevels[current > 2u ? 2u : current]))) {
        for (u32 level = 0; level < 3u; ++level) {
            if (ImGui::Selectable(i18n::tr(kLevels[level]), level == current)) {
                render.SetWowPhysicsLevel(level);
                ctx_.MarkSettingsDirty();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_physics_level.tip"));
}

// The `WindSettings` row bone-wind models sway to. 12.1 takes it from the zone;
// the viewer has none, so it is picked here, from the table the WoW storage
// holds (read on first sight of the page, 15 rows).
void SettingsWindow::BuildWowWindRow() {
#if WDX_ENABLE_M2
    renderer::RenderService& svc = ctx_.app.Service();
    RenderSettings& render = svc.Settings();
    auto& table = svc.Loader().WowWindSettings();
    if (!table.Loaded()) {
        if (auto* provider = svc.Scene().ActiveContentProvider())
            table.Load(*provider);
    }

    const u32 current = render.WowWindSettingsId();
    const auto label = [](const io::wow::WindSettingsRow& r) {
        char band[64];
        std::snprintf(band, sizeof(band), " %u: %.1f - %.1f", r.id, r.baseMag - r.varianceMagUnder,
                      r.baseMag + r.varianceMagOver);
        return std::string(i18n::tr("settings.general.wow_wind.row")) + band;
    };
    std::string preview = i18n::tr("settings.general.wow_wind.none");
    if (current != 0) {
        const auto* row = table.Find(current);
        preview = row ? label(*row) : std::string(i18n::tr("settings.general.wow_wind.row")) + " " +
                                          std::to_string(current);
    }
    if (ImGui::BeginCombo(i18n::tr("settings.general.wow_wind"), preview.c_str())) {
        if (ImGui::Selectable(i18n::tr("settings.general.wow_wind.none"), current == 0)) {
            render.SetWowWindSettingsId(0);
            ctx_.MarkSettingsDirty();
        }
        for (const auto& row : table.Rows()) {
            if (ImGui::Selectable(label(row).c_str(), row.id == current)) {
                render.SetWowWindSettingsId(row.id);
                ctx_.MarkSettingsDirty();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_wind.tip"));
    if (!table.Loaded())
        ImGui::TextDisabled("%s", i18n::tr("settings.general.wow_wind.unloaded"));
#endif
}

void SettingsWindow::BuildD3Page() {
    // Lazy clip loading is on by default, unlike the `.m2` twin: one character
    // AnimSet names 259 clips and 5.8 MB of keys to play one idle, and D3 has no
    // byte-identical gate recorded against an eager parse to protect.
    RenderSettings& render = ctx_.app.Service().Settings();
    if (ui::SettingCheckbox(render, settings::kD3LazyAnimations))
        ctx_.MarkSettingsDirty();
    if (ui::SettingCheckbox(render, settings::kD3Bloom))
        ctx_.MarkSettingsDirty();
}

// The game's own Anti Aliasing setting, its FXAA aside.
void SettingsWindow::BuildD2rPage() {
    RenderSettings& render = ctx_.app.Service().Settings();
    using Mode = RenderSettings::D2rAntialiasing;
    struct Choice {
        Mode mode;
        const char* key;
    };
    static constexpr Choice kChoices[] = {{Mode::Off, "settings.general.d2r_aa.off"},
                                          {Mode::Smaa, "settings.general.d2r_aa.smaa"},
                                          {Mode::SmaaT2x, "settings.general.d2r_aa.t2x"}};
    const Mode current = render.GetD2rAntialiasing();
    const char* preview = kChoices[0].key;
    for (const Choice& c : kChoices) {
        if (c.mode == current)
            preview = c.key;
    }
    if (ImGui::BeginCombo(i18n::tr("settings.general.d2r_aa"), i18n::tr(preview))) {
        for (const Choice& c : kChoices) {
            if (ImGui::Selectable(i18n::tr(c.key), c.mode == current)) {
                render.SetD2rAntialiasing(c.mode);
                ctx_.MarkSettingsDirty();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.d2r_aa.tip"));
}

// Route B (D4_ROUTE_B_PLAN.md): the game's own programs, a reference mode.
void SettingsWindow::BuildD4Page() {
    RenderSettings& render = ctx_.app.Service().Settings();
    // The programs are DXIL, which only the D3D12 device binds as is.
    gfx::IGFXDevice* device = ctx_.app.Service().Pipeline().Gfx();
    const bool native = device && device->NativeDxil();
    const char* const choices[] = {i18n::tr("settings.general.d4_shading.flakes"),
                                   i18n::tr("settings.general.d4_shading.game")};
    const bool routeB = render.D4RouteB();
    ImGui::BeginDisabled(!native);
    if (ImGui::BeginCombo(i18n::tr(settings::kD4RouteB.labelKey), choices[routeB])) {
        for (const bool pick : {false, true}) {
            if (ImGui::Selectable(choices[pick], pick == routeB) && pick != routeB) {
                render.SetD4RouteB(pick);
                ctx_.MarkSettingsDirty();
                // A model reads the programs when it loads.
                const ModelFormat* format = FindModelFormat(ctx_.app.Documents().ActiveState().modelPath);
                if (format && format->game == ProductId::D4)
                    ctx_.app.Loader().ReloadActiveModel();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", i18n::tr(native ? settings::kD4RouteB.tipKey : "settings.general.d4_shading.d3d12"));
}

void SettingsWindow::BuildSc2Page() {
    // Physics substepping is on by default: it needs nothing from the host, and
    // the cadence it replaces is visibly wrong on shipped content.
    RenderSettings& render = ctx_.app.Service().Settings();
    if (ui::SettingCheckbox(render, settings::kPhysicsSubstepping))
        ctx_.MarkSettingsDirty();
    BuildSc2LightRow();
}

// The tileset light InGame shades with, each game's from the lights its
// editor files under LightGroup:Tilesets, as the install the last model came
// from has them.
void SettingsWindow::BuildSc2LightRow() {
#if WDX_ENABLE_M3
    renderer::RenderService& svc = ctx_.app.Service();
    RenderSettings& render = svc.Settings();
    const auto& rigs = svc.Loader().Sc2LightRigs();
    if (rigs.Tilesets(false).empty() && rigs.Tilesets(true).empty()) {
        ImGui::TextDisabled("%s", i18n::tr("settings.general.sc2_light.unloaded"));
        return;
    }
    for (const bool heroes : {false, true}) {
        const auto& ids = rigs.Tilesets(heroes);
        if (ids.empty())
            continue;
        const std::string& current = render.Sc2TilesetLight(heroes);
        const std::string_view fallback = renderer::profiles::sc2_heroes::DefaultTileset(heroes);
        char byDefault[160];
        std::snprintf(byDefault, sizeof(byDefault), "%s (%.*s)", i18n::tr("settings.general.sc2_light_default"),
                      static_cast<i32>(fallback.size()), fallback.data());
        ImGui::SetNextItemWidth(ui::kSettingsWideFieldWidth);
        const char* label = i18n::tr(heroes ? "settings.general.heroes_light" : "settings.general.sc2_light");
        if (ImGui::BeginCombo(label, current.empty() ? byDefault : current.c_str())) {
            if (ImGui::Selectable(byDefault, current.empty())) {
                render.SetSc2TilesetLight(heroes, {});
                ctx_.MarkSettingsDirty();
            }
            for (const std::string& id : ids) {
                if (ImGui::Selectable(id.c_str(), id == current)) {
                    render.SetSc2TilesetLight(heroes, id);
                    ctx_.MarkSettingsDirty();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("%s", i18n::tr("settings.general.sc2_light.tip"));
    }
#endif
}

// Warcraft III's, and only its: the day/night cycle is a rig the game ships, the
// IBL probes are its Reforged environment maps, the cascades are the only shadow
// pass any profile registers, and the depth of field is where WC3 runs its own.
void SettingsWindow::BuildWc3Page() {
    renderer::RenderService& svc = ctx_.app.Service();
    RenderSettings& render = svc.Settings();

    // ---- Time of day ----
    if (auto* dnc = svc.GetDncService()) {
        const f32 hoursPerDay = dnc->GetHoursPerDay();
        f32 tod = dnc->GetTimeOfDay();
        if (ui::SliderFloat(i18n::tr("settings.general.time_of_day"), &tod, 0.0f, hoursPerDay, "%.2f h",
                            ImGuiSliderFlags_AlwaysClamp)) {
            dnc->SetTimeOfDay(tod);
            ctx_.MarkSettingsDirty();
        }
        bool animating = dnc->GetTodScale() > 0.0f;
        if (ImGui::Checkbox(i18n::tr("settings.general.animate_tod"), &animating)) {
            dnc->SetTodScale(animating ? 1.0f : 0.0f);
            ctx_.MarkSettingsDirty();
        }
    }

    ImGui::Separator();

    // ---- IBL mode ----
    {
        i32 sel = static_cast<i32>(render.GetIblMode());
        if (ui::KeyCombo(i18n::tr("settings.general.ibl"), sel, kIblKeys)) {
            render.SetIblMode(static_cast<IblMode>(sel));
            ctx_.MarkSettingsDirty();
        }
    }

    // ---- Shadows ----
    {
        auto* shadow = svc.GetShadowService();
        i32 sel = (shadow && shadow->IsEnabled()) ? std::clamp(shadow->Params().cascadeCount, 0, kMaxShadowCascades) : 0;
        if (ui::KeyCombo(i18n::tr("settings.general.shadows"), sel, kShadowKeys) && shadow) {
            shadow::ShadowParams p = shadow->Params();
            p.enabled = sel > 0;
            p.cascadeCount = sel > 0 ? sel : 1;
            shadow->SetParams(p);
            ctx_.MarkSettingsDirty();
        }
    }

    // ---- World fog ----
    // The game reads fog from the map; a viewer has none, so this is the only
    // source. Distances are world units, the camera distance's scale.
    if (ImGui::CollapsingHeader(i18n::tr("settings.fog.header"))) {
        RenderSettings::WorldFog fog = render.GetWorldFog();
        bool changed = false;
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        changed |= ui::KeyCombo(i18n::tr("settings.fog.mode"), fog.mode, kFogModeKeys);
        tools::Rgb8 color{fog.color[0], fog.color[1], fog.color[2]};
        if (ui::ColorEditRgb8(i18n::tr("settings.fog.color"), color, 0, /*round=*/true)) {
            fog.color[0] = color.r;
            fog.color[1] = color.g;
            fog.color[2] = color.b;
            changed = true;
        }
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        changed |= ui::DragFloat(i18n::tr("settings.fog.start"), &fog.start, 5.0f, 0.0f, 20000.0f, "%.0f",
                                 ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        changed |= ui::DragFloat(i18n::tr("settings.fog.end"), &fog.end, 5.0f, 0.0f, 20000.0f, "%.0f",
                                 ImGuiSliderFlags_AlwaysClamp);
        // The exponential modes, plain and banded, read a density.
        if (fog.mode == 2 || fog.mode == 3 || fog.mode == 5 || fog.mode == 6) {
            ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
            changed |= ui::DragFloat(i18n::tr("settings.fog.density"), &fog.density, 0.0001f, 0.0f, 1.0f, "%.4f",
                                     ImGuiSliderFlags_AlwaysClamp);
        }
        // Volumetric reads a height band and a radial falloff.
        if (fog.mode == 4) {
            ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
            changed |= ui::DragFloat(i18n::tr("settings.fog.height_top"), &fog.heightTop, 1.0f, -5000.0f, 5000.0f,
                                    "%.0f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
            changed |= ui::DragFloat(i18n::tr("settings.fog.height_bottom"), &fog.heightBottom, 1.0f, -5000.0f,
                                    5000.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
            changed |= ui::DragFloat(i18n::tr("settings.fog.radial_inner"), &fog.radialInner, 5.0f, 0.0f,
                                    20000.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
            changed |= ui::DragFloat(i18n::tr("settings.fog.radial_outer"), &fog.radialOuter, 5.0f, 0.0f,
                                    20000.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
            changed |= ui::SliderFloat(i18n::tr("settings.fog.radial_strength"), &fog.radialStrength, 0.0f, 1.0f,
                                      "%.2f", ImGuiSliderFlags_AlwaysClamp);
            changed |= ImGui::Checkbox(i18n::tr("settings.fog.everywhere"), &fog.everywhere);
        }
        if (changed) {
            render.SetWorldFog(fog);
            ctx_.MarkSettingsDirty();
        }
    }

    ImGui::Separator();

    // ---- DNC model ----
    // The stock DNC set is small and fully enumerable (dnc_catalog.h), so this
    // is two combos instead of a free-text path: which light rig, and which mod
    // layer to read it from. A path the catalog does not know — an older ini, a
    // hand-edited one — still shows and still loads.
    if (auto* dnc = svc.GetDncService()) {
        const auto catalog = dnc::DncCatalog();
        const std::string current = dnc->UnitMdlPath();
        const i32 sel = dnc::DncCatalogIndexOf(current);
        const dnc::DncVariant variant = dnc::DncVariantOf(current);

        ImGui::SetNextItemWidth(ui::kSettingsWideFieldWidth);
        const std::string preview = (sel >= 0) ? dnc::DncEntryLabel(catalog[sel]) : current;
        if (ImGui::BeginCombo(i18n::tr("settings.general.dnc_model"), preview.c_str())) {
            for (usize i = 0; i < catalog.size(); ++i) {
                const auto& e = catalog[i];
                if (ImGui::Selectable(dnc::DncEntryLabel(e).c_str(), static_cast<i32>(i) == sel)) {
                    dnc->SetUnitMdl(dnc::DncPathForVariant(e.path, variant));
                    ctx_.MarkSettingsDirty();
                }
                if (ImGui::IsItemHovered()) {
                    std::string tilesets;
                    for (const auto& ts : dnc::DncTilesets()) {
                        if (ts.family != e.family)
                            continue;
                        if (!tilesets.empty())
                            tilesets += ", ";
                        tilesets += std::string(ts.name);
                    }
                    ImGui::SetTooltip("%.*s\n%s %s", static_cast<i32>(e.path.size()), e.path.data(),
                                      i18n::tr("settings.general.dnc_tilesets"), tilesets.c_str());
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button(i18n::tr("settings.general.dnc_reset"))) {
            dnc->SetUnitMdl(dnc::DncService::kDefaultUnitMdl);
            ctx_.MarkSettingsDirty();
        }

        // Auto follows the scene's art tier; SD/HD/DE pin the path to one layer.
        // Only Lordaeron's legacy target rig is SD-only, so the overlay entries
        // are greyed out rather than hidden.
        const bool hasSd = sel < 0 || catalog[sel].hasSd;
        const bool hasHd = sel < 0 || catalog[sel].hasHd;
        const bool hasDe = sel < 0 || catalog[sel].hasDe;
        const char* variantLabels[] = {i18n::tr("settings.general.dnc_variant_auto"), "SD", "HD", "DE"};
        ImGui::SetNextItemWidth(ui::kSettingsWideFieldWidth);
        if (ImGui::BeginCombo(i18n::tr("settings.general.dnc_variant"), variantLabels[static_cast<usize>(variant)])) {
            const bool enabled[] = {true, hasSd, hasHd, hasDe};
            for (usize i = 0; i < std::size(variantLabels); ++i) {
                ImGui::BeginDisabled(!enabled[i]);
                if (ImGui::Selectable(variantLabels[i], i == static_cast<usize>(variant))) {
                    dnc->SetUnitMdl(dnc::DncPathForVariant(current, static_cast<dnc::DncVariant>(i)));
                    ctx_.MarkSettingsDirty();
                }
                ImGui::EndDisabled();
            }
            ImGui::EndCombo();
        }
    }

    ImGui::Separator();

    // ---- Depth of Field (HD-only) ----
    // Runs the shipped depthoffield.bls. The pass self-disables until a focal
    // distance > 0 is set, so enabling with a zero distance seeds a sensible
    // default — otherwise the checkbox would appear to do nothing.
    if (ImGui::CollapsingHeader(i18n::tr("settings.dof.header"))) {
        // Focus on the subject: the camera→target distance is the model centre's
        // view-space depth, which is what `linearDepth` carries. The CoC is
        // hyperbolic — (1/focus − 1/depth)·focusScale — so at view-space depths
        // (hundreds) focusScale needs to be tens to hundreds for visible blur.
        const f32 camDist = svc.Scene().Camera().GetDistance();
        const f32 autoFocus = camDist > 0.0f ? camDist : settings::kDofFocusDistance.resetValue;
        if (ui::SettingCheckbox(render, settings::kDofEnabled)) {
            if (render.DofEnabled()) {
                // Seed a visible strength when the current values would blur nothing.
                if (render.DofFocusDistance() <= 0.0f)
                    render.SetDofFocusDistance(autoFocus);
                if (render.DofFocusScale() < settings::kDofVisibleFocusScale)
                    settings::Reset(render, settings::kDofFocusScale);
            }
            ctx_.MarkSettingsDirty();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(i18n::tr("settings.dof.reset"))) {
            render.SetDofFocusDistance(autoFocus);
            settings::Reset(render, settings::kDofFocusScale);
            settings::Reset(render, settings::kDofMaxBlurSize);
            settings::Reset(render, settings::kDofRadiusScale);
            render.SetDofFarFieldOnly(false);
            ctx_.MarkSettingsDirty();
        }
        for (const settings::FloatSetting* level : settings::kDofLevels) {
            if (ui::SettingSlider(render, *level))
                ctx_.MarkSettingsDirty();
        }
        if (ui::SettingCheckbox(render, settings::kDofFarFieldOnly))
            ctx_.MarkSettingsDirty();
        if (ui::SettingCheckbox(render, settings::kDofFromCamera))
            ctx_.MarkSettingsDirty();
    }
}

void SettingsWindow::BuildGeneralPage() {
    renderer::RenderService& svc = ctx_.app.Service();
    RenderSettings& render = svc.Settings();

    // ---- Background colour ----
    {
        tools::Rgb8 background = tools::UnpackBgr(render.BackgroundColorRaw());
        if (ui::ColorEditRgb8(i18n::tr("settings.general.background"), background)) {
            render.SetBackgroundColor(background.r, background.g, background.b);
            ctx_.MarkSettingsDirty();
        }
    }

    // ---- Exposure ----
    if (ui::SettingSlider(render, settings::kExposure))
        ctx_.MarkSettingsDirty();

    // ---- Sound volume ----
    {
        f32 volume = svc.Sound().GetVolume();
        if (ui::SliderFloat(i18n::tr("settings.general.snd_volume"), &volume, 0.0f, 1.0f, "%.2f",
                            ImGuiSliderFlags_AlwaysClamp)) {
            svc.Sound().SetVolume(volume);
            ctx_.MarkSettingsDirty();
        }
    }

    // ---- Loop non-looping ----
    {
        bool on = ctx_.app.Playback().LoopNonLooping();
        if (ImGui::Checkbox(i18n::tr("settings.general.loop_nonlooping"), &on)) {
            ctx_.app.Playback().SetLoopNonLooping(on);
            ctx_.MarkSettingsDirty();
        }
    }

#if defined(__APPLE__)
    // ---- Trackpad navigation ----
    {
        bool on = ctx_.app.CameraInput().TrackpadNavigation();
        if (ImGui::Checkbox(i18n::tr("settings.general.trackpad_navigation"), &on)) {
            ctx_.app.CameraInput().SetTrackpadNavigation(on);
            SaveTrackpadNavigation(on);
        }
        ImGui::SetItemTooltip("%s", i18n::tr("settings.general.trackpad_navigation.tip"));
    }
#endif

    ImGui::Separator();

    // ---- Ambient occlusion (GTAO) ----
    {
        if (ui::SettingCheckbox(render, settings::kAoEnabled))
            ctx_.MarkSettingsDirty();

        i32 quality = static_cast<i32>(render.AoQuality());
        if (quality < 0 || quality >= static_cast<i32>(kAoQualityKeys.size()))
            quality = kDefaultAoQuality;
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        if (ui::KeyCombo(i18n::tr("settings.general.ao_quality"), quality, kAoQualityKeys)) {
            render.SetAoQuality(static_cast<u32>(quality));
            ctx_.MarkSettingsDirty();
        }

        if (ui::SettingSlider(render, settings::kAoBentBoost))
            ctx_.MarkSettingsDirty();
    }

    // ---- Bloom (HD-only) ----
    // A collapsing header keeps three sliders and a reset button from crowding
    // the page while bloom is off. The reset values mirror the engine's
    // RegisterBloom (threshold 1.0, intensity 1.25, saturation 1.0).
    if (ImGui::CollapsingHeader(i18n::tr("settings.bloom.header"))) {
        if (ui::SettingCheckbox(render, settings::kBloomEnabled))
            ctx_.MarkSettingsDirty();
        ImGui::SameLine();
        if (ImGui::SmallButton(i18n::tr("settings.bloom.reset"))) {
            for (const settings::FloatSetting* level : settings::kBloomLevels)
                settings::Reset(render, *level);
            ctx_.MarkSettingsDirty();
        }
        for (const settings::FloatSetting* level : settings::kBloomLevels) {
            if (ui::SettingSlider(render, *level))
                ctx_.MarkSettingsDirty();
        }
    }

    ImGui::Separator();
    ImGui::TextDisabled("%s", i18n::tr("settings.general.startup_note"));
    BuildBackendChoice();
    BuildDeviceChoice();

    if (ui::SettingCheckbox(render, settings::kGraphicsDebug))
        ctx_.MarkSettingsDirty();

    ImGui::Separator();
    BuildOptimizeSection();
#if WDX_HAVE_MCP
    ImGui::Separator();
    ui::BuildMcpSection(ctx_.app);
#endif
    // A download on Windows, a notice elsewhere (platform/app_update.h).
    ImGui::Separator();
    ui::BuildUpdateSettingRows();
}

// Written on change: the next conversion reads it, and nothing already
// converted is touched.
void SettingsWindow::BuildOptimizeSection() {
    EditService& edit = ctx_.app.Edit();
    ConversionOptimize optimize = edit.Optimize();
    ImGui::TextUnformatted(i18n::tr("settings.general.optimize"));
    ui::WrappedTextDisabled(i18n::tr("settings.general.optimize_note"));
    if (ui::ConversionOptimizeRows(optimize))
        edit.SetOptimize(optimize, /*save=*/true);
    // A shipped StarCraft II or Heroes model's own set (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R6).
    ImGui::Spacing();
    ImGui::TextUnformatted(i18n::tr("settings.general.sc2_entry"));
    ui::WrappedTextDisabled(i18n::tr("settings.general.sc2_entry_note"));
    Sc2EntryChoices choices = edit.Sc2Entry();
    if (ui::Sc2EntryRows(choices))
        edit.SetSc2Entry(choices, /*save=*/true);
}

// What this build has, in the order it lists them (backend_names.h): Windows
// D3D11, D3D12, Vulkan and, with Dawn, WebGPU; macOS Metal, Vulkan and WebGPU;
// Linux Vulkan alone, so the combo shows it and offers nothing else. One with
// no device here stays in the list, marked: its driver may come later.
void SettingsWindow::BuildBackendChoice() {
    RenderSettings& render = ctx_.app.Service().Settings();
    const std::span<const gfx::GfxApi> apis = tools::kSettingsBackends;
    if (apis.empty()) {
        ImGui::BeginDisabled();
        i32 only = 0;
        const char* vulkan = tools::BackendNameOf(gfx::GfxApi::Vulkan).label.data();
        ImGui::Combo(i18n::tr("settings.general.backend"), &only, &vulkan, 1);
        ImGui::EndDisabled();
        return;
    }
    // The stored choice as it is, listed or not: it is kept until changed here.
    const gfx::GfxApi current = render.DefaultBackend();
    if (ImGui::BeginCombo(i18n::tr("settings.general.backend"), tools::BackendNameOf(current).label.data())) {
        if (backendWorks_.empty())
            for (const gfx::GfxApi api : apis)
                backendWorks_.push_back(!gfx::EnumerateDevices(api).empty());
        for (usize i = 0; i < apis.size(); ++i) {
            const char* label = tools::BackendNameOf(apis[i]).label.data();
            const std::string text =
                (backendWorks_[i] ? std::string(label) : i18n::Formatted("settings.general.backend_missing", label)) +
                "###" + label;
            const bool isSel = apis[i] == current;
            if (ImGui::Selectable(text.c_str(), isSel) && !isSel) {
                render.SetDefaultBackend(apis[i]);
                ctx_.MarkSettingsDirty();
            }
            if (isSel)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    const tools::BackendTry& used = ctx_.app.Window().Backend();
    const char* label = tools::BackendNameOf(used.api).label.data();
    ImGui::TextDisabled("%s", i18n::Formatted(used.software ? "settings.general.backend_in_use_software"
                                                            : "settings.general.backend_in_use",
                                              label)
                                  .c_str());
}

void SettingsWindow::BuildDeviceChoice() {
    RenderSettings& render = ctx_.app.Service().Settings();
    const i32 backend = static_cast<i32>(render.DefaultBackend());
    if (backend != devicesBackend_) {
        devices_ = gfx::EnumerateDevices(render.DefaultBackend());
        devicesBackend_ = backend;
    }
    const std::string& cur = render.PreferredDevice();
    const char* preview = cur.empty() ? i18n::tr("settings.general.device_auto") : cur.c_str();
    if (ImGui::BeginCombo(i18n::tr("settings.general.device"), preview)) {
        if (ImGui::Selectable(i18n::tr("settings.general.device_auto"), cur.empty())) {
            render.SetPreferredDevice("");
            ctx_.MarkSettingsDirty();
        }
        for (const auto& name : devices_) {
            const bool isSel = (name == cur);
            if (ImGui::Selectable(name.c_str(), isSel)) {
                render.SetPreferredDevice(name);
                ctx_.MarkSettingsDirty();
            }
            if (isSel)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
}

} // namespace whiteout::flakes
