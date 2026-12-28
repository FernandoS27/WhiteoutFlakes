// ============================================================================
// WhiteoutFlakes Renderer — Overwatch graphs of gear that light flows over.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.ow_graph;

// ---- Vendetta's sword --------------------------------------------------------------------

// Up and down by row @p row a second and row @p row + 1 a turn, from @p phase, less row
// @p row + 2. As the game's, it is under 0 where the phase is.
float3 SwordWave(OwAt at, float phase, int row)
{
    return abs(fmod(K(row).xyz * at.time + phase, K(row + 1).xyz) - K(row + 2).xyz);
}

// How much of its light there is: the sparks, those that a wave lets through by rows
// @p row to @p row + 3 and the power in @p power, and its line.
float3 SwordLevel(OwAt at, float phase, float sparks, float shown, float edge, int row, int power)
{
    let waved = SwordWave(at, phase, row) * K(row + 3).xyz * Power(sparks, K(power).xyz);
    return max(max(shown.xxx, waved), edge.xxx);
}

// Where row @p row lets its light be seen, off its line.
float3 SwordOff(float edge, int row)
{
    return saturate(K(row).xyz - edge + K(row + 1).xyz - K(row + 2).xyz);
}

// Sparks that turn and drift over the blade, a line along it, and a flash.
// @program 0610892ca4ed80d3
struct OwVendettaSword : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static float Sparks(OwAt at, float phase)
    {
        let from = at.uv1 - K(3).xy;
        let turn = float4(K(7).x * at.time + K(8).x * K(9).x, K(10).x * at.time + K(11).x * K(12).x,
                          K(13).x * at.time + K(14).x * K(15).x, K(4).x * at.time + K(5).x * K(6).x);
        let turned = float2(from.x * cos(turn.y) - from.y * sin(turn.z),
                            from.x * sin(turn.w) + from.y * cos(turn.x));
        let drift = (turned + K(16).xy) * K(17).xy + at.time * K(18).xy + K(19).xy;
        return M<9>(drift + SwordWave(at, phase, 21).xy * K(20).xy).x;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 65);
        GearPlate<7, 8>(at, 91, g);

        let edge = M<10>(at.uv0).x;
        let phase = M<11>(K(24).xy * at.uv1 + K(25).xy).xy;
        let sparks = Sparks(at, phase.x);
        let shown = sparks * phase.y;
        let flash = M<12>(at.time * K(1).xy + K(0).xy * at.uv1 + K(2).xy).x * phase.y * Live(1);

        let level = SwordLevel(at, phase.x, sparks, shown, edge, 26, 30).x;
        let light = lerp(Curve<4>(level, 0.75).xyz, Curve<4>(flash, 0.25).xyz, edge * flash);
        let plain = max(SwordLevel(at, phase.x, sparks, shown, edge, 47, 51), flash.xxx) * SwordOff(edge, 52);
        let other = max(SwordLevel(at, phase.x, sparks, shown, edge, 55, 59), flash.xxx) * SwordOff(edge, 60);
        let bare = lerp(lerp(g.color, light, plain), lerp(g.color, light, other) * K(63).xyz, Live(0));
        g.color = lerp(g.color, bare, g.bare);

        // Of its glow the game's plating has more than the blade, which has its lamps' alone.
        let glows = SwordOff(edge, 39).x * (flash + SwordLevel(at, phase.x, sparks, shown, edge, 42, 46).x);
        g.glow = lerp(max(g.glow, glows), g.glow, g.bare);
        g.occlusion *= saturate(max(SwordLevel(at, phase.x, sparks, shown, edge, 31, 35).x, flash) *
                                SwordOff(edge, 36).x);
        g.Draw(o);
    }
}

// Where she wears it: light that runs along the blade, faster in the middle of its way.
float SwordAlong(float along)
{
    let near = saturate((along - K(1).x) / max(K(2).x - K(3).x, K(4).x));
    let far = saturate((along - K(8).x) / max(K(9).x - K(10).x, K(11).x));
    let to = lerp(K(7).x, K(5).x - K(6).x + K(7).x, near);
    return lerp(along, to, (K(12).x - K(13).x) * far + K(14).x);
}

// @program 0610b7f392e1bb71
struct OwVendettaSwordWorn : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 27);
        g.Tints(M<4>(at.uv0).xy, 28);
        let along = SwordAlong(at.uv1.y);
        let picture = M<6>(float2(along * K(0).x, K(0).y * at.uv1.x)).x;
        let pulse = Curve<5>(frac(along * K(16).x + at.time * K(15).x), 0.5).x;
        let straight = Power(GearFacing(at, g.normal, 19), K(20).x) * K(18).x * K(21).x;
        let rim = K(22).x - Power(GearFacing(at, g.normal, 23), K(24).x) * K(25).x;
        g.glow = (straight * M<7>(at.uv0).x * picture * pulse + rim) * K(17).x;
        g.Draw(o);
    }
}

