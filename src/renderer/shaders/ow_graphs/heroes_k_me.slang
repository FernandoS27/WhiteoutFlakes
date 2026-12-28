// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: what glows on the heroes and their gear, Kiriko to
// Mercy.
// ============================================================================

import ow_graphs.ow_graph;

// Two noises in a curve's colours over a picture, on Kiriko and Tracer.
// @program 061087c441834a43
struct OwKirikoStreams : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = M<3>(at.time * K(2).xy + K(1).xy * at.uv0).x + K(6).x;
        let second = M<2>(at.time * K(4).xy + K(3).xy * at.uv0).x + K(5).x;
        o.color = M<1>(at.uv0).xyz * Curve<0>(first * second * Curve<0>(at.Facing(K(0).xyz), 0.5).x, 0.5).yzw;
    }
}

// Lifeweaver's barrier: cells that flash one after another, brighter toward the edge.
// @program 0610986e2db39a51
struct OwLifeweaverCells : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let grain = M<2>(K(1).xy * at.uv0).x;
        let cells = MMirror<2>(K(2).xy * at.uv0 * K(3).xy).x;
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.5);
        let noise = M<1>(at.Moved(at.uv1, 5, 6) + K(4).xy).x;
        let blinks = abs(abs(sin(K(10).x * at.time)) - grain) + K(11).x;
        o.color = K(14).xyz;
        o.opacity = (blinks * (abs(K(8).x - cells) + K(9).x) * edge.y * K(12).x + edge.x +
                     noise * cells * K(7).x) * K(13).x;
    }
}

// ---- Lucio's amplifier -----------------------------------------------------------------
//
// How full it is cuts it, and it is in one song's colours or the other's (OwAmplifier).

// One song's: up to a line along it in a map's colours, and past it in a curve's.
float3 AmplifierSong(OwAt at, float3 before, float3 past, float light, int row)
{
    let glow = saturate(Power(light * K(row + 1).xyz, K(row + 2).xyz)) - Ge(at.uv0.xxxx, K(row)).xyz;
    return lerp(before, glow + past, Ge(at.uv0.xxxx, K(row + 3)).xyz);
}

void DrawAmplifierSongs(OwAt at, float noise, float full, inout OwDrawn o)
{
    let base = M<7>(at.uv0).x;
    let mask = M<6>(at.uv0).x;
    let level = (base + noise * K(12).xy) * mask * full;
    let healing = AmplifierSong(at, MClamp<5>(level).xyz, Curve<0>(level.x, 0.75).xyz, mask + base, 4);
    let speed = AmplifierSong(at, MClamp<1>(level).xyz, Curve<0>(level.x, 0.25).xyz, mask + base, 8);
    o.color = lerp(healing, speed, Live(1));
    o.glow = level.x;
}

// @program 0610a416848bc71d
struct OwAmplifierSongs : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = (M<4>(at.Moved(at.uv0, 0, 1)).x - K(2).xy) * K(3).xy;
        let full = MClamp<2>(at.uv0 - float2(0.0, Live(0))).x;
        DrawAmplifierSongs(at, M<3>(bend + at.uv0).x, full, o);
    }
}

// @program 0610b698dd08d34e
struct OwAmplifierSongsAround : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = (M<4>(at.Moved(at.uv0, 0, 1)).x - K(2).xy) * K(3).xy;
        let full = M<2>(at.uv0 - float2(0.0, Live(0))).x;
        DrawAmplifierSongs(at, MClampV<3>(bend + at.uv0).x, full, o);
    }
}

// @program 0610e4d814f29655
struct OwAmplifierSnowFox : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let base = M<0>(at.uv0).x;
        let mask = M<2>(at.uv0).x;
        let bend = (M<3>(at.Moved(at.uv0, 0, 1)).x - K(2).xy) * K(3).xy;
        let noise = M<1>(bend + at.uv0).x;
        let level = float2((base + noise * K(4).x) * mask, 0.0);
        o.color = lerp(MClamp<4>(level).xyz, MClamp<5>(level).xyz, Live(0));
        o.glow = (base + noise * K(5).x) * mask;
    }
}

// @program 0610e859e0ddcc71
struct OwAmplifierJazzy : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let full = MClamp<2>(at.uv0 - float2(0.0, Live(1))).x;
        let picture = M<1>(at.uv0);
        let level = float2(full * picture.x, 0.0);
        o.color = lerp(MClamp<3>(level).xyz, MClamp<0>(level).xyz, Live(0));
        o.glow = K(0).x;
        if (picture.w + abs(full - K(1).x) < 0.001)
            discard;
    }
}

