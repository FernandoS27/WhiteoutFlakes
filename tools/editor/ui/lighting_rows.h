#pragma once

// ============================================================================
// The settings that light the view, a row or a few each. A game's Settings
// page and the viewport bar's Shading ▸ Lighting draw them from here, so both
// write the same setting the same way. A row answers true when it changed
// something; saving that is the caller's.
// ============================================================================

#include <array>
#include <optional>

namespace whiteout::flakes::renderer {
class RenderService;
class RenderSettings;
class SceneManager;
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes::ui {

/// `LightingMode`'s names, in its order.
inline constexpr std::array<const char*, 3> kLightingModeKeys = {"lighting.ingame", "lighting.glue",
                                                                 "lighting.dynamic"};

/// Whether @p scene is drawn through a tone map, which is what reads the
/// exposure: World of Warcraft, Diablo III and classic Warcraft III are not.
bool TakesExposure(renderer::RenderService& service, const renderer::SceneManager& scene);

// ---- Warcraft III ----
/// The time of day, and whether it runs.
bool Wc3TimeOfDayRows(renderer::RenderService& service);
/// Reforged's environment maps.
bool Wc3IblRow(renderer::RenderSettings& render);
/// The sun's cascades, which only the Reforged frame reads.
bool Wc3ShadowRow(renderer::RenderService& service);
/// What makes the Reforged frame's ambient occlusion, and ASSAO's own option.
bool Wc3AoRows(renderer::RenderSettings& render);
/// The day and night rig, and the mod layer it is read from.
bool Wc3LightRigRows(renderer::RenderService& service);

// ---- StarCraft II and Heroes of the Storm ----
/// Each game's tileset light, or the one game's: @p only is true for Heroes.
bool Sc2TilesetRows(renderer::RenderService& service, std::optional<bool> only = {});

// ---- Diablo III and Diablo IV ----
/// The weather a scene is lit by, from the install's own.
bool D3WeatherRow(renderer::RenderService& service);
/// The same, and the time of day its lights are read at.
bool D4WeatherRows(renderer::RenderService& service);

// ---- World of Warcraft ----
bool WowShadowRow(renderer::RenderSettings& render);
bool WowSsaoRow(renderer::RenderSettings& render);
/// Where the models stand, when, and in what weather: what its light comes from.
bool WowLightRows(renderer::RenderService& service);

} // namespace whiteout::flakes::ui
