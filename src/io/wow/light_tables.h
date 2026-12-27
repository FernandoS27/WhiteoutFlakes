#pragma once

// ============================================================================
// Light / LightParams / LightData / SSAOSettings / ZoneLight → the zone light
// 12.1 lights every model by, and LightWorldShadow / WorldShadow → its clouds.
//
// A map's `Light` rows name up to eight `LightParams` slots (0 normal, 1
// underwater, 4 ghost, the rest weather); each params id owns `LightData` keys
// over the day. Layouts from the client's metas (Light 0x143BC7190, LightParams
// 0x143BC75F0, LightData 0x143BC79C0, SSAOSettings 0x143BC42D0). Only what the
// model light, its fog and the AO read is kept. See M2_FLAGS_RE.md §5.1e, §5.1f.
//
// The field numbers here are 12.1.0's. 12.1.7 moved those of LightData, of Map
// and of AreaTable; the reader takes either.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::io::wow {

/// One `Light` row.
struct LightRow {
    u32 id = 0;
    Vector3f gameCoords = {0.0f, 0.0f, 0.0f};
    f32 falloffStart = 0.0f;
    f32 falloffEnd = 0.0f;
    i32 continentId = 0;
    u16 paramsId[8] = {};
};

/// One `LightParams` row.
struct LightParamsRow {
    u32 id = 0;
    Vector3f overrideCelestialSphere = {0.0f, 0.0f, 0.0f}; ///< field 0: the sky bodies' direction under Flags 0x20
    Vector3f overrideSunPosition = {0.0f, 0.0f, 0.0f};
    f32 glow = 0.0f;
    i32 flags = 0;
    f32 sunPolarDeg = 0.0f;
    f32 sunAzimuthDeg = 0.0f;
    f32 sunAttenuationStart = 0.0f;
    f32 sunAttenuationEnd = 0.0f;
    u32 ssaoSettingsId = 0;
    /// Fields 6-9: WaterShallowAlpha, WaterDeepAlpha, OceanShallowAlpha,
    /// OceanDeepAlpha, the liquid surfaces' opacities.
    std::array<f32, 4> waterAlpha{};
};

/// One `SSAOSettings` row: fields 3-7. Fields 0-2 have no reader in 12.1.
struct SsaoSettingsRow {
    u32 id = 0;
    f32 radius = 0.0f;
    f32 shadowMult = 0.0f;
    f32 shadowPower = 0.0f;
    f32 shadowClamp = 0.0f;
    f32 k = 0.0f; ///< the AO's weight on the point lights
};

/// One `ZoneLight` polygon (`DayNight_LoadZoneLights` 0x143489EA0): its
/// `ZoneLightPoint` ring in PointOrder, and the height band it covers. The
/// client walks a ring from its point at PointOrder = count and never reaches a
/// ring without one; a ring whose last point is not there loads empty (every
/// 12.1 ring runs 1 to count).
struct ZoneLightRow {
    u32 id = 0;
    i32 mapId = 0;
    u32 lightId = 0;
    i32 flags = 0;
    f32 zMin = 0.0f;
    f32 zMax = 0.0f;
    std::vector<Vector2f> points; ///< game x, y
};

/// One `LiquidType` row's light (`DayNight_SetColors` 0x14347E9A0): how deep
/// the darkening reaches, how much it takes from the fog, the ambient and the
/// direct light (fields 6-9), and a `LightParams` row that replaces the
/// underwater light (field 10, 0 for none).
struct LiquidTypeRow {
    u32 id = 0;
    f32 maxDarkenDepth = 0.0f;
    f32 fogDarken = 0.0f;
    f32 ambientDarken = 0.0f;
    f32 directDarken = 0.0f;
    u16 lightParamsId = 0;
    u32 flags = 0; ///< field 2: 0x20, 0x40 and 0x100 steer the WMO fog merge
    // What a liquid surface draws with (`Liquid_CMaterialSettings_Init`
    // 0x14352AC50, WMO_RENDER_RE.md part 7 §1).
    u8 materialId = 0;                   ///< field 14: LiquidMaterial's id
    std::array<std::string, 6> textures; ///< field 1, for a type without LiquidTypeXTexture rows
    std::array<u8, 6> frameCounts{};     ///< field 16
    std::array<u32, 3> colors{};         ///< field 17
    std::array<f32, 18> floats{};        ///< field 18: the 18 of its 38 the client reads
    std::array<u32, 4> ints{};           ///< field 19: [0] the depth curve, [1] the frame period (ms)
    std::array<f32, 4> coefficients{};   ///< field 20
    /// LiquidTypeXTexture's rows in OrderIndex order, dealt out a slot at a
    /// time, `max(frameCounts[i], 1)` each: FileDataIDs, 0 for a procedural row.
    std::array<std::vector<u32>, 6> slotFiles;
    bool hasTextureRows = false;
    /// The procedural depth texture a row's Type names: 0 ocean, 1 river,
    /// 2 WMO water; −1 none.
    i32 depthTexture = -1;
    i32 materialFlags = 0; ///< LiquidMaterial field 0: 1 the transparent list
    i32 lvf = 0;           ///< LiquidMaterial field 1
};

