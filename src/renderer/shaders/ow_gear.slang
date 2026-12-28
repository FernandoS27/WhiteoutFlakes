// ============================================================================
// WhiteoutFlakes Renderer — what Overwatch's heroes wear and carry.
//
// A plain surface with any of these over it, in the order the game has them:
// a relief that is looked into, dyes or a team's colours, the small patterns,
// tints by the angle it is seen at, and a shimmer with glitter in it. A tint may
// make cloth of what it covers, and a second coat lies over all.
//
// OwMaterialData::values:
//   [0], [1]  the two tints, .w the power of the facing, times the glossiness; under
//             0 what faces the eye is tinted, over it what turns away
//   [2], [3]  of each: .x the least it glows, .y is added to its weight; .w it makes
//             cloth, whose glossiness .z has a half say in
//   [4], [5]  the colours of what such cloth reflects
//   [6]       the shimmer: .x how strong, .y how far its noise shifts the colour; the
//             glitter: .z how strong, .w how sharp
//   [7]       the glitter's colour, .w kGear...
//   [8]       how far a second, and how closely, the glitter goes over the surface
//   [9]       the relief: .xy how often it repeats, .z and .w its layers seen from the
//             side and straight on
//   [10]      .x how deep it is, .y how it glows and .z how much, .w a metre is so
//             many units
//   [11], [12] what the colour is times at its bottom, and what it is at its top
//   [13]      what a team's glow makes of the colour
//   [14]      how the coat's normal map is turned, [15] .xy and moved; .z how much
//             the coat has of it; .w the power of a team's rim
//   [16], [18] how much there is of what is seen through: what its opacity is times, and
//             what is added; of each .x from the side, .y how much more straight on, .z
//             which row of curves by that angle, and
//   [17], [19] how much of each of the four in it
// ============================================================================

import ow_inputs;
import ow_light;
import ow_nodes;
import ow_patterns;
import ow_team;

static const int kGearShimmers = 1;
static const int kGearGlitters = 2;      // Its map is kMapGearExtra,
static const int kGearRelief = 4;        // or this one's is,
static const int kGearCoatNormal = 8;    // or this.
static const int kGearCoat = 16;         // Its glossiness is in kMapOpacity.
static const int kGearDyed = 32;         // With three dyes, by the channels of a mask.
static const int kGearPalette = 64;      // Coloured by a League team's palette.
static const int kGearTintByMap = 128;   // Both tints have the colour of a map,
static const int kGearClothByMap = 256;  // and what cloth reflects that of another.
static const int kGearOneRim = 512;      // One tint, all around, where the mask has any.
static const int kGearGlowColors = 1024; // The glow brings its own colour.
static const int kGearReliefTimes = 2048;  // The top's colour is times the base's too,
static const int kGearReliefSmooth = 4096; // and the normal is not looked into.
static const int kGearTeam = 8192;       // Coloured by a team's dyes, ow_team.slang.
static const int kGearSeenThrough = 16384;

bool OwGearHas(int bit)
{
    return (int(material.values[7].w) & bit) != 0;
}

bool OwIsGear()
{
    return OwKind() == kKindStandard && int(material.options.z) == kMoreGear;
}

struct OwGear
{
    OwLayer layer;
    float glow;    // The emission, as a share of the colour.
    bool cloth;    // It is lit as such,
    bool wraps;    // all around it or not, and
    float3 sheen;  // reflects this.
    float coat;    // The second coat's glossiness, 0 for none,
    float3 coatNormal; // and its normal, in the tangent frame.
}

// ---- The relief ------------------------------------------------------------------

struct OwRelief
{
    float2 uv; // Where on the first set the eye meets it.
    float height;
}

// Down through its layers until one is under the relief, then between that and the last.
OwRelief OwLookInto(PSInput input, float3 n, float3 t, float3 b)
{
    let scale = material.values[9].xy;
    let v = OwToEye(input.worldPos);
    let way = normalize(float3(dot(t, v), dot(b, v), dot(n, v)));
    let layer = 1.0 / max(lerp(material.values[9].z, material.values[9].w, saturate(way.z)), 1.0);
    let step = float2(way.x, -way.y) * (layer * material.values[10].x) * scale;
    let start = input.uv * scale;
    let dx = ddx(start);
    let dy = ddy(start);
    var at = start;
    var height = texExtra5.Sample(sampWrap, start).r;
    float depth = 0.0;
    [loop]
    for (int i = 0; i < 64; ++i)
    {
        if (depth >= height)
            break;
        at -= step;
        height = texExtra5.SampleGrad(sampWrap, at, dx, dy).r;
        depth += layer;
    }
    let last = at + step;
    let before = texExtra5.SampleGrad(sampWrap, last, dx, dy).r;
    let over = height - depth;
    let between = over / min(over - layer - before + depth, -1e-5);
    let found = lerp(at, last, saturate(between));
    OwRelief r;
    r.uv = input.uv + (found - start) / scale;
    r.height = texExtra5.SampleGrad(sampWrap, found, dx, dy).r;
    return r;
}

