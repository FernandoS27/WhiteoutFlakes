#pragma once

// ============================================================================
// The zone light 12.1 lights a model by (`DayNight_DoAreaLights` 0x143472350):
// at a map and a position, the map's global light, its ZoneLight polygons and
// the area lights within reach, each a `Light` row's `LightParams` slot at a
// time of day (`DayNight_CalcColors` 0x14346DAD0), blended per byte; and the
// sun for that time (`DayNight_SetDirection` 0x14347FE50). The viewer has no
// player, so the host picks the map and the position. See M2_FLAGS_RE.md
// §5.1e, §5.1f.
// ============================================================================

#include "io/wow/light_tables.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <array>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::profiles::wow {

/// The colours `DayNight_CalcColors` interpolates, still packed `0x00RRGGBB`.
struct WowZoneColors {
    u32 ambient = 0;
    u32 horizon = 0;
    u32 ground = 0;
    u32 direct = 0;
    u32 sun = 0;
    std::array<u32, 4> water{}; ///< OceanClose, OceanFar, RiverClose, RiverFar
};

/// The zone's fog, as `DayNight_CalcColors` leaves it (its CurrentFog and the
/// fog colours of its CurrentLight): distances in yards, colours byte / 255.
struct WowZoneFog {
    f32 scaler = 0.0f; ///< the start, as a fraction of the far clip
    f32 density = 0.9f;
    f32 startOffset = 0.0f;
    f32 height = 0.0f;
    f32 heightScaler = 0.0f;
    f32 heightDensity = 0.0f;
    f32 zScalar = 0.0f; ///< the height band the distance ignores
    f32 mainStart = 0.0f;
    f32 mainEnd = 0.0f;
    f32 endColorDistance = 0.0f;
    /// CurrentFog+92: neither key authors an EndFogColorDistance. A blend then
    /// leaves this layer's distance out, and an accumulator without one takes
    /// the next authored layer's outright.
    bool endColorDistanceUnset = false;
    /// 1 for the pure exponential, 0 when the coefficient curves are authored.
    f32 mix = 1.0f;
    Vector4f heightCoefficients = {0.0f, 0.0f, 0.0f, 0.0f};
    Vector4f mainCoefficients = {0.0f, 0.0f, 0.0f, 0.0f};
    Vector4f heightDensityCoefficients = {0.0f, 0.0f, 0.0f, 0.0f};
    Vector3f skyFog = {0.0f, 0.0f, 0.0f};
    Vector3f endFog = {0.0f, 0.0f, 0.0f};
    Vector3f sunFog = {0.0f, 0.0f, 0.0f};
    Vector3f heightFog = {0.0f, 0.0f, 0.0f};
    Vector3f endHeightFog = {0.0f, 0.0f, 0.0f};
    f32 sunFogAngle = 1.0f;
    /// The sun's in-scatter weight (CurrentLight+180): 0 when neither key has a
    /// SunFogColor, the share of the one that has, 1 when both have; the day's
    /// ramp (WowSunFogRamp) follows the blend.
    f32 sunFogWeight = 0.0f;
    /// SunFogStrength (field 39) of the keys with a SunFogColor.
    f32 sunFogStrength = 0.0f;
    /// LightData field 43, lerped: what a model's AFRA scale multiplies into its
    /// fog strength (WowFogStrength).
    f32 modelFogScale = 1.0f;
    /// The info's start and end in yards once a WMO fog merge set them
    /// (MergeWmoFog); otherwise the record takes `scaler·min(far, 3000)` and
    /// the far clip.
    bool rangeSet = false;
    f32 start = 0.0f;
    f32 end = 0.0f;
    /// What reg0.z's and reg4.x's densities are scaled by per yard.
    f32 densityPerYard = 0.0005f;
    /// reg7.x when the info carries its own in-scatter (the interior record);
    /// else the light's.
    std::optional<f32> sunInScatter;
};

/// One entry of `DayNight_DoAreaLights`' fog list: a layer's own fog, its
/// colours the blended light's, and its share of the model's fog.
struct WowZoneFogLayer {
    WowZoneFog fog;
    f32 weight = 1.0f;
};

