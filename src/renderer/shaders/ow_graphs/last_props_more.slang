// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: more props: signs lit by streams, potions and what else a
// curve colours by the angle, a knife that is looked into, and what wears a team's colours.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.last_props;
import ow_graphs.lit_liquids;
import ow_graphs.mixed_signs;
import ow_graphs.ow_graph;
import ow_graphs.solid_light;
import ow_graphs.worn_effects;
import ow_inputs;

// ---- Signs with a room behind the pane --------------------------------------------------------

// As DrawFramedSign, whose streams swing over and over after @p every, and whose picture is at @p on.
void DrawPropSign(OwAt at, float2 on, float every, inout OwDrawn o)
{
    let bump = Bump(M<6>(at.uv0));
    let room = M<5>(SignBehind(at, bump, K(15).w, 14));
    let curtain = M<4>(SignBehind(at, bump, K(15).w, 13));
    let picture = M<9>(on * K(8).xy + K(7).xy).xyz;
    let lit = M<12>(at.uv1).x * SignStreams<10, 11>(at, every, 0.5, 0.55779);
    DrawSignSurface(at, bump, M<7>(at.uv0), M<0>(at.uv0).x, o);
    o.color = lerp(SignPane(room, curtain, M<1>(at.uv0)), picture + K(10).xyz,
                   saturate((lit + picture) * K(11).xyz));
    o.glow = (lit + picture.x) * K(9).x + M<3>(K(15).xy * at.uv0).x * K(15).z;
}

// Its picture is on the UV set the material says by a number, as rows 0, 1 and 2 have those.
// @program 0610a9cd8edecfe7
struct OwPanelSignBySet : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let set = K(2).z;
        let on = set <= K(1).x             ? at.uv0
                 : Same(set, K(0).x) > 0.0 ? at.uv1
                 : set >= K(2).y           ? at.uv2
                                           : float2(0.0, 0.0);
        DrawPropSign(at, on, K(0).x, o);
    }
}

// @program 0610bc8f78511bff
struct OwSignDaysAWeek : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPropSign(at, at.uv0, K(2).y, o);
    }
}

// @program 0610ea3faa6984a4
struct OwTrussSign : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPropSign(at, at.uv0, K(3).x, o);
    }
}

// ---- In the colours of a curve -----------------------------------------------------------------

// Its lamps take a brightness that beats, in one of two colours by the game's number.
// @program 0610bf2a6d476e3d
struct OwCubeLampsBeating : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (K(2).x < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 6);
        let beat = Curve<4>(fmod(at.time * K(0).x, K(1).x), 0.5).x;
        g.color = lerp(g.color, beat * lerp(K(2).xyz, K(3).xyz, Live(0)), saturate(g.lamp * K(5).xyz));
        g.Draw(o);
    }
}

// How far along its curve a liquid is: as its edge says, and a noise more of it there.
float PotionAlong(float edge, float noise, int row)
{
    return lerp(edge, (noise + edge) * K(row).x, edge);
}

// A potion, whose noise waves on the world's axes.
// @program 0610c7e77125e650
struct OwPotion : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let normal = at.Bend(Bump(M<2>(at.uv0)));
        let edge = Curve<4>(dot(K(5).xyz + at.v, normal), 0.25);
        let waves = sin(at.place.xy * K(0).xy) * K(1).xy + K(2).xy;
        let noise = M<5>(waves * K(3).xy + at.time * K(4).xy).x;
        o.normal = normal;
        o.color = Curve<4>(PotionAlong(edge.y, noise, 6), 0.75).xyz;
        o.reflectance = K(10).x;
        o.gloss = K(8).x - edge.y * K(9).x;
        o.occlusion = M<0>(GearUv(at, K(12).y)).w;
        o.glow = edge.x * K(7).x;
    }
}

// Two noises run over it.
// @program 0610c959949267ef
struct OwPropStreams : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let packed = M<3>(at.uv0);
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        let edge = Curve<4>(dot(K(4).xyz + at.v, o.normal), 0.25);
        let noise = M<5>(at.time * K(3).xy + K(2).xy * at.uv0).x *
                    M<6>(at.time * K(1).xy + K(0).xy * at.uv0).x;
        o.color = Curve<4>(PotionAlong(edge.y, noise, 5), 0.75).xyz;
        o.reflectance = packed.x;
        o.gloss = OwGloss(packed.xyz);
        o.occlusion = K(1).x;
        o.glow = edge.x * K(6).x;
    }
}

