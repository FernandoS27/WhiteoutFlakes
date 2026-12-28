// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: more moving pictures: marks and rings in the colours
// of a ramp, screens, and pictures that break up.
// ============================================================================

import ow_graphs.ow_graph;

// ---- In the colours of a ramp -----------------------------------------------------------
//
// Several maps and noises are added up, and the sum is looked up in a map of colours. One
// of the maps is shoved about by a noise, as hard as a curve says.

// Scrolled by the product of row @p row and the next, scaled by the one after.
float2 RampUv(OwAt at, int row)
{
    return (K(row).xy * at.time * K(row + 1).xy + at.uv0) * K(row + 2).xy;
}

// It swells and fades with the time, at least by the row after @p row.
float RampBeat(OwAt at, int row)
{
    return abs(sin(K(row).x * at.time)) + K(row + 1).x;
}

// One of its noises comes out of a stack of pictures, of which this is the first; so in the
// next two.
// @program 0610fd89776e1245
struct OwRampSpray : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = Curve<0>(K(14).x * at.time, 0.5);
        if (M<7>(at.uv0).x < loop.z)
            discard;
        let still = M<5>(at.uv0);
        let shoved = M<4>((M<6>(RampUv(at, 0)).x - K(3).xy) * loop.y + at.uv0).x;
        let noise = M<3>(RampUv(at, 5) + K(4).xy).x + M<2>(RampUv(at, 9) + K(8).xy).x;
        o.color = MClamp<1>(float2(noise * K(13).x + still.x + shoved, 0.0)).xyz * K(15).xyz;
        o.opacity = Curve<0>(0.0, 0.5).x * still.w;
    }
}

// @program 0610f6e02f3e441d
struct OwRampStrip : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = Curve<0>(K(0).x * at.time, 0.5);
        let still = M<6>(at.uv0);
        let shoved = M<5>(loop.y * (M<1>(RampUv(at, 1)).x - K(4).xy) + at.uv0).x;
        let noise = M<4>(RampUv(at, 6) + K(5).xy).x + M<3>(RampUv(at, 10) + K(9).xy).x;
        o.color = MClamp<2>(float2(noise * K(14).x + still.x + shoved, 0.0)).xyz * K(15).xyz;
        o.opacity = loop.x * still.w;
    }
}

// @program 0610b6bfddbafc0d
struct OwRampPlane : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<6>(at.uv0).x < K(1).x)
            discard;
        let loop = Curve<0>(K(0).x * at.time, 0.5);
        let still = M<4>(at.uv0);
        let shoved = M<3>(loop.y * (M<5>(RampUv(at, 1)).x - K(4).xy) + at.uv0).x;
        let noise = M<1>(RampUv(at, 10) + K(9).xy).x * K(14).x + M<2>(RampUv(at, 6) + K(5).xy).x * K(15).x;
        o.color = MClamp<7>(float2(shoved + still.x + noise * K(16).x, 0.0)).xyz * K(17).xyz;
        o.opacity = Curve<0>(0.0, 0.5).x * still.w;
    }
}

// Each part of these two beats at a pace of its own. The shoved map of the first grows as
// the thing lives; ours is at its start.
// @program 0610cb282930aa7c
struct OwRampBeatsGrown : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<6>(at.uv0).x < K(1).x)
            discard;
        let life = Curve<0>(0.0, 0.5);
        let still = M<4>(at.uv0);
        let shove = Curve<0>(K(0).x * at.time, 0.5).z * (M<5>(RampUv(at, 1)).x - K(4).xy);
        let shoved = MClamp<3>((at.uv0 - K(5).xy + shove) / life.xy + K(6).xy).x;
        let first = M<1>(at.uv0 * K(14).xy + K(11).xy).x * life.w * K(15).x;
        let second = M<2>(at.uv0 * K(10).xy + K(7).xy).x * RampBeat(at, 17) * K(16).x;
        let level = still.x + still.x * RampBeat(at, 23) * K(25).x + (first + second) * K(19).x +
                    shoved * RampBeat(at, 21) * K(20).x;
        o.color = MClamp<7>(float2(level, 0.0)).xyz * K(28).xyz;
        o.opacity = still.w * K(27).x;
    }
}