void OwAddRelief(float height, inout OwGear g)
{
    let low = material.values[11].rgb * g.layer.base;
    let high = material.values[12].rgb * (OwGearHas(kGearReliefTimes) ? g.layer.base : float3(1.0, 1.0, 1.0));
    g.layer.base = lerp(low, high, height);
    g.glow += smoothstep(0.0, 1.0, saturate(material.values[10].y * height)) * material.values[10].z;
}

// ---- Dyes ------------------------------------------------------------------------
//
// OwMaterialData::dyes, twelve rows each: [0] and [1] a ramp's offset and slope up to a
// kink and [2] and [3] over it; [4], [5] the colours of its two shades and how strong;
// [6] the kink, the glossiness and the reflectance it brings, [7] .xy how much of those;
// [8] how much the shades change the glossiness and, .zw, the reflectance, by a factor of
// [9] less [10] times the shade. The first tint's colour is in [6].w and [7].zw, the
// second's in [11].

struct OwGearTints
{
    float3 color[2];
    float3 sheen[2];
}

float3 OwDyeColor(int row, float3 shades)
{
    let over = shades.r > material.dyes[row + 6].x ? 2 : 0;
    let offset = material.dyes[row + over];
    let slope = material.dyes[row + over + 1];
    var c = saturate(shades.r * slope.w + offset.w) * slope.xyz + offset.xyz;
    c = lerp(c, material.dyes[row + 4].rgb, material.dyes[row + 4].w * shades.g);
    return lerp(c, material.dyes[row + 5].rgb, material.dyes[row + 5].w * shades.b);
}

void OwDyeGear(PSInput input, inout OwGear g, inout OwGearTints tints)
{
    if (!OwBound(kMapTintMask + 1) || !OwBound(kMapDyeShades))
        return;
    let mask = texExtra1.Sample(sampWrap, input.uv).rgb;
    let shades = texExtra2.Sample(sampWrap, input.uv).rgb;
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        let row = i * 12;
        let m = mask[i];
        let brings = material.dyes[row + 6];
        let much = material.dyes[row + 7];
        g.layer.base = lerp(g.layer.base, OwDyeColor(row, shades), m);
        g.layer.gloss = lerp(g.layer.gloss, brings.y, much.x * m);
        g.layer.reflectance = lerp(g.layer.reflectance, brings.z, much.y * m);
        let share = material.dyes[row + 8] * m;
        let factor = material.dyes[row + 9] - material.dyes[row + 10] * shades.gbgb;
        g.layer.gloss *= lerp(1.0, factor.x, share.x);
        g.layer.gloss *= lerp(1.0, factor.y, share.y);
        g.layer.reflectance *= lerp(1.0, factor.z, share.z);
        g.layer.reflectance *= lerp(1.0, factor.w, share.w);
        let first = float3(brings.w, much.zw);
        let second = material.dyes[row + 11].xyz;
        tints.color[0] = lerp(tints.color[0], first, m);
        tints.color[1] = lerp(tints.color[1], second, m);
        tints.sheen[0] = lerp(tints.sheen[0], first, m);
        tints.sheen[1] = lerp(tints.sheen[1], second, m);
    }
}

// ---- A League team's colours -------------------------------------------------------
//
// OwMaterialData::dyes, a row each: the colour a row of the palette is shaded with.

// An index map's texel. Its numbers are read as shares of 255.
int2 OwIndexAt(float2 uv, out float2 within)
{
    uint w, h;
    texExtra1.GetDimensions(w, h);
    let size = float2(w, h);
    let at = frac(uv) * size;
    within = frac(at);
    return int2(round(texExtra1.Load(int3(int2(min(at, size - 1.0)), 0)).rg * 255.0));
}

