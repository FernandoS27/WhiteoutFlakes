// ============================================================================
// WhiteoutFlakes Renderer — Overwatch graphs that are lit in their own shader, on heroes
// from Sojourn to Zenyatta: liquids, flames and what burns in.
// ============================================================================

import ow_graphs.lit_liquids;
import ow_graphs.ow_graph;

// ---- Liquids (OwSlime) ---------------------------------------------------------------

// @program 0610c2e8ac60bd88
// @over
struct OwVentureSlime : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = Curve<0>(Slime(at, at.Sets(K(0).x, K(4).y, K(0).z), 0.5, o), 0.5).yzw;
        o.reflectance = K(1).z;
        o.gloss = K(1).y;
    }
}

// Widowmaker's.
// @program 06108b5684647978
// @over
struct OwCyberdevilSlime : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = Curve<0>(Slime(at, at.Sets(K(0).x, K(8).x, K(0).z), 0.5, o), 0.5).yzw;
        o.reflectance = K(1).z;
        o.gloss = K(1).y;
    }
}

// Sombra's, in a picture's shape. By the angle it fades alone.
// @program 0610bf015d636786
// @over
struct OwZhulongLiquid : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.uv1;
        let stir = M<1>(at.Moved(uv, 5, 6)).xx;
        let noise = LiquidNoise<4, 3>(at, uv, stir, 1, 3, 8, 10);
        o.color = Curve<0>(noise * K(12).x * K(13).x, 0.5).yzw;
        o.reflectance = K(6).x;
        o.gloss = K(2).x;
        o.glow = LiquidGlow(at, K(17).x, K(18).x) * K(19).x;
        o.opacity = MBorder<2>(uv).x * Curve<0>(at.Facing(K(0).xyz), 0.5).x *
                    saturate(abs(K(15).x - K(16).x) + noise * K(14).x);
    }
}

// What is in Wrecking Ball's ball as Lucio's, which Live(0) uncovers.
// @program 0610fe78b7ba0ee3
// @over
struct OwLucioBallLiquid : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (saturate(M<5>(K(14).xy * at.uv0).x - Live(0)) < 0.001)
            discard;
        let uv = at.Sets(K(0).x, K(4).x, K(0).z);
        let stir = M<3>(at.Moved(uv, 7, 8)).xx;
        let noise = LiquidNoise<1, 2>(at, uv, stir, 9, 11, 3, 5);
        let facing = at.Facing(K(2).xyz);
        let edge = saturate(facing) - K(0).x;
        o.color = Curve<0>(Curve<0>(facing, 0.5).x * noise * K(13).x, 0.5).yzw;
        o.reflectance = K(1).z;
        o.gloss = K(1).y;
        o.glow = LiquidGlow(at, K(18).x, K(19).x) * (edge * K(0).w + K(1).x);
        o.opacity = M<4>(at.uv0).x * (edge * K(0).y + K(0).z) *
                    saturate(abs(K(16).x - K(17).x) + noise * K(15).x);
    }
}

// ---- Sojourn -------------------------------------------------------------------------

// Rises smoothly from @p from to @p to, which may be the smaller.
float FlameRise(float from, float to, float x)
{
    let t = saturate((x - from) / (to - from));
    return t * t * (3.0 - 2.0 * t);
}

struct SojournFlames
{
    float v;
    float part;
    float wisps;
    float spots;
    float jet;

    // How bright each of the two parts is.
    float2 Level(int row)
    {
        let low = Power(K(row).x - v, K(row + 1).x) * K(row + 2).x *
                  (spots * K(row + 6).x + Power(K(row + 3).x - v, K(row + 4).x) * K(row + 5).x);
        return float2(low + wisps * K(row + 7).x, jet * K(row + 8).x * K(row + 9).x);
    }

    // Which of them the second UV set puts a point in.
    float Second(int row)
    {
        return saturate(K(row).x - ceil(K(row + 1).x + part));
    }
}