/// The records the model programs sum (12.1's cb5 records 1-4).
inline constexpr u32 kWowFogLayers = 4;

/// One cloud layer a light carries (CurrentLight+1092, 24 bytes): its
/// `WorldShadow` look at the time of day, keyed by the `LightParams` id.
struct WowWorldShadow {
    u32 key = 0; ///< 0 is an empty slot
    u32 textureFileId = 0;
    f32 intensity = 0.0f;
    f32 scale = 1.0f;
    Vector2f speed = {0.0f, 0.0f};
};

/// The cloud slots a blended light has (`DayNight_BlendOutputs` 0x143470B80).
inline constexpr u32 kWowWorldShadows = 8;

/// What reaches the model: the colours as floats (byte / 255, no gamma) and the
/// sun.
struct WowZoneLight {
    Vector3f ambient = {0.0f, 0.0f, 0.0f};
    Vector3f horizon = {0.0f, 0.0f, 0.0f};
    Vector3f ground = {0.0f, 0.0f, 0.0f};
    Vector3f direct = {0.0f, 0.0f, 0.0f};
    /// The direction the light travels, in game (and model) axes, NOT unit
    /// length: models take it raw.
    Vector3f sunDirection = {0.0f, 0.0f, -1.0f};
    /// `LightParams.Flags & 0x100`: a sun with a position and a falloff. The
    /// position is in yards from the model, which stands at the row's position.
    bool sunPositional = false;
    Vector3f sunPosition = {0.0f, 0.0f, 0.0f};
    f32 sunAttenuationStart = 0.0f;
    f32 sunAttenuationEnd = 0.0f;
    /// The fog, and the game height the model stands at, which its height
    /// plane measures from.
    bool hasFog = false;
    WowZoneFog fog;
    f32 gameZ = 0.0f;
    /// The fog list, strongest first: what the model, decal and projected
    /// programs sum. `fog` is the blend of them all, the particles' record.
    std::array<WowZoneFogLayer, kWowFogLayers> fogLayers{};
    u32 fogLayerCount = 0;
    /// The underwater record's density doubling (`DayNight_BuildFogInfos`): 2
    /// but on a map that keeps it; 1 above water.
    f32 fogDensityScale = 1.0f;
    /// The character ambient multiplier a unit's three ambients take
    /// (`MapEntity_SelectLights` 0x141AFCA70, WowCharacterAmbient).
    f32 characterAmbient = 1.0f;
    /// The outside light's cloud layers, filled from slot 0 up; underwater too.
    std::array<WowWorldShadow, kWowWorldShadows> worldShadows{};
    /// CurrentLight+228 bit 0: the sun is measured. `LightParams` Flags 0x4
    /// clears it.
    bool sunVisible = true;
    /// The sky bodies' override (`LightParams` Flags 0x20, field 0): by day the
    /// sun body's direction moves to @ref celestialSphere, keeping
    /// @ref celestialWeight of its own (WowSunBodyDirection).
    bool celestialOverride = false;
    Vector3f celestialSphere = {0.0f, 0.0f, 0.0f};
    f32 celestialWeight = 1.0f;
    /// The outdoor records' `reg7.x`, the sun's in-scatter (WowSunInScatter),
    /// which the host sets from the sun's visibility: 0 until then, and under water.
    f32 sunInScatter = 0.0f;
    /// `LightParams.SsaoSettingsID`'s row (`DayNight_CalcColors`): when there
    /// is one, its radius, multiplier, power and clamp replace the `assao*`
    /// CVars'. `ssaoK` is the AO's weight on the point lights, `cb8[8].z`: 0
    /// without a row, and a value outside [0, 1] is not taken.
    bool hasSsao = false;
    f32 ssaoRadius = 0.0f;
    f32 ssaoShadowMult = 0.0f;
    f32 ssaoShadowPower = 0.0f;
    f32 ssaoShadowClamp = 0.0f;
    f32 ssaoK = 0.0f;
    /// 12.1's cb5 record 0 (6 under water), which interior doodads and a
    /// WMO's interior-fog batches take: the zone's fog merged with the camera
    /// WMO's (MergeWmoFog).
    WowZoneFog interiorFog;
    /// The liquid surfaces' colours (LightData 15-18: OceanClose, OceanFar,
    /// RiverClose, RiverFar), byte / 255, and their opacities (LightParams
    /// 6-9: WaterShallow, WaterDeep, OceanShallow, OceanDeep).
    std::array<Vector3f, 4> waterColor{};
    /// LightData's SunColor (field 10), byte / 255: the liquids' specular.
    Vector3f sunColor = {0.0f, 0.0f, 0.0f};
    std::array<f32, 4> waterAlpha{0.5f, 1.0f, 0.75f, 1.0f};
    /// DN+768: how far the WMO fog has taken over, 0 at its portal and 1 from
    /// 25 yd in; the WMO skybox's weight.
    f32 wmoFogWeight = 0.0f;
};