// The base colour as the team has it, its reflectance in .w: a row of the palette by the
// grey of a shade map, or one of the little tiles, or @p plain.
float4 OwPaletteColor(PSInput input, float4 plain)
{
    if (!OwBound(kMapPaletteIndex) || !OwBound(kMapPalette) || !OwBound(kMapPaletteTiles) ||
        !OwBound(kMapPaletteShade))
        return plain;
    float2 within;
    let index = OwIndexAt(input.uv, within);
    let shade = texExtra4.Sample(sampWrap, input.uv).rgb;
    let row = index.x & 127;
    let ramp = texExtra2.SampleLevel(sampClamp, float2(shade.r, (float(row) * 4.0 + 1.0) * 0.03125), 0.0).rgb;
    let shaded = lerp(ramp, material.dyes[min(row, 47)].rgb, (shade.g + shade.b) * 0.5);
    uint w, h;
    texExtra3.GetDimensions(w, h);
    let corner = float2(float(index.y), float(row) - 1.0) * 12.0 + 2.5;
    let tile = texExtra3.SampleLevel(sampClamp, (corner + within * 8.0) / float2(w, h), 0.0);
    if (index.x == 0 && index.y == 0)
        return plain;
    return (index.x & 128) != 0 ? float4(shaded, float(index.y) / 255.0) : tile;
}

// ---- What depends on the eye -----------------------------------------------------

void OwAddTints(PSInput input, float3 n, OwGearTints tints, inout OwGear g)
{
    let mask = texExtra0.Sample(sampWrap, input.uv).rg;
    let width = abs(ddx(mask)) + abs(ddy(mask));
    let facing = max(saturate(dot(n, OwToEye(input.worldPos))), 1e-5);
    if (OwGearHas(kGearOneRim))
    {
        let there = saturate(1.0 - pow(facing, material.values[15].w * g.layer.gloss)) * saturate(mask.r + mask.g);
        g.layer.base = lerp(g.layer.base, tints.color[0], there);
        return;
    }
    [unroll]
    for (int i = 0; i < 2; ++i)
    {
        let power = material.values[i].w;
        let how = material.values[2 + i];
        let there = mask[i] * saturate(how.y - sign(power) * pow(facing, abs(power) * g.layer.gloss));
        g.layer.base = lerp(g.layer.base, tints.color[i], there);
        g.glow = lerp(g.glow, max(g.glow, how.x), there);
        // Sharp: a texel is lit one way or the other.
        let edge = saturate((mask[i] - 0.5 + width[i]) / max(2.0 * width[i], 1e-5));
        if (how.w != 0.0 && mask[i] > 0.0 && edge >= 0.5)
        {
            g.cloth = true;
            g.wraps = material.values[4 + i].w != 0.0;
            g.sheen = saturate(tints.sheen[i] * g.layer.reflectance);
            g.layer.gloss = saturate(how.z) * 0.51 + g.layer.gloss * 0.49;
        }
    }
}

void OwAddShimmer(PSInput input, float3 n, inout OwGear g)
{
    let facing = saturate(dot(n, OwToEye(input.worldPos)));
    let mask = OwBound(kMapShimmerMask) ? texExtra4.Sample(sampWrap, input.uv).r : 0.0;
    let noise = OwBound(kMapShimmerNoise) ? texExtra3.Sample(sampWrap, OwUv(input, kMapShimmerNoise)).r : 0.0;
    let curve = OwBound(kMapShimmerCurve) ? saturate(texExtra2.SampleLevel(sampClamp, float2(facing, 0.5), 0.0).r) : 0.0;
    let at = (noise + curve) * curve - curve;
    let color = texExtra1.SampleLevel(sampClamp, float2(at * material.values[6].y + curve, 0.5), 0.0).rgb;
    let there = curve * mask;
    float3 glitter = float3(0.0, 0.0, 0.0);
    if (OwGearHas(kGearGlitters) && OwBound(kMapGearExtra))
    {
        let over = material.values[8];
        let place = mul(float4(input.worldPos, 1.0), pass.view).xy / material.values[10].w;
        let one = texExtra5.Sample(sampWrap, input.uv * over.zw).r;
        let other = texExtra5.Sample(sampWrap, (pass.surroundings.w * over.xy + place) * over.zw).r;
        let spark = one * other * material.values[6].z;
        let sharp = there * spark * material.values[6].w;
        glitter = (spark * material.values[7].rgb - g.layer.base) * saturate(sharp);
        g.glow = lerp(g.glow, dot(glitter + g.layer.base, float3(1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0)), saturate(sharp * mask));
    }
    g.layer.base += (material.values[6].x * color + glitter) * there;
}