// ---- Genji's blade out of an old game -------------------------------------------------------

// Its light moves in steps, on big square pixels. The game's plating has no map left here.
// @program 06109635a08cd5c2
// @maps 0 1 2 3 4 5 10 11 12 13 14 15
struct OwGenjiPixelBlade : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // From the edge in, by rows @p row to @p row + 2.
    static float Edge(float facing, int row)
    {
        return Power(K(row).x - facing, K(row + 1).x) * K(row + 2).x;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(24).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 24);
        GearAddShimmer<6>(at, 56, g);

        let steps = M<10>(ceil(at.time * K(2).xy) / K(3).xy + K(1).xy * at.uv0).x;
        let beat = abs(sin(K(4).x * at.time * K(5).x - K(6).x) * K(7).x + K(8).x - steps);
        let light = lerp(Curve<5>(beat, 0.75).x, Curve<5>(0.0, 0.25).y, steps) * K(9).x;
        let facing = Curve<5>(GearFacing(at, g.normal, 0), 0.25).x;
        let blade = M<11>(at.uv0).x;
        let rim = Edge(facing, 10) * Power(blade, K(13).x) + g.glow;
        let inner = K(14).x + Edge(facing, 15);
        let share = lerp(rim, inner, saturate(Edge(facing, 18) * Power(blade, K(21).x)));
        g.glow = lerp(g.color.x, light, share) * Power(blade, K(22).x);
        g.Draw(o);
    }
}

// ---- Others ------------------------------------------------------------------------------

// Freja's bolt. Two noises move on a picture of it, each shifted as its dice fall.
// @program 0610848b2ab3c386
struct OwFrejaBolt : IOwGraph
{
    static const float3 kThrown = float3(0.21279, 0.1925, 0.71391);
    static const float2 kFirst = float2(0.0197766, 0.0098056);
    static const float2 kSecond = float2(0.993321, 0.995892);
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 12);
        g.Tints(M<4>(at.uv0).xy, 13);
        g.color = g.color * K(7).xyz + Curve<5>(0.0, 0.625).xyz + Curve<5>(0.0, 0.875).xyz * kThrown;

        let first = Curve<5>(0.0, 0.375);
        let second = Curve<5>(0.0, 0.125);
        let picture = MClamp<6>(at.uv0 * K(6).xy + K(4).xy).x;
        let noise = M<7>(at.uv0 * K(3).xy + first.xy + first.zw * kFirst).x *
                    M<8>(at.uv0 * K(1).xy + second.xy + second.zw * kSecond).x;
        g.glow += picture * lerp(K(8).x, noise * K(9).x, Live(1));
        g.glow *= Live(0);
        g.Draw(o);
    }
}

// The cartridge of a rifle of Ana's.
// @program 0610d7aebf7ee1f0
struct OwAnaCartridge : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        let lamps = g.glow;
        GearPlate<6, 7>(at, 26, g);
        g.glow -= lamps * (1.0 - g.bare); // None where it is plated.
        GearAddGlitter<8>(at, 31, g);
        g.Draw(o);
    }
}

// Sombra at a festival: her lamps lend what is around them the colours of a curve.
// @program 0610c0d7612be755
// @maps 0 1 2 3 4 5 7 8 9 10 11 12 13
struct OwSombraFestival : IOwGraph
{
    static const float3 kThrown = float3(0.79663, 0.009302, 0.25819);
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (saturate(M<11>(K(3).xy * at.uv0).x - Live(0)) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 6);
        g.Tints(M<4>(at.uv0).xy, 32);
        GearAddGlitter<6>(at, 38, g);

        let uv = at.Sets(K(2).y, K(1).x, K(2).x);
        let moved = uv + K(0).xy * at.time * K(1).xy;
        let along = fmod(Same(K(1).x, K(2).y) > 0.0 ? moved.x : moved.y, K(1).x);
        let from = Curve<5>(along, 0.25).xyz;
        let more = Curve<5>(along, 0.75).xyz;
        g.color += M<12>(uv).x * g.glow * K(4).xyz * (from + more * kThrown);
        g.Draw(o);
    }
}

// Sleeves of D.Va's that dissolve, with lamps that show in the sun; the shade the game shows
// others in is not known here.
// @program 0610b70d42ed2237
struct OwDvaSleeves : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(14).w)).x < 0.5 || saturate(M<8>(K(5).xy * at.uv0).x - Live(1)) < 0.001)
            discard;
        var g = GearMaps<3, 4>(at, 14);
        g.Tints(M<5>(at.uv0).xy, 16);
        let noise = M<7>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        g.color *= Live(0);
        g.glow *= g.lamp * (noise + K(11).x - GearFacing(at, g.normal, 12));
        g.Draw(o);
    }
}
