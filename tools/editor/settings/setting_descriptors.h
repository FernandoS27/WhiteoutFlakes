#pragma once

// ============================================================================
// The scalar settings the viewer persists, one descriptor each: the ini key,
// how the value is read back, the Settings page row that edits it, and what its
// Reset button restores. One descriptor drives the ini load, the ini save, the
// row, and the reset — so a new setting is one row here.
//
// The structured settings (display flags, fog, backend, shadows, the day/night
// rig, the IO overrides) stay hand-written in settings_ini.cpp and settings_io.cpp,
// where a table would be contortion. Device-free and ImGui-free.
// ============================================================================

#include "ini_file.h"
#include "renderer/render_settings.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <span>
#include <string_view>

namespace whiteout::flakes::settings {

using renderer::RenderSettings;

struct BoolSetting {
    /// Empty: edited on a page but not persisted.
    std::string_view iniKey;
    const char* labelKey;
    const char* tipKey;
    bool (RenderSettings::*get)() const;
    void (RenderSettings::*set)(bool);
    /// The physics toggles only ever read back "1" as on; the rest take
    /// ini::ParseBool's spellings. Both write "1" / "0".
    bool strictOne = false;
};

struct FloatSetting {
    std::string_view iniKey;
    const char* labelKey;
    f32 min;
    f32 max;
    /// What the page's Reset button puts back.
    f32 resetValue;
    const char* format;
    /// The row takes the settings field width rather than the window's.
    bool fieldWidth;
    /// Clamp a stored value to [min, max] on load.
    bool clampOnLoad;
    f32 (RenderSettings::*get)() const;
    void (RenderSettings::*set)(f32);
};

// ---- Debug ▸ Physics ----
inline constexpr BoolSetting kShowPhysicsDynamic = {"ShowPhysicsDynamic", "menu.debug.physics.dynamic", nullptr,
                                                    &RenderSettings::ShowPhysicsDynamic,
                                                    &RenderSettings::SetShowPhysicsDynamic, true};
inline constexpr BoolSetting kShowPhysicsKinematic = {"ShowPhysicsKinematic", "menu.debug.physics.kinematic", nullptr,
                                                      &RenderSettings::ShowPhysicsKinematic,
                                                      &RenderSettings::SetShowPhysicsKinematic, true};
inline constexpr BoolSetting kShowPhysicsStatic = {"ShowPhysicsStatic", "menu.debug.physics.static", nullptr,
                                                   &RenderSettings::ShowPhysicsStatic,
                                                   &RenderSettings::SetShowPhysicsStatic, true};
inline constexpr BoolSetting kShowPhysicsCloth = {"ShowPhysicsCloth", "menu.debug.physics.cloth", nullptr,
                                                  &RenderSettings::ShowPhysicsCloth,
                                                  &RenderSettings::SetShowPhysicsCloth, true};
/// Not an overlay: this one changes the picture.
inline constexpr BoolSetting kClothDeform = {"ClothDeform", "menu.debug.physics.deform", nullptr,
                                             &RenderSettings::ClothDeform, &RenderSettings::SetClothDeform, true};
/// The overlays, in menu order.
inline constexpr std::array<const BoolSetting*, 4> kPhysicsOverlays = {&kShowPhysicsDynamic, &kShowPhysicsKinematic,
                                                                      &kShowPhysicsStatic, &kShowPhysicsCloth};

// ---- StarCraft II page ----
inline constexpr BoolSetting kPhysicsSubstepping = {
    "PhysicsSubstepping", "settings.general.physics_substep", "settings.general.physics_substep.tip",
    &RenderSettings::PhysicsSubstepping, &RenderSettings::SetPhysicsSubstepping, true};

// ---- General page ----
inline constexpr FloatSetting kExposure = {
    "Exposure", "settings.general.exposure", 0.0f, 3.0f, 1.0f, "%.2f", false, true,
    &RenderSettings::GetTonemapExposure, &RenderSettings::SetTonemapExposure};
inline constexpr BoolSetting kGraphicsDebug = {"GraphicsDebug", "settings.general.graphics_debug", nullptr,
                                               &RenderSettings::GraphicsDebug, &RenderSettings::SetGraphicsDebug};

// ---- Warcraft III page ----
inline constexpr BoolSetting kWc3ToneMapping = {"Wc3ToneMapping", "settings.general.wc3_tone",
                                                "settings.general.wc3_tone.tip", &RenderSettings::Wc3ToneCurve,
                                                &RenderSettings::SetWc3ToneCurve};
inline constexpr BoolSetting kWc3Antialiasing = {"Wc3Antialiasing", "settings.general.wc3_aa",
                                                 "settings.general.wc3_aa.tip", &RenderSettings::Wc3Antialiasing,
                                                 &RenderSettings::SetWc3Antialiasing};

// ---- World of Warcraft page ----
inline constexpr BoolSetting kM2LazyAnimations = {"M2LazyAnimations", "settings.general.m2_lazy_anim",
                                                  "settings.general.m2_lazy_anim.tip",
                                                  &RenderSettings::M2LazyAnimations,
                                                  &RenderSettings::SetM2LazyAnimations};
inline constexpr BoolSetting kM2ModelLights = {"M2ModelLights", "settings.general.m2_model_lights",
                                               "settings.general.m2_model_lights.tip", &RenderSettings::M2ModelLights,
                                               &RenderSettings::SetM2ModelLights};
inline constexpr BoolSetting kWowDepthEffects = {"WowDepthEffects", "settings.general.wow_depth_effects",
                                                 "settings.general.wow_depth_effects.tip",
                                                 &RenderSettings::WowDepthEffects,
                                                 &RenderSettings::SetWowDepthEffects};
inline constexpr BoolSetting kWowZoneFog = {"WowZoneFog", "settings.general.wow_zone_fog",
                                            "settings.general.wow_zone_fog.tip", &RenderSettings::WowZoneFog,
                                            &RenderSettings::SetWowZoneFog};
/// The page's rows, in order.
inline constexpr std::array<const BoolSetting*, 4> kWowPage = {&kM2LazyAnimations, &kM2ModelLights,
                                                              &kWowDepthEffects, &kWowZoneFog};

// ---- Diablo III page ----
/// Not in the ini: it has only ever lasted the session.
inline constexpr BoolSetting kD3LazyAnimations = {{}, "settings.general.d3_lazy_anim",
                                                  "settings.general.d3_lazy_anim.tip",
                                                  &RenderSettings::D3LazyAnimations,
                                                  &RenderSettings::SetD3LazyAnimations};
inline constexpr BoolSetting kD3Bloom = {"D3Bloom", "settings.general.d3_bloom", "settings.general.d3_bloom.tip",
                                         &RenderSettings::D3BloomEnabled, &RenderSettings::SetD3BloomEnabled};

// ---- StarCraft II and Heroes page ----
inline constexpr BoolSetting kSc2Shadows = {"Sc2Shadows", "settings.general.sc2_shadows",
                                            "settings.general.sc2_shadows.tip", &RenderSettings::Sc2Shadows,
                                            &RenderSettings::SetSc2Shadows};
inline constexpr BoolSetting kSc2Ground = {"Sc2Ground", "settings.general.sc2_ground",
                                           "settings.general.sc2_ground.tip", &RenderSettings::Sc2Ground,
                                           &RenderSettings::SetSc2Ground};
inline constexpr BoolSetting kSc2Creep = {"Sc2Creep", "settings.general.sc2_creep", "settings.general.sc2_creep.tip",
                                          &RenderSettings::Sc2Creep, &RenderSettings::SetSc2Creep};
inline constexpr BoolSetting kSc2Fog = {"Sc2Fog", "settings.general.sc2_fog", "settings.general.sc2_fog.tip",
                                        &RenderSettings::Sc2Fog, &RenderSettings::SetSc2Fog};
inline constexpr BoolSetting kSc2Antialiasing = {"Sc2Antialiasing", "settings.general.sc2_aa",
                                                 "settings.general.sc2_aa.tip", &RenderSettings::Sc2Antialiasing,
                                                 &RenderSettings::SetSc2Antialiasing};
inline constexpr BoolSetting kSc2Bloom = {"Sc2Bloom", "settings.general.sc2_bloom", "settings.general.sc2_bloom.tip",
                                          &RenderSettings::Sc2BloomEnabled, &RenderSettings::SetSc2BloomEnabled};

// ---- Diablo IV page ----
/// Its row is a two-choice combo of its own, not a checkbox.
inline constexpr BoolSetting kD4RouteB = {"D4RouteB", "settings.general.d4_shading", "settings.general.d4_shading.tip",
                                          &RenderSettings::D4RouteB, &RenderSettings::SetD4RouteB};

// ---- Overwatch page ----
/// As Diablo IV's.
inline constexpr BoolSetting kOwRouteB = {"OwRouteB", "settings.general.ow_shading", "settings.general.ow_shading.tip",
                                          &RenderSettings::OwRouteB, &RenderSettings::SetOwRouteB};

// ---- Ambient occlusion ----
inline constexpr BoolSetting kAoEnabled = {"AoEnabled", "settings.general.ao", nullptr, &RenderSettings::AoEnabled,
                                           &RenderSettings::SetAoEnabled};
/// Warcraft III's ASSAO alone.
inline constexpr BoolSetting kAoFullUpClose = {"AoFullUpClose", "settings.general.ao_full", "settings.general.ao_full.tip",
                                               &RenderSettings::AoFullUpClose, &RenderSettings::SetAoFullUpClose};
inline constexpr FloatSetting kAoBentBoost = {
    "AoBentBoost", "settings.general.ao_bent_boost", 0.0f, 0.5f, 0.0f, "%.3f", true, false,
    &RenderSettings::AoBentBoost, &RenderSettings::SetAoBentBoost};

// ---- Bloom (HD only) ----
// The reset values mirror the engine's RegisterBloom.
inline constexpr BoolSetting kBloomEnabled = {"BloomEnabled", "settings.bloom.enabled", nullptr,
                                              &RenderSettings::BloomEnabled, &RenderSettings::SetBloomEnabled};
inline constexpr FloatSetting kBloomThreshold = {"BloomThreshold", "settings.bloom.threshold", 0.0f, 4.0f, 1.0f,
                                                 "%.2f", true, false, &RenderSettings::BloomThreshold,
                                                 &RenderSettings::SetBloomThreshold};
inline constexpr FloatSetting kBloomIntensity = {"BloomIntensity", "settings.bloom.intensity", 0.0f, 4.0f, 1.25f,
                                                 "%.2f", true, false, &RenderSettings::BloomIntensity,
                                                 &RenderSettings::SetBloomIntensity};
inline constexpr FloatSetting kBloomSaturation = {"BloomSaturation", "settings.bloom.saturation", 0.0f, 4.0f, 1.0f,
                                                  "%.2f", true, false, &RenderSettings::BloomSaturation,
                                                  &RenderSettings::SetBloomSaturation};
/// The three sliders, in page order.
inline constexpr std::array<const FloatSetting*, 3> kBloomLevels = {&kBloomThreshold, &kBloomIntensity,
                                                                   &kBloomSaturation};

/// Warcraft III's own, under the same names. Reset, each level is the game's value.
inline constexpr BoolSetting kWc3BloomEnabled = {"Wc3BloomEnabled", "settings.bloom.enabled", nullptr,
                                                 &RenderSettings::Wc3BloomEnabled,
                                                 &RenderSettings::SetWc3BloomEnabled};
inline constexpr FloatSetting kWc3BloomThreshold = {
    "Wc3BloomThreshold", "settings.bloom.threshold", 0.0f, 4.0f, RenderSettings::kWc3BloomFromGame, "%.2f", true, false,
    &RenderSettings::Wc3BloomThreshold, &RenderSettings::SetWc3BloomThreshold};
inline constexpr FloatSetting kWc3BloomIntensity = {
    "Wc3BloomIntensity", "settings.bloom.intensity", 0.0f, 4.0f, RenderSettings::kWc3BloomFromGame, "%.2f", true, false,
    &RenderSettings::Wc3BloomIntensity, &RenderSettings::SetWc3BloomIntensity};
inline constexpr FloatSetting kWc3BloomSaturation = {
    "Wc3BloomSaturation", "settings.bloom.saturation", 0.0f, 4.0f, RenderSettings::kWc3BloomFromGame, "%.2f", true,
    false, &RenderSettings::Wc3BloomSaturation, &RenderSettings::SetWc3BloomSaturation};
inline constexpr std::array<const FloatSetting*, 3> kWc3BloomLevels = {&kWc3BloomThreshold, &kWc3BloomIntensity,
                                                                      &kWc3BloomSaturation};

// ---- Depth of field (HD only) ----
inline constexpr BoolSetting kDofEnabled = {"DofEnabled", "settings.dof.enabled", nullptr,
                                            &RenderSettings::DofEnabled, &RenderSettings::SetDofEnabled};
/// Its reset is the camera's distance to the model, so the value here is the
/// fallback when the camera has none.
inline constexpr FloatSetting kDofFocusDistance = {
    "DofFocusDistance", "settings.dof.focus_dist", 0.0f, 3000.0f, 600.0f, "%.0f", true, false,
    &RenderSettings::DofFocusDistance, &RenderSettings::SetDofFocusDistance};
/// The CoC is hyperbolic — (1/focus − 1/depth)·focusScale — so at view-space
/// depths (hundreds) the scale needs tens to hundreds for visible blur.
inline constexpr FloatSetting kDofFocusScale = {
    "DofFocusScale", "settings.dof.focus_scale", 0.0f, 200.0f, 50.0f, "%.1f", true, false,
    &RenderSettings::DofFocusScale, &RenderSettings::SetDofFocusScale};
/// Below this a freshly enabled depth of field blurs nothing visible, so
/// enabling it seeds the reset scale.
inline constexpr f32 kDofVisibleFocusScale = 5.0f;
inline constexpr FloatSetting kDofMaxBlurSize = {
    "DofMaxBlurSize", "settings.dof.max_blur", 1.0f, 40.0f, 20.0f, "%.1f", true, false,
    &RenderSettings::DofMaxBlurSize, &RenderSettings::SetDofMaxBlurSize};
inline constexpr FloatSetting kDofRadiusScale = {
    "DofRadiusScale", "settings.dof.sample_density", 0.25f, 4.0f, 1.0f, "%.2f", true, false,
    &RenderSettings::DofRadiusScale, &RenderSettings::SetDofRadiusScale};
/// The four sliders, in page order.
inline constexpr std::array<const FloatSetting*, 4> kDofLevels = {&kDofFocusDistance, &kDofFocusScale,
                                                                 &kDofMaxBlurSize, &kDofRadiusScale};
inline constexpr BoolSetting kDofFarFieldOnly = {"DofFarFieldOnly", "settings.dof.far_field_only", nullptr,
                                                 &RenderSettings::DofFarFieldOnly,
                                                 &RenderSettings::SetDofFarFieldOnly};
/// A model camera's own focus while the view looks through it (Warcraft III
/// 3.0 cinematics), independent of the knobs above.
inline constexpr BoolSetting kDofFromCamera = {"DofFromCamera", "settings.dof.from_camera",
                                               "settings.dof.from_camera_tip", &RenderSettings::DofFromCamera,
                                               &RenderSettings::SetDofFromCamera};

// ---- Load and save ----
// The ini section every descriptor above lives in.
inline constexpr std::string_view kDisplaySection = "Display";

void Load(RenderSettings& settings, const ini::IniMap& ini, const BoolSetting& setting);
void Load(RenderSettings& settings, const ini::IniMap& ini, const FloatSetting& setting);
void Save(const RenderSettings& settings, ini::IniMap& ini, const BoolSetting& setting);
void Save(const RenderSettings& settings, ini::IniMap& ini, const FloatSetting& setting);

void Load(RenderSettings& settings, const ini::IniMap& ini, std::span<const BoolSetting* const> group);
void Load(RenderSettings& settings, const ini::IniMap& ini, std::span<const FloatSetting* const> group);
void Save(const RenderSettings& settings, ini::IniMap& ini, std::span<const BoolSetting* const> group);
void Save(const RenderSettings& settings, ini::IniMap& ini, std::span<const FloatSetting* const> group);

/// Warcraft III's bloom. An ini from before it had its own keys gives it what
/// the shared ones were moved to.
void LoadWc3Bloom(RenderSettings& settings, const ini::IniMap& ini);

/// Put @p setting back to its reset value.
void Reset(RenderSettings& settings, const FloatSetting& setting);

/// World of Warcraft's shadow CVars and `SSAO`, one key each, named for 12.1's.
/// A missing or unreadable key keeps its value.
void LoadWowShadows(RenderSettings& settings, const ini::IniMap& ini);
void SaveWowShadows(const RenderSettings& settings, ini::IniMap& ini);

/// Where World of Warcraft models stand: the map and the position in game yards.
/// A missing or unreadable key keeps its value.
void LoadWowZonePlace(RenderSettings& settings, const ini::IniMap& ini);
void SaveWowZonePlace(const RenderSettings& settings, ini::IniMap& ini);

/// The player's state the World of Warcraft zone light is picked by: dead, the
/// weather, the camera under water. A missing or unreadable key keeps its value.
void LoadWowPlayerState(RenderSettings& settings, const ini::IniMap& ini);
void SaveWowPlayerState(const RenderSettings& settings, ini::IniMap& ini);

} // namespace whiteout::flakes::settings
