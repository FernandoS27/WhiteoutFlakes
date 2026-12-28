// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: ordinary surfaces of maps, with one thing more: a
// glow the game drives, a colour that moves, a layer on top.
//
// What an ordinary surface's own maps say is here once, for the other plain_ files too.
// ============================================================================

import ow_graphs.ow_graph;
import ow_inputs;
import ow_nodes;

// ---- What is ordinary ----------------------------------------------------------------
//
// A family's own rows come after the graph's: at @p row the scale and offset of its maps,
// in the next how fast they scroll and, .z, how bright the glow is.

float2 PlainStill(OwAt at, int row)
{
    return K(row).xy * at.uv0 + K(row).zw;
}

float2 PlainUv(OwAt at, int row)
{
    return PlainStill(at, row) + K(row + 1).xy * at.time;
}

float PlainGlow(OwAt at, int row)
{
    return Power(M<2>(PlainUv(at, row)).x, 2.2) * K(row + 1).z;
}

// All but the colour and the glow. The shade does not scroll, and lies at @p shadeUv.
void DrawOrdinary(OwAt at, int row, float2 shadeUv, inout OwDrawn o)
{
    let packed = M<4>(PlainUv(at, row));
    o.normal = at.Bend(Bump(M<3>(PlainUv(at, row))));
    o.reflectance = packed.x;
    o.gloss = OwGloss(packed.xyz);
    o.occlusion = M<0>(shadeUv).x;
}

// The same with holes in it, whose maps are in another order and never scroll.
void DrawPierced(OwAt at, int row, inout OwDrawn o, bool gone = false)
{
    let uv = PlainStill(at, row);
    let packed = M<5>(uv);
    o.normal = at.Bend(Bump(M<4>(uv)));
    o.reflectance = packed.x;
    o.gloss = OwGloss(packed.xyz);
    o.occlusion = M<0>(uv).x;
    o.glow = Power(M<2>(uv).x, 2.2) * K(row + 1).x;
    if (gone || M<3>(uv).x < 0.5) // One discard: fxc fails at two.
        discard;
}

// A bump whose slopes a second map, that scrolls, flattens where the material lets it.
float3 StilledBump(OwAt at, int row)
{
    let bump = M<4>(PlainStill(at, row));
    let share = K(row + 2).w == 0.0 ? 1.0 : M<5>(PlainUv(at, row)).x;
    return Bump(float4(0.5 + (bump.xy - 0.5) * share, bump.z * share, 1.0));
}

// @program 06109b093ab640f3
struct OwPlainShaded : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 0, PlainStill(at, 0), o);
        o.color = M<1>(PlainUv(at, 0)).xyz;
        o.glow = PlainGlow(at, 0);
    }
}

// Its shade is in the second UV set.
// @program 0610c9a9d400347a
struct OwPlainShadedApart : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 0, at.uv1, o);
        o.color = M<1>(PlainUv(at, 0)).xyz;
        o.glow = PlainGlow(at, 0);
    }
}

// @program 06108c04f7b94a19
struct OwPlainPierced : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPierced(at, 0, o);
        o.color = M<1>(PlainStill(at, 0)).xyz;
    }
}

// Plush toys. Where its fifth map is not black the game lights the pile in a way of its own,
// with a second normal along the hairs; ours is lit as cloth without a pile.
// @program 0610f4d85427b882
struct OwPlushToy : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = PlainStill(at, 0);
        let packed = M<3>(uv);
        o.normal = at.Bend(Bump(M<2>(uv)));
        o.color = M<0>(uv).xyz;
        o.reflectance = packed.x;
        o.gloss = OwGloss(packed.xyz);
        o.glow = Power(M<1>(uv).x, 2.2) * K(1).x;
    }
}

// ---- Lamps, and colours that move ------------------------------------------------------

// A lamp that burns as far as the game says.
// @program 0610d7b2de9aa493
struct OwLampByState : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 0, PlainStill(at, 0), o);
        o.color = M<1>(PlainUv(at, 0)).xyz;
        o.glow = PlainGlow(at, 0) * Live(0);
    }
}

// @program 0610c174f642a9d7 0610ae5a66dff68e
struct OwLampByStateShaded : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 0, at.uv1, o);
        o.color = M<1>(PlainUv(at, 0)).xyz;
        o.glow = PlainGlow(at, 0) * Live(0);
    }
}