// The screen on another of his amplifiers: by a number a picture for each song, dim or
// in two colours of its own, or a noise.
// @program 0610ff35a3418c4d
struct OwAmplifierScreen : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let healing = M<1>(at.uv0).xyz;
        let speed = M<3>(at.uv0).xyz;
        let mask = M<2>(at.uv0).x;
        let bend = M<4>(K(0).xy * at.uv0 + at.time * K(1).xy).x * K(4).xy;
        let noise = M<4>(bend + at.time * K(3).xy + K(2).xy * at.uv0).x;
        let which = Live(1);
        if (Same(which, K(0).x) + Same(which, K(1).x) != 0.0)
            o.color = lerp(healing * K(8).xyz, speed * K(9).xyz, Live(0)) * mask;
        else if (Same(which, K(7).x) != 0.0)
            o.color = lerp(healing, speed, Live(0));
        else if (Same(which, K(5).x) != 0.0)
            o.color = lerp(healing.z * Curve<0>(noise, 0.75).xyz * K(5).xyz,
                           Curve<0>(noise, 0.25).xyz * speed.x * K(6).xyz, Live(0));
    }
}

// @program 0610a9b7b78e8cdb
struct OwLucioLines : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.33226, 0.28826, 0.38272);
        let lines = M<1>(at.uv0).x;
        let speed = Curve<0>(lines, 0.16667).xyz + Curve<0>(lines, 0.5).xyz * kDice;
        o.color = Power(at.Facing(K(1).xyz), K(2).xyz) * lerp(Curve<0>(lines, 0.83333).xyz, speed, Live(0)) *
                  K(0).xyz;
    }
}

// The screen of his arcade body: a picture, and light that falls off from a corner. The
// game shows one picture after another; ours is the first.
// @program 06109970923181a8
struct OwLucioPixels : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let off = length(at.uv0 - K(0).x);
        o.color = Power(off, K(6).xyz) * K(7).xyz + MClamp<0>((at.uv0 - K(0).xy) / K(1).xy + K(2).xy).xyz;
        o.glow = Power(off, K(4).x) * K(5).x;
    }
}

// ---- Mei ---------------------------------------------------------------------------

// Where ice is looked into: what is around is seen in it, by where it faces, and what
// is in it moves aside.
float2 MeiIceAround(OwAt at, int facing, int aside, float up)
{
    return OwGameWorld(at.n).xy * K(facing).xy * K(facing + 1).xy +
           at.Aside() * float2(1.0, up) * K(aside).xy;
}

// A picture in a colour of its own, from three rows.
float3 MeiPicture(float picture, int row)
{
    return (picture * K(row + 1).xyz + K(row + 2).xyz - K(row + 3).xyz) * K(row).xyz;
}

// The ice she freezes in, with snow on what looks up. The game also brightens it about
// the middle of the thing on the screen, which we do not have: ours is as in the middle.
// @program 0610c066cd13cfa1
struct OwMeiIceBlock : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.012892, 0.38701, 0.61374);
        let up = min(max(dot(K(2).xyz, OwGameWorld(at.n)), K(4).x), K(2).y);
        let snow = saturate(Curve<0>(K(10).y * (up - K(4).x), 0.125).z);
        let middle = Curve<0>(length(K(10).xy * K(11).xy), 0.125).y;
        let shine = M<1>((at.uv0 + MeiIceAround(at, 6, 5, K(4).x) * K(8).xy) * K(9).xy).x;
        let level = lerp(middle + at.Facing(K(13).xyz) * shine * K(12).x, K(14).x, M<2>(at.uv0).x * K(15).x);
        let picture = M<5>(K(3).xy * at.uv0).x;

        let still = lerp(Curve<0>(level, 0.875).xyz, MeiPicture(picture, 16), snow);
        let ice = Curve<0>(level, 0.375).xyz + Curve<0>(level, 0.625).xyz * kDice;
        o.normal = at.Bend(lerp(Bump(M<3>(at.uv0)), Bump(M<4>(K(1).xy * at.uv0)), snow));
        o.color = lerp(still, lerp(ice, MeiPicture(picture, 20), snow), Same(K(0).x, Live(0)));
        o.reflectance = lerp(K(27).x, K(28).x, snow);
        o.gloss = lerp(K(25).x, picture * K(26).x, snow);
        o.glow = lerp(Curve<0>(at.Facing(K(0).xyz), 0.125).x, K(24).x, snow);
    }
}