// A paper aeroplane, brighter with the light around and as the eye goes away from it. The game
// knows where it is, ours is where the model stands.
// @program 0610ea5ac3d9108d
struct OwPaperAeroplane : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shown = Curve<4>(Live(1), 5.0 / 6.0).xy;
        if (MBorderU<5>(at.uv0 * K(5).xy + shown).x < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 16);
        let level = Power(K(0).x - GearFacing(at, g.normal, 1), K(2).x);
        let away = length(at.place - OwGameWorld(at.pos));
        let far = saturate((away - K(8).x) / max(K(9).x - K(10).x, K(11).x));
        g.color = lerp(Curve<4>(level, 1.0 / 6.0).xyz, Curve<4>(level, 0.5).xyz, Live(0));
        g.glow = (far * (K(12).x - K(13).x) + K(14).x) * LiquidGlow(at, K(7).x - K(6).x, K(6).x);
        g.Draw(o);
    }
}

// ---- Tinted, and two layers ----------------------------------------------------------------------

// A rock that is tinted by how far up it faces.
// @program 0610d12ab73c98a3
struct OwRockTintedUp : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 5);
        let up = OwGameWorld(at.n).y;
        let share = min(max((up + K(2).xyz) * K(3).xyz, K(1).xyz), K(4).xyz);
        g.color = lerp(g.color, g.color * K(0).xyz, share);
        g.Draw(o);
    }
}

// Cloth where its tint makes it, with light in the shape a map has. As the game says, it is still
// or torn by two noises, which dice say where to start.
// @program 0610de7dadd42030
struct OwPropTornLight : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static float2 Start(float of, float2 dice)
    {
        let start = Curve<5>(0.0, of);
        return start.xy + start.zw * float2(DieToEnds(dice.x), DieToEnds(dice.y));
    }
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shape = MClamp<9>(at.uv0 * K(6).xy + K(4).xy).x;
        let first = M<7>(at.uv0 * K(1).xy + Start(0.25, float2(0.11213, 0.93066))).x;
        let second = M<6>(at.uv0 * K(3).xy + Start(0.75, float2(0.72044, 0.17501))).x;
        let light = lerp(shape * K(9).x, first * second * shape * K(10).x, Live(1)) + K(11).x;
        let there = M<8>(at.uv0).x >= K(12).x ? Live(0) : 0.0;
        var g = GearMaps<2, 3>(at, 15);
        g.Tint(M<4>(at.uv0).x, 16, 17, 18);
        g.color = g.color * K(8).xyz + K(7).xyz;
        g.glow = light * there;
        g.Draw(o);
    }
}

// Along its U it goes over to a second layer, which slides as the game says. Its light goes out by
// a curve, and it burns away.
// @program 0610e8ead652899b
struct OwPropTwoLayers : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (PropGone(M<9>(K(2).xy * at.uv0).x, Live(4)))
            discard;
        let share = Curve<4>(at.uv0.x, 0.5).yzw;
        let uv = (float2(Live(1), Live(2)) + at.uv0) * K(1).xy + K(0).xy;
        let base = M<5>(uv);
        let packed = M<6>(uv);
        var g = GearMaps<2, 3>(at, 5);
        g.normal = lerp(g.normal, at.Bend(Bump(M<7>(uv))), share);
        g.color = lerp(g.color, base.xyz, share) * Live(3);
        g.reflectance = lerp(g.reflectance, packed.x, share.x);
        g.gloss = lerp(g.gloss, packed.y, share.x);
        g.occlusion = lerp(g.occlusion, base.w, share.x);
        g.glow = lerp(g.glow, M<8>(uv).x, share.x) * K(3).x * saturate(Curve<4>(Live(0), 0.5).x);
        g.Draw(o);
    }
}

// ---- Looked into -----------------------------------------------------------------------------------

// A knife with a relief under its surface, as OwSojournRelief. Where map 4 says, the game lights it
// as something that light spreads in, by the thickness map 5 has: ours is ordinary there.
// @program 06108e2aaf213519
struct OwKnifeRelief : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let relief = LookIntoRelief<7>(at, 0.0, 1);
        var g = GearInRelief<2, 3>(at, relief, 0, K(2).y);
        TintRelief(relief.height, K(3).xyz, K(4).xyz, K(5).y, g);
        g.color *= Curve<6>(Live(1), 0.5).xyz;
        g.glow = (g.glow + smoothstep(0.0, 1.0, relief.height * K(5).x) * K(4).w) * Live(0);
        // There its colour has the occlusion in it.
        if (M<4>(at.uv0).x * K(6).x > 0.0)
        {
            g.color *= g.occlusion;
            g.occlusion = 1.0;
        }
        g.Draw(o);
    }
}