// Flames on her body: one part burns up along its map, and through the other one a jet
// runs in a picture's shape.
// @program 0610c929ed582996
// @over
struct OwSojournFlames : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.uv0;
        let along = float2(Power(K(9).x - uv.x, K(10).x), uv.y);
        let up = float2(uv.x, Power(K(0).x - uv.y, K(1).x));
        let runs = M<3>(at.time * K(12).xy + K(11).xy * along).x;
        let rises = M<3>(at.time * K(3).xy + K(2).xy * up).x;
        let jet = FlameRise(K(4).w, K(4).z, Power(uv.x, K(13).x) * (K(14).x - runs));

        SojournFlames flames;
        flames.v = uv.y;
        flames.part = at.uv1.y;
        flames.wisps = FlameRise(K(4).y, K(4).x, Power(uv.y, K(5).x) * (K(6).x - rises));
        flames.spots = MBorder<1>(K(8).xy * at.uv1 + K(7).xy).x;
        flames.jet = jet * MBorder<2>(uv).x;

        let first = Curve<0>(uv.y, 0.75).xyz;
        let second = Curve<0>(jet * K(17).x * Power(K(15).x - at.uv1.y, K(16).x), 0.25).xyz;
        o.color = lerp(first, second, flames.Second(43));
        let glow = flames.Level(31);
        o.glow = lerp(glow.x, glow.y, flames.Second(41));
        let there = saturate(flames.Level(18));
        o.opacity = saturate(at.behind - K(30).x) * lerp(there.x, there.y, flames.Second(28));
        o.mirrors = 0.0;
    }
}

// ---- Widowmaker ----------------------------------------------------------------------

// Turned by @p angle.
float2 WidowTurned(float2 from, float angle)
{
    let s = sin(angle);
    let c = cos(angle);
    return float2(from.x * c - from.y * s, from.x * s + from.y * c);
}

// A pattern that burns in over her body as Live(0) rises, hot at its edge. Live(1) turns
// where it begins about.
// @program 0610d423cce56a4a
// @over
struct OwWidowBurnsIn : IOwGraph
{
    static const float kThrown = 0.082618;
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        // Where it begins, frayed by a noise and a pattern.
        let about = WidowTurned(at.uv1 - K(29).xy,
                                at.time * K(30).x + lerp(K(31).x, K(32).x, Live(1)) * K(33).x);
        let begins = MClamp<2>(about + K(46).xy).x;
        let front = Curve<0>(begins, 0.5);
        let noise = M<3>(K(27).xy * at.uv1 + at.time * K(28).xy).x;
        let whole = lerp(Curve<0>(begins, 0.83333).x, front.w, Live(1)) -
                    lerp(K(2).x, saturate(noise), K(2).z);
        let pattern = M<1>(WidowTurned(K(11).xy * at.uv1 + at.time * K(12).xy - K(13).xy,
                                       at.time * K(14).x + K(15).x * K(16).x) + K(26).xy).x;
        let frayed = Curve<0>(whole - pattern, 0.83333).y;
        let burnt = saturate(lerp(frayed, whole, front.z)) + Power(Live(0), K(47).x);
        if (smoothstep(K(7).x, K(2).w, burnt) < 0.001)
            discard;

        let edge = step(K(7).x, burnt) - smoothstep(K(7).x, K(2).y, burnt);
        let hot = Curve<0>(edge, 0.5).xy;
        let cells = M<4>(at.Moved(at.uv1, 9, 10) + K(8).xy).x;
        let cool = (Power(cells, K(54).xyz) * K(55).xyz + K(56).xyz) * K(52).xyz * K(53).xyz;
        o.color = lerp(cool, lerp(K(57).xyz, K(58).xyz, edge), hot.y);
        o.glow = lerp(Power(cells, K(49).x) * K(50).x, hot.x * K(51).x, hot.x);

        let shape = Curve<0>(MClampU<5>(K(3).xy * at.uv0 + K(4).xy).x, 0.16667).y;
        let eaten = M<6>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        let holes = Curve<0>(smoothstep(K(2).x, K(7).x, eaten), 0.16667).x;
        let fade = Curve<0>(K(5).x - at.uv0.y, 0.16667);
        o.opacity = (shape - holes + shape * holes) * (fade.z + kThrown * fade.w) * K(48).x;
        o.mirrors = 0.0;
    }
}

// ---- Zenyatta ------------------------------------------------------------------------

// A body that shows at its edges and in a mask, with light that runs over it.
// @program 0610ea20249c111a
// @over
struct OwZenyattaSpirit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let packed = M<2>(at.uv0);
        let noise = M<4>(at.time * K(4).xy + K(3).xy * at.uv1).x *
                    M<5>(at.time * K(2).xy + K(1).xy * at.uv1).x;
        let rim = Power(K(10).x - at.Facing(K(11).xyz), K(12).x) * K(13).x;
        let middle = Power(at.Facing(K(7).xyz), K(8).x) * noise * K(6).x * K(9).x;
        o.color = M<1>(at.uv0).xyz;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.glow = (rim + middle) * K(5).x;
        o.opacity = Curve<0>(at.Facing(K(0).xyz), 0.5).x + M<3>(at.uv0).x;
    }
}
