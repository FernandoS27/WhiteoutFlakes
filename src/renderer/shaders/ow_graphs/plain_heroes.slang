// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: parts of heroes that are ordinary but for what
// streams, burns or glows on them.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.plain_by_state;
import ow_inputs;

// ---- Streams in the light of their edge --------------------------------------------------

// Two noises multiplied, the first moved by a third.
float BodyStreams(OwAt at, float2 uv)
{
    let stir = M<7>(at.Moved(uv, 1, 2)).x;
    let first = M<9>(at.Moved(uv, 3, 4) + (stir - K(5).xy) * K(6).xy).x;
    return first * M<8>(at.Moved(uv, 8, 9)).x;
}

// The first UV set, and with it the others whose number is that of the first in the rows.
float2 BodyUv(OwAt at)
{
    return at.Sets(K(0).x, K(2).x, K(7).x);
}

// Or the second, and with it the others.
float2 BodyUvFromSecond(OwAt at)
{
    return at.uv1 + Same(K(7).y, K(0).x) * at.uv0 + Same(K(7).y, K(7).x) * at.uv2;
}

// @program 0610f89d7ebb9939
struct OwRamattraPoseidon : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<1>(at.Facing(K(0).xyz), 0.5);
        let level = saturate(BodyStreams(at, BodyUvFromSecond(at)) * edge.y * K(10).x);
        o.normal = at.Bend(StilledBump(at, 15));
        o.color = (level - K(0).x) * K(11).xyz + K(12).xyz;
        o.reflectance = K(7).w;
        o.gloss = K(7).z;
        o.glow = edge.x * K(13).x;
    }
}

// @program 0610db59dabe1187
struct OwZenyattaStreams : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let facing = at.Facing(K(0).xyz);
        let level = saturate(BodyStreams(at, BodyUvFromSecond(at)) * K(10).x *
                             lerp(K(0).x, saturate(facing), K(7).z));
        o.normal = at.Bend(StilledBump(at, 15));
        o.color = (level - K(0).x) * K(11).xyz + K(12).xyz;
        o.reflectance = K(11).w;
        o.gloss = K(7).w;
        o.glow = Curve<1>(facing, 0.5).x * K(13).x;
    }
}

// Honey.
// @program 0610b7fcd0d0f59c
struct OwSigmaBeekeeper : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<1>(at.Facing(K(0).xyz), 0.25);
        o.normal = at.Bend(StilledBump(at, 14));
        o.color = Curve<1>(edge.y * BodyStreams(at, BodyUv(at)) * K(10).x, 0.75).xyz;
        o.reflectance = K(2).x;
        o.gloss = K(7).y;
        o.glow = edge.x * K(11).x;
    }
}

// Her grapple's line, in a colour of dice.
// @program 0610b524647e3990
struct OwWidowmakerLine : IOwGraph
{
    static const float3 kThrown = float3(0.28569, 0.11201, 0.19938);
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<1>(at.Facing(K(0).xyz), 0.16667);
        let level = edge.y * BodyStreams(at, BodyUv(at)) * K(10).x;
        o.normal = at.Bend(StilledBump(at, 13));
        o.color = Curve<1>(level, 0.5).xyz + Curve<1>(level, 0.83333).xyz * kThrown;
        o.reflectance = K(2).x;
        o.gloss = K(5).x;
        o.glow = edge.x * K(11).x;
    }
}

// Ashe's bob: a heat that flows, and more of it at the edge.
// @program 061082510332ed74
struct OwAsheBob : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPierced(at, 6, o);
        let edge = Curve<6>(dot(K(2).xyz + at.v, o.normal), 0.25);
        let flow = M<7>(at.time * K(1).xy + K(0).xy * at.uv0).x;
        o.color = Curve<6>(lerp(edge.y, (flow + edge.y) * K(3).x, edge.y), 0.75).xyz;
        o.occlusion = K(1).x;
        o.glow = edge.x * K(4).x;
    }
}

// ---- Painted ---------------------------------------------------------------------------

// Ana's rifle: the vertices' colour paints it, in one of two ways by its red, and it turns to
// another colour at its edge.
// @program 0610aeb51e2a4fbc
struct OwAnaSniper : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPierced(at, 16, o);
        let base = M<1>(PlainStill(at, 16)).xyz;
        let bright = Power(K(10).xyz + at.color.xyz, K(11).xyz) * base * K(12).xyz;
        let dark = K(4).xyz - (K(6).xyz - Power(K(7).xyz + at.color.xyz, K(8).xyz)) * (K(5).xyz - base) *
                                  K(9).xyz;
        let painted = Power(K(0).x + at.color.x, K(1).x) <= K(2).x ? bright : dark;
        let facing = saturate(dot(K(14).xyz + at.v, o.normal));
        o.color = lerp(K(3).xyz, painted, Power(facing + K(13).xyz, K(15).xyz));
    }
}

