// ============================================================================
// WhiteoutFlakes Renderer — Overwatch graphs that are lit, and go over what is behind.
// ============================================================================

import ow_graphs.ow_graph;

// A plain see-through surface: colour and opacity, reflectance and glossiness, a normal.
// @program 06109caa73c7c338
// @over
struct OwLitSheet : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let color = M<0>(at.uv0);
        let packed = M<1>(at.uv0);
        o.color = color.xyz;
        o.opacity = color.w;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
    }
}

// The wings of Mercy's staff: healing in one map, boosting damage in the other.
// @program 0610856d78278af0
// @over
struct OwMercyStaff : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let heal = M<0>(at.uv0);
        let boost = M<1>(at.uv0);
        o.opacity = lerp(saturate(heal.x * K(3).x), saturate(boost.z * K(4).x), Live(0));
        if (o.opacity < 0.001)
            discard;
        o.color = lerp(heal.xyz, boost.xyz, Live(0));
        o.glow = sin(at.time * K(0).x) * K(1).x + K(2).x;
    }
}

// The dust on a monitor's glass, which each monitor has shifted by its own throw of dice.
// @program 061093f61637b0d8
// @over
struct OwMonitorDust : IOwGraph
{
    static const float2 kThrown = float2(0.996445, 0.382996);
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shift = Curve<0>(0.0, 0.5);
        let uv = at.uv0 * K(0).xy + shift.xy + shift.zw * kThrown;
        let dust = MClamp<2>(uv).x;
        o.color = K(2).yzw;
        o.opacity = dust;
        o.reflectance = K(2).x;
        o.gloss = abs(dust - K(1).x);
        o.normal = at.Bend(Bump(MClamp<1>(uv)));
    }
}

// Gold leaf on the ridges of roofs. A second picture, which their height scrolls, lights it up.
// @program 0610f06a0370d421
// @over
struct OwGoldRidge : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let gold = M<0>(at.uv0).xyz;
        let shift = K(3).x + fmod(at.time, K(1).x) / K(2).x;
        let light = M<1>(at.place.y / K(0).xy + float2(shift, 0.0)).xyz;
        o.color = lerp(gold * K(5).xyz, gold * K(6).xyz / saturate(K(7).xyz - light + K(8).xyz), K(9).x);
        o.opacity = light.x + gold.x - K(4).x;
    }
}

// The runes on Freja's body. The game shifts their noise by dice thrown for each thing drawn.
// @program 0610a67549e68d66
// @over
struct OwFrejaRunes : IOwGraph
{
    static const float2 kThrown = float2(0.0341284, 0.926441);
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = M<4>(K(7).xy * at.uv1 + at.time * K(8).xy).x;
        let rune = MClamp<3>(bend * K(6).xy + at.uv0).x;
        let shift = Curve<0>(0.0, 0.25);
        let noise = M<1>(at.Moved(at.uv0, 4, 5) + K(3).xy).x *
                    M<2>(at.Moved(at.uv0, 1, 2) + shift.xy + shift.zw * kThrown).x;
        let share = saturate(rune * (rune + noise));
        o.color = Curve<0>(bend * K(9).x + rune * rune, 0.75).xyz * share;
        o.opacity = share * K(10).x * Live(0);
    }
}

// The sight of Sierra's rifle: a frame, and in it a gauge that Live(0) moves.
// @program 0610fd718c3d618d
// @over
struct OwSierraSight : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let rest = M<2>(at.uv0).xyz;
        let charged = M<3>(at.uv0).xyz;
        let within = MClampV<5>(at.uv0).x;
        let frame = MClamp<4>(at.uv0).x;
        let level = MBorder<1>(at.uv0 - float2(0.0, Live(0))).x;
        let blink = Curve<0>((fmod(at.time, K(0).x) - K(0).y) * K(0).z, 0.5).x;
        let full = Live(0) > K(0).w ? 1.0 : 0.0;
        o.color = lerp(rest, charged, full) * (within + frame) * K(1).xyz;
        o.glow = K(6).x;
        let gauge = lerp(K(2).x, K(3).x, Live(1)) * level * within * lerp(K(4).x, blink, full);
        o.opacity = (gauge + frame) * K(5).x;
    }
}
