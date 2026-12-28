// ============================================================================
// WhiteoutFlakes Renderer — what an Overwatch surface's shaders read.
//
// A draw's and a material's constants, its maps, and what a vertex hands on. The
// material itself is ow_material.slang's; hero gear (ow_gear.slang) and the small
// patterns (ow_patterns.slang) are parts of it.
// ============================================================================

import ow_light;

// OwSurfaceDesc::Kind.
static const int kKindStandard = 0;
static const int kKindHair = 1;
static const int kKindEye = 2;
static const int kKindGlass = 3;
static const int kKindShell = 4;
static const int kKindSkin = 5;
static const int kKindUnlit = 7;
static const int kKindDecal = 8;

// OwSurfaceDesc::Map.
static const int kMapBase = 0;
static const int kMapNormal = 1;
static const int kMapPacked = 2;
static const int kMapOcclusion = 3;
static const int kMapEmission = 4;
static const int kMapOpacity = 5;
static const int kMapRimMask = 6;
static const int kMapStrandDirection = 6;
static const int kMapStrandNoise = 7;
static const int kMapDyeMask = 8;
static const int kMapGlowNoise = 9;
static const int kMapHighlightMask = 10;
static const int kMapStrandDetail = 11;
static const int kMapStrandTile = 12;
static const int kMapSkinColor = 6;
static const int kMapSkinCurvature = 7;
static const int kMapSkinTable = 8;
static const int kMapIrisNormal = 6;
static const int kMapPupilMask = 7;
static const int kMapCloudGlow = 6;
static const int kMapCloudFlow = 7;
static const int kMapStars = 6;
static const int kMapStarMask = 7;
static const int kMapStarColors = 8;
static const int kMapRoom = 6;
static const int kMapCurtain = 7;
static const int kMapGlassRamp = 6;
static const int kMapGlassPaint = 7;
static const int kMapGlassBump = 8;
static const int kMapOverlayColor = 6;
static const int kMapOverlayNormal = 7;
static const int kMapLayerColor = 8;
static const int kMapLayerNormal = 9;
static const int kMapLayerPacked = 10;
static const int kMapGlossFactor = 11;
static const int kMapDetailMask = 12;
static const int kMapPatterns = 13; // OwSurfaceDesc::kDetail.
static const int kMapTintMask = 6;
static const int kMapShimmerColors = 7;
static const int kMapShimmerCurve = 8;
static const int kMapShimmerNoise = 9;
static const int kMapShimmerMask = 10;
static const int kMapGearExtra = 11;
static const int kMapDyeShades = 8;
static const int kMapClothColor = 3;
static const int kMapFacingCurves = 3;
static const int kMapPaletteIndex = 7;
static const int kMapPalette = 8;
static const int kMapPaletteTiles = 9;
static const int kMapPaletteShade = 10;
static const int kMapTintColor = 11;
static const int kMapTeamIndex = 9;
static const int kMapTeamShade = 10;
static const int kMapTeamShares = 11;
static const int kMapLayerHeight = 5;
static const int kMapGlints = 4;
static const int kMapOwnShadow = 6;

// OwSurfaceDesc::Layers::Overlay, but for none.
static const int kOverlayOnFirst = 2;
static const int kOverlayOnSecond = 3;

// A standard surface's switch, OwMaterialData::options.z.
static const int kMorePlain = 0;
static const int kMoreOneLayer = 1;
static const int kMoreTwoLayers = 2;
static const int kMoreRoom = 3;
static const int kMoreGear = 4;

// Bits of skin's.
static const int kSkinBendByColor = 1; // The bend is in the second colour.
static const int kSkinTeam = 2;        // It is a team's, ow_team.slang.
static const int kSkinGlowColors = 4;  // The glow brings its own colour.

// Bits of an unlit surface's switch, OwMaterialData::options.z.
static const int kSkyGreyClouds = 1;
static const int kSkySmoothed = 2;
static const int kSkyAir = 4;
static const int kSkyFarthest = 8; // Nothing is behind it, however near its dome is.

// Bits of a decal's.
static const int kDecalClamps = 1;
static const int kDecalVertexAlpha = 2;
static const int kDecalNormalByRed = 4; // Of the opacity, else by its green.
static const int kDecalReflectsByGloss = 8;
static const int kDecalMultiplies = 16;
static const int kDecalBlendsOcclusion = 32;

