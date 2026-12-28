// ============================================================================
// WhiteoutFlakes Renderer — Overwatch materials an artist put together.
//
// The game's artists join small steps (look a map up, scroll it, fade by the angle)
// into programs of their own, one per effect, window or screen. Each has a shader of
// ours here, written by hand from what the game's calculates; the files beside this one
// hold them by what they are for. What they share is here: a graph says what its
// surface is at a point, and is lit, blended and stored as every surface is
// (ow_shade.slang).
//
// A material's numbers are its program's rows, K(n), and its maps the program's in their
// order, M<n>. scripts/build-ow-graphs.py builds the graphs into bundles.
// ============================================================================

import ow_inputs;
import ow_light;
import ow_nodes;
import ow_own_light;
import ow_point;

// ---- What a material sets ----------------------------------------------------------
//
// OwMaterialData as a graph has it: .head .x the kind, .y what is added to the V of the
// third UV set, .z which of the values the game changes as it plays rest at 1, a bit
// each; .options .x metres a unit, .y and .w added to the V of the first two sets; and
// the program's rows from .uv on.

static const int kOwGraphRows = 132;

[ForceInline]
float4 K(int row)
{
    if (row < 14)
        return material.uv[row];
    if (row < 18)
        return material.uvSets[row - 14];
    if (row < 51)
        return material.values[row - 18];
    if (row < 75)
        return material.patterns[row - 51];
    if (row < 76)
        return material.patternRange;
    return material.dyes[row - 76];
}

// A value the game changes as it plays, at rest.
[ForceInline]
float Live(int n)
{
    return (uint(material.head.z) & (1u << uint(n))) != 0 ? 1.0 : 0.0;
}

// ---- Maps --------------------------------------------------------------------------

[ForceInline]
Texture2D OwMap<let n : int>()
{
    switch (n)
    {
    case 0: return texBase;
    case 1: return texNormal;
    case 2: return texPacked;
    case 3: return texOcclusion;
    case 4: return texEmission;
    case 5: return texOpacity;
    case 6: return texExtra0;
    case 7: return texExtra1;
    case 8: return texExtra2;
    case 9: return texExtra3;
    case 10: return texExtra4;
    case 11: return texExtra5;
    default: return texExtra6;
    }
}

[ForceInline]
float4 M<let n : int>(float2 uv)
{
    return OwMap<n>().Sample(sampWrap, uv);
}

// Which does not repeat,
[ForceInline]
float4 MClamp<let n : int>(float2 uv)
{
    return OwMap<n>().Sample(sampClamp, uv);
}

// or repeats turned over,
[ForceInline]
float4 MMirror<let n : int>(float2 uv)
{
    return OwMap<n>().Sample(sampClamp, 1.0 - abs(frac(uv * 0.5) * 2.0 - 1.0));
}

// or is nothing past its edges.
[ForceInline]
float4 MBorder<let n : int>(float2 uv)
{
    let inside = all(uv >= 0.0) && all(uv <= 1.0);
    return OwMap<n>().Sample(sampClamp, uv) * (inside ? 1.0 : 0.0);
}

// Where a map is looked up that repeats along one axis alone: the other is kept half a
// texel off its edge.
[ForceInline]
float2 OwEnds<let n : int>(float2 uv, bool2 ends)
{
    uint w, h;
    OwMap<n>().GetDimensions(w, h);
    let edge = 0.5 / float2(w, h);
    let kept = clamp(uv, edge, 1.0 - edge);
    return float2(ends.x ? kept.x : uv.x, ends.y ? kept.y : uv.y);
}

[ForceInline]
float4 MClampU<let n : int>(float2 uv)
{
    return OwMap<n>().Sample(sampWrap, OwEnds<n>(uv, bool2(true, false)));
}

[ForceInline]
float4 MClampV<let n : int>(float2 uv)
{
    return OwMap<n>().Sample(sampWrap, OwEnds<n>(uv, bool2(false, true)));
}

// Nothing above and below, and repeating along the other axis.
[ForceInline]
float4 MBorderV<let n : int>(float2 uv)
{
    return MClampV<n>(uv) * (uv.y >= 0.0 && uv.y <= 1.0 ? 1.0 : 0.0);
}

[ForceInline]
float4 MBorderU<let n : int>(float2 uv)
{
    return MClampU<n>(uv) * (uv.x >= 0.0 && uv.x <= 1.0 ? 1.0 : 0.0);
}

// The coordinate of a map turned over at every whole number, for an axis alone.
float Turned(float x)
{
    return 1.0 - abs(frac(x * 0.5) * 2.0 - 1.0);
}

// Curves are drawn into a map, one above the other: @p x along, @p at which.
[ForceInline]
float4 Curve<let n : int>(float x, float at)
{
    return OwMap<n>().SampleLevel(sampClamp, float2(saturate(x) * 0.99609375 + 0.001953125, at), 0.0);
}

