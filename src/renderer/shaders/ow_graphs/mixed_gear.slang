// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: gear and skin of heroes that do one thing more than
// the usual ones: a tint, a stream, a state of the game's.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.ow_graph;
import ow_inputs;
import ow_light;

// How much of the sun reaches the surface. The game asks its shadow map, which a graph does
// not have: here nothing lies in the shade.
float HeroSunlit(OwAt at)
{
    return 1.0;
}

// ---- Two pictures added ------------------------------------------------------------------------
//
// Skin, whose table for the light is map 5. @p bends is 1 where it bends as sharply as its
// second picture is red, and as map 1 says elsewhere.
GearLook HeroSkin(OwAt at, float bends, inout OwDrawn o)
{
    let first = M<0>(at.uv0);
    let packed = M<4>(at.uv0).xyz;
    let second = M<6>(at.uv0).xyz;
    o.model = kOwLightSkin;
    o.bend = asint(bends) == 1 ? saturate(3.0 * second.x) : M<1>(at.uv0).x;
    GearLook g;
    g.color = second + first.xyz;
    g.reflectance = packed.x;
    g.gloss = OwGloss(packed);
    g.occlusion = first.w;
    g.lamp = 0.0;
    g.glow = 0.0;
    g.bump = Bump(M<3>(at.uv0));
    g.normal = at.Bend(g.bump);
    g.facing = saturate(dot(at.v, g.normal));
    g.bare = 1.0;
    g.cloth = false;
    g.wraps = false;
    g.sheen = float3(0.0, 0.0, 0.0);
    g.coat = 0.0;
    return g;
}

// Fur that goes over to a colour, as a curve says by the angle.
// @program 0610d8886e16c9b4
struct OwWreckingBallJunkerFur : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = HeroSkin(at, K(4).y, o);
        let share = M<8>(at.uv0).x * Curve<7>(at.Facing(K(0).xyz), 0.5).x;
        g.color = lerp(g.color, K(1).xyz, share * K(2).xyz);
        g.Draw(o);
    }
}

// Illari in winter, painted with what glows in the shade, or everywhere when the game has it so.
// @program 0610bb253671c894
struct OwIllariWinter : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = HeroSkin(at, K(5).w, o);
        SkinPatterns<7>(at, K(6), 7, g);
        let sunlit = HeroSunlit(at);
        let paint = M<9>(at.uv0);
        let lamps = Power(M<8>(GearUv(at, K(5).y)).x, 2.2) * K(5).x;
        g.color = lerp(g.color, paint.xyz, paint.w * lerp(K(3).xyz - sunlit, float3(1.0, 1.0, 1.0), Live(0)));
        g.glow = lerp(max(paint.x * (K(0).x - sunlit) * K(1).x, lamps), paint.x * K(2).x, Live(0));
        g.Draw(o);
    }
}

// Moira's lamps flicker with two noises where a map has it so.
// @program 06109b8a06b4d0f0
struct OwMoiraHollowHeart : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = HeroSkin(at, K(9).w, o);
        SkinPatterns<7>(at, K(10), 11, g);
        let uv = Same(K(2).z, K(2).y) * at.uv0 + at.uv1 + Same(K(2).z, K(2).x) * at.uv2;
        let noise = M<9>(at.time * K(4).xy + uv * K(3).xy).x * M<10>(at.time * K(1).xy + uv * K(0).xy).x;
        let lamps = Power(M<8>(GearUv(at, K(9).y)).x, 2.2) * K(9).x;
        g.glow = Power(lerp(lamps, noise * lamps * K(5).x, M<11>(at.uv0).x * K(6).x), K(7).x);
        g.Draw(o);
    }
}

// ---- Tinted edges, and more --------------------------------------------------------------------

// Two tints toward the edge, where @p mask has them: rows @p row and the next are their colours
// and how sharply they end, and the one after says which are there.
void HeroEdges(float2 mask, int row, inout GearLook g)
{
    [unroll]
    for (int i = 0; i < 2; ++i)
    {
        let tint = K(row + i);
        let faced = g.facing > 0.0 ? pow(g.facing, g.gloss * tint.w) : 0.0;
        if (K(row + 2)[i] > 0.0)
            g.color = lerp(g.color, tint.xyz, mask[i] * saturate(1.0 - faced));
    }
}

// Lucio's lamps, in the colours of the song he plays.
// @program 0610d83223298953
struct OwLucioRibbit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.28569, 0.11201, 0.19938);
        var g = GearMaps<2, 3>(at, 0);
        HeroEdges(M<5>(at.uv0).xy, 1, g);
        let one = Curve<4>(g.glow, 0.83333).xyz;
        let other = Curve<4>(g.glow, 0.16667).xyz + Curve<4>(g.glow, 0.5).xyz * kDice;
        g.color = lerp(g.color, lerp(one, other, Live(0)), g.lamp);
        g.Draw(o);
    }
}

