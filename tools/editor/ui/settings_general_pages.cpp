// The Settings window's General page and each game's own page.

#include "ui/settings_window.h"

#include "app/frame_pace.h"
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
#include "renderer/post_process/cmaa_service.h"
#include "renderer/core/render_profile.h"
#include "renderer/profiles/wc3/wc3_post_config.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/model/model_loader.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "ui/lighting_rows.h"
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

namespace {

using renderer::RenderSettings;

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
        {ProductId::Overwatch, &SettingsWindow::BuildOverwatchPage},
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
    if (ui::WowShadowRow(render))
        ctx_.MarkSettingsDirty();
    if (ui::WowSsaoRow(render))
        ctx_.MarkSettingsDirty();
    if (ui::WowLightRows(ctx_.app.Service()))
        ctx_.MarkSettingsDirty();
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
    if (ui::D3WeatherRow(ctx_.app.Service()))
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

// The game's own programs, a reference mode: Diablo IV's route B
// (D4_ROUTE_B_PLAN.md) and Overwatch's (OVERWATCH_MATERIAL_PLAN.md M6).
void SettingsWindow::BuildGameProgramsRow(const settings::BoolSetting& row, ProductId game) {
    RenderSettings& render = ctx_.app.Service().Settings();
    // The programs are DXIL, which only the D3D12 device binds as is.
    gfx::IGFXDevice* device = ctx_.app.Service().Pipeline().Gfx();
    const bool native = device && device->NativeDxil();
    const char* const choices[] = {i18n::tr("settings.general.d4_shading.flakes"),
                                   i18n::tr("settings.general.d4_shading.game")};
    const bool routeB = (render.*row.get)();
    ImGui::BeginDisabled(!native);
    if (ImGui::BeginCombo(i18n::tr(row.labelKey), choices[routeB])) {
        for (const bool pick : {false, true}) {
            if (ImGui::Selectable(choices[pick], pick == routeB) && pick != routeB) {
                (render.*row.set)(pick);
                ctx_.MarkSettingsDirty();
                // A model reads the programs when it loads.
                const ModelFormat* format = FindModelFormat(ctx_.app.Documents().ActiveState().modelPath);
                if (format && format->game == game)
                    ctx_.app.Loader().ReloadActiveModel();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", i18n::tr(native ? row.tipKey : "settings.general.d4_shading.d3d12"));
}

void SettingsWindow::BuildOverwatchPage() {
    BuildGameProgramsRow(settings::kOwRouteB, ProductId::Overwatch);
}

void SettingsWindow::BuildD4Page() {
    RenderSettings& render = ctx_.app.Service().Settings();
    BuildGameProgramsRow(settings::kD4RouteB, ProductId::D4);
    static const char* const kAa[] = {"settings.general.d4_aa.off", "settings.general.d4_aa.low",
                                      "settings.general.d4_aa.high"};
    const auto aa = static_cast<usize>(render.GetD4Antialiasing());
    if (ImGui::BeginCombo(i18n::tr("settings.general.d4_aa"), i18n::tr(kAa[aa]))) {
        for (usize i = 0; i < std::size(kAa); ++i) {
            if (ImGui::Selectable(i18n::tr(kAa[i]), i == aa)) {
                render.SetD4Antialiasing(static_cast<RenderSettings::D4Antialiasing>(i));
                ctx_.MarkSettingsDirty();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.d4_aa.tip"));
    if (ui::D4WeatherRows(ctx_.app.Service()))
        ctx_.MarkSettingsDirty();
}

void SettingsWindow::BuildSc2Page() {
    // Physics substepping is on by default: it needs nothing from the host, and
    // the cadence it replaces is visibly wrong on shipped content.
    RenderSettings& render = ctx_.app.Service().Settings();
    if (ui::SettingCheckbox(render, settings::kPhysicsSubstepping))
        ctx_.MarkSettingsDirty();
    if (ui::SettingCheckbox(render, settings::kSc2Shadows))
        ctx_.MarkSettingsDirty();
    if (ui::SettingCheckbox(render, settings::kSc2Antialiasing))
        ctx_.MarkSettingsDirty();
    if (ui::SettingCheckbox(render, settings::kSc2Ground))
        ctx_.MarkSettingsDirty();
    if (ui::SettingCheckbox(render, settings::kSc2Creep))
        ctx_.MarkSettingsDirty();
    if (ui::SettingCheckbox(render, settings::kSc2Fog))
        ctx_.MarkSettingsDirty();
    if (ui::SettingCheckbox(render, settings::kSc2Bloom))
        ctx_.MarkSettingsDirty();
    if (ui::Sc2TilesetRows(ctx_.app.Service()))
        ctx_.MarkSettingsDirty();
}

// Warcraft III's, and only its: the day/night cycle is a rig the game ships, the
// IBL probes are its Reforged environment maps, the cascades are the only shadow
// pass any profile registers, and the depth of field is where WC3 runs its own.
void SettingsWindow::BuildWc3Page() {
    renderer::RenderService& svc = ctx_.app.Service();
    RenderSettings& render = svc.Settings();

    if (ui::Wc3TimeOfDayRows(svc))
        ctx_.MarkSettingsDirty();
    ImGui::Separator();
    if (ui::Wc3IblRow(render))
        ctx_.MarkSettingsDirty();
    if (ui::Wc3ShadowRow(svc))
        ctx_.MarkSettingsDirty();
    if (ui::SettingCheckbox(render, settings::kWc3ToneMapping))
        ctx_.MarkSettingsDirty();
    const gfx::IGFXDevice* device = svc.Pipeline().Gfx();
    const bool canSmooth = device && renderer::post_process::CmaaService::Supported(*device);
    ImGui::BeginDisabled(!canSmooth);
    if (ui::SettingCheckbox(render, settings::kWc3Antialiasing))
        ctx_.MarkSettingsDirty();
    ImGui::EndDisabled();
    if (!canSmooth && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr("settings.general.wc3_aa.unsupported"));
    // Steps, not a slider: each one makes every texture of the scene anew.
    const auto percent = [](i32 value) { return std::to_string(value) + " %"; };
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    if (ImGui::BeginCombo(i18n::tr("settings.general.wc3_ss"), percent(render.Wc3Supersampling()).c_str())) {
        for (const i32 step : {100, 125, 150, 175, 200}) {
            if (ImGui::Selectable(percent(step).c_str(), step == render.Wc3Supersampling())) {
                render.SetWc3Supersampling(step);
                ctx_.MarkSettingsDirty();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wc3_ss.tip"));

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
        }
        if (fog.mode != 0)
            changed |= ImGui::Checkbox(i18n::tr("settings.fog.everywhere"), &fog.everywhere);
        if (changed) {
            render.SetWorldFog(fog);
            ctx_.MarkSettingsDirty();
        }
    }

    ImGui::Separator();

    if (ui::Wc3LightRigRows(svc))
        ctx_.MarkSettingsDirty();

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
    if (ui::BackgroundRow(render))
        ctx_.MarkSettingsDirty();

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

    BuildFrameRateRow();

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

    // ---- Ambient occlusion ----
    {
        if (ui::SettingCheckbox(render, settings::kAoEnabled))
            ctx_.MarkSettingsDirty();

        ImGui::PushItemWidth(ui::kSettingsFieldWidth);
        if (ui::Wc3AoRows(render))
            ctx_.MarkSettingsDirty();
        ImGui::PopItemWidth();

        // Both are GTAO's, which every game but Warcraft III still draws.
        const bool assao = render.GetAoMethod() == AoMethod::Assao &&
                           ctx_.app.Service().Pipeline().LoadTimeProfile().Bloom() == renderer::core::BloomRule::Wc3;
        ImGui::BeginGroup();
        ImGui::BeginDisabled(assao);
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
        ImGui::EndDisabled();
        ImGui::EndGroup();
        if (assao && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr("settings.general.ao_gtao_only"));
    }

    // ---- Bloom (HD-only) ----
    // A collapsing header keeps three sliders and a reset button from crowding
    // the page while bloom is off. Warcraft III has three of its own, whose
    // reset is what its file says; the other games share a set.
    if (ImGui::CollapsingHeader(i18n::tr("settings.bloom.header"))) {
        const renderer::RenderService& svc = ctx_.app.Service();
        const bool wc3 = ctx_.app.Service().Pipeline().LoadTimeProfile().Bloom() == renderer::core::BloomRule::Wc3;
        const auto& game = svc.Wc3Post().BloomFor(svc.Scene().Portrait());
        const f32 gameLevels[] = {game.threshold, game.intensity, game.saturation};
        const auto& levels = wc3 ? settings::kWc3BloomLevels : settings::kBloomLevels;
        if (ui::SettingCheckbox(render, wc3 ? settings::kWc3BloomEnabled : settings::kBloomEnabled))
            ctx_.MarkSettingsDirty();
        ImGui::SameLine();
        if (ImGui::SmallButton(i18n::tr("settings.bloom.reset"))) {
            for (const settings::FloatSetting* level : levels)
                settings::Reset(render, *level);
            ctx_.MarkSettingsDirty();
        }
        for (usize i = 0; i < levels.size(); ++i) {
            if (ui::SettingSlider(render, *levels[i], gameLevels[i]))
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

void SettingsWindow::BuildFrameRateRow() {
    // In kFrameRates' order.
    static constexpr std::array<const char*, std::size(kFrameRates)> kKeys = {
        "settings.general.frame_rate.auto", "settings.general.frame_rate.screen", "settings.general.frame_rate.60",
        "settings.general.frame_rate.30"};
    FramePacer& pacer = ctx_.app.Pacer();
    i32 index = static_cast<i32>(std::find(std::begin(kFrameRates), std::end(kFrameRates), pacer.Rate()) -
                                 std::begin(kFrameRates));
    if (ui::KeyCombo(i18n::tr("settings.general.frame_rate"), index, kKeys)) {
        pacer.SetRate(kFrameRates[index]);
        SaveFrameRateKey(FrameRateKey(pacer.Rate()));
    }
    ui::HelpMarker(i18n::tr("settings.general.frame_rate.tip"));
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