// @program 0610cc69d3ecdf86
struct OwRampBeats : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<6>(at.uv0).x < K(1).x)
            discard;
        let still = M<4>(at.uv0);
        let shove = Curve<0>(K(0).x * at.time, 0.5).x * (M<5>(RampUv(at, 1)).x - K(4).xy);
        let shoved = M<3>(shove + at.uv0).x;
        let first = M<1>(at.uv0 * K(12).xy + K(9).xy).x * Curve<0>(0.0, 0.5).y * K(13).x;
        let second = M<2>(at.uv0 * K(8).xy + K(5).xy).x * RampBeat(at, 15) * K(14).x;
        let level = still.x + still.x * RampBeat(at, 21) * K(23).x + (first + second) * K(17).x +
                    shoved * RampBeat(at, 19) * K(18).x;
        o.color = MClamp<7>(float2(level, 0.0)).xyz * K(25).xyz * K(26).xyz;
        o.opacity = still.w * K(24).x;
    }
}

// A ring that two bands of light run around, one on each of two UV sets.
// @program 06109365ca97f5ae
struct OwRampRing : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;

    static float Band(float2 uv, float2 moved)
    {
        return MClampV<5>(moved + uv).x * MBorderV<4>(uv).x;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let bright = Curve<0>(K(7).x * at.time, 0.75);
        let moves = Curve<0>(K(7).x * at.time, 0.25);
        let shoved = (M<3>(RampUv(at, 1) + K(0).xy).x - K(4).xy) * moves.z + at.uv0;
        let mark = MBorder<8>(shoved).x;
        let level = MBorder<1>(shoved).x * K(6).x + M<2>(moves.xy + at.uv1).x * moves.w + mark;
        let color = MClamp<7>(float2(level, 0.0)).xyz * mark * bright.z * K(9).xyz;
        let runs = Curve<0>(at.time, 0.75).xy;
        o.color = (M<6>(at.uv1).x * bright.w * K(8).xyz + color) *
                  saturate(Band(at.uv1, runs) + Band(at.uv2, runs));
    }
}

// Rings on the ground, bent by a noise as hard as the game's number says, with seams where
// they meet the scene.
// @program 0610f8b89411a313
struct OwRampRings : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let life = Curve<0>(0.0, 0.5);
        let bends = Live(0) < K(4).x ? life.x : life.y;
        let bend = M<2>(at.Moved(at.uv0, 5, 6)).x;
        let first = M<5>((bend - K(3).xy) * bends + K(2).xy * at.time + at.uv1).x;
        let second = M<4>(K(8).xy * at.uv0 + (bend - K(7).xy) * bends).x;
        let seams = Curve<0>(at.behind - K(0).x, 0.5).z + Curve<0>(at.behind - K(1).x, 0.5).w;
        o.color = MClamp<3>(float2(first * K(9).x + seams + second, 0.0)).xyz * K(10).xyz * K(11).xyz;
        o.opacity = MClamp<1>(at.uv0).x;
    }
}

// ---- Pictures a noise bends -----------------------------------------------------------------

// Two noises crossed bend a band that runs along it, its ends, and a third noise.
// @program 06108121cf2aed9c
struct OwBentStream : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = Curve<0>(at.time, 0.25);
        let noise = M<2>(K(4).xy * at.uv0 + K(5).xy * at.time).x *
                    M<1>(K(6).xy * at.uv0 + K(7).xy * at.time).x;
        let band = MBorderV<5>(loop.yz + at.uv0 + loop.w * (noise * K(0).xy - K(1).xy)).x;
        let ends = MBorderU<4>(loop.w * (noise * K(2).xy - K(3).xy) + at.uv0).x;
        let grain = M<3>(K(9).xy * at.time + K(8).xy * at.uv0 + loop.w * (noise * K(10).xy - K(11).xy)).x;
        let level = band * ends * grain;
        o.color = Curve<0>(level * K(12).x * K(13).x, 0.75).xyz;
        o.opacity = loop.x * level * K(14).x * K(15).x;
    }
}

// A mark lies over a picture in a curve's colours, and is moved where a noise is bright.
// @program 0610e2297c99aab8
struct OwNoisedMark : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = M<2>(at.Moved(at.uv0, 5, 4)).x;
        let mark = MBorder<3>(K(2).xy * at.uv0 + K(3).xy + smoothstep(K(0).y, K(0).x, noise) * K(1).xy);
        let ground = M<1>(at.uv0);
        o.color = noise * lerp(mark.xyz * K(7).xyz, Curve<0>(ground.x, 0.5).yzw, K(8).xyz - mark.w);
        o.opacity = Curve<0>(0.0, 0.5).x * ground.w + mark.w * K(6).x;
    }
}