// ---- All of it -------------------------------------------------------------------

// @p g has the plain maps, @p n is the vertices' normal and @p t and @p b lie across it.
void OwDress(PSInput input, float3 n, float3 t, float3 b, float height, inout OwGear g)
{
    OwGearTints tints;
    [unroll]
    for (int i = 0; i < 2; ++i)
    {
        tints.color[i] = material.values[i].rgb;
        tints.sheen[i] = material.values[4 + i].rgb;
    }
    if (OwGearHas(kGearRelief) && OwBound(kMapGearExtra))
        OwAddRelief(height, g);
    if (OwGearHas(kGearDyed))
        OwDyeGear(input, g, tints);
    if (OwGearHas(kGearTeam))
    {
        OwTeamLook plain;
        plain.base = float4(g.layer.base, g.layer.reflectance);
        plain.tint = tints.color[0];
        plain.sheen = tints.sheen[0];
        plain.dyed = false;
        let look = OwWearTeam(input, plain);
        g.layer.base = look.base.rgb;
        g.layer.reflectance = look.base.w;
        if (look.dyed)
        {
            tints.color[0] = look.tint;
            tints.color[1] = look.tint;
            tints.sheen[0] = look.sheen;
            tints.sheen[1] = look.sheen;
        }
    }
    else if (OwGearHas(kGearPalette))
    {
        let c = OwPaletteColor(input, float4(g.layer.base, g.layer.reflectance));
        g.layer.base = c.rgb;
        g.layer.reflectance = c.w;
    }
    if (OwGearHas(kGearTintByMap) && OwBound(kMapTintColor))
    {
        let color = texExtra5.Sample(sampWrap, input.uv).rgb;
        tints.color[0] = color;
        tints.color[1] = color;
    }
    if (OwGearHas(kGearClothByMap) && OwBound(kMapClothColor))
    {
        let sheen = texOcclusion.Sample(sampWrap, input.uv).rgb;
        tints.sheen[0] = sheen;
        tints.sheen[1] = sheen;
    }
    OwAddPatterns(input, float3(1.0, 1.0, 1.0), g.layer);
    let m = g.layer.normal;
    let bumped = normalize(m.x * t + m.y * b + m.z * n);
    if (OwBound(kMapTintMask))
        OwAddTints(input, bumped, tints, g);
    if (OwGearHas(kGearShimmers) && OwBound(kMapShimmerColors))
        OwAddShimmer(input, bumped, g);
    if (OwGearHas(kGearCoat) && OwBound(kMapOpacity))
    {
        g.coat = saturate(texOpacity.Sample(sampWrap, input.uv).r);
        var over = float3(0.0, 0.0, 1.0);
        if (OwGearHas(kGearCoatNormal) && OwBound(kMapGearExtra))
        {
            let turn = material.values[14];
            let uv = float2(dot(input.uv, turn.xz), dot(input.uv, turn.yw)) + material.values[15].xy;
            over = OwSlopeNormal(OwMapSlope(texExtra5.Sample(sampWrap, uv).rgb));
        }
        g.coatNormal = normalize(lerp(m, over, material.values[15].z));
    }
    if (OwGearHas(kGearGlowColors))
    {
        var e = saturate(material.head.w > 0.0 ? g.glow / material.head.w : 0.0);
        if (OwGearHas(kGearTeam))
            e = pow(max(e, 1e-5), 1.0 / 2.2);
        g.layer.base = lerp(g.layer.base, material.values[13].rgb, e);
    }
}

// ---- What is seen through ----------------------------------------------------------

float OwSeenThroughPart(int part, float facing)
{
    let by = material.values[part];
    float o = by.x + by.y * facing;
    if (OwBound(kMapFacingCurves))
    {
        uint w, h;
        texOcclusion.GetDimensions(w, h);
        let at = float2((facing * (float(w) - 1.0) + 0.5) / float(w), (by.z + 0.5) / float(h));
        o += dot(texOcclusion.SampleLevel(sampClamp, at, 0.0), material.values[part + 1]);
    }
    return o;
}

// How much there is of it, of @p opacity and seen at this cosine.
float OwSeenThrough(float opacity, float facing)
{
    return saturate(opacity * OwSeenThroughPart(16, facing) + OwSeenThroughPart(18, facing));
}