struct OwDrawData
{
    float4x4 world;
    // .x what is left out: under this opacity, or from its negative on (0 =
    // nothing), .y the draw's own opacity, .z how it blends (kBlend...), .w they are eyes
    float4 how;
    uint4 bound; // .x a bit per map that has landed, .y texSurroundings is the material's own
    float4 eyes[4]; // Which way is right and which is up of the first eye, and of the second.
}

// How a draw goes over what is there: OwStandardShading::Blend.
static const int kBlendSolid = 0;
static const int kBlendAlpha = 1;
static const int kBlendAdd = 2;
static const int kBlendPremultiplied = 3;
static const int kBlendTint = 4;      // What a tint leaves of the colours behind,
static const int kBlendTintLight = 5; // and then its light on top.

// OwMaterialConstants (ow_material_constants.h), by draw and not by pass.
struct OwMaterialData
{
    // .x kind, .y the opacity (0 none, 1 its map, 2 the base colour's alpha, 3 the
    // emission's, or of grey clouds its green),
    // .z the emission (0 none, 1 a mask in gamma 2.2, 2 a colour, 3 a linear
    // mask), .w its scale
    float4 head;
    // .x without a map of its own the occlusion is the base colour's alpha, 1, or
    // the vertices' red, 2; .y a shell's reflectance, .z the kind's switch: hair
    // is dyed, 1 with the first dye, 2 by the mask; kMore..., kSkin..., kSky...,
    // kDecal...; .w the packed map is a league skin's, 1, or
    // water's, 2
    float4 options;
    float4 uv[14];     // By map: scale, offset.
    float4 uvSets[4];  // By map, four a row.
    // Standard  [0], [1] a rim tint and its exponent, 0 for none; [2] .x where the
    //           overlay is, .y its normal's strength, .z the upper layer's
    //           brightness, .w the glossiness's factor; [3] what the upper layer
    //           lies toward, .w that factor's map has a gamma; [4] .xy how it lies;
    //           [5], [6] ow_own_light.slang says
    // Gear      ow_gear.slang says
    // Window    how far the view and, .zw, the normal's bend move [0] the room, [1]
    //           the curtain, [2] the light; [3], [4] the tints of the first two, .w
    //           how sharply the pane and its light fade by its facing; [5] how much
    //           of the light is on the room and on the curtain, .z where that is so
    // Glass     [0] its reflectance, .w its thickness; [1] between which cosines it
    //           comes to mirror, .z it does at all; at the edge [2] its tint, [3]
    //           its light, [4] its paint; [5] how far the bump map moves a second;
    //           a team's: from [6] two ramps' offsets and slopes, [10] its paint and
    //           .w the kink, [11] the glow's colour, .w it is one, by the green of
    //           its map, 1, or that and its blue, 2; [12] .x its glow has a colour
    // Skin      [0] what its glow makes of the colour
    // Hair      [0] the highlights' widths and shifts; [1] .x the surroundings
    //           reflected, .y their falloff, .z the noise's shift, .w their glossiness;
    //           [2], [3] the highlights' colours, .w kHair... and how much its glow comes
    //           and goes; [4] the scatter's colour and its wrap;
    //           [5] the dyes' kinks; from [6] the three dyes, a row each: the
    //           ramps' offsets up to the kink and over it, their slopes, the
    //           highlights' colours, the scatter, the weights; [30] how often its finer
    //           strands repeat, how much they change the occlusion and the highlights'
    //           and shift those; [31] .xy where they fade, .zw how far its glow moves a
    //           second; [32] what its roots go over to at the edge, and the power
    //           Fur's: [0] the highlight's colour faced, and the power it goes to white
    //           by; [2] how far all strands lean, how much of the scatter's colour the
    //           edge has and how much light comes through there
    // Eye       [0] how large its picture is, how deep the iris is in it, the cornea's
    //           refraction, how far from the middle the iris is seen; [1] the pupil's
    //           stretch and the scales it goes between; [2] how much of that, the
    //           glossiness of the white and of the iris, the reflectance; [3] .xy how
    //           light wraps on the white, .z the highlight's least, .w the iris's glow
    // Unlit     [0] the emission's tint, .w how sharply it fades by its facing;
    //           clouds: [1] how far they drift a second and how far they swing,
    //           [2] how fast they do, .z how far they flow and .w how often, [3]
    //           .x the sun through them and .y how close around it; .z the stars'
    //           scale and .w how fast they twinkle; from [4] OwAir
    // Shell     [0] .x its glossiness, .y how much of the surroundings it reflects,
    //           .z its opacity
    float4 values[33];
    // The small patterns, three rows each: how it is turned; .xy how far it is moved
    // before, .z its layer of the stack; .xyz how much it counts.
    float4 patterns[24];
    // .xy where they fade, .z there is one a texel, by its number
    float4 patternRange;
    float4 dyes[56]; // Gear's, or a team's.
}

