// ============================================================================
// WhiteoutFlakes Renderer — Overwatch's liquids behind glass: two noises that a third
// moves, coloured by a curve, and lit.
// ============================================================================

import ow_graphs.ow_graph;

// How strong the colour of a liquid glows: what is all around, by its red, times @p share,
// and @p rest.
float LiquidGlow(OwAt at, float share, float rest)
{
    return at.Around().x * share + rest;
}

// The noises multiplied. The first is moved by @p drift, the second by @p other; both
// rows of each: where the noise that moves them is nothing, and how far it moves them.
float LiquidNoise<let a : int, let b : int>(OwAt at, float2 uv, float2 stir, int first, int drift, int second,
                                            int other)
{
    let one = M<a>(at.Moved(uv, first, first + 1) + (stir - K(drift).xy) * K(drift + 1).xy).x;
    let two = M<b>(at.Moved(uv, second, second + 1) + (stir - K(other).xy) * K(other + 1).xy).x;
    return one * two;
}

// What is in Ana's darts.
// @program 0610f3ff558b9d89
// @over
struct OwDartLiquid : IOwGraph
{
    static const float3 kThrown = float3(0.45083, 0.68916, 0.83524);
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(6).x, K(7).x);
        let stir = M<1>(at.Moved(uv, 5, 6)).xx;
        let noise = LiquidNoise<2, 3>(at, uv, stir, 8, 10, 1, 3);
        // By the angle: opacity, glow, and how far along the colours.
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.16667);
        let along = noise * edge.z * K(12).x;
        o.color = Curve<0>(along, 0.5).xyz + Curve<0>(along, 0.83333).xyz * kThrown;
        o.reflectance = K(6).x;
        o.gloss = K(7).y;
        o.glow = edge.y * LiquidGlow(at, K(17).x, K(18).x);
        o.opacity = edge.x * K(16).x * saturate(noise * K(13).x + abs(K(14).x - K(15).x));
    }
}

// A liquid whose glow and opacity change toward its edge; how far along its colours it is,
// which row @p of its curves says by the angle.
float Slime(OwAt at, float2 uv, float of, inout OwDrawn o)
{
    let stir = M<1>(at.Moved(uv, 7, 8)).xx;
    let noise = LiquidNoise<2, 3>(at, uv, stir, 9, 11, 3, 5);
    let facing = at.Facing(K(2).xyz);
    let edge = saturate(facing) - K(0).x;
    o.glow = LiquidGlow(at, K(18).x, K(19).x) * (edge * K(0).w + K(1).x);
    o.opacity = saturate(abs(K(15).x - K(16).x) + noise * K(14).x) * (edge * K(0).y + K(0).z) * K(17).x;
    return Curve<0>(facing, of).x * noise * K(13).x;
}

// The slime of the toxic and the magic looks.
// @program 0610922e8ec50ce5
// @over
struct OwSlime : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = Curve<0>(Slime(at, at.Sets(K(0).x, K(4).x, K(0).z), 0.5, o), 0.5).yzw;
        o.reflectance = K(1).z;
        o.gloss = K(1).y;
    }
}

// @program 06109abff793c2c6
// @over
struct OwSlimeOnGear : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = Curve<0>(Slime(at, at.Sets(K(0).x, K(1).y, K(0).z), 0.5, o), 0.5).yzw;
        o.reflectance = K(1).w;
        o.gloss = K(1).z;
    }
}

// What drips over floors and pipes, each in a colour of its own throw of dice.
// @program 0610a995dbbd6e78
// @over
struct OwSlimeOnFloor : IOwGraph
{
    static const float3 kThrown = float3(0.45083, 0.68916, 0.83524);
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let along = Slime(at, at.Sets(K(0).x, K(4).y, K(0).z), 0.25, o);
        o.color = Curve<0>(along, 0.25).yzw + Curve<0>(along, 0.75).xyz * kThrown;
        o.reflectance = K(1).z;
        o.gloss = K(1).y;
    }
}
