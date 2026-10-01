#pragma once

// ============================================================================
// World of Warcraft 12.1's shadow map (M2_FLAGS_RE.md §5.1f, §5.1h): its
// settings, the Shadow Quality presets that set them, the cascades
// (`CSM_ComputeCascades` 0x1419DC290), which 12.1 fits in yards, and the
// mask's constants.
// ============================================================================

#include "gfx/gfx_pipeline_types.h"
#include "renderer/profiles/wow/wow_zone_light.h"
#include "renderer/render_settings.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <functional>
#include <span>

namespace whiteout::flakes::renderer::profiles::wow {

using WowShadowSettings = RenderSettings::WowShadows;

/// @brief The Shadow Quality dropdown: Low, Fair, Good, High, Ultra, Ultra High.
inline constexpr u32 kWowShadowQualityCount = 6;
/// @brief Ultra, which the viewer starts at (WOW_LIGHT_PLAN.md decision 1).
inline constexpr u32 kWowShadowQualityUltra = 4;

/// @brief Dropdown entry @p quality's preset (`GraphicsPreset_UIValueToLevel`
///        0x141A7D7D0 over the rows at `off_1439F3B80`), with shadow mapping on.
///        Past the end, Ultra High.
WowShadowSettings WowShadowQuality(u32 quality);

/// @brief The dropdown entry whose preset @p s is, or -1 for a tuple none has.
///        `useShadowMapping` is not part of the preset.
i32 WowShadowQualityOf(const WowShadowSettings& s);

/// @brief `GfxSettings_ShadowsEnabled` 0x1419BB5B0: a mode above 0 with shadow
///        mapping on.
bool WowShadowsEnabled(const WowShadowSettings& s);

/// @brief The SSAO dropdown: Off, Low, Good, High, Ultra.
inline constexpr u32 kWowSsaoLevelCount = 5;

/// @brief ASSAO's quality for `SSAO` 1-4 (`SSAO_CreateForDevice` 0x14355C5F0):
///        -1, 0, 1 and 3, the adaptive one. Past 4, 3.
i32 WowAssaoQuality(u32 ssao);

/// @brief `WorldRender_Setup`'s gate: AO runs only while the shadows do, with
///        `SSAO` above 0.
bool WowAoEnabled(const WowShadowSettings& shadows, u32 ssao);

/// @brief The camera the cascades fit.
struct WowShadowView {
    Matrix44f view = Matrix44f::identity(); ///< world → view (look_at_rh), renderer units
    f32 tanHalfFovY = 1.0f;
    f32 aspect = 1.0f;
    f32 nearYd = 0.1f;      ///< the camera's near plane
    f32 farYd = 1000.0f;    ///< 12.1's far clip
    f32 unitsPerYard = 1.0f; ///< the profile's world scale
};

inline constexpr u32 kWowMaxCascades = 4;

/// @brief One layer of the map. Positions are in yards, save `worldToClip`.
struct WowCascade {
    f32 nearYd = 0.0f;
    f32 farYd = 0.0f;
    Vector3f centre = {0.0f, 0.0f, 0.0f};
    f32 radius = 0.0f;
    Matrix44f lightView = Matrix44f::identity();  ///< look_at_lh from centre − r·L, +Z up
    Matrix44f projection = Matrix44f::identity(); ///< the ortho, snapped to texels
    /// World in renderer units → the layer's clip space, for drawing casters.
    Matrix44f worldToClip = Matrix44f::identity();
    /// The slice's corners through the look and the ortho: their bounds.
    Vector3f ndcMin = {0.0f, 0.0f, 0.0f};
    Vector3f ndcMax = {0.0f, 0.0f, 0.0f};
    /// The extended frustum casters are gathered by (`ShadowCasters_Gather`
    /// 0x141B6FE9C), in the look's yards: x/y the slice's bounds, depth from
    /// r − 2·r_last to 2r, so casters behind the light's eye pancake.
    Vector3f casterMin = {0.0f, 0.0f, 0.0f};
    Vector3f casterMax = {0.0f, 0.0f, 0.0f};
};

/// @brief The frame's cascades. The interior layer follows the view cascades
///        and copies cascade 0 (0x1419DCE42).
struct WowCascades {
    Vector3f light = {0.0f, 0.0f, -1.0f}; ///< WowShadowLight
    u32 count = 0;                        ///< view cascades
    std::array<WowCascade, kWowMaxCascades + 1> layer{};
};

/// @brief Cascade @p i's far split: `min(26.666666·i³ − 40·i² + 53.333332·i + 20,
///        far)`, 20, 60, 180 and 540 yards.
f32 WowCascadeSplit(u32 i, f32 farYd);

/// @brief `CSM_BoundingRadius16th` 0x1419DBFB0's rounding: up to the next 1/16.
f32 WowRoundRadius16th(f32 radius);

/// @brief Whether a world box in yards touches @p c's caster volume
///        (`CFrustum_TestAABB`, with its 7/360 yd slack).
bool WowCascadeTouches(const WowCascade& c, const Vector3f& lo, const Vector3f& hi);

/// @brief The direction the cascades look along (`CSM_Update` 0x1419DD4A6):
///        `normalize(L.x, L.y, max(3·L.z, −1.2))` of the sun's.
Vector3f WowShadowLight(const Vector3f& sunDirection);

/// @brief 12.1's cascades for @p view, the sun @p sunDirection (game axes, the
///        way the light travels) and @p settings' count, overlap and size.
WowCascades WowComputeCascades(const WowShadowView& view, const Vector3f& sunDirection,
                               const WowShadowSettings& settings);

// ---- The casters (M2_FLAGS_RE.md §5.1h) ----------------------------------------

/// @brief `pixel/shadowmask`'s cb1 (`CSM_BuildShaderConstants` 0x1419DD200 and
///        `ShadowMask_Prepare` 0x1419DB4F0), row for row:
///        - per layer j, rows 6j..6j+3 the view → shadow matrix's columns, 6j+4
///          its UV bounds (x0, y0, x1, y1), 6j+5 (split, radius);
///        - [30..45] the PCF taps over the size; [46] (layers, interior) as
///          ints; [47] (AO, ray-traced, blend); [48].x the taps as an int; [49]
///          the light in view space.
struct WowShadowMaskBlock {
    std::array<Vector4f, 50> row{};
};

/// @brief The block for @p cascades seen through @p view (world → the viewer's
///        view, in renderer units). Its matrices and light take 12.1's view
///        space, +z forward and in yards.
WowShadowMaskBlock WowBuildShadowMaskBlock(const WowCascades& cascades,
                                           const WowShadowSettings& settings, const Matrix44f& view,
                                           f32 unitsPerYard, bool ambientOcclusion);

/// @brief The mask's cb2 (`WorldShadow_GetCloudShadowParams` 0x141A95740) and
///        which cloud layer each of its three textures shows, null for black.
struct WowCloudBlock {
    std::array<Vector4f, 5> row{};
    std::array<const WowCloudLayer*, 3> layer{};
};

/// @brief The block for @p clouds under shadow mode @p shadowMode: below 2 no
///        clouds, rows 2-4 (0, 1, 0, 0). From 2, rows 0-1 take 12.1's view
///        (yards, +z forward) to the game's x and y, the viewer's world standing
///        at @p place; each of the first 3 layers is (intensity, 1/max(scale,
///        1), offset) once @p loaded, else (1, 1, 0, 0) over black.
WowCloudBlock WowBuildCloudBlock(std::span<const WowCloudLayer> clouds, u32 shadowMode, const Matrix44f& view,
                                 f32 unitsPerYard, const Vector2f& place,
                                 const std::function<bool(const WowCloudLayer&)>& loaded);

/// @brief Whether a shadow batch of alpha @p alpha casts (0x1418D4DD5): above
///        1/255 under `flags2 & 4`, else above 0.55.
bool WowCasterCasts(f32 alpha, u8 flags2);

/// @brief Whether a caster of model fade @p fade draws dithered: below 0.999.
bool WowCasterFading(f32 fade);

/// @brief Whether a shadow batch alpha-tests its texture: `flags2 & 2` clear.
bool WowCasterAlphaTest(u8 flags2);

/// @brief The faces a caster culls (0x143542D42): front, or none under
///        `flags2 & 1`; a mirrored model culls back, and front under `flags2 & 1`.
gfx::CullMode WowCasterCull(u8 flags2, bool mirrored);

} // namespace whiteout::flakes::renderer::profiles::wow
