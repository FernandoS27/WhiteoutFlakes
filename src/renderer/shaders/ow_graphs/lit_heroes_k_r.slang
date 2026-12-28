// ============================================================================
// WhiteoutFlakes Renderer — Overwatch graphs that are lit in their own shader, on heroes
// from Kiriko to Ramattra: charms, cloaks, ice, holograms and liquids.
// ============================================================================

import ow_graphs.heroes_k_me;
import ow_graphs.lit_heroes_a_j;
import ow_graphs.lit_liquids;
import ow_graphs.ow_graph;
import ow_inputs;
import ow_light;

// ---- Kiriko --------------------------------------------------------------------------

// Signs on her clothes, which Live(0) moves out of their frame.
// @program 0610ddb9fd04e2c2
// @over
struct OwKirikoSigns : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let pattern = M<0>(at.Moved(at.uv0, 4, 5) + K(6).xy).x;
        o.color = pattern * K(8).xyz * K(9).xyz;
        o.glow = K(1).y;
        o.opacity = MBorder<1>(at.Moved(at.uv0, 2, 3) + float2(K(1).x, K(0).x + Live(0))).x * K(7).x;
        o.mirrors = 0.0;
    }
}

// Others, which are there where Live(0) is on.
// @program 0610d67523a35a19
// @over
struct OwKirikoSignsShown : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (saturate(Live(0)) < 0.001)
            discard;
        let pattern = M<1>(at.Moved(at.uv0, 2, 3) + K(4).xy).x;
        o.color = pattern * K(7).xyz * K(8).xyz;
        o.glow = K(6).x;
        o.opacity = MBorder<0>(at.Moved(at.uv0, 0, 1)).x * K(5).x;
        o.mirrors = 0.0;
    }
}

// Light that runs along her kunai, once each beat.
// @program 0610c4cd47e4df6d
// @over
struct OwKunaiRunning : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let beat = fmod(at.time * K(0).x, K(0).x);
        let shift = lerp(K(1).xx, float2(beat, beat), K(1).yz);
        o.color = K(5).xyz;
        o.glow = K(0).x;
        o.opacity = M<0>(at.Moved(at.uv0, 2, 3) + shift).x * K(4).x;
        o.mirrors = 0.0;
    }
}

// And light that turns on them.
// @program 0610d6d23a54ca73
// @over
struct OwKunaiTurning : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let turn = at.time * K(4).x + K(5).x * K(6).x;
        let from = at.Moved(at.uv0, 0, 1) + K(2).xy - K(3).xy;
        let turned = float2(from.x * cos(turn) - from.y * sin(turn), from.x * sin(turn) + from.y * cos(turn));
        o.color = K(18).xyz;
        o.glow = K(1).x;
        o.opacity = MBorder<0>(turned + K(16).xy).x * K(17).x;
        o.mirrors = 0.0;
    }
}

// ---- Lifeweaver ----------------------------------------------------------------------

// The water of his lifeguard look: waves a third noise bends, over a picture whose edge
// they wash. The red of the vertices starts each card elsewhere.
// @program 0610a142b3c2edc5
// @over
struct OwLifeguardWater : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float2 kDice = float2(0.993321, 0.995892);
        let card = at.uv0 + float2(at.color.x, 0.0);
        let life = Curve<0>(0.0, 0.25);
        let drift = life.xy + life.zw * kDice;
        let bend = M<3>((drift * at.time + card) * K(16).xy).xx;
        let waves = M<1>(at.time * K(15).xy + ((bend - K(12).xy) * K(13).xy + card) * K(14).xy).x +
                    M<1>(((bend - K(17).xy) * K(18).xy + card) * K(19).xy + at.time * K(20).xy).x;
        let water = M<2>(at.time * K(11).xy + at.uv0).x * waves;

        let foam = M<4>(at.time * K(10).xy + card * K(9).xy).x;
        let wash = MClamp<6>(K(0).xy * at.uv0 + K(1).xy).w * K(3).x * (foam + K(2).x) * K(4).x * K(5).x;
        let picture = MClamp<7>(float2(at.uv0.x, lerp(at.uv0.y, K(6).x, wash)));
        let foamed = saturate(picture.w + foam) - K(1).x;
        o.color = saturate(Curve<0>(water * K(21).x, 0.75).xyz) +
                  saturate(picture.x * K(28).xyz + foamed * K(22).xyz + K(23).xyz);
        o.light = water * K(26).xyz * K(27).xyz;
        o.reflectance = K(1).x;
        o.gloss = K(1).x;
        o.opacity = (K(24).x - picture.z) * K(25).x;
    }
}