/// One `GroundEffectDoodad` row: a detail doodad kind as the draw reads it
/// (RE_DETAIL_DOODAD_DRAW §7.1).
struct GroundEffectDoodadRow {
    u32 modelFileId = 0; ///< field 0
    u32 flags = 0;       ///< field 1: bit 0 aligns an instance to its triangle
    f32 sway = 0.0f;     ///< field 2: the wind's amplitude
    f32 bend = 0.0f;     ///< field 3: the push's bend weight
    f32 minScale = 1.0f; ///< fields 4-5
    f32 maxScale = 1.0f;
    f32 yawMin = 0.0f; ///< fields 6-7, degrees
    f32 yawMax = 0.0f;
    u32 colorRamp = 0; ///< field 8: a TerrainColorGradingRamp, 0 for none
};

/// One `TerrainColorGradingRamp` row: the distances a detail doodad's colour
/// grading runs between, its 32³ LUT and its distance ramp.
struct ColorGradingRampRow {
    i32 nearDistance = 0;
    i32 farDistance = 0;
    u32 lutFileId = 0;
    u32 rampFileId = 0;
};

/// One `AreaTable` row's part in the character light (`CGWorldFrame_UpdateDayNight`
/// 0x141B9ECE0): its parent (field 3), its AmbientMultiplier (field 14) and its
/// first Flags word (field 21).
struct AreaRow {
    u32 id = 0;
    u16 parentAreaId = 0;
    f32 ambientMultiplier = 0.0f;
    u32 flags = 0;
};

/// One `WorldShadow` row (meta 0x143BC7F70): a cloud layer's look.
struct WorldShadowRow {
    u32 id = 0;
    Vector2f speed = {0.0f, 0.0f}; ///< yards a second (field 0)
    u32 textureFileId = 0;         ///< field 1
    i32 scale = 0;                 ///< yards the texture spans (field 2)
    f32 intensity = 0.0f;          ///< field 3
};

/// One `LightWorldShadow` row (meta 0x143BC8AE0): the `WorldShadow` a params
/// id shows from a `LightData` key's time.
struct LightWorldShadowKey {
    u32 worldShadowId = 0;
    i32 time = -1; ///< the `LightData` row's, in half-minutes; -1 without the row
};

/// One `LightData` key. Colours stay `0x00RRGGBB`, as the client lerps them.
struct LightDataRow {
    u32 id = 0;
    u16 paramsId = 0;
    u16 time = 0; ///< Half-minutes, 0..2879.
    u32 direct = 0;
    u32 ambient = 0;
    u32 skyFog = 0;
    u32 sun = 0;
    u32 horizon = 0;
    u32 ground = 0;
    /// Fields 15-18: OceanClose, OceanFar, RiverClose, RiverFar.
    std::array<u32, 4> water{};
    // Fog.
    f32 fogEnd = 0.0f;
    f32 fogScaler = 0.0f;
    f32 fogDensity = 0.0f;
    f32 fogHeight = 0.0f;
    f32 fogHeightScaler = 0.0f;
    f32 fogHeightDensity = 0.0f;
    f32 fogZScalar = 0.0f;
    f32 mainFogStartDist = 0.0f;
    f32 mainFogEndDist = 0.0f;
    f32 sunFogAngle = 0.0f;
    u32 endFogColor = 0;
    f32 endFogColorDistance = 0.0f;
    f32 fogStartOffset = 0.0f;
    u32 sunFogColor = 0;
    f32 sunFogStrength = 0.0f;
    u32 fogHeightColor = 0;
    u32 endFogHeightColor = 0;
    f32 field43 = 0.0f;
    Vector4f fogHeightCoefficients = {0.0f, 0.0f, 0.0f, 0.0f};
    Vector4f mainFogCoefficients = {0.0f, 0.0f, 0.0f, 0.0f};
    Vector4f heightDensityFogCoefficients = {0.0f, 0.0f, 0.0f, 0.0f};
};

