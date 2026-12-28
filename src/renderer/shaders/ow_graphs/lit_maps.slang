// ============================================================================
// WhiteoutFlakes Renderer — Overwatch's maps: lit sheets over what is behind them, on
// signs, screens, trims and floors, and the liquids in glasses and pipes.
//
// The game lights a colour as strong as it comes, and some of these are many times white:
// they are bright wherever there is light at all.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.lit_liquids;

// ---- Trims, decals and signs ----------------------------------------------------------

// A worn metal strip.
// @program 061083ffc682f976
// @over
struct OwLitStrip : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(0).xy * at.uv0 + K(1).xy;
        let color = M<0>(uv);
        let packed = M<1>(uv);
        o.color = color.xyz;
        o.opacity = color.w * at.color.w;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<3>(uv).x;
        o.normal = at.Bend(Bump(M<2>(uv)));
        o.glow = K(1).x;
    }
}

// Paint splashed on the ground, which comes and goes along a curve.
// @program 061095d577c5f492
// @over
struct OwLitSplat : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let color = M<1>(at.uv0);
        let packed = M<2>(at.uv0);
        let there = Curve<0>(fmod(K(0).x * at.time, K(1).x), 0.5).x;
        o.color = color.xyz;
        o.opacity = color.w * at.color.w * there;
        o.reflectance = packed.x * there;
        o.gloss = packed.y;
        o.occlusion = M<4>(at.uv0).x;
        o.normal = at.Bend(Bump(M<3>(at.uv0)));
        o.glow = K(1).y;
    }
}

// A light runs over the cross.
// @program 061097c6146d4941
// @over
struct OwLitCross : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let sweep = M<2>(K(0).xy * at.time + at.uv0).x;
        o.color = M<1>(at.uv0).xyz * K(1).xyz + sweep * K(2).xyz;
        o.opacity = M<0>(at.uv0).x * K(3).x;
        o.glow = sweep * K(5).x + K(4).x;
    }
}

// The stripes of a tram.
// @program 06109e316e07b186
// @over
struct OwLitTram : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = M<0>(at.uv0).x;
        o.color = M<1>(at.uv0).xyz * K(2).xyz;
        o.opacity = light;
        o.reflectance = K(1).x;
        o.gloss = K(1).x;
        o.glow = light * K(0).x;
    }
}

// Two pictures by turns, colour by colour. What is dark in red is not there.
// @program 0610930b9be3befd
// @over
struct OwLitTurns : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(0).xy * at.uv0 + K(1).xy;
        let turn = Ge(sin(K(3) * at.time) + K(4), K(5)).xyz;
        o.color = lerp(M<0>(uv).xyz, M<1>(uv).xyz, turn) * K(6).xyz;
        o.opacity = o.color.x;
        o.glow = K(2).x;
    }
}

// Beams on a facade that flicker by two rhythms.
// @program 0610846450b53e82
// @over
struct OwLitBeams : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let whole = M<3>(at.uv0).x;
        let first = lerp((K(3).x - K(2).x + K(4).x) * M<2>(K(1).xy * at.uv0).x + K(2).x, whole,
                         floor(sin(at.time) / K(5).x + K(6).x));
        let second = lerp((K(8).x - K(7).x + K(9).x) * M<4>(K(0).xy * at.uv0).x + K(7).x, whole,
                          floor(cos(at.time * K(10).x) / K(11).x + K(12).x));
        o.color = M<0>(at.uv0).xyz;
        o.opacity = M<1>(at.uv0).x;
        o.glow = lerp(first, second, floor(sin(at.time) + K(13).x));
    }
}

