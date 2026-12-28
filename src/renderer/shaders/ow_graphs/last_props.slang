// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: props that burn away, slide or are filled as the game
// says, boards with a picture that runs, a curtain and woven twigs.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.mixed_gear;
import ow_graphs.mixed_leaves;
import ow_graphs.ow_graph;
import ow_graphs.plain_by_state;
import ow_inputs;

// A noise eats it away as far as @p burnt.
bool PropGone(float noise, float burnt)
{
    return saturate(noise - burnt) < 0.001;
}

// ---- With holes in them ------------------------------------------------------------------

// @program 0610c23b1b16162a
struct OwPropBurnt : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPierced(at, 2, o, PropGone(M<6>(K(0).xy * at.uv0).x, Live(1)));
        o.color = M<1>(PlainStill(at, 2)).xyz * Live(0);
    }
}

// Its lamps go out by a curve besides.
// @program 0610a8ee2a25163c
struct OwPropBurntLamps : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPierced(at, 3, o, PropGone(M<7>(K(0).xy * at.uv0).x, Live(2)));
        o.color = M<1>(PlainStill(at, 3)).xyz * Live(1);
        o.glow *= K(1).x * saturate(Curve<6>(Live(0), 0.5).x);
    }
}

// The screen of a monitor, as OwPouredStream but in one colour: what runs over it, and nothing
// where that is dark.
// @program 0610d55cbef6bd82
struct OwMonitorRunning : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let level = M<6>(K(0).xy * at.time + at.uv0).x;
        DrawPierced(at, 5, o, saturate(level) <= K(1).x);
        o.color = level * K(3).xyz;
        o.glow = level * K(2).x;
    }
}

// @program 0610eea7c90fa3c9
struct OwPlaneRunning : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<6>(K(0).xy * at.time + at.uv0).xyz;
        DrawPierced(at, 4, o, saturate(picture.x) <= K(0).x);
        o.color = picture * K(2).xyz;
        o.glow = picture.x * K(1).x;
    }
}

// Where a map says, its lamps beat over and over, and it takes a tint in the first seconds.
// @program 0610d963a643d79a
struct OwTankBeating : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<7>(at.uv0).x;
        let beat = Curve<6>((fmod(K(0).x * at.time, K(1).x) - K(1).y) * K(1).z, 0.5).x;
        let since = min(max(K(1).w, at.time), K(2).x) - K(2).y;
        let base = M<1>(PlainStill(at, 5)).xyz;
        DrawPierced(at, 5, o);
        o.color = lerp(base, base * K(3).xyz, mask * Curve<6>(K(0).x * since, 0.5).y);
        o.glow *= mask * beat;
    }
}

// Toward its edge a stick of light goes over to the colours of a curve, and there it glitters: one
// map over it and one that lies on the screen. The game can take that light off it, and burn it away.
// @program 0610e9fe2cfe2ff4
struct OwLightstick : IOwGraph
{
    static const float3 kThrown = float3(0.91705, 0.342, 0.81828);

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPierced(at, 18, o, PropGone(M<11>(K(7).xy * at.uv0).x, Live(2)));
        let base = M<1>(PlainStill(at, 18)).xyz;
        let edge = Curve<6>(dot(K(5).xyz + at.v, o.normal), 0.25).x;
        let noise = M<10>(K(4).xy * at.uv1).x;
        let along = lerp(edge, (edge + noise) * edge, saturate(K(6).x));
        let tint = Curve<6>(along, 0.25).yzw + Curve<6>(along, 0.75).xyz * kThrown;
        let onScreen = (K(1).xy * at.time * K(2).xy + at.pos.xy) * K(3).xy;
        let spark = M<8>(K(0).xy * at.uv1).x * M<7>(onScreen).x;
        let mask = M<9>(at.uv0).x;

        let glitters = saturate(mask * edge * K(15).xyz * saturate(spark * K(16).xyz));
        let light = tint * K(12).xyz + (spark * K(13).xyz * K(14).xyz - base) * glitters;
        o.color = base + light * saturate(mask * edge) * (1.0 - Live(1));
        let glints = lerp(o.glow, spark * K(8).x * K(9).x,
                          saturate(mask * K(10).x * saturate(spark * K(11).x)));
        o.glow = lerp(glints * Live(0), o.glow, Live(1));
    }
}

// ---- With the maps of gear ----------------------------------------------------------------

// Boards that show one of a pile of pictures. The game counts which; ours has the first.
void DrawPropBoard(OwAt at, int row, inout OwDrawn o)
{
    var g = GearMaps<2, 3>(at, row);
    g.color = M<4>(at.uv0).xyz;
    g.glow = g.color.x * K(1).x;
    g.Draw(o);
}

// @program 0610a3d0a72be6b8
struct OwBoardOfPictures : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPropBoard(at, 3, o);
    }
}

// @program 0610ea8b0d831d12
struct OwBoardOfPicturesToo : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPropBoard(at, 4, o);
    }
}

// A gauge: a picture slides over its bar as far as the game has filled it, and past a number its
// mark is lit.
float2 PropFilledUv(OwAt at)
{
    return abs(K(2).xy * float2(Live(0), K(0).x) + K(1).xy) + at.uv0;
}

// @p filled is the colour of what slides, @p of its row in the curves and @p ofBar the bar's.
float3 PropGauge<let kCurves : int>(float bar, float mark, float3 filled, float of, float ofBar)
{
    let lit = Live(0) >= K(0).y ? mark * Curve<kCurves>(0.0, of).w : 0.0;
    return lit + Curve<kCurves>(bar, ofBar).xyz + bar * filled;
}

