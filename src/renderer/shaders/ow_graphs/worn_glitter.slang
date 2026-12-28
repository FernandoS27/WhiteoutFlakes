// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: gear that shimmers in a ramp's colours by the angle,
// and mostly glitters too.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.ow_graph;
import ow_inputs;
import ow_light;

// GearAddGlitter for gear that can be plated, where nothing glitters. The noise which shifts
// the colours need not lie after the other maps.
[ForceInline]
void WornGlitter<let kColors : int, let kNoise : int>(OwAt at, int row, inout GearLook g)
{
    let curve = saturate(GearRamp<kColors + 1>(g.facing).x);
    let mask = M<kColors + 3>(at.uv0).x;
    let there = curve * mask;
    let still = M<kColors + 2>(K(row + 1).zw * at.uv0).x;
    let other = M<kColors + 2>((K(row + 1).xy * at.time + at.pos.xy) * K(row + 1).zw).x;
    let spark = still * other * K(row + 3).x;
    let sharp = there * spark * K(row + 3).y;
    let glitter = lerp(g.color, spark * K(row + 2).xyz, saturate(sharp));
    let level = dot(glitter, float3(1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0));
    g.glow = lerp(g.glow, level, saturate(sharp * mask) * g.bare);
    g.color += (GearShimmer<kColors, kNoise>(at, curve, row) + glitter - g.color) * there * g.bare;
}

// ---- Shimmer alone ---------------------------------------------------------------------------

// @program 0610d51862152f50
struct OwShimmerTwoTints : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPatterns<5>(at, K(1), 2, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 26);
        GearAddShimmer<6>(at, 32, g);
        g.Draw(o);
    }
}

// ---- Glitter ---------------------------------------------------------------------------------

// @program 0610a2d0182ad4d1
struct OwGlitterGear : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPatterns<4>(at, K(1), 2, 1.0, g);
        GearAddGlitter<5>(at, 26, g);
        g.Draw(o);
    }
}

// @program 061080c43233217a
struct OwGlitterTwoTints : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPatterns<5>(at, K(1), 2, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 26);
        GearAddGlitter<6>(at, 32, g);
        g.Draw(o);
    }
}

// @program 0610decf943b2209
struct OwGlitterPlated : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPatterns<5>(at, K(1), 2, 1.0 - GearPlated<6>(at, 26), g);
        GearPlate<6, 7>(at, 26, g);
        WornGlitter<8, 12>(at, 31, g);
        g.Draw(o);
    }
}

// The noise is map 13 of the game's, which comes in the empty place 5.
// @program 0610d3e5f40c5890
struct OwGlitterPlatedTwoTints : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPatterns<6>(at, K(1), 2, 1.0 - GearPlated<7>(at, 32), g);
        GearPlate<7, 8>(at, 32, g);
        g.Tints(M<4>(at.uv0).xy, 26);
        WornGlitter<9, 5>(at, 37, g);
        g.Draw(o);
    }
}

// Moira's lamps are in one of three pairs of colours: by the number of her grasp, which
// heals or hurts, and where map 12 says in those of a curve.
// @program 0610ce75874a2ea6
struct OwMoiraGlitter : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 5);
        GearPatterns<6>(at, K(6), 7, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 31);
        GearAddGlitter<7>(at, 37, g);
        let past = saturate(g.lamp) - K(0).x;
        let curved = Curve<5>(g.lamp, 0.5).xyz;
        let resting = lerp(past * K(2).xyz + K(3).xyz, curved, saturate(M<12>(at.uv0).x * Live(1)));
        g.color += lerp(resting, past * K(0).yzw + K(1).xyz, saturate(Live(0))) * g.lamp;
        g.Draw(o);
    }
}

// ---- Glitter on what is cut out --------------------------------------------------------------

// @program 0610da330f485345
struct OwGlitterCut : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(0).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 0);
        GearPatterns<5>(at, float4(K(1).yzw, K(2).x), 3, 1.0, g);
        GearAddGlitter<6>(at, 27, g);
        g.Draw(o);
    }
}

// @program 0610880619c33131
struct OwGlitterCutOneTint : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(0).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 0);
        GearPatterns<6>(at, float4(K(1).yzw, K(2).x), 3, 1.0, g);
        g.Tint(M<5>(at.uv0).x, 27, 28, 29);
        GearAddGlitter<7>(at, 30, g);
        g.Draw(o);
    }
}

// And with more that glows while a number of the game's says so.
// @program 0610830c9f0a351f
struct OwGlitterCutGlowing : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(1).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 1);
        GearPatterns<5>(at, float4(K(2).yzw, K(3).x), 4, 1.0, g);
        GearAddGlitter<6>(at, 28, g);
        g.glow += M<11>(at.uv0).x * Live(0);
        g.Draw(o);
    }
}