// A sign behind which two pictures drift that a third bends. The game fades it out by how far the thing's
// middle is from the eye; ours by how far the point is.
// @program 0610c44b880f9599
// @over
struct OwLitSign : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let blink = Curve<0>(fmod(at.time / K(0).x, K(0).x), 0.5);
        let bend = Bump(M<1>((K(3).xy * at.time + at.uv0) * K(2).xy)).xy * blink.x;
        let picture = M<4>((K(5).xy * at.time + at.uv0) * K(4).xy + bend).xyz;
        let sweep = M<5>((K(1).xy * at.time + at.uv0) * K(0).xy + bend).x;
        let edge = Power(saturate(at.Facing(K(16).xyz)) + K(15).xyz, K(17).xyz);
        o.color = M<6>(at.uv0).x * blink.y * sweep * picture * K(18).xyz * edge;
        o.glow = K(14).x * M<2>(at.uv0).x;
        let far = saturate((length(at.pos) - K(6).x) / max(K(7).x - K(8).x, K(9).x));
        o.opacity = (far * (K(10).x - K(11).x) + K(12).x) * M<3>(at.uv0).x * K(13).x;
    }
}

// A panel that turns about its middle, at rest here.
// @program 0610cfbf8d059eba
// @over
struct OwLitOctagon : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    // The angle a turn has come to after @p time: how fast, and of what a half turn is made.
    static float Angle(int row, float time)
    {
        return K(row).x * time * K(row + 1).x / K(row + 2).x;
    }
    static void Read(OwAt at, inout OwDrawn o)
    {
        let from = (K(1).xy * at.time + at.uv0) * K(2).xy + K(0).xy - K(3).xy;
        let turned = float2(cos(Angle(10, at.time)) * from.x - sin(Angle(13, at.time)) * from.y,
                            sin(Angle(4, at.time)) * from.x + cos(Angle(7, at.time)) * from.y);
        let panel = M<1>(turned + K(16).xy);
        o.color = panel.xyz;
        o.opacity = panel.w * Curve<0>(0.0, 0.5).x;
        o.glow = K(17).x;
    }
}

// ---- Light on things ------------------------------------------------------------------

// Two noises that a third bends run up the trims, dimmed by two sweeps of one map.
// @program 0610eb7e14caa796
// @over
struct OwLitTrim : IOwGraph
{
    static const float2 kThrown = float2(0.38741, 0.03085);
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = M<1>(K(10).xy * at.uv1 + at.time * K(11).xy).x;
        let shift = Curve<0>(0.0, 0.5);
        let start = shift.xy + shift.zw * kThrown;
        let one = M<2>(K(12).xy * at.uv1 + at.time * K(13).xy + start + (bend - K(14).xy) * K(15).xy).x;
        let two = M<3>(K(6).xy * at.uv1 + at.time * K(7).xy + start + (bend - K(8).xy) * K(9).xy).x;
        let sweeps = M<4>(K(4).xy * at.uv0 + at.time * K(5).xy + K(3).xy).x *
                     M<4>(K(1).xy * at.uv0 + at.time * K(2).xy + K(0).xy).x;
        o.color = K(17).yzw;
        o.glow = K(17).x;
        o.opacity = MBorder<5>(at.uv2).x * sweeps * (one + two) * K(16).x;
    }
}

// A tank of light in glass, brighter by the angle.
// @program 0610f840af4449c9
// @over
struct OwLitTank : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<0>(at.Facing(K(10).xyz), 0.5);
        let bend = M<1>((K(1).xy * at.time + at.uv0) * K(2).xy + K(0).xy).x;
        let noise = M<3>((bend - K(5).xy) * K(6).xy + K(4).xy * at.time + K(3).xy + at.uv0).x;
        let plain = MClamp<2>((K(8).xy * at.time + at.uv0) * K(9).xy + K(7).xy).x;
        o.color = edge.y * K(11).xyz * K(12).xyz * (noise * K(13).xyz + plain);
        o.opacity = edge.x * K(14).x;
    }
}

// The wings of the bombardment.
// @program 0610e552a1928064
// @over
struct OwLitBombardment : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let one = M<2>((K(1).xy * at.time + at.uv1) * K(2).xy + K(0).xy).x;
        let two = M<1>((K(4).xy * at.time + at.uv1) * K(5).xy + K(3).xy).x;
        o.color = Curve<0>(one * two * K(6).x, 0.5).xyz;
        o.glow = K(2).x;
        o.opacity = K(7).x;
    }
}