/// What 12.1 picks the light by that the viewer has no world for
/// (`DayNight_Update`, `DayNight_SetColors` 0x14347E9A0); the host sets it.
struct WowZoneConditions {
    /// Dead: `LightParams` slot 4 instead of 0, and no storm.
    bool ghost = false;
    /// The weather row's light kind (`Weather` field 1: 0 the storm's slot, 1
    /// none) and its intensity; the storm is min(4·intensity, 1). A settled
    /// weather, which leaves no crossfade.
    u8 weather = 1;
    f32 weatherIntensity = 0.0f;
    /// The camera in liquid: the underwater light (slot 1) and its one fog
    /// record, darkened by the depth in yards through the `LiquidType` row.
    bool underwater = false;
    u32 liquidType = 0;
    f32 liquidDepth = 0.0f;
    /// The `AreaTable` row the player stands in, which sets the character
    /// ambient multiplier; 0 for none, which leaves it where it is.
    u32 areaId = 0;
};

/// A cloud layer 12.1 keeps from frame to frame (`DayNight::WorldShadow`,
/// DNWorldShadow.cpp), made when the outside light first names its key.
struct WowCloudLayer {
    u32 key = 0;
    u32 textureFileId = 0;
    u32 texture = 0; ///< the host's handle (WowCloudTextures); 0 for none
    std::shared_ptr<const void> held; ///< what keeps it loaded
    f32 target = 0.0f;
    f32 scale = 1.0f;
    Vector2f speed = {0.0f, 0.0f};
    Vector2f offset = {0.0f, 0.0f}; ///< yards, from the camera's x, y when made
    f32 intensity = 0.0f;           ///< what the mask reads
    i32 keepalive = 60;             ///< frames
};

/// What 12.1 carries from frame to frame: the underwater darkening's spring
/// (the DayNight's +8552, `sub_14367FE20`), the character ambient multiplier
/// (`dword_1443B3EF8`, `CGWorldFrame_UpdateDayNight` 0x141B9ECE0) and the cloud
/// layers in the order they were made (the DayNight's +8624).
struct WowZoneState {
    Vector4f darkening = {0.0f, 0.0f, 0.0f, 0.0f}; ///< depth factor, fog, ambient, direct intensity
    Vector4f darkeningVelocity = {0.0f, 0.0f, 0.0f, 0.0f};
    f32 characterAmbient = 1.0f;
    std::vector<WowCloudLayer> clouds;
    /// The sun's visibility (its celestial's +192, WowStepSunVisibility), and
    /// the host's latest measure of it (WowSunQuad).
    f32 sunVisibility = 0.0f;
    f32 sunVisibilityRaw = 0.0f;
    /// The WMO fog merge's carried fields, above water [0] and under it [1]
    /// (MergeWmoFog): what the WMO info never writes, overwritten by a liquid
    /// veto, and the interior record's end-height colour, frozen while it
    /// blends. 12.1 builds both pairs each frame; the one not lit here waits.
    struct WmoFogCarry {
        f32 sunFogAngle = 0.0f;
        f32 sunInScatter = 0.0f;
        Vector4f heightCoefficients = {0.0f, 0.0f, 1.0f, 0.0f};
        std::optional<Vector3f> endHeightFog;
    };
    std::array<WmoFogCarry, 2> wmoFog{};
    /// The detail doodads' sway phase (`sub_141AB7B90`): advanced at speed 1
    /// with no weather wind, wrapped at 10π.
    f32 detailWindPhase = 0.0f;
    /// The clock the WMO view cull fades doodads on, in seconds: unpaused, so
    /// a doodad the camera comes near still fades in while playback stands.
    f64 viewCullClock = 0.0;
};