/// The tables, parsed. `SSAOSettings` and the zone polygons are optional: a
/// zone without an SSAO row keeps the AO's defaults, and a map without
/// polygons blends its area lights alone.
class LightTables {
public:
    bool Load(IContentProvider& provider);

    bool Loaded() const noexcept {
        return loaded_;
    }

    const std::vector<LightRow>& Lights() const noexcept {
        return lights_;
    }
    const std::vector<ZoneLightRow>& ZoneLights() const noexcept {
        return zoneLights_;
    }
    const LightRow* FindLight(u32 id) const;
    const LightParamsRow* FindParams(u32 id) const;
    const SsaoSettingsRow* FindSsao(u32 id) const;
    const LiquidTypeRow* FindLiquidType(u32 id) const;
    const AreaRow* FindArea(u32 id) const;
    const GroundEffectDoodadRow* FindGroundEffectDoodad(u32 id) const;
    const ColorGradingRampRow* FindColorGradingRamp(u32 id) const;
    /// `WmoMaxScale`'s row for the root @p wmoFileId: the density its detail
    /// doodads are capped to.
    std::optional<f32> WmoMaxScale(u32 wmoFileId) const;

    /// @p paramsId's keys, sorted by time as the client's parent index sorts
    /// them: the file does not keep them in order.
    std::span<const LightDataRow> Keys(u32 paramsId) const;

    /// @p paramsId's cloud keys in file order: their meta has no sort, so the
    /// client's parent index keeps the rows' order, which is not by time.
    std::span<const LightWorldShadowKey> WorldShadowKeys(u32 paramsId) const;
    const WorldShadowRow* FindWorldShadow(u32 id) const;

    /// The map's global light: its row at the origin, the last one when there
    /// are several, else `Light` 1 (`DayNight_LightLoad`).
    u32 GlobalLightFor(i32 continentId) const;

    /// `Map.Flags[1]` bit 27 clear: the map blends its ZoneLight polygons in
    /// groups of equal Flags (`CWorldScene_UpdateDayNight` 0x141A9027F). A map
    /// without a row, or without the table, blends them one by one.
    bool GroupsZoneLights(i32 mapId) const {
        return groupedZoneMaps_.count(mapId) != 0;
    }

    /// `Map.Flags[2]` bit 1, the DayNight's +4: the underwater fog keeps its
    /// density, which is otherwise doubled (`DayNight_BuildFogInfos`).
    bool KeepsUnderwaterFogDensity(i32 mapId) const {
        return singleUnderwaterFogMaps_.count(mapId) != 0;
    }

private:
    bool loaded_ = false;
    std::vector<LightRow> lights_;
    std::unordered_map<u32, LightParamsRow> params_;
    std::unordered_map<u32, SsaoSettingsRow> ssao_;
    std::vector<ZoneLightRow> zoneLights_;
    std::unordered_set<i32> groupedZoneMaps_;
    std::unordered_set<i32> singleUnderwaterFogMaps_;
    std::unordered_map<u32, LiquidTypeRow> liquidTypes_;
    std::unordered_map<u32, AreaRow> areas_;
    std::unordered_map<u32, GroundEffectDoodadRow> groundEffectDoodads_;
    std::unordered_map<u32, ColorGradingRampRow> colorRamps_;
    std::unordered_map<u32, f32> wmoMaxScales_;
    std::unordered_map<u32, WorldShadowRow> worldShadows_;
    // The cloud keys, grouped by params id in file order.
    std::vector<LightWorldShadowKey> worldShadowKeys_;
    std::unordered_map<u32, std::pair<usize, usize>> worldShadowKeyRange_;
    // Every key, grouped by params id and sorted by time within a group.
    std::vector<LightDataRow> keys_;
    std::unordered_map<u32, std::pair<usize, usize>> keyRange_;
};

} // namespace whiteout::flakes::io::wow