// Flames about the chains, which have no light of their own.
// @program 0610e40a59cab65f
// @over
struct OwLitChains : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    // Moved and scaled by the rows from @p row on.
    static float2 Moved(OwAt at, float2 uv, int row)
    {
        return (K(row + 2).xy * at.time + uv) * K(row + 1).xy + K(row).xy;
    }
    static void Read(OwAt at, inout OwDrawn o)
    {
        let flames = M<2>(Moved(at, at.uv1, 12)).x * M<2>(Moved(at, at.uv1, 15)).x;
        let smoke = M<4>(Moved(at, at.uv1, 6)).x * M<3>(Moved(at, at.uv1, 9)).x;
        let licks = M<0>(Moved(at, at.uv0, 0)).x * M<0>(Moved(at, at.uv0, 3)).x;
        o.color = (flames * K(20).xyz + saturate(smoke * K(21).xyz + K(22).xyz)) * K(23).xyz;
        o.opacity = licks * MBorder<1>(at.uv2).x * saturate(smoke * K(18).x + K(19).x);
    }
}

// Light that runs along a strip. The game dims it by a second colour of the vertices, which we do not have.
// @program 0610b3633c4571b7
// @over
struct OwLitPlatform : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let gap = M<2>((at.time * K(0).xy + at.uv0) * K(1).xy).x;
        let stream = M<1>(K(4).xy * at.uv0 + at.time * K(2).xy * K(3).xy).x;
        let edge = Curve<0>(dot(normalize(K(5).xyz + at.v), at.n), 0.5).x;
        o.color = saturate(lerp(K(13).xyz, K(14).xyz, gap)) * edge * K(15).xyz *
                  (stream * K(11).xyz + Power(stream, K(12).xyz));
        o.glow = K(10).x;
        o.opacity = (stream * K(6).x + Power(stream, K(7).x)) * edge * K(10).x *
                    saturate(lerp(K(8).x, K(9).x, gap));
    }
}

// Spikes of rock that glow at the foot. Its maps lie in the thing's own space, which is the world's here.
// @program 0610a1f0c0d71a97
// @over
struct OwLitSpikes : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let foot = MClamp<0>(at.place.xy * K(4).xy + K(3).xy).x;
        let noise = M<1>((at.place.xy + K(1).xy * at.time) * K(2).xy + K(0).xy).x;
        o.color = ((K(6).xyz - foot) * noise * K(7).xyz + foot * K(5).xyz) * K(8).xyz;
        o.opacity = foot * K(9).x * K(10).x;
        o.reflectance = K(16).y;
        o.gloss = K(16).x;
        o.glow = ((K(12).x - foot) * noise * K(13).x + foot * K(11).x) * K(14).x * K(15).x;
    }
}

// A band of light that runs over it as Live(0) goes from 0 to 1, between colours by the angle. The game
// lays a grain over the thing's place on the screen, which we do not have: ours is as at its middle.
// @program 0610df7f56e94691
// @over
struct OwLitScan : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    // Of each colour, by the rows from @p row on: where it starts, how fast, how wide and how sharp it is.
    static float3 Band(OwAt at, float noise, int row)
    {
        let wave = sin((Live(0) - K(row).xyz) * K(row + 1).xyz + at.uv0.x);
        return saturate(Power(wave * K(row + 2).xyz - noise, K(row + 3).xyz));
    }
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<0>(at.Facing(K(2).xyz), 0.5).x;
        let noise = M<1>((K(4).xy * at.time + at.uv0) * K(5).xy + K(3).xy).x;
        let grain = M<2>(float2(0.0, 0.0)).x;
        let front = Band(at, noise, 6) * Ge(K(10), float4(Band(at, noise, 11), 0.0)).xyz * K(15).xyz;
        let rest = lerp(K(16).xyz, K(17).xyz, edge);
        let lit = lerp(K(18).xyz, K(19).xyz, edge);
        let passed = lerp(lit, K(20).xyz, lerp(grain * K(21).xyz, K(22).xyz, edge));
        o.color = float3(1.0, 1.0, 1.0);
        o.light = rest + front + Band(at, noise, 23) * (passed - rest);
        o.reflectance = K(5).y;
        o.gloss = K(5).y;
        o.mirrors = 0.0;
        o.opacity = edge;
    }
}