// A strip of colours that runs along it, and glows.
// @program 061083046a820b9d
struct OwRunningTrim : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 3, PlainStill(at, 3), o);
        o.color = M<6>(at.time * K(0).xy + at.uv0).xyz;
        o.glow = o.color.x * K(1).x;
    }
}

// A board of flights: all its maps run along together, but for its shade.
// @program 0610a1086926ccc7
struct OwRunningBoard : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.time * K(0).xy + at.uv0;
        let packed = M<7>(uv);
        o.normal = at.Bend(Bump(M<8>(uv)));
        o.color = M<6>(uv).xyz;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<9>(at.uv1).x;
        o.glow = M<10>(uv).x * K(1).x;
    }
}

// A lit part takes the colour the game sets, as on OwLitByCurve; the material says in which
// UV set the lit part and the shade are.
// @program 0610e47f3e17f61b
struct OwLitByCurveShaded : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(1).xy * at.uv0 + K(2).xy;
        let lit = Power(M<11>(K(0).y == 0.0 ? uv : at.uv1).x, 2.2);
        let packed = M<7>(uv);
        o.normal = at.Bend(Bump(M<8>(uv)));
        o.color = lerp(M<10>(uv).xyz, Curve<5>(Live(0), 0.5).xyz, saturate(lit * K(4).xyz));
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<9>(K(0).x == 0.0 ? uv : at.uv1).x;
        o.glow = lit * K(3).x;
    }
}

// The ball of a match: its lit part is one of a team's two shades, or neither's.
// @program 0610a2f37a88e0bd
struct OwBallOfTeams : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let lit = Power(M<8>(at.uv0).x, 2.2);
        let level = saturate(lit) - K(1).x;
        let packed = M<7>(at.uv0);
        let nobody = level * K(5).xyz + K(1).xyz;
        let team = lerp(level * K(3).xyz + K(4).xyz, level * K(0).yzw + K(2).xyz, Live(0));
        o.normal = at.Bend(Bump(M<9>(at.uv0)));
        o.color = lerp(M<11>(at.uv0).xyz, lerp(nobody, team, Curve<5>(Live(0), 0.75).x),
                       saturate(lit * K(7).xyz));
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<10>(K(0).x == 0.0 ? at.uv0 : at.uv1).x;
        o.glow = lit * K(6).x;
    }
}

// ---- Something over it -----------------------------------------------------------------

// Dirt that lies on its own UV set takes the shine off it.
// @program 061092e3ffd615d7
struct OwDulledByDirt : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let dirt = M<6>(lerp(at.uv1, at.uv2, saturate(K(1).xy + K(2).xy)) * K(0).xy).x;
        DrawOrdinary(at, 5, PlainStill(at, 5), o);
        o.color = M<1>(PlainUv(at, 5)).xyz;
        o.gloss *= Power(dirt, 2.2) * K(3).x;
        o.glow = PlainGlow(at, 5);
    }
}

// Old wood, with stains painted over all of it.
// @program 0610dc3e541255fd
struct OwStainedWood : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let base = M<1>(PlainStill(at, 2)).xyz;
        DrawPierced(at, 2, o);
        o.color = saturate(lerp(base, Overlay(base, M<6>(at.uv1).xyz), K(0).xyz));
    }
}

// A finer picture and bump over the whole surface. Which UV set they are in the material
// says by number.
float2 FinerUv(OwAt at, float set)
{
    let which = asuint(set); // One of the few numbers that is whole.
    return which == 1u ? at.uv0 : which == 2u ? at.uv1 : float2(0.0, 0.0);
}

// The colour twice over: a middle grey changes nothing.
void DrawFiner(OwAt at, int row, inout OwDrawn o)
{
    let uv = PlainStill(at, row);
    let finer = FinerUv(at, K(row + 2).z) * K(row + 1).xy + K(row + 1).zw;
    let packed = M<4>(uv);
    o.normal = at.Bend(OwNormalOver(Bump(M<1>(uv)), Slope(M<2>(finer)) * K(row + 2).x));
    o.color = 2.0 * M<0>(uv).xyz * M<3>(finer).xyz;
    o.reflectance = packed.x;
    o.gloss = OwGloss(packed.xyz);
}

// @program 06108eca06aa0a59
struct OwRubble : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawFiner(at, 0, o);
        o.occlusion = at.color.x;
    }
}