/// A cloud layer's texture: its handle, 0 for none, and what keeps it, let go
/// with the layer.
struct WowCloudTexture {
    u32 handle = 0;
    std::shared_ptr<const void> held;
};

/// The host's side of the cloud layers' textures.
class WowCloudTextures {
public:
    virtual ~WowCloudTextures() = default;
    /// @p fileId's texture, which may still be loading.
    virtual WowCloudTexture Acquire(u32 fileId) = 0;
    virtual bool Loaded(u32 texture) const = 0;
};

/// One frame of the cloud layers (`sub_14347DCB0`, then
/// `DayNight_UpdateWorldShadows` 0x14347E1B0), from @p entries, the outside
/// light's slots, with the camera at @p camera (game yards):
/// - each entry up to the first empty slot refreshes its layer's target, scale
///   and speed, keeps it 60 frames more and scrolls it by `speed·dt`; a new key
///   makes a layer at the camera, at intensity 0;
/// - a layer no entry refreshed has target 0, and goes after 60 frames;
/// - the first 3 in the list, gone ones counted, chase their target at 0.5 a
///   second once their texture has loaded, and scroll again; the rest are 0.
/// Without @p textures a layer holds none and counts as loaded.
void WowStepCloudLayers(WowZoneState& state, std::span<const WowWorldShadow, kWowWorldShadows> entries,
                        const Vector2f& camera, f32 dt, WowCloudTextures* textures);

/// World of Warcraft's far clip in yards, the `farclip` default; the fog's end.
inline constexpr f32 kWowFarClip = 1000.0f;

/// `CGWorldFrame_UpdateDayNight`'s stored time: `(int)(tod·10000 + 0.5)·0.0001`.
f32 WowQuantizeTimeOfDay(f32 tod);

/// `CMath_CosApprox` / `CMath_SinApprox` (0x143680600 / 0x143680980): the
/// client's cubic approximations, not libm.
f32 WowCosApprox(f32 x);
f32 WowSinApprox(f32 x);

/// The sun's polar and azimuth angles for @p tod (`DayNight_InterpTable` over
/// the two four-key tables at 0x144571F60 / 0x144571F40).
f32 WowSunPolar(f32 tod);
f32 WowSunAzimuth(f32 tod);

/// `(C(θ)S(φ), S(θ)S(φ), C(φ))`.
Vector3f WowSunDirection(f32 polar, f32 azimuth);

/// The in-scatter weight's day (`DayNight_SetPlanets`, the table at
/// 0x1445803B0): 0 before 06:30, 1 from 07:00 to 18:00, 0 after 18:30.
f32 WowSunFogRamp(f32 tod);

/// The sky's sun body (`DayNight_SetPlanets`): its direction from the camera in
/// game axes, unit length — polar 100° at 06:00, 5° from 11:55 to 12:05, 100°
/// at 19:00, azimuth 45° — and its size in yards, 2 at 06:30 and 18:30 and 1
/// from 07:15 to 17:45. It stands 12 yd from the camera.
Vector3f WowSunBodyDirection(f32 tod);
f32 WowSunBodySize(f32 tod);
inline constexpr f32 kWowSunBodyDistance = 12.0f;

/// The body's direction under @p light's override: from 06:00 to 21:30 the
/// table's direction lerps from the override's by the weight it keeps, then is
/// made unit length.
Vector3f WowSunBodyDirection(f32 tod, const WowZoneLight& light);

/// `SkyCelestial_Update`'s smoothing of the sun's visibility: @p s moves toward
/// @p raw by `(raw − s)·dt·1.25`, at most 0.25, and stays in [0, 1].
f32 WowStepSunVisibility(f32 s, f32 raw, f32 dt);

/// The outdoor records' `reg7.x` (`sub_14347CA00`): @p visibility × the
/// in-scatter weight × SunFogStrength, or the strength alone under a positional
/// sun.
f32 WowSunInScatter(const WowZoneLight& light, f32 visibility);