// ---- Screens ----------------------------------------------------------------------------

// Two marks that come and go over a picture that stays, in a curve's colours.
// @program 0610ca965e71f2c0
struct OwCurvedStandMarks : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = MBorder<2>((K(4).xy + at.uv0) * K(5).xy * K(6).xy * K(7).xy).x *
                    Curve<0>(fmod(K(3).x * at.time, K(1).x), 0.25).y;
        let second = MBorder<3>((K(0).xy + at.uv0) * K(1).xy * K(2).xy).x *
                     Curve<0>(fmod(at.time, K(1).x), 0.25).x;
        o.color = Curve<0>(first + MBorder<1>(at.uv0).x - second, 0.75).xyz;
        o.opacity = K(1).x;
    }
}

// @program 0610e9bf545d2186
struct OwCurvedStandMark : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mark = MBorder<2>((K(0).xy + at.uv0) * K(1).xy * K(2).xy).x *
                   Curve<0>(fmod(at.time, K(1).x), 0.5).x;
        o.color = Curve<0>(MBorder<1>(at.uv0).x - mark, 0.5).yzw;
        o.opacity = K(1).x;
    }
}

// On a wall: lines, a window cut out of them, and a seam where it meets the scene, all
// flickering.
// @program 0610e59344f84fc6
struct OwWallFlicker : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let flicker = Curve<0>(fmod(K(2).x * at.time, K(0).x), 0.25).x;
        let lines = M<2>(at.time * K(9).xy + K(7).xy * at.uv0 * K(8).xy).x;
        let window = MBorder<3>((at.uv1 - K(3).xy) / K(4).xy + K(5).xy).x;
        let shown = Curve<0>(at.behind - K(6).x, 0.25).y + lines - window;
        let noise = M<1>(at.time * K(1).xy + K(0).xy * at.uv1).x;
        o.color = Curve<0>(flicker * (shown + K(10).x), 0.75).xyz;
        o.opacity = (noise * flicker * (shown + K(11).x) + K(12).x) * Live(0);
    }
}

// A picture torn sideways in strips that jump, more so to the right, and its red, green and
// blue each by as much as its map says.
// @program 0610e5c6d683db18
struct OwTornPicture : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;

    static float Thrown(float x)
    {
        return frac(543.25 * sin(dot(float2(x, x), float2(3525.5, -54.341))));
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let time = frac(K(4).x * at.time);
        let jumps = Thrown(trunc(time * K(3).x)) < K(1).x ? 1.0 : 0.0;
        let torn = Thrown(time + trunc(K(5).x * at.uv0.x) / K(6).x) * jumps *
                   M<0>(float2(time + at.uv0.x, at.uv0.y)).x * K(7).x;
        let red = M<1>(float2(torn + at.uv0.x, at.uv0.y));
        let green = M<2>(at.uv0);
        let blue = M<4>(float2(torn * at.uv0.x * K(2).x + at.uv0.x, at.uv0.y));
        if (max(blue.w, max(red.w, green.w)) * K(9).x < 0.001)
            discard;
        let lines = M<3>(float2(K(0).x * at.uv0.x, K(0).y * at.uv0.y + K(1).x * at.time)).x;
        o.color = float3(red.x, green.y, blue.z) * lines * K(8).xyz;
    }
}

// Lines run down a picture. The game now and then flips through a stack of them; ours is
// the first.
// @p color is the row that tints it, and the next says where it ends.
void DrawFlippedPicture(OwAt at, int color, inout OwDrawn o)
{
    let picture = M<0>(at.uv0);
    let lines = M<1>(float2(at.uv0.x, K(0).x * at.time + at.uv0.y)).x;
    if (picture.w * lines * K(color + 1).x < 0.001)
        discard;
    o.color = picture.xyz * lines * K(color).xyz;
}

// @program 06108e403ddbba7f
struct OwFlippedPicture : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawFlippedPicture(at, 9, o);
    }
}

// @program 06109ab716d50683
struct OwFlippedPictureToo : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawFlippedPicture(at, 10, o);
    }
}