struct OwBoneData
{
    float4 rows[768]; // 256 bones x 3 transposed rows, bls::PackBone's layout.
}

[[vk::binding(1, 0)]] ConstantBuffer<OwDrawData> draw : register(b1);
// Each stage's own b2: the vertex stage's bones, which the rigid entry never
// references, and the pixel stage's material.
[[vk::binding(2, 0)]] ConstantBuffer<OwBoneData> bones : register(b2);
[[vk::binding(WF_PS_CB_OFFSET + 2, 0)]] ConstantBuffer<OwMaterialData> material : register(b2);

[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D texBase : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D texNormal : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D texPacked : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D texOcclusion : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D texEmission : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D texOpacity : register(t5);
// From OwSurfaceDesc::kExtra on, the kind's own.
[[vk::binding(WF_PS_BIND_OFFSET + 6, 1)]] Texture2D texExtra0 : register(t6);
[[vk::binding(WF_PS_BIND_OFFSET + 7, 1)]] Texture2D texExtra1 : register(t7);
[[vk::binding(WF_PS_BIND_OFFSET + 8, 1)]] Texture2D texExtra2 : register(t8);
[[vk::binding(WF_PS_BIND_OFFSET + 9, 1)]] Texture2D texExtra3 : register(t9);
[[vk::binding(WF_PS_BIND_OFFSET + 10, 1)]] Texture2D texExtra4 : register(t10);
[[vk::binding(WF_PS_BIND_OFFSET + 11, 1)]] Texture2D texExtra5 : register(t11);
[[vk::binding(WF_PS_BIND_OFFSET + 12, 1)]] Texture2D texExtra6 : register(t12);
[[vk::binding(WF_PS_BIND_OFFSET + 13, 1)]] Texture2DArray texPatterns : register(t13);

struct PSInput
{
    float4 position  : SV_POSITION;
    float2 uv        : TEXCOORD0;
    float3 worldPos  : TEXCOORD1;
    float3 normalWS  : TEXCOORD2;
    float4 tangentWS : TEXCOORD3; // .w the bitangent sign
    float4 moreUvs   : TEXCOORD4; // Of an eye .xyz which way is its up,
    float4 color     : TEXCOORD5; // and here its right, .w 1 for the first and -1 for the second.
}

int OwKind()
{
    return int(material.head.x);
}

bool OwDecalHas(int bit)
{
    return OwKind() == kKindDecal && (int(material.options.z) & bit) != 0;
}

bool OwBound(int map)
{
    return (draw.bound.x & (1u << uint(map))) != 0;
}

// Where @p map is looked up.
float2 OwUv(PSInput input, int map)
{
    let set = material.uvSets[map >> 2][map & 3];
    let uv = set >= 2.0 ? input.moreUvs.zw : set >= 1.0 ? input.moreUvs.xy : input.uv;
    let at = uv * material.uv[map].xy + material.uv[map].zw;
    let ends = OwDecalHas(kDecalClamps) ? map != kMapPatterns : OwKind() == kKindEye;
    return ends ? saturate(at) : at;
}

// The packed map's green and blue: the finer half of the glossiness, or all.
float OwGloss(float3 packed)
{
    return packed.b > 0.0 ? saturate((packed.g + packed.b) * 0.5) : packed.g;
}

// What a surface is made of before there is light or a place for it. The normal is
// in the tangent frame.
struct OwLayer
{
    float3 base;
    float reflectance;
    float gloss;
    float occlusion;
    float3 normal;
}