// The light on his petal platform, in one of two colours.
// @program 0610f623b95e8c5f
// @over
struct OwPetalLight : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let veins = M<1>(K(0).xy * at.uv0).x * M<0>(at.Moved(at.uv0, 1, 2) + K(3).xy).x;
        o.color = veins * K(7).xyz * K(8).xyz + 1.0 + lerp(K(4).xyz, K(6).xyz, Live(1));
        o.glow = M<2>(at.uv0).x * K(12).x;
        o.opacity = K(9).x * Live(0) * K(10).x;
        o.mirrors = 0.0;
    }
}

// ---- Mei -----------------------------------------------------------------------------

// The ice she freezes in where it is seen through (OwMeiIceBlock): snow lies on what looks
// up, and it is brighter about the middle of the thing on the screen, which we do not have:
// ours is as in the middle.
// @program 0610f61c300f37f4
// @over
struct OwMeiClearIce : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let up = min(max(dot(K(2).xyz, OwGameWorld(at.n)), K(6).x), K(2).y);
        let snow = saturate(Curve<0>(K(3).y * (up - K(6).x), 0.25).w);
        let middle = Curve<0>(length(K(3).xy * K(4).xy), 0.25).y;
        let shine = M<1>((MeiIceAround(at, 8, 7, K(6).x) * K(10).xy + at.uv0) * K(11).xy).x;
        let seen = shine * Curve<0>(at.Facing(K(5).xyz), 0.25).z * middle;
        let level = lerp(seen, K(12).x, M<2>(at.uv0).x * K(13).x);
        o.color = lerp(Curve<0>(level, 0.75).xyz, K(14).xyz, snow);
        // Where snow and ice meet, their normal is short, and the sun weaker by that.
        let bent = at.Bend(lerp(Bump(M<3>(at.uv0)), Bump(M<4>(K(1).xy * at.uv0)), snow));
        o.normal = normalize(bent);
        o.sun = length(bent);
        o.reflectance = lerp(K(19).x, K(20).x, snow);
        o.gloss = lerp(K(17).x, K(18).x, snow);
        o.glow = lerp(middle, K(16).x, snow);
        o.opacity = saturate(snow + Curve<0>(at.Facing(K(0).xyz), 0.25).x) * K(15).x;
    }
}

// ---- Mercy ---------------------------------------------------------------------------

// The wings of another of her staffs (OwMercyStaff).
// @program 0610f75d8d8339bb
// @over
struct OwMercyStaffPlain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let heal = M<0>(at.uv0).xyz;
        let boost = M<1>(at.uv0).xyz;
        o.color = lerp(heal, boost, Live(0));
        o.glow = sin(at.time * K(2).x) * K(3).x + K(4).x;
        o.opacity = lerp(saturate(heal.x * K(0).x), saturate(boost.z * K(1).x), Live(0));
        o.mirrors = 0.0;
    }
}

// The light in her blaster, of which Live(0) and Live(1) pick one of three: each has a third
// of the maps' width. Where the sun does not reach it the game lets a tenth of its colour
// glow, which is left out.
// @program 0610c6fe5617f983
// @over
struct OwMercyBlaster : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = K(4).xy * at.uv0;
        let second = K(2).xy * at.uv0 + K(3).xy;
        let third = K(0).xy * at.uv0 + K(1).xy;
        let packed = M<0>(first);
        o.color = lerp(lerp(M<7>(first).xyz, M<8>(second).xyz, Live(1)), M<9>(third).xyz, Live(0));
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.normal = at.Bend(lerp(lerp(Bump(M<1>(first)), Bump(M<2>(second)), Live(1)),
                                Bump(M<3>(third)), Live(0)));
        o.opacity = lerp(lerp(M<4>(first).x, M<5>(second).x, Live(1)), M<6>(third).x, Live(0));
    }
}