// @program 0610a61f019b7c68
struct OwGauge : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 4);
        let filled = Curve<4>(MBorderU<5>(PropFilledUv(at)).x, 0.25).xyz;
        g.color = PropGauge<4>(MClamp<7>(at.uv0).x, M<6>(at.uv0).x, filled, 0.25, 0.75);
        g.glow = K(2).y;
        g.Draw(o);
    }
}

// @program 0610bc986bb446c6
struct OwGaugeDiced : IOwGraph
{
    static const float3 kThrown = float3(0.54216, 0.062395, 0.97288);

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 4);
        let slid = MBorderU<5>(PropFilledUv(at)).x;
        let filled = Curve<4>(slid, 1.0 / 6.0).xyz + Curve<4>(slid, 0.5).xyz * kThrown;
        g.color = PropGauge<4>(MClamp<7>(at.uv0).x, M<6>(at.uv0).x, filled, 1.0 / 6.0, 5.0 / 6.0);
        g.glow = K(2).y;
        g.Draw(o);
    }
}

// @program 0610eafca0ccf4b5
struct OwGaugePierced : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(at.uv0).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 4);
        let filled = Curve<5>(MBorderU<6>(PropFilledUv(at)).x, 0.25).xyz;
        g.color = PropGauge<5>(MClamp<8>(at.uv0).x, M<7>(at.uv0).x, filled, 0.25, 0.75);
        g.glow = K(2).y;
        g.Draw(o);
    }
}

// A shape, turned, that grows from a point as the game says. Before that there is nothing.
// @program 0610ae8b70aebd0e
struct OwShapeGrowing : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let grown = Live(0);
        let from = (at.uv0 - K(0).xy) / max(grown, 1e-6);
        let turned = float2(from.x * cos(K(3).x) - from.y * sin(K(4).x),
                            from.x * sin(K(1).x) + from.y * cos(K(2).x));
        let shape = MBorder<5>(turned + K(5).xy + K(7).xy).x;
        if (grown <= 0.0 || shape < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 10);
        g.color = Curve<4>(shape, 0.5).xyz;
        g.glow = shape * K(8).x;
        g.Draw(o);
    }
}

// Hot metal, whose colour and glow a curve has by the time.
// @program 0610ba1cd688cf9c
struct OwNozzleHot : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (K(2).x < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 3);
        HeroEdges(M<5>(at.uv0).xy, 4, g);
        let heat = Curve<4>(K(0).x * at.time, 0.5);
        g.color = lerp(g.color, heat.yzw, heat.x);
        g.glow = lerp(g.glow, K(1).x, heat.x);
        g.Draw(o);
    }
}

// All its maps slide with two numbers of the game's, its lamps go out by a curve and it burns away.
// @program 0610c095861940af
struct OwPropSliding : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (PropGone(M<5>(K(0).xy * at.uv0).x, Live(4)))
            discard;
        let slid = float2(Live(0), Live(1));
        var by = at;
        by.uv0 += slid;
        by.uv1 += slid;
        by.uv2 += slid;
        var g = GearMaps<2, 3>(by, 3);
        HeroEdges(M<6>(by.uv0).xy, 4, g);
        g.color *= Live(3);
        g.glow *= K(1).x * saturate(Curve<4>(Live(2), 0.5).x);
        g.Draw(o);
    }
}

// ---- Cloth and twigs -------------------------------------------------------------------------

// A tint of gear's over all of it, which makes it cloth.
// @program 0610d03d9e06c042
struct OwCurtain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(0).yz * at.uv0 + K(1).xy;
        let packed = M<4>(uv).xyz;
        GearLook g;
        g.color = M<1>(uv).xyz;
        g.reflectance = packed.x;
        g.gloss = OwGloss(packed);
        g.occlusion = M<0>(asint(K(0).x) == 1 ? uv : float2(0.0, 0.0)).x;
        g.lamp = Power(M<2>(uv).x, 2.2);
        g.glow = g.lamp * K(1).z;
        g.bump = Bump(M<3>(uv));
        g.normal = at.Bend(g.bump);
        g.facing = saturate(dot(at.v, g.normal));
        g.bare = 1.0;
        g.cloth = false;
        g.wraps = false;
        g.sheen = float3(0.0, 0.0, 0.0);
        g.coat = 0.0;
        g.Tint(1.0, 2, 3, 4);
        g.Draw(o);
    }
}

// Woven twigs that light comes through, as leaves. A map tints some by the angle, and they glow.
// @program 0610add3166b953f
struct OwTwigsLit : IOwGraph
{
    static const float3 kThrown = float3(0.75376, 0.27506, 0.59054);

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<4>(at.uv0).x < 0.5)
            discard;
        DrawLeafSurface(at, at.Bend(Bump(M<3>(at.uv0))), M<5>(at.uv0), M<0>(at.uv1).x, o);
        let mask = M<6>(at.uv0).x;
        let facing = dot(K(0).xyz + at.v, o.normal);
        let tint = Curve<2>(facing, 0.25).xyz + Curve<2>(facing, 0.75).xyz * kThrown;
        let base = M<1>(at.uv0);
        LetThrough(base, 5, o);
        o.color = lerp(base.xyz, tint, saturate(mask * K(3).xyz));
        o.glow = saturate(mask * K(2).x) * K(1).x;
    }
}