// Winston's ugly sweater: its lamps run along it.
// @program 0610a1642a16ae0f
struct OwWinstonSweater : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 5, at.uv1, o);
        o.color = Curve<5>(M<7>(at.uv0).x, 0.5).xyz;
        o.glow = MClampV<8>(K(0).xy + at.uv1 + at.Moved(at.uv0, 1, 2)).x * K(3).x;
    }
}

// ---- Healing and harming ----------------------------------------------------------------

// Lifeweaver's blossom: a petal burns from its sides to its middle, again and again. Each of
// its numbers has an edge of its own, on whose inside it is the petal's and outside the ember's.
struct BlossomBurn
{
    float across; // From the one side of the petal to the other,
    float opened; // and how far it has burnt.
    float ember;

    float Inside(float from)
    {
        return (from - across) * across >= opened ? 1.0 : 0.0;
    }

    float3 Inside(float3 from)
    {
        return float3(Inside(from.x), Inside(from.y), Inside(from.z));
    }
}

// @program 0610b97413832a9b
struct OwLifeweaverBlossom : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float2 kDice = float2(0.78163, 0.37543);
        let drift = Curve<5>(fmod(K(6).x * at.time, K(7).x), 0.25);
        let drifted = drift.xy + drift.zw * kDice + at.uv0;
        let held = MClamp<7>(at.uv0).xy;
        let uv = lerp(drifted, held, K(1).xy) * K(2).xy - K(3).xy / K(4).xy + K(5).xy;
        let bump = Bump(M<8>(uv));

        BlossomBurn burn;
        burn.across = lerp(drifted.x, held.x, K(8).x);
        burn.opened = Curve<5>(fmod(K(0).x * at.time, K(9).x), 0.75).x;
        let line = saturate((K(9).x - burn.across) * burn.across) - K(1).x;
        burn.ember = line * K(7).y + K(10).x;

        DrawOrdinary(at, 20, PlainStill(at, 20), o);
        o.normal = lerp(o.normal, at.Bend(bump), burn.Inside(K(13).xyz));
        o.color = lerp(line * K(7).yzw + K(10).xyz, M<10>(uv).xyz, burn.Inside(K(18).xyz));
        o.reflectance = lerp(burn.ember, K(16).x, burn.Inside(K(17).x));
        o.gloss = lerp(burn.ember, K(14).x, burn.Inside(K(15).x));
        o.glow = lerp(burn.ember, M<9>(uv).x * K(11).x, burn.Inside(K(12).x));
    }
}

// Moira's body: as OwMoiraGrasp, and what heals is in a colour that a pattern gives.
// @program 0610c57f0f86ac4e
struct OwMoiraCyber : IOwGraph
{
    static const float3 kThrown = float3(0.28569, 0.11201, 0.19938);
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let slide = Live(0) + Live(1);
        let heals = Live(2);
        let harms = Live(3);
        let bend = M<10>(at.Moved(at.uv0, 11, 12) + K(10).xy + float2(K(9).x, slide * K(8).x)).x;
        let first = MMirror<8>(K(5).xy + float2(K(9).y, slide * K(13).x) + at.Moved(at.uv0, 6, 7)).x;
        let secondUv = K(15).xy + K(18).xy + float2(K(9).y + K(9).z, slide * (K(13).x + K(14).x)) +
                       at.Moved(at.uv0, 16, 17) + at.Moved(at.uv0, 19, 20);
        let noise = first * M<7>(bend * K(21).xy + secondUv).x;

        let life = Curve<5>(0.0, 0.083333);
        let edge = Curve<5>(at.Facing(K(4).xyz), 0.083333);
        let pattern = MMirror<9>(at.Moved(at.uv0, 27, 28) + K(26).xy).x;
        let tint = life.w * (Curve<5>(pattern, 0.75).xyz + Curve<5>(pattern, 0.91667).xyz * kThrown);
        let level = noise * K(22).x * saturate((noise * K(25).x + K(24).x) * edge.y * K(23).x);
        let harmLevel = noise * K(0).x * saturate((noise * K(3).x + K(2).x) * edge.x * K(1).x);
        let rest = tint * Curve<5>(level, 0.58333).xyz;
        let healing = tint * Curve<5>(level, 0.25).xyz;
        let harming = life.z * Curve<5>(harmLevel, 0.41667).xyz;
        let share = saturate(saturate(noise * K(32).xyz) + heals + harms + K(31).xyz - K(33).xyz);

        DrawOrdinary(at, 38, PlainStill(at, 38), o);
        o.color = rest + ((healing - K(30).xyz) * heals + K(30).xyz + (harming - K(29).xyz) * harms +
                          K(29).xyz - rest) * share;
        o.glow = lerp(K(34).x, K(35).x, harms);
    }
}
