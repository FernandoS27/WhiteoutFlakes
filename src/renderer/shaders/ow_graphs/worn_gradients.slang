// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: the looks of the tenth year, whose gear goes over a
// gradient from one colour to another.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.ow_graph;
import ow_graphs.worn_lamps;
import ow_inputs;
import ow_light;

// ---- The gradient ----------------------------------------------------------------------------
//
// It lies along one axis of the second or the third UV set, and past a line across it, along
// the other axis, another begins. Which set and which axis, by pairs of rows of which the
// first is no less than the second.

float2 GradientUv(OwAt at)
{
    return lerp(at.uv1, at.uv2, Ge(K(2), K(3)).xy);
}

float GradientAlong(OwAt at)
{
    let uv = GradientUv(at);
    return saturate(lerp(uv.x, uv.y, Ge(K(4), K(5)).x));
}

// 1 past the line of row @p row + 2, across the axis that row and the next choose. Colours have
// one each for red, green and blue, and what is a number alone takes .x.
float3 GradientPast(OwAt at, int row)
{
    let uv = GradientUv(at);
    let across = lerp(uv.yyy, uv.xxx, Ge(K(row), K(row + 1)).xyz);
    return Ge(across.xyzz, K(row + 2)).xyz;
}

// Two gradients, the one past the line from rows 6 and 7,
float3 GradientColors(OwAt at)
{
    let along = GradientAlong(at) - K(1).x;
    return lerp(along * K(8).xyz + K(9).xyz, along * K(6).xyz + K(7).xyz, GradientPast(at, 24));
}

// or past the line the colours of a curve, of which one is thrown with dice.
[ForceInline]
float3 GradientCurved<let kCurves : int>(OwAt at)
{
    static const float3 kDice = float3(0.45083, 0.68916, 0.83524);
    let along = GradientAlong(at);
    let curved = Curve<kCurves>(along, 0.25).xyz + Curve<kCurves>(along, 0.75).xyz * kDice;
    return lerp((along - K(1).x) * K(6).xyz + K(7).xyz, curved, GradientPast(at, 22));
}

// Lays @p colors over the gear where @p mask has them and no plating is. What has them glows
// toward the edge, except its lamps, and reflects as its side of the line says. Those rows
// begin at @p row.
void GradientOver(OwAt at, float3 colors, float mask, int row, inout GearLook g)
{
    let plated = 1.0 - g.bare;
    let straight = smoothstep(K(0).y, K(0).x, GearFacing(at, g.normal, 1));
    let level = lerp(K(row + 2).x, K(row + 3).x, GradientPast(at, row + 4).x);
    let glow = (K(row).x - straight) * (K(row + 1).x - g.lamp) * level;
    let metal = lerp(saturate(K(row + 8).x), saturate(K(row + 9).x), GradientPast(at, row + 10).x);
    g.glow = lerp(g.glow, glow, mask * (K(row + 7).x - plated));
    g.reflectance = lerp(g.reflectance, metal, mask * (K(row + 13).x - plated));
    g.color = lerp(g.color, g.color * colors, mask * (K(row + 17).xyz - plated));
}

// ---- Of two gradients ------------------------------------------------------------------------

// @program 06108651e9731aca
struct OwGradientGear : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 29);
        GradientOver(at, GradientColors(at), M<4>(at.uv0).x, 10, g);
        g.Draw(o);
    }
}

// @program 0610c4aa39c1feec
struct OwGradientOneTint : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 29);
        g.Tint(M<4>(at.uv0).x, 30, 31, 32);
        GradientOver(at, GradientColors(at), M<5>(at.uv0).x, 10, g);
        g.Draw(o);
    }
}

// @program 0610e041c9968ea7
struct OwGradientTwoTints : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 29);
        g.Tints(M<4>(at.uv0).xy, 30);
        GradientOver(at, GradientColors(at), M<5>(at.uv0).x, 10, g);
        g.Draw(o);
    }
}

// With holes in it.
// @program 0610d8f20a2304f3
struct OwGradientCut : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(29).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 29);
        g.Tints(M<5>(at.uv0).xy, 31);
        GradientOver(at, GradientColors(at), M<6>(at.uv0).x, 10, g);
        g.Draw(o);
    }
}

// With small patterns besides, seen from near.
// @program 06109bbb69186ab8
struct OwGradientPatterned : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 29);
        GearPatterns<5>(at, K(30), 31, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 55);
        GradientOver(at, GradientColors(at), M<6>(at.uv0).x, 10, g);
        g.Draw(o);
    }
}

// And with patterns too. Lucio's lamps are in the colours of the song he plays.
// @program 0610953c2a801de8
struct OwGradientLucio : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.012892, 0.38701, 0.61374);
        var g = GearMaps<2, 3>(at, 29);
        GearPatterns<6>(at, K(30), 31, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 55);
        GradientOver(at, GradientColors(at), M<7>(at.uv0).x, 10, g);
        g.color = lerp(g.color, LucioSong<5>(g.glow, kDice), g.lamp);
        g.Draw(o);
    }
}

// ---- Of a gradient and a curve ---------------------------------------------------------------

// @program 0610b5e79a7291bf
struct OwGradientCurve : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 27);
        GradientOver(at, GradientCurved<4>(at), M<5>(at.uv0).x, 8, g);
        g.Draw(o);
    }
}

// @program 0610a8e9cbe78b0e
struct OwGradientCurveOneTint : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 27);
        g.Tint(M<4>(at.uv0).x, 28, 29, 30);
        GradientOver(at, GradientCurved<5>(at), M<6>(at.uv0).x, 8, g);
        g.Draw(o);
    }
}

// @program 061097b53c3e2da7
struct OwGradientCurveTwoTints : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 27);
        g.Tints(M<4>(at.uv0).xy, 28);
        GradientOver(at, GradientCurved<5>(at), M<6>(at.uv0).x, 8, g);
        g.Draw(o);
    }
}

// With holes in it.
// @program 0610cb74e35c6228
struct OwGradientCurveCut : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(27).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 27);
        g.Tints(M<5>(at.uv0).xy, 29);
        GradientOver(at, GradientCurved<6>(at), M<7>(at.uv0).x, 8, g);
        g.Draw(o);
    }
}

// Bastion's gun, which can be plated.
// @program 06108e8bd1391d9e
struct OwGradientBastionGun : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 27);
        GearPlate<7, 8>(at, 31, g);
        g.Tint(M<4>(at.uv0).x, 28, 29, 30);
        GradientOver(at, GradientCurved<5>(at), M<9>(at.uv0).x, 8, g);
        g.Draw(o);
    }
}

// Bastion's tracks. The game moves all their maps along as he drives, by two of its values
// that come one after the other, and leaves the gradient where it is.
// @program 06109781b527a8a2
struct OwGradientBastionTracks : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let driven = asint(K(27).y);
        let along = float2(Live(driven), Live(driven + 1));
        var track = at;
        track.uv0 += along;
        track.uv1 += along;
        track.uv2 += along;
        var g = GearMaps<2, 3>(track, 27);
        // Which UV sets these are on comes one number later than on other gear.
        g.occlusion = M<0>(GearUv(track, K(27).z)).w;
        g.lamp = Power(M<1>(GearUv(track, K(27).w)).x, 2.2);
        g.glow = g.lamp * K(27).x;
        GradientOver(at, GradientCurved<4>(at), M<5>(at.uv0).x, 8, g);
        g.Draw(o);
    }
}