// The normal a map holds, in the tangent frame. The middle of a map is 128 of 255 where
// it is made flatter, and a half where it is read: what is flat leans by a hair.
float2 Slope(float4 texel)
{
    return OwMapSlope(texel.rgb) + 1.0 / 255.0;
}

float3 Bump(float4 texel)
{
    return OwSlopeNormal(Slope(texel));
}

// ---- Steps -------------------------------------------------------------------------

float4 Ge(float4 a, float4 b)
{
    return select(a >= b, float4(1.0, 1.0, 1.0, 1.0), float4(0.0, 0.0, 0.0, 0.0));
}

float Same(float a, float b)
{
    return abs(a - b) < 0.001 ? 1.0 : 0.0;
}

// How a painter lays @p over on @p base: darker where that is dark, lighter where light.
float3 Overlay(float3 base, float3 over)
{
    return select(base > 0.5, 1.0 - 2.0 * (1.0 - base) * (1.0 - over), 2.0 * base * over);
}

float Overlay(float base, float over)
{
    return base > 0.5 ? 1.0 - 2.0 * (1.0 - base) * (1.0 - over) : 2.0 * base * over;
}

float Power(float x, float by)
{
    return pow(max(x, 1e-6), by);
}

float3 Power(float3 x, float3 by)
{
    return pow(max(x, 1e-6), by);
}

float3 Power(float x, float3 by)
{
    return pow(max(float3(x, x, x), 1e-6), by);
}

// ---- A point -----------------------------------------------------------------------

struct OwAt
{
    float2 uv0;
    float2 uv1;
    float2 uv2;
    float4 color;  // The vertices'.
    // In the game's view, whose X is to the left and Z away from the eye, in metres.
    float3 pos;
    float3 n;
    float3 t;
    float3 b;
    float3 v;      // Toward the eye.
    float3 place;  // In the game's world, whose Y is up, in metres.
    float2 pixel;
    float time;    // Seconds.
    float behind;  // How far behind it the scene is, in metres.

    // The first or the second UV set, by axis: where row @p a is no less than row @p b
    // the first.
    [ForceInline]
    float2 Pick(int a, int b)
    {
        return lerp(uv1, uv0, Ge(K(a), K(b)).xy);
    }

    // The first set, and with it the others where @p which is the number of one.
    float2 Sets(float which, float second, float third)
    {
        return uv0 + Same(which, second) * uv1 + Same(which, third) * uv2;
    }

    // Scrolled by row @p speed a second, then scaled by row @p scale.
    [ForceInline]
    float2 Moved(float2 uv, int speed, int scale)
    {
        return (K(speed).xy * time + uv) * K(scale).xy;
    }

    // How far a look through the surface moves along it, for what lies behind.
    float2 Aside()
    {
        return -float2(dot(v, t), dot(v, b));
    }

    float3 Bend(float3 bump)
    {
        return bump.x * t + bump.y * b + bump.z * n;
    }

    // Between the surface and the eye, which @p lean moves.
    float Facing(float3 lean)
    {
        return dot(lean + v, n);
    }

    // What reaches the surface from all around.
    float3 Around()
    {
        return OwIrradiance(OwFromGameView(n));
    }

    // Fades what comes near the scene behind it, over @p over metres.
    float Soft(float over)
    {
        return over > 0.0 ? saturate(max(behind, 1e-5) / max(over, 1e-5)) : 1.0;
    }
}

// Into the game's view.
float3 OwGameView(float3 world)
{
    let v = mul(float4(world, 0.0), pass.view).xyz;
    return float3(-v.x, v.y, -v.z);
}

float3 OwFromGameView(float3 view)
{
    let v = float3(-view.x, view.y, -view.z);
    return mul(pass.view, float4(v, 0.0)).xyz;
}

// From the game's view into its world, whose axes are the renderer's in another order.
float3 OwGameWorld(float3 view)
{
    return OwFromGameView(view).yzx;
}

// A graph's normal is as long as its waves and shares leave it, and the game keeps it in
// two numbers as it is. What it reads back.
float3 OwKept(float3 n)
{
    let across = dot(n.xy, n.xy) / max(1.0 - n.z, 1e-6);
    return float3(n.xy * sqrt(max(2.0 - across, 0.0) / max(1.0 - n.z, 1e-6)), across - 1.0);
}

// What a graph draws.
struct OwDrawn
{
    float3 color;
    float reflectance;
    float gloss;
    float occlusion;
    float3 normal;    // As OwAt has it.
    float glow;       // How much of its colour is light of its own.
    float opacity;
    float3 through;   // What it leaves of what is behind, where it has two colours.
    float3 light;     // On top of a lit surface.
    // Of a lit surface that does not take light as others do: how much of the sun's, how much
    // of what it mirrors, and what it reflects head on where its reflectance does not say.
    float sun;
    float mirrors;
    float headOn;
    // How much of it is clear, of what is seen through and has a colour on top: that part alone
    // shows the sun's highlight, and the colour is lit as if there were none. Under 0 it is
    // as other surfaces are.
    float clear;
    // Of a solid one, a light of ow_light.slang that is not the ordinary: skin with how sharply
    // it bends, cloth with its sheen, leaves, or a second coat with how smooth it is and its
    // normal. OwSurface says what they mean.
    int model;
    float bend;
    float3 sheen;
    float held;
    float coat;
    float3 coatNormal;
}