// The gauge on another of her guns (OwMeiGauge).
// @program 0610b3da1ddc45e8
struct OwMeiGaugeCurved : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shine = M<1>((MeiIceAround(at, 5, 4, K(3).x) * K(7).xy + at.uv0) * K(8).xy).x;
        let level = lerp(shine * K(10).x * at.Facing(K(11).xyz) + K(9).x, K(12).x, M<2>(at.uv0).x * K(13).x);
        let picture = M<5>(K(2).xy * at.uv0).x;
        let still = lerp(Curve<0>(level, 0.75).xyz, MeiPicture(picture, 14), saturate(K(18).xyz));
        let fired = lerp(Curve<0>(level, 0.25).yzw, MeiPicture(picture, 19), saturate(K(23).xyz));
        o.normal = lerp(at.Bend(Bump(M<3>(at.uv0))), at.Bend(Bump(M<4>(K(1).xy * at.uv0))),
                        saturate(K(26).xyz));
        o.color = lerp(still, fired, Same(K(0).x, Live(0)));
        o.reflectance = K(30).x;
        o.gloss = lerp(K(27).x, picture * K(28).x, saturate(K(29).x));
        o.glow = lerp(Curve<0>(at.Facing(K(0).xyz), 0.25).x, K(24).x, saturate(K(25).x));
    }
}

// Her blaster's dial, and a hand that moves and grows with it.
// @program 061085eb6477a8c5
struct OwMeiDial : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let turned = Live(0) - K(0).x;
        let dial = MBorder<1>(at.uv0).x;
        let hand = MClamp<2>(turned * K(1).zw + K(2).xy +
                             (turned * K(0).yz + K(1).xy) * (K(3).xy * at.time + at.uv2)).x;
        o.color = Curve<0>(Live(0), 0.5).xyz * dial * K(5).xyz;
        o.opacity = (dial + hand) * K(4).x;
    }
}

// @program 06109ef4c6a64968
struct OwTintedPicture : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.uv0).xyz * K(0).xyz;
    }
}

// ---- Mercy -------------------------------------------------------------------------

// @program 0610adfa46deb5d4
struct OwStaffGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.uv0).x * K(0).xyz * K(1).xyz;
    }
}

// Her staff: a picture, or, as it heals or strengthens, its light and dark in a curve's
// colours.
// @program 0610bc9f908e4935
struct OwStaffStreams : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<1>(at.uv0).xyz;
        let noise = M<2>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        let level = lerp(picture.x, dot(K(2).xyz, picture), K(3).x);
        let strong = lerp(picture, noise * Curve<0>(level, 0.75).xyz, Live(1));
        o.color = lerp(strong, noise * Curve<0>(level, 0.25).xyz, Live(0)) * K(4).xyz *
                  saturate(Power(at.Facing(K(5).xyz), K(6).xyz));
    }
}

// @program 06108568976e7794
struct OwMercyRim : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = saturate(Power(at.Facing(K(1).xyz), K(2).xyz) * K(3).xyz) * M<0>(at.uv0).xyz * K(0).xyz;
    }
}

// Lights on her festival dress, as on Ashe's: a spot of light goes from one to the next,
// and a picture beats with it.
// @program 0610df5cacc31d09
struct OwMercyFestivalLights : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let beat = fmod(at.time, K(0).x) - K(0).y;
        let scale = Curve<0>(K(0).z * beat, 0.16667).xy;
        let offset = Curve<0>(K(0).w * beat, 0.16667).zw;
        let spot = MClamp<3>(offset + scale * at.uv1).x;
        let grown = Curve<0>(K(0).z * beat, 0.5);
        let picture = MClamp<2>(grown.xy * at.uv0 + grown.zw).x;
        let lamps = MClamp<1>(at.uv0).xy;
        o.color = saturate(Power(at.Facing(K(6).xyz), K(7).xyz)) * spot * K(5).xyz *
                  lerp(lamps.y * K(2).xyz + lamps.x * K(1).xyz, Power(picture, K(3).xyz) * K(4).xyz,
                       Curve<0>(K(0).z * beat, 0.83333).x);
    }
}