/// One params id's colours at @p tod (`DayNight_FindLightDataKeys` +
/// `DayNight_CalcColors`): the time-sorted key pair around `(int)(tod·2880)`,
/// wrapping last to first, each channel lerped as a byte and truncated;
/// horizon and ground fall back to ambient when they come out black.
WowZoneColors EvaluateWowZoneColors(std::span<const io::wow::LightDataRow> keys, f32 tod);

/// 12.1's fog record (`sub_1419C9440`, the pixel shader's cb5 record), in
/// yards: what `WowFogAt` in wow_light.slang reads. Register 2 is the height
/// plane as the model's game height less the fog's; register 7's sun
/// intensity is the light's `sunInScatter`.
struct WowFogRecord {
    Vector4f reg[14] = {};
};

/// 12.1's fog strength, `cb0[23].z` (`M2DrawCtx_GetFogStrength` 0x1418FE540):
/// 1 for a model without an AFRA chunk, else the zone's field 43 × the chunk's
/// first float. The shader thins the fog by it, 1 − (1 − f)·strength.
f32 WowFogStrength(const WowZoneFog& fog, std::optional<f32> afraScale);

/// @p light's fog as the record the world builds for its outdoor models, at a
/// far clip of @p farClip yards. Null (no fog) without @p light's fog.
WowFogRecord MakeWowFogRecord(const WowZoneLight& light, f32 farClip);

/// Records 1-4: one per fog layer, @p light's record with that layer's fog and
/// its share in reg[12].w. One record, the blended one, without a list.
struct WowFogRecords {
    std::array<WowFogRecord, kWowFogLayers> rec{};
    u32 count = 1;
};
WowFogRecords MakeWowFogRecords(const WowZoneLight& light, f32 farClip);

/// @p light's interior fog as its record (12.1's record 0, or 6 under water).
WowFogRecord MakeWowInteriorFogRecord(const WowZoneLight& light, f32 farClip);

/// The camera's WMO fog as the world hands it to the DayNight
/// (`CWorldScene_UpdateDayNight` 0x141A8FF70).
struct WowWmoFogView {
    bool valid = false;        ///< `CMapObj_QueryGroupFog` gave a fog (DN+2648)
    bool inInterior = false;   ///< a camera group without MOGP 0x48 (DN+2701)
    f32 portalDistance = 0.0f; ///< dPort, yards (DN+2704)
    u32 flags = 0;             ///< the fog's MFOG flags; 0x10 and 0x100 are read
    f32 end = 0.0f;
    f32 startScalar = 0.0f;
    u32 color = 0; ///< 0xAARRGGBB
    f32 underwaterEnd = 0.0f;
    f32 underwaterStartScalar = 0.0f;
    u32 underwaterColor = 0;
};

/// `DayNight_BuildFogInfos`' WMO stage (WMO_RENDER_RE.md part 5 §3) on @p light,
/// the outdoor light or, @p underwater, the underwater one, after its
/// in-scatter is set. Sets @p light's interior fog: the zone's blended toward
/// the WMO's by `min(dPort/25, 1)` while the camera is in an interior, else
/// the zone's own, at `(1 + t)·0.0005` a yard in an interior and 0.001
/// outside. In an interior the zone fog takes the blend's range, density,
/// and above water its height block and mix; its colours stay. @p liquid is
/// the camera's `LiquidType` row (@p liquidTypeId 0 for none), which can veto
/// the WMO fog. The fog list is never touched.
void MergeWmoFog(WowZoneLight& light, const WowWmoFogView& view, f32 farClip, bool underwater,
                 u32 liquidTypeId, const io::wow::LiquidTypeRow* liquid, bool keepsUnderwaterDensity,
                 i32 mapId, WowZoneState& state);

/// One params id's fog at @p tod: the same key pair as the colours, with
/// `DayNight_CalcColors`' per-key fallbacks, at a far clip of @p farClip yards.
WowZoneFog EvaluateWowZoneFog(std::span<const io::wow::LightDataRow> keys, f32 tod, f32 farClip);