// ---- Moira ---------------------------------------------------------------------------

// Smoke on her as a heavenly king: three noises, the first of which moves the second. Live(0) and
// Live(1) shift them, Live(2) and Live(3) give it other colours.
// @program 061083571b27a1eb
// @over
struct OwMoiraKingSmoke : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let turn = Live(0) + Live(1);
        let bend = M<3>(at.Moved(at.uv0, 8, 9) + K(7).xy + float2(K(6).x, turn * K(5).x)).x;
        let one = M<2>((bend - K(14).xy) * K(15).xy + at.Moved(at.uv0, 12, 13) + K(11).xy +
                       float2(K(6).y, turn * K(10).x)).x;
        let two = M<1>(at.Moved(at.uv0, 18, 19) + K(17).xy + float2(K(6).z, turn * K(16).x)).x;
        let smoke = one * two;
        let edge = Curve<0>(at.Facing(K(4).xyz), 0.125).xy;
        let along = smoke * K(20).x * saturate((smoke * K(23).x + K(22).x) * edge.y * K(21).x);
        let alongToo = saturate((smoke * K(3).x + K(2).x) * edge.x * K(1).x) * smoke * K(0).x;

        let strong = Curve<0>(0.0, 0.125).zw;
        let plain = strong.y * Curve<0>(along, 0.875).xyz;
        let other = lerp(K(25).xyz, strong.y * Curve<0>(along, 0.375).xyz, Live(2)) +
                    lerp(K(24).xyz, strong.x * Curve<0>(alongToo, 0.625).xyz, Live(3));
        let share = saturate(Live(2) + Live(3) + K(26).xyz - K(28).xyz + saturate(smoke * K(27).xyz));
        o.color = lerp(plain, other, share);
        o.glow = lerp(K(32).x, K(33).x, Live(3));
        o.opacity = Power(at.Facing(K(29).xyz), K(30).x) * two * K(31).x;
        o.mirrors = 0.0;
    }
}

// ---- Orisa and Ramattra ----------------------------------------------------------------

// What is in Orisa's driver at the cafe.
// @program 0610cca711247730
// @over
struct OwNyanCafeDrink : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        ThrownSlime(at, at.Sets(K(0).x, K(4).x, K(0).z), o);
        o.reflectance = K(0).x;
        o.gloss = K(1).y;
    }
}

// @program 0610c5eb0809daf4
// @over
struct OwMaidLiquid : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(2).x, K(7).x);
        let stir = M<1>(at.Moved(uv, 5, 6)).xx;
        let noise = LiquidNoise<3, 2>(at, uv, stir, 1, 3, 8, 10);
        // By the angle: opacity, glow, and how far along the colours.
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.25);
        o.color = Curve<0>(edge.z * noise * K(12).x, 0.75).xyz;
        o.reflectance = K(2).x;
        o.gloss = K(7).y;
        o.glow = edge.y * LiquidGlow(at, K(17).x, K(18).x);
        o.opacity = edge.x * K(16).x * saturate(noise * K(13).x + abs(K(14).x - K(15).x));
    }
}

// Where on the screen a point is, from -1 at the left and the bottom to 1.
float2 PlaceOnScreen(OwAt at)
{
    let seen = float3(-at.pos.x, at.pos.y, -at.pos.z) / material.options.x;
    let place = mul(float4(seen, 1.0), pass.projection);
    return place.xy / place.w;
}

// Ramattra as a hologram: a pattern that stays where it is on the screen runs up through
// him, and his edges shine.
// @program 0610a676cdeaa57c
// @over
struct OwRamattraHologram : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let packed = M<1>(at.uv0);
        let pattern = M<2>((PlaceOnScreen(at) + K(1).xy * at.time) * K(2).xy + K(0).xy).x;
        let rim = Curve<0>(dot(K(3).xyz + at.v, at.Bend(Bump(M<3>(at.uv0)))), 0.5).w;
        o.color = Curve<0>(pattern, 0.5).xyz + rim + K(6).xyz;
        o.reflectance = packed.y;
        o.gloss = packed.x;
        o.glow = o.color.x;
        o.opacity = pattern * K(5).x + K(4).x;
    }
}