// Mist that streams by, thicker at its edge and where the vertices say. It thins out before the
// scene behind it and near the eye, and glows where it has torn.
// @program 0610ee47cfcb1432
// @over
struct OwLitMist : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = true;
    // What is left of it @p metres before the scene, by the rows' softness and strength.
    static float Before(float metres, float whole, float by, float over)
    {
        return saturate(whole - exp(by * metres / over));
    }
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stream = M<1>(K(4).xy * at.uv0 + at.time * K(5).xy).x *
                     M<3>(K(6).xy * at.uv0 + at.time * K(7).xy).x;
        let torn = M<2>(K(1).xy * at.uv0 + at.time * K(2).xy).x;
        let edge = Curve<0>((clamp(at.Facing(K(3).xyz), K(8).x, K(0).x) - K(8).y) * K(8).z, 0.25).x;
        let holes = torn * edge * at.color.x;

        let hole = saturate(((K(9).x - stream * K(10).x) * holes - K(11).x) / K(12).x);
        let depth = (K(15).x - (K(16).x - stream * K(17).x) * holes) * K(14).x;
        let glow = hole * Before(at.behind - depth, K(13).x, K(19).x, K(18).x);
        o.color = K(33).xyz;
        o.reflectance = K(8).w;
        o.gloss = K(2).x;
        o.occlusion = Curve<0>(stream * K(0).x, 0.75).x;
        o.mirrors = 0.0;
        o.light = Curve<0>(glow, 0.25).yzw * K(32).xyz;

        let near = saturate((at.pos.z - K(27).x) / K(28).x);
        let thick = saturate((near * stream * at.color.w * edge * K(26).x - K(29).x) / K(30).x);
        o.opacity = Before(at.behind - (K(22).x - stream * K(23).x) * K(21).x, K(20).x, K(25).x, K(24).x) *
                    K(31).x * thick;
    }
}

// ---- Liquids --------------------------------------------------------------------------

// What runs in pipes and under arches, coloured by a curve.
// @program 0610a24d5bb52874 0610bd5c87559a8b
// @over
struct OwLiquidPipe : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(3).x, K(5).x, K(1).x);
        let stir = M<1>(at.Moved(uv, 4, 5)).xx;
        let noise = LiquidNoise<4, 3>(at, uv, stir, 0, 2, 6, 8);
        o.color = Curve<0>(noise * K(10).x * K(11).x, 0.5).xyz;
        o.reflectance = K(3).x;
        o.gloss = K(2).x;
        o.glow = LiquidGlow(at, K(16).x, K(17).x) * K(18).x;
        o.opacity = M<2>(uv).x * K(15).x * saturate(abs(K(13).x - K(14).x) + noise * K(12).x);
    }
}

// Champagne, from one colour to another by its noises.
// @program 0610b37b2b4dec85
// @over
struct OwLiquidChampagne : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(7).x, K(0).w);
        let stir = M<1>(at.Moved(uv, 6, 7)).xx;
        let noise = LiquidNoise<3, 2>(at, uv, stir, 2, 4, 8, 10);
        let facing = at.Facing(K(1).xyz);
        let edge = Curve<0>(facing, 0.5);
        o.color = (saturate(edge.y * noise * K(12).x) - K(0).x) * K(13).xyz + K(14).xyz;
        o.reflectance = K(14).w;
        o.gloss = K(13).w;
        o.glow = LiquidGlow(at, K(19).x, K(20).x) * edge.x;
        o.opacity = ((saturate(facing) - K(0).x) * K(0).y + K(0).z) * K(18).x *
                    saturate(abs(K(16).x - K(17).x) + noise * K(15).x);
    }
}