// A tank that is darker, and glows, where it is looked at from the side.
// @program 0610dd3630d1d149
struct OwGlowingTank : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawFiner(at, 8, o);
        let faced = saturate(Power(dot(K(5).xyz + at.v, o.normal), K(6).xyz));
        let side = K(0).x - saturate(Power(dot(K(1).xyz + at.v, o.normal), K(2).x));
        o.color *= lerp(faced, float3(1.0, 1.0, 1.0), K(4).xyz);
        o.glow = M<5>(at.uv1).x * K(3).x * side;
    }
}

// Something that grew over a column, from above or from below, by a height map and as far as
// the vertices' alpha lets it; it glows where that is.
// @program 0610fce6a9b93363
struct OwOvergrownColumn : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(2).xy * at.uv0 + K(3).xy;
        let upperUv = K(2).zw * at.uv0 + K(3).xy;
        let up = K(5).x;
        let lies = saturate(dot(OwGameWorld(at.n), K(4).xyz) * abs(up) + K(5).y);
        let height = M<7>(upperUv).x + (up == 0.0 ? 0.0 : up > 0.0 ? lies : -lies);
        let bare = saturate(1.0 - at.color.w);
        let share = saturate((height - bare) / min(1.0, max(0.01, at.color.y)) + 1.0 - bare);
        let packed = M<2>(uv);
        let upperPacked = M<9>(upperUv);
        o.normal = at.Bend(OwSlopeNormal(lerp(Slope(M<1>(uv)), Slope(M<8>(upperUv)), share)));
        o.color = 2.0 * M<3>(FinerUv(at, K(6).y) * K(3).zw).xyz *
                  lerp(M<0>(uv).xyz, M<6>(upperUv).xyz * K(5).z, share);
        o.reflectance = lerp(packed.x, upperPacked.x, share);
        o.gloss = lerp(OwGloss(packed.xyz), OwGloss(upperPacked.xyz), share);
        o.occlusion = at.color.x;
        o.glow = o.color.x * at.color.w * M<10>(at.uv0).x * K(0).x;
    }
}

// A roof of two layers in the rain. It is wet as far as the vertices' blue says: drops that
// burst in turn, two streams that run down it, and the colour drawn along by both.
// @program 0610c949de658c19
struct OwRoofInRain : IOwGraph
{
    static const float kDropDice = 0.78163;

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        // Each drop's ring in the map, when it falls, and where it is.
        let drop = Bump(M<7>(K(10).xy * at.uv0));
        let falls = M<8>(K(10).xy * at.uv0);
        let life = Curve<5>(fmod(falls.x * K(6).y + at.time, K(6).y) - 1.0 + falls.y, 0.5);
        let splash = at.color.x * (kDropDice * life.y + life.x);
        let ring = falls.y * splash;
        let inside = saturate(3.0 * falls.y - 2.0);
        let streams = 0.5 * (Bump(M<9>(K(9).xy * at.time + K(8).zw * at.uv0)) +
                             Bump(M<9>(K(8).xy * at.time + K(6).yz * at.uv0)));

        let drawn = lerp(lerp(K(11).xy, drop.xy, ring), lerp(K(12).xy, streams.xy, K(13).xy), K(14).xy);
        let uv = at.uv0 + drawn * K(15).xy * at.color.z;
        let lower = M<1>(uv).xyz;
        let upper = M<3>(uv);
        let bare = 1.0 - at.color.w;
        let share = saturate((bare - upper.w) / at.color.y + bare);
        let color = lerp(lower, upper.xyz, share);

        let edge = saturate((at.Facing(K(7).xyz) - 1.0 + K(0).z) / K(0).z);
        let seen = edge * edge * (3.0 - 2.0 * edge) * (1.0 - K(6).x);
        o.color = lerp(color, lerp(K(19).xyz, color, seen), at.color.z);

        let tiles = lerp(at.Bend(Bump(M<11>(at.uv0))), at.Bend(Bump(M<12>(at.uv0))), share);
        let dripping = lerp(K(4).xyz, lerp(K(5).xyz, drop, ring), inside);
        let water = lerp(lerp(K(0).xyz, drop, ring), lerp(K(1).xyz, streams, K(2).xyz), K(3).xyz);
        o.normal = lerp(lerp(tiles, at.Bend(dripping), K(16).xyz), at.Bend(water), at.color.z);

        let gloss = M<10>(at.uv0);
        o.gloss = lerp(lerp(lerp(gloss.y, gloss.x, share), K(17).x, at.color.z), K(18).x,
                       abs(splash) * inside);
        o.reflectance = K(3).x;
        o.occlusion = M<0>(PlainStill(at, 21)).x;
        o.glow = PlainGlow(at, 21);
    }
}