interface IOwGraph
{
    // It is lit; else its colour is its light.
    static const bool kLit;
    // It asks how far behind it the scene is.
    static const bool kDepth;
    static void Read(OwAt at, inout OwDrawn o);
}

// ---- Drawn as every surface is ------------------------------------------------------

// The scene's depth, where a graph asks for it.
float OwBehind(float2 pixel, float metres)
{
    if (!OwBound(12))
        return 1e4;
    return texExtra6.Load(int3(int2(pixel), 0)).r * material.options.x - metres;
}

OwAt OwAtOf<G : IOwGraph>(PSInput input)
{
    OwAt at;
    at.uv0 = input.uv + float2(0.0, material.options.y);
    at.uv1 = input.moreUvs.xy + float2(0.0, material.options.w);
    at.uv2 = input.moreUvs.zw + float2(0.0, material.head.y);
    at.color = input.color;
    at.pos = OwGameView(input.worldPos - pass.cameraPosWS.xyz) * material.options.x;
    at.n = OwGameView(normalize(input.normalWS));
    let t = OwGameView(input.tangentWS.xyz);
    at.t = normalize(t - dot(t, at.n) * at.n);
    at.b = input.tangentWS.w * cross(at.n, at.t);
    at.v = -normalize(at.pos);
    at.place = input.worldPos.yzx * material.options.x;
    at.pixel = input.position.xy;
    at.time = pass.surroundings.w;
    at.behind = 1e4;
    if (G::kDepth)
        at.behind = OwBehind(input.position.xy, at.pos.z);
    return at;
}

OwDrawn OwDraw<G : IOwGraph>(PSInput input)
{
    let at = OwAtOf<G>(input);
    OwDrawn o;
    o.color = float3(0.0, 0.0, 0.0);
    o.reflectance = 0.0;
    o.gloss = 0.0;
    o.occlusion = 1.0;
    o.normal = at.n;
    o.glow = 0.0;
    o.opacity = 1.0;
    o.through = float3(0.0, 0.0, 0.0);
    o.light = float3(0.0, 0.0, 0.0);
    o.sun = 1.0;
    o.mirrors = 1.0;
    o.headOn = 0.0;
    o.clear = -1.0;
    o.model = kOwLightOrdinary;
    o.bend = 0.0;
    o.sheen = float3(0.0, 0.0, 0.0);
    o.held = 0.0;
    o.coat = 0.0;
    o.coatNormal = at.n;
    G::Read(at, o);
    return o;
}

// @p kOver is 1 where it goes over what is behind it: its colour does not end at 1 then, as
// what the G-buffer holds does.
struct OwOfGraph<G : IOwGraph, let kOver : int> : IOwMaterial
{
    [ForceInline]
    static int Kind()
    {
        return G::kLit ? kKindStandard : kKindUnlit;
    }
    [ForceInline]
    static int OwnLight()
    {
        return kOwnNothing;
    }
    [ForceInline]
    static bool Through()
    {
        return true;
    }
    static float2 Uv(PSInput input)
    {
        return input.uv;
    }
    static float Opacity(PSInput input)
    {
        return OwDraw<G>(input).opacity;
    }
    static OwPoint Read(PSInput input)
    {
        let o = OwDraw<G>(input);
        OwPoint p = {};
        p.mirrors = float2(o.clear < 0.0 ? 1.0 : o.clear, o.mirrors);
        p.headOn = o.headOn;
        p.wholeSun = o.clear >= 0.0;
        p.furGloss = -1.0;
        p.shine.shade = o.sun;
        p.vertexNormal = normalize(input.normalWS);
        p.opacity = saturate(o.opacity);
        p.glow = o.glow;
        p.through = o.through;
        OwSurface s = {};
        s.model = kOver != 0 ? kOwLightOrdinary : o.model;
        s.normal = normalize(OwFromGameView(OwKept(o.normal)));
        s.reflectance = saturate(o.reflectance);
        s.roughness = OwRoughness(saturate(o.gloss));
        s.occlusion = saturate(o.occlusion);
        s.bend = saturate(o.bend);
        s.sheen = saturate(o.sheen);
        s.held = saturate(o.held);
        s.coat = saturate(o.coat);
        s.coatNormal = o.model == kOwLightCoat ? normalize(OwFromGameView(OwKept(o.coatNormal))) : s.normal;
        if (G::kLit)
        {
            s.base = kOver != 0 ? max(o.color, 0.0) : saturate(o.color);
            s.emission = o.color * o.glow + o.light;
        }
        else
        {
            s.base = o.through;
            s.emission = o.color;
        }
        p.surface = s;
        return p;
    }
}