/// @p paramsId's cloud layer at @p tod (`DayNight_FindLightWorldShadowKeys`
/// 0x143487E70, `DayNight_CalcColors`): the first pair of keys, in file order,
/// around `(int)(tod·2880)`, else the last and the first; intensity, scale and
/// speed lerped, the texture the first key's. Empty without keys, or where the
/// walk meets a key without its `LightData` row or the pair lacks a `WorldShadow`.
WowWorldShadow EvaluateWowWorldShadow(const io::wow::LightTables& tables, u32 paramsId, f32 tod);

/// What 12.1 lights by with no light data (`DayNight_SetLightColors`): white
/// ambient, no direct colour, the sun still following the clock.
WowZoneLight WowZoneLightWithoutData(f32 tod = 0.5f);

/// `DayNight_CalcColors`' SSAO half: @p row's overrides onto @p light, and its k
/// when it lies in [0, 1] (`DayNight_Update`). No row, no change.
void ApplyWowSsaoSettings(const io::wow::SsaoSettingsRow* row, WowZoneLight& light);

/// `DayNight_BlendOutputs` on one colour byte: the float lerp, truncated.
u8 WowBlendByte(u8 acc, u8 layer, f32 w);

/// `DayNight_BlendOutputs`' in-scatter: the weight and the strength lerp; the
/// angle is taken whole over no weight, and lerps only toward a layer that has
/// one.
void WowBlendSunFog(WowZoneFog& acc, const WowZoneFog& layer, f32 w);

/// `DayNight_BlendOutputs`' SunFogColor (`0x00RRGGBB`): as bytes, but a black
/// one on either side keeps the other whole.
u32 WowBlendSunFogColor(u32 acc, u32 layer, f32 w);

/// `DayNight_BlendOutputs`' clouds: @p layer joins the slot of its key at
/// intensity × @p w, else the first empty slot whole at intensity × @p w; past
/// 8 keys it is dropped. An empty entry adds nothing.
void WowBlendWorldShadow(std::array<WowWorldShadow, kWowWorldShadows>& acc, const WowWorldShadow& layer, f32 w);

/// `DayNight_BlendColors` 0x14346C470 on one colour byte, the weather's blend:
/// `w8 = (int)(clamp(w)·255)`, then `acc + (u16(w8·(layer − acc)) >> 8)`,
/// wrapping; 255 takes the layer's byte.
u8 WowWeatherBlendByte(u8 acc, u8 layer, f32 w);

/// The underwater darkening's factors on the ambient and the direct light
/// (`DayNight_SetColors`): `clamp(1 + (d − 1)·intensity, 0, 1)`, with `d = 1 −
/// depth/MaxDarkenDepth` unless the light's `LightParams` Flags 0x1 holds
/// (@p noDarken, lerped). 1 without a row.
struct WowUnderwaterDarkening {
    f32 ambient = 1.0f;
    f32 direct = 1.0f;
};
WowUnderwaterDarkening WowUnderwaterDarkeningFor(const io::wow::LiquidTypeRow* liquid, f32 noDarken, f32 depth);

/// The darkening's target, which the spring chases: (d, fog, ambient, direct
/// intensity), 0 without a row. WowUnderwaterDarkeningOf reads its factors.
Vector4f WowUnderwaterDarkeningTarget(const io::wow::LiquidTypeRow* liquid, f32 noDarken, f32 depth);
WowUnderwaterDarkening WowUnderwaterDarkeningOf(const Vector4f& darkening);

/// `sub_14367FE20`: one step of a critically damped spring at @p omega over
/// @p dt seconds, toward @p target; it snaps within max(@p epsilon, 1e-5) of
/// it, and where the step would overshoot.
void WowSpringStep(Vector4f& value, Vector4f& velocity, const Vector4f& target, f32 omega, f32 dt, f32 epsilon);

/// The character ambient multiplier's target: `1 + 2·AmbientMultiplier` of
/// @p areaId's row, or of its parent's unless its Flags hold 0x2000. None
/// without a row, which leaves the multiplier where it is.
std::optional<f32> WowCharacterAmbientTarget(const io::wow::LightTables& tables, u32 areaId);

