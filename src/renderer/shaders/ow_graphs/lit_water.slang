// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: water that is seen through, in channels, basins
// and falls, and a pane of ice.
//
// What is behind is tinted, and a share of the water's own colour and what it mirrors come
// on top. By the angle it goes from one tint to another, and from one share to another.
// ============================================================================

import ow_graphs.ow_graph;

// Two maps of waves that drift each its own way, both bent by a third.
float3 ClearWaves(OwAt at)
{
    let bend = Bump(M<2>(K(3).xy * at.uv0)).xy;
    let one = Bump(M<0>(K(4).xy * at.uv0 + K(5).xy * at.time + K(6).xy * bend));
    let two = Bump(M<1>(K(0).xy * at.uv0 + K(1).xy * at.time + K(2).xy * bend));
    return at.Bend((one + two) * K(7).xyz);
}

// How much of its own colour it shows: from @p edge on to @p facing the eye.
float ClearShare(OwAt at, float3 waves, float edge, float facing, float3 lean, float by)
{
    return saturate(lerp(edge, facing, saturate(Power(dot(lean + at.v, waves), by))));
}

void DrawClearWater(OwAt at, float3 waves, float share, float3 color, float gloss, inout OwDrawn o)
{
    let tint = lerp(K(13).xyz, K(14).xyz, saturate(Power(dot(K(15).xyz + at.v, waves), K(16).xyz)));
    o.color = color * share;
    o.clear = 1.0 - share;
    o.through = tint * o.clear;
    o.normal = waves;
    o.gloss = gloss;
    o.headOn = 0.04;
}

// @program 0610c89b1a2e4627 06109cb4ea7293dc
// @over
struct OwClearWater : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = ClearWaves(at);
        let share = ClearShare(at, waves, K(9).x, K(10).x, K(11).xyz, K(12).x);
        DrawClearWater(at, waves, share, K(8).yzw, K(8).x, o);
    }
}

// With its numbers in other rows.
// @program 0610f14a40d87686
// @over
struct OwClearWaterRound : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = ClearWaves(at);
        let share = ClearShare(at, waves, K(8).x, K(9).x, K(10).xyz, K(11).x);
        DrawClearWater(at, waves, share, K(12).xyz, K(7).x, o);
    }
}

// @program 0610ac955b415ab4
// @over
struct OwClearWaterTiered : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = ClearWaves(at);
        let share = ClearShare(at, waves, K(8).x, K(9).x, K(10).xyz, K(11).x);
        DrawClearWater(at, waves, share, K(12).xyz, K(4).x, o);
    }
}

// Falling water, which mirrors nothing but the sun.
// @program 0610f4ea9aed012f 0610e32ba0c2bcf8
// @over
struct OwFallingWater : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = ClearWaves(at);
        let share = ClearShare(at, waves, K(9).x, K(10).x, K(11).xyz, K(12).x);
        DrawClearWater(at, waves, share, K(8).yzw, K(8).x, o);
        o.mirrors = 0.0;
    }
}

// In the shade: the sun does not reach it.
// @program 0610de513132d812
// @over
struct OwShadedWater : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = ClearWaves(at);
        let share = ClearShare(at, waves, K(9).x, K(10).x, K(11).xyz, K(12).x);
        DrawClearWater(at, waves, share, K(8).yzw, K(8).x, o);
        o.sun = 0.0;
    }
}

// A pane of ice: snow on it covers what is behind the more the flatter it is looked at, and lies
// a little deeper than its glass.
// @program 0610d80d7813667f
// @over
struct OwClearIce : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let ice = M<0>(at.uv0).xyz;
        let bent = at.Bend(Bump(M<1>(at.uv0)));
        let snow = M<2>((at.Aside() * float2(1.0, K(0).x) * K(1).xy + at.uv0) * K(2).xy).x;
        let share = saturate(snow + K(4).x - dot(K(5).xyz + at.v, bent) * dot(K(6).xyz + at.v, bent));
        o.color = ice * share;
        o.clear = 1.0 - share;
        o.through = ice * o.clear;
        o.normal = bent;
        o.gloss = K(3).x;
        o.headOn = 0.04;
    }
}
