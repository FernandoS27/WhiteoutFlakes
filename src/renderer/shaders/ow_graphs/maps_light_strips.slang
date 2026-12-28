// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: strips, trims and outlines of light on the maps,
// which cover what is behind them by how bright they are.
// ============================================================================

import ow_graphs.ow_graph;

// A map that scrolls by row @p speed, scaled by the next and moved by the one before.
float2 StripUv(OwAt at, float2 uv, int speed)
{
    return at.Moved(uv, speed, speed + 1) + K(speed - 1).xy;
}

// The curves, @p fast times as fast, over and over.
float4 StripLoop(OwAt at, float fast, float end)
{
    return Curve<0>(end != 0.0 ? fmod(at.time * fast, end) : 0.0, 0.5);
}

// ---- One colour ----------------------------------------------------------------------

// @program 0610cc19618c22db
struct OwTrimBand : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let band = MClamp<0>(StripUv(at, at.uv0, 1)).x;
        o.color = band * K(4).xyz;
        o.opacity = band * Live(0) * K(3).x;
    }
}

// @program 0610cbc1f953809c
struct OwTwistedBand : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let band = MClampV<0>(StripUv(at, at.uv0, 1)).x;
        o.color = band * K(4).xyz;
        o.opacity = band * Live(0) * K(3).x;
    }
}

// @program 0610b3e4751900a7
struct OwHatchBand : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let band = MClamp<1>(StripUv(at, at.uv0, 1)).x;
        o.color = band * K(3).xyz;
        o.opacity = Curve<0>(0.0, 0.5).x * band * Live(0);
    }
}

// Its colour is where a number of the game's is between two ends.
// @program 0610fc967696a49d
struct OwGaugeBand : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let band = MClamp<1>(StripUv(at, at.uv0, 1)).x;
        let level = (clamp(Live(1), K(0).x, K(3).x) - K(0).x) * K(3).y;
        o.color = Curve<0>(level, 0.5).xyz * band;
        o.opacity = band * Live(0) * K(4).x;
    }
}

// @program 0610fd463151142f
struct OwPillarPulse : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StripLoop(at, K(0).x, K(1).x).xyz * K(2).xyz;
        o.opacity = at.Soft(K(1).y);
    }
}

// @program 061083f99c39e225
struct OwFaintPulse : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let pulse = StripLoop(at, 1.0, K(2).x).x;
        let picture = MClampV<1>(StripUv(at, at.uv0, 1)).xyz;
        o.color = pulse * picture * K(3).xyz;
        o.opacity = pulse * picture.x * K(3).x;
    }
}

// It shows where it is near the scene, and noise beats in it.
// @program 0610cc73e2153134
struct OwSeamStrip : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = M<1>(StripUv(at, at.uv0, 1)).x;
        let seam = Curve<0>(at.behind - K(7).x, 0.25).x;
        let pulse = abs(sin(K(4).x * at.time)) + K(5).x;
        let ground = seam + K(8).x;
        o.color = Curve<0>(pulse * noise * K(6).x + seam * K(3).x, 0.25).yzw + Curve<0>(ground, 0.75).xyz;
        o.opacity = ground;
    }
}

// ---- A band with noise in it, let through by a mask ----------------------------------

// @program 06109d83c7591f59
struct OwBladeTrail : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = StripUv(at, at.uv0, 4);
        let band = MClampV<3>(uv).x;
        let noise = M<0>(StripUv(at, at.uv0, 1)).x;
        o.color = MClamp<2>(uv).xyz * K(6).xyz;
        o.opacity = (noise * band * K(8).x + band) * at.Soft(K(7).x) * M<1>(at.uv1).x * Live(0) * K(9).x;
    }
}

// @program 0610951db61110a0
struct OwFrameTrail : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let band = MClampV<2>(StripUv(at, at.uv0, 4)).x;
        let noise = M<3>(StripUv(at, at.uv0, 1)).x;
        o.color = MClamp<1>(StripUv(at, at.uv0, 7)).xyz * K(12).xyz;
        let mask = M<0>(at.uv1).x * at.color.x;
        o.opacity = (noise * band * K(10).x + band) * at.Soft(K(9).x) * mask * Live(0) * K(11).x;
    }
}

// @program 06109d983fe3ff62
struct OwRoadBand : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let band = MClampV<1>(at.uv1).x;
        let noise = M<2>(StripUv(at, at.uv0, 1)).x;
        o.color = M<0>(StripUv(at, at.uv0, 4)).xyz * K(7).xyz;
        o.opacity = (noise * band + band) * Live(0) * K(6).x;
    }
}

// @program 06109b1f30013a8a
struct OwPaintedBand : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let painted = M<2>(at.uv1).xyz;
        let band = MClampV<1>(StripUv(at, at.uv0, 1)).x;
        o.color = (M<3>(StripUv(at, at.uv0, 4)).xyz * K(8).xyz + painted) * K(7).xyz;
        o.opacity = Curve<0>(0.0, 0.5).x * at.Soft(K(6).x) * painted.x * band;
    }
}

// The game fills it along the second UV set.
// @program 061090f2b4917bda
struct OwTwistedFill : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(StripUv(at, at.uv1, 1)).xyz * K(4).xyz;
        o.opacity = M<2>(at.uv0).x * MBorderU<1>(float2(at.uv1.x - Live(0), at.uv1.y)).x * Live(1) * K(3).x;
    }
}

// @program 0610e908f10e703f
struct OwWireStream : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = StripUv(at, at.uv1, 1);
        o.color = M<0>(uv).xyz * K(4).xyz;
        o.opacity = MBorder<2>(uv).x * M<1>(at.uv0).x * K(3).x;
    }
}

// ---- Neon ----------------------------------------------------------------------------

// A frame on the floor: the light runs along it over a dim ground, in a picture's colours
// or, as the game says, in two of its own.
// @program 0610b498fc2e05c0
struct OwNeonOutline : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let time = at.time * Live(0);
        let other = Live(2);
        let across = Curve<0>(at.uv0.y, 0.5);
        let along = time * K(6).xy * K(7).xy + at.uv0 + float2(0.0, K(8).x);
        let picture = MClampV<1>(along * float2(K(10).x, K(9).x)).xyz;
        let band = MClampV<2>((time * K(4).xy + at.uv0) * K(5).xy + K(3).xy).x;
        let noise = M<3>((time * K(1).xy + at.uv0) * K(2).xy + K(0).xy).x;
        let streams = band + band * noise;
        let lit = Curve<0>(0.0, 0.5).y * at.Soft(K(11).x) * Live(1);
        let tint = saturate(lerp(across.zzz, picture * K(16).xyz, picture));
        let first = tint * (lit * (K(17).xyz * other + streams) + lerp(K(18).xyz, K(19).xyz, other));
        let second = lerp(K(20).xyz, K(21).xyz * K(22).xyz, saturate(across.x * K(23).xyz));
        o.color = lerp(first, second, other);
        let ground = saturate(at.behind * K(15).x) + lerp(K(13).x, K(14).x, other);
        o.opacity = lit * (K(12).x * other + streams) + ground;
    }
}