// Symmetra's turret, whose lamps have one of two colours.
// @program 0610de6280e111ec
struct OwSymmetraOasis : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 3);
        HeroEdges(M<4>(at.uv0).xy, 4, g);
        g.color = lerp(g.color, lerp(K(1).xyz, K(2).xyz, Same(K(0).x, Live(0))), g.glow);
        g.Draw(o);
    }
}

// Fur as the junker's, its hairs cut out.
// @program 0610be8826d779b0
struct OwWreckingBallBostonFur : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(at.uv0).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 4);
        HeroEdges(M<7>(at.uv0).xy, 5, g);
        let share = M<6>(at.uv0).x * Curve<5>(at.Facing(K(0).xyz), 0.5).x;
        g.color = lerp(g.color, K(1).xyz, share * K(2).xyz);
        g.Draw(o);
    }
}

// The porcelain ball: the game darkens it, dims its lamps and lets it vanish along a noise.
// @program 06109018ffb945fa
struct OwWreckingBallPorcelain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (saturate(M<5>(K(0).xy * at.uv0).x - Live(2)) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 3);
        HeroEdges(M<6>(at.uv0).xy, 4, g);
        g.color *= Live(1);
        g.glow *= K(1).x * saturate(Curve<4>(Live(0), 0.5).x);
        g.Draw(o);
    }
}

// A pumpkin bucket whose light beats, and which burns away along a noise as it is taken.
// @program 061098b3db7818ba
struct OwPumpkinBucket : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let burned = M<4>(K(0).xy * at.uv0).x + Live(0);
        if (saturate((burned - K(18).x) / K(19).x) > 0.999)
            discard;
        var g = GearMaps<2, 3>(at, 21);
        HeroEdges(M<5>(at.uv0).xy, 22, g);
        let wave = K(5).x + sin(K(1).x * at.time * K(2).x - K(3).x) * K(4).x;
        let beat = saturate((wave - K(6).x) / max(K(7).x - K(8).x, K(9).x));
        g.color += saturate((burned - K(16).xyz) / K(17).xyz) * K(15).xyz;
        g.glow *= saturate(beat * (K(10).x - K(11).x) + K(12).x);
        g.glow += saturate((burned - K(13).x) / K(14).x);
        g.Draw(o);
    }
}

// ---- All in the colours of a curve ---------------------------------------------------------------

// Two noises multiplied say how far along the colours his arms are.
// @program 0610ee8eb79832b4
struct OwDoomfistNoise : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = saturate(Curve<4>(at.Facing(K(0).xyz), 0.5).x);
        let noise = M<5>(at.time * K(4).xy + K(3).xy * at.uv0).x *
                    M<6>(at.time * K(2).xy + K(1).xy * at.uv0).x;
        let level = smoothstep(0.0, 1.0, (noise - K(0).x) / (K(5).x - K(0).x));
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        o.color = lerp(Curve<4>(level, 0.5).yzw, (edge - K(0).x) * K(5).yzw + K(6).xyz, edge);
        o.reflectance = K(0).x;
        o.gloss = K(1).x;
        o.occlusion = M<0>(GearUv(at, K(8).y)).w;
        o.glow = K(6).w;
    }
}

// Echo at the beach: streams, over which a mask lays her suit.
// @program 0610bd96bb344785
struct OwEchoSurfsUp : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        // How the game's dice fell, of what the second noise's pace may differ by.
        static const float2 kDice = float2(0.958199, 0.0370737);
        let edge = Curve<4>(at.Facing(K(2).xyz), 0.16667);
        let life = Curve<4>(0.0, 0.5);
        let stir = M<6>(at.Moved(at.uv0, 7, 8)).x;
        let first = M<5>(at.Moved(at.uv0, 3, 4) + (stir - K(5).xy) * K(6).xy).x;
        let pace = life.xy + kDice * life.zw;
        let second = M<9>((stir - K(10).xy) * K(11).xy + (pace * at.time + at.uv0) * K(9).xy).x;
        let streams = Curve<4>(edge.w * first * second * K(12).x, 0.83333).xyz;

        var g = GearMaps<2, 3>(at, 16);
        HeroEdges(M<10>(at.uv0).xy, 17, g);
        g.color = lerp(streams, g.color, saturate(M<8>(at.uv0).x + K(14).xyz));
        g.reflectance = edge.z * K(13).x;
        g.gloss = K(1).y;
        g.glow = Curve<4>(fmod(at.time * K(0).x, K(1).x), 0.16667).x * M<7>(at.uv0).x + edge.y;
        g.Draw(o);
    }
}