/// The multiplier's chase: `current + (target − current)·dt` while it is more
/// than 0.01 off and @p dt is under a second, else the target.
f32 WowChaseCharacterAmbient(f32 current, f32 target, f32 dt);

/// A unit's ambient (`MapEntity_SelectLights`, entity flag 8): times the
/// multiplier, then over its largest channel when that passes 1.
Vector3f WowCharacterAmbient(const Vector3f& color, f32 multiplier);

/// `0x00RRGGBB` with its HSV value scaled by @p factor (`Color_RGBToHSV`
/// 0x143689120, `Color_HSVToRGB` 0x143688F60), packed back truncated, so even a
/// factor of 1 can take a byte off.
u32 WowDarkenColor(u32 rgb, f32 factor);

/// The distance from @p p to a ZoneLight ring's nearest edge, negative inside
/// (even-odd) (`ZoneLight_SignedDistances` 0x143489C40).
f32 WowZoneLightPolygonDistance(std::span<const Vector2f> ring, const Vector2f& p);

/// How far within a ZoneLight's reach @p position stands
/// (`DayNight_FindAndAddZoneLight` 0x14348A580): `min(|edge − 50|, |height −
/// 50|)`, both distances negative inside; none when either is 50 yd or more. A
/// zone whose band is 0 to 0 skips the box test, but its height still counts
/// from 0.
std::optional<f32> WowZoneLightMargin(const io::wow::ZoneLightRow& zone, const Vector3f& position);

/// A margin's weight (`DayNight_BlendZoneLight` 0x143471E70): `1 − (100 −
/// m)·0.01` in [0, 1], 0.5 on the edge. With a zone and a position, 0 out of
/// reach.
f32 WowZoneLightWeight(f32 margin);
f32 WowZoneLightWeight(const io::wow::ZoneLightRow& zone, const Vector3f& position);

/// An area light's weight at distance @p d (`DayNight_BlendAreaLight`
/// 0x1434720C0): 1 within @p start, falling to 0 at @p end.
f32 WowAreaLightWeight(f32 d, f32 start, f32 end);

/// `DayNight_DoAreaLights`' shares, in place: each weight times `1 − w` of every
/// later one, so a list that starts at 1 sums to 1.
void WowFogShares(std::span<f32> weights);

/// The light at @p position (game yards) on map @p mapId, under @p conditions, at @p tod:
/// the global light, then up to 5 ZoneLight polygons (one by one, or in groups
/// of equal Flags where the map says so), then the area lights far to near.
/// Each layer also joins the fog list, which keeps its 4 largest shares.
/// WowZoneLightWithoutData when the global light has no data.
/// Each layer takes the weather's slot by the storm. Underwater, the walk runs
/// again for slot 1, a `LiquidType` with its own `LightParams` replaces it,
/// and its ambient and direct darken with depth.
/// With @p state the client's chases step by @p dt seconds; without it the
/// light is their target.
WowZoneLight EvaluateWowZoneLightAt(const io::wow::LightTables& tables, i32 mapId, const Vector3f& position,
                                    const WowZoneConditions& conditions, f32 tod, WowZoneState* state = nullptr,
                                    f32 dt = 0.0f);

/// Where to stand for the light a stretch of a map is known by, and the `Light`
/// row most of it is lit by.
struct WowZoneSpot {
    Vector3f position = {0.0f, 0.0f, 0.0f};
    u32 lightId = 0;
};

/// The spot of the box @p lo to @p hi (game yards) on @p mapId: the row with the
/// largest share over the box, its middle counting most, and the point nearest
/// the middle where that row has the light to itself. The tables have no ground,
/// so a point takes the height of the area light nearest it. The viewer's own;
/// the game has a player to ask.
WowZoneSpot FindWowZoneSpot(const io::wow::LightTables& tables, i32 mapId, const Vector3f& lo, const Vector3f& hi);

/// @p lightId's @p slot alone at @p tod, standing at the row's own position;
/// WowZoneLightWithoutData when the row, its params or their keys are missing.
WowZoneLight EvaluateWowZoneLight(const io::wow::LightTables& tables, u32 lightId, u32 slot,
                                  f32 tod);

} // namespace whiteout::flakes::renderer::profiles::wow
