// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: more graphs that are lit in their own shader and go
// over what is behind: Echo's light, inks and counters on heroes, smoke and windows on the
// maps.
// ============================================================================

import ow_graphs.lit_heroes_a_j;
import ow_graphs.maps_light_barriers;
import ow_graphs.ow_graph;

// ---- Echo --------------------------------------------------------------------------

// The light she is made of, as in lit_echo.slang; the colour at her edge is thrown by dice.
// @program 0610db5584148723
// @over
struct OwEchoHotRod : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.21892, 0.50929, 0.16411);
        let paint = M<7>(at.uv0);
        let bent = at.Bend(Bump(M<5>(at.uv0)));
        let thick = M<6>(at.uv1).x;
        let threads = MClamp<1>(at.uv2).x;
        let whole = lerp(K(26).x, saturate((K(27).x - at.uv2.x - Live(0)) / K(28).x), threads);
        if (whole < 0.001)
            discard;

        let facing = dot(K(0).xyz + at.v, bent);
        let edge = Curve<0>(facing, 0.16667).xyz + Curve<0>(facing, 0.5).xyz * kDice;
        // What is bright around her makes her brighter.
        let around = at.Around().x;
        let pulse = M<4>(K(3).xy * at.uv1).x *
                    Curve<0>(frac(at.time * K(1).x + K(2).x * at.uv2.x), 0.16667).w;
        var glow = pulse * K(15).x * lerp(K(16).x, K(17).x, around) * Power(K(13).x - thick, K(14).x);
        glow += lerp(K(18).x, K(19).x, around) + Curve<0>(facing, 0.83333).x;
        glow += M<2>(at.uv0).x * K(7).x * lerp(K(8).x, K(9).x, around);
        glow += lerp(K(11).x, K(12).x, around) * M<3>(at.uv1).x * K(10).x;
        glow = paint.w * glow +
               lerp(K(20).x, K(21).x, saturate((K(22).x - at.uv2.x - Live(0)) / K(23).x)) * threads;

        let color = edge * (K(5).xyz - thick + K(6).xyz) + paint.xyz;
        o.color = color * saturate(thick) * paint.w;
        o.light = color * glow;
        o.through = float3(1.0, 1.0, 1.0) * (1.0 - saturate(thick));
        o.normal = bent;
        o.gloss = K(4).x;
        o.headOn = 0.04;
        o.mirrors = paint.w;
        o.sun = 0.0;
    }
}

// ---- Freja, Genji, Kiriko ------------------------------------------------------------

// Freja's bolt, which two noises light up. Where they start is thrown by dice, and they
// stand still.
// @program 06108da468dc320e
// @over
struct OwFrejaBolt : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static float2 Start(float row, float2 dice)
    {
        let start = Curve<0>(0.0, row);
        return start.xy + start.zw * BallFall(dice);
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        if (K(0).x < 0.001)
            discard;
        let first = M<2>(at.uv0 * K(1).xy + Start(0.25, float2(0.012892, 0.38701))).x;
        let second = M<1>(at.uv0 * K(3).xy + Start(0.75, float2(0.80885, 0.73611))).x;
        o.color = K(0).xyz;
        o.glow = first * second * K(4).x;
        o.opacity = K(0).x;
    }
}

// The edge of Genji's short blade, by a number in one of three colours. Two of them leave
// the hilt out.
// @program 06109660711b61d4
// @over
struct OwGenjiShortEdge : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shape = M<0>(at.uv0).x;
        let hilt = saturate(K(0).x - floor(saturate(K(1).x * at.uv0.x)));
        let which = Live(0);
        o.opacity = 0.0;
        if (Same(which, K(0).x) + Same(which, K(1).y) != 0.0)
        {
            o.color = K(5).xyz;
            o.opacity = hilt * shape;
        }
        else if (Same(which, K(2).y) != 0.0)
        {
            o.color = K(4).xyz;
            o.opacity = hilt * shape;
        }
        else if (Same(which, K(2).x) != 0.0)
        {
            o.color = K(3).xyz;
            o.opacity = shape;
        }
        o.normal = at.Bend(Bump(M<1>(at.uv0)));
    }
}

// The tint of the signs on Kiriko, by dice within what two curves say.
float3 KirikoTint(float3 dice)
{
    return Curve<0>(0.0, 0.25).xyz + Curve<0>(0.0, 0.75).xyz * dice;
}

// One of a stack of signs, which Live(1) picks; ours is the first.
// @program 0610c6e96af64b91
// @over
struct OwKirikoSignInTurn : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (saturate(K(6).x * Live(3)) < 0.001)
            discard;
        let noise = M<2>(at.Moved(at.uv0, 1, 2) + K(3).xy).x;
        o.color = noise * KirikoTint(float3(0.45083, 0.68916, 0.83524)) * K(5).xyz;
        o.glow = K(0).y;
        o.opacity = MBorderU<1>(at.uv0).x * K(4).x;
    }
}

// Live(0) moves it down.
// @program 0610a63781a46db6
// @over
struct OwKirikoSignMoved : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (K(3).x < 0.001)
            discard;
        let noise = M<2>(at.Moved(at.uv0, 4, 5) + K(6).xy).x;
        o.color = noise * KirikoTint(float3(0.28569, 0.11201, 0.19938)) * K(8).xyz;
        o.glow = K(1).y;
        o.opacity = MBorder<1>(at.Moved(at.uv0, 2, 3) + float2(K(1).x, K(0).x + Live(0))).x * K(7).x;
    }
}

// ---- Lucio, Sombra, Soldier: 76, a Zomnic ------------------------------------------------

// The dial of Lucio's amplifier: a ring and a sweep turn on a ground, in one set of colours
// as he heals and in another as he speeds up, and Live(0) fills it.
// @program 0610cc2bad499352
// @over
struct OwLucioDial : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kRingDice = float3(0.54216, 0.062395, 0.97288);
        static const float3 kSweepDice = float3(0.79663, 0.009302, 0.25819);
        let from = K(4).xy * at.uv0 + K(5).xy - K(6).xy;
        let uv = float2(cos(K(14).x * K(15).x + K(13).x * at.time) * from.x -
                            sin(K(16).x * at.time + K(17).x * K(18).x) * from.y,
                        cos(K(11).x * K(12).x + K(10).x * at.time) * from.y +
                            sin(K(7).x * at.time + K(8).x * K(9).x) * from.x) + K(19).xy;
        let ring = MClamp<1>(uv).x;
        let sweep = MClampV<2>(uv).x;
        let filled = sweep * MBorder<3>(K(2).xy * at.uv0 + float2(K(3).x, K(3).y + Live(0))).x;

        let speeds = Live(1);
        let ringColor = lerp(Curve<0>(ring, 0.61111).xyz + Curve<0>(ring, 0.72222).xyz * kRingDice,
                             Curve<0>(ring, 0.5).xyz, speeds);
        let sweepColor = lerp(Curve<0>(sweep, 0.27778).xyz + Curve<0>(sweep, 0.38889).xyz * kSweepDice,
                              Curve<0>(sweep, 0.16667).xyz, speeds);
        let ground = lerp(Curve<0>(at.uv0.y, 0.94444).xyz, Curve<0>(at.uv0.y, 0.83333).xyz, speeds);
        let shown = Ge(saturate((ring + filled) * K(21)), K(22)).xyz;
        o.color = lerp(ground, ringColor * K(20).xyz + sweepColor, shown) * K(23).xyz;
        o.glow = K(1).w;

        // Once it is full it blinks.
        let blink = Curve<0>((fmod(at.time, K(1).y) - K(0).x) * K(1).z, 0.055556).z;
        let full = Live(0) > K(1).x ? 1.0 : 0.0;
        let rim = Curve<0>(at.uv0.y, 0.055556).x * Curve<0>(at.Facing(K(0).xyz), 0.055556).y;
        o.opacity = saturate(ring + lerp(K(24).x, blink, full) * filled + lerp(K(25).x, blink, full) * rim) *
                    K(26).x;
    }
}

// Sombra as she changes her face: all her maps are shoved about, and light runs over them in
// the colours of a ramp, as bright as it is around her. The game turns through stacks of her
// maps; ours are the first. @p row is the first of the last rows: how fast the shoving goes.
void DrawFaceChange(OwAt at, int row, inout OwDrawn o)
{
    let shove = Curve<0>(fmod(K(row).x * at.time, K(0).y), 0.5).z;
    let uv = shove * (M<10>(K(row + 1).xy * at.uv0).x - K(row + 2).xy) + at.uv0;
    let base = M<1>(uv).xyz;
    let packed = M<2>(uv);
    o.normal = at.Bend(Bump(M<6>(uv)));

    let masks = M<7>(at.uv0).xy;
    let edge = Curve<0>(dot(K(1).xyz + at.v, o.normal), 0.5).xy;
    let lines = M<9>(at.Moved(at.uv1, 2, 3)).x * K(10).x;
    let noise = M<8>(at.Moved(at.uv1, 4, 5)).x * K(9).x + M<5>(at.Moved(at.uv1, 6, 7)).x * K(8).x;
    let runs = MClamp<4>(float2(lines * masks.x + edge.y + masks.y * noise, 0.0)).xyz;
    o.color = base;
    o.reflectance = packed.x;
    o.gloss = packed.y;
    o.light = runs * base * (at.Around() + K(row + 3).xyz) * K(row + 4).xyz + M<3>(uv).x;
    o.opacity = edge.x * ((saturate(Live(0)) - K(0).x) * K(0).y + K(0).z);
    o.sun = 0.0;
}

// @program 0610eed51a01af34
// @over
struct OwSombraFaceChange : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawFaceChange(at, 12, o);
    }
}

// @program 0610a99a4cfa659c
// @over
struct OwSombraFaceChangeGun : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawFaceChange(at, 11, o);
    }
}

// The counter on Soldier: 76's rifle, made as Ashe's clock (OwDynamiteClock): its signs are
// one above the other in one picture. By a number it stands still, or its points blink and
// two digits say what Live(1) leaves.
// @program 0610d1b1423eec31
// @over
struct OwSoldierHeistCounter : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let v = at.uv0.y;
        let counts = Same(Live(0), K(0).x);
        let left = K(39).x - Live(1);
        let blink = (sin(K(27).x * at.time) + K(28).x) * K(29).x >= K(30).x ? K(26).x : K(25).x;
        let tens = floor(left * K(40).x / K(41).x);
        let ones = floor(fmod((K(52).x - Live(1)) * K(53).x + K(54).x, K(55).x));
        var sign = ClockLine(v, 6) * (v + K(1).x * K(2).x + lerp(K(4).x, K(5).x, counts) * K(3).x);
        sign += ClockLine(v, 16) * (v + K(11).x * K(12).x + lerp(K(14).x, K(15).x, counts) * K(13).x);
        sign += ClockLine(v, 31) * (v + K(21).x * K(22).x + lerp(K(24).x, blink, counts) * K(23).x);
        sign += ClockLine(v, 43) * (v + K(36).x * K(37).x + lerp(K(38).x, tens, counts) * K(42).x);
        sign += ClockLine(v, 56) * (v + K(48).x * K(49).x + lerp(K(51).x, ones, counts) * K(50).x);
        let lit = MBorder<0>(K(61).xy * float2(at.uv0.x, sign)).x;
        o.color = lit * K(66).xyz;
        o.glow = lit * K(64).x * K(65).x;
        o.opacity = lit * K(62).x * K(63).x;
    }
}

// A Zomnic's rim: white under a light in a curve's colours. The sun does not reach it.
// @program 061083cce32442bb
// @over
struct OwZomnicRim : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.5).x * K(1).x;
        o.color = float3(1.0, 1.0, 1.0);
        o.light = Curve<0>(edge, 0.5).yzw;
        o.opacity = edge;
        o.sun = 0.0;
    }
}

// ---- Smoke on the maps ----------------------------------------------------------------
//
// Two noises, multiplied or added, are looked up in curves: for the colour, and for how
// much there is. The sun does not reach them, only what is all around. The game sets some
// off by where they stand, which we do not have.

// Two noises in one, by the number @p adds.
float SmokeOf(float product, float sum, float adds)
{
    return lerp(product, sum, saturate(adds));
}

// It fades where it is seen from the side, by a normal of its own from row @p row on, near
// the scene behind it, and by the vertices' alpha.
float SmokeEdge(OwAt at, int row)
{
    let across = abs(dot(K(row + 2).xyz + at.v, lerp(at.n, K(row).xyz, K(row + 1).xyz)));
    return Power(across, K(row + 3).x) * at.Soft(K(row + 4).x) *
           lerp(K(row + 5).x, at.color.w, K(row + 6).x);
}

// From row @p row on: the tint of its own light, by how much the vertices' colour, and how
// strong it is; then the same two for the light around.
void DrawSmoke(OwAt at, float3 color, int row, inout OwDrawn o)
{
    o.light = color * lerp(K(row).xyz, at.color.xyz, K(row + 1).xyz) * K(row + 2).xyz;
    o.color = color * lerp(K(row + 3).xyz, at.color.xyz, K(row + 4).xyz);
    o.sun = 0.0;
}

static const float kSmokeDice = 0.28569;

// Each noise jumps on at a pace of its own; how strongly each is let in is said once for the
// colour and once for how much there is.
// @program 0610fec07bf8234f
// @over
struct OwSmokeWall : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = true;

    // From @p from on, over the length of the last three rows, between the first two.
    static float Ramp(float x, int low, int from)
    {
        return (K(low + 1).x - K(low).x) * saturate(x - K(from).x) /
               (K(from + 1).x - K(from + 2).x + K(from + 3).x);
    }

    static float Mixed(float first, float second, int row)
    {
        let product = (K(row).x + Ramp(first, row, row + 2)) * second;
        let sum = Ramp(first, row + 6, row + 8) + second + K(row + 6).x;
        return SmokeOf(product, sum, K(row + 12).x) * Curve<0>(0.0, 0.5).x;
    }

    static float2 Streamed(OwAt at, int speed)
    {
        return (frac(K(speed).xy * at.time) * K(speed + 2).xy + at.uv0) * K(speed + 3).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let firstPlace = Curve<0>(frac(K(24).x * at.time), 0.16667).xy;
        let secondPlace = Curve<0>(frac(K(28).x * at.time), 0.16667).zw;
        let first = M<1>(Streamed(at, 24) + firstPlace).x;
        let second = M<2>(Streamed(at, 28) + secondPlace).x;
        DrawSmoke(at, Curve<0>(Mixed(first, second, 33), 0.5).yzw, 46, o);
        o.opacity = Curve<0>(Mixed(first, second, 0) * SmokeEdge(at, 13), 0.83333).x;
    }
}

// @program 0610bac42ae5af48
// @over
struct OwSmokePlane : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = (M<2>(at.Moved(at.uv0, 13, 14) + K(12).xy).x - K(20).xy) * K(21).xy;
        let first = M<1>(bend + (frac(at.time * K(15).xy) * K(18).xy + at.uv0) * K(19).xy + K(17).xy).x;
        let second = M<3>(at.Moved(at.uv0, 23, 24) + K(22).xy).x;
        let life = Curve<0>(0.0, 0.25).x;
        let level = SmokeOf(first * second, first + second, K(25).x) * life;
        DrawSmoke(at, Curve<0>(level, 0.25).yzw + Curve<0>(level, 0.75).xyz * kSmokeDice, 26, o);
        let there = SmokeOf(first * second, first + second, K(0).x) * life * SmokeEdge(at, 1);
        o.opacity = Curve<0>(there, 0.75).w;
    }
}

// @program 061090f5463f297d
// @over
struct OwSmokeBand : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = M<3>(at.Moved(at.uv0, 19, 20) + K(18).xy).x;
        let bend = (M<2>(at.Moved(at.uv0, 11, 12) + K(10).xy).x - K(16).xy) * K(17).xy;
        let second = M<1>(at.Moved(at.uv0, 14, 15) + K(13).xy + bend).x;
        let level = SmokeOf(first * second * K(21).x, (first + second) * K(22).x, K(23).x);
        DrawSmoke(at, Curve<0>(level, 0.25).xyz + Curve<0>(level, 0.75).xyz * kSmokeDice, 25, o);
        let there = SmokeOf(first * second * K(0).x, (first + second) * K(1).x, K(2).x) * SmokeEdge(at, 3);
        o.opacity = (saturate(there) - K(2).x) * K(24).x + K(24).y;
    }
}

// ---- Glass and a ring --------------------------------------------------------------------

// An arched window's pane and its frame. The shade of the whole darkens its colour, its
// reflectance and how smooth it is alike.
// @program 0610c871dce4072f
// @over
struct OwArchedWindow : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shade = M<3>(at.uv1).x;
        let packed = M<4>(at.uv0).xy * shade;
        let color = M<2>(at.uv0);
        o.color = color.xyz * shade * K(1).xyz;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.normal = at.Bend(Bump(M<1>(at.uv0)));
        o.opacity = M<0>(at.uv1).x * (color.w - shade + K(0).x);
        o.sun = 0.0;
    }
}

// Clear film with a rim of light: it hides nothing and only mirrors.
// @program 0610bce51bb3d7dd
// @over
struct OwGamepadFilm : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.light = Curve<0>(0.0, 0.5).xyz * Curve<0>(at.Facing(K(0).xyz), 0.5).w;
        o.through = float3(1.0, 1.0, 1.0);
        o.normal = at.Bend(Bump(M<1>(at.uv0)));
        o.headOn = 0.04;
    }
}

// A ring of dust that thins out near the scene behind it, near the eye and, as Live(0) says,
// with the time. A curve shades it where its two noises cross.
// @program 0610afabf709f169
// @over
struct OwDustRing : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = M<2>(at.time * K(4).xy + (K(2).xy + at.uv0) * K(3).xy).x *
                    M<1>(at.time * K(7).xy + (K(5).xy + at.uv0) * K(6).xy).x;
        o.color = K(21).xyz;
        o.reflectance = K(7).y;
        o.gloss = K(0).x;
        o.occlusion = Curve<0>(noise * K(8).x, 0.5).y;
        o.light = K(20).xyz;
        o.mirrors = 0.0;

        let facing = clamp(at.Facing(K(0).xyz), K(1).x, K(1).y) - K(1).x;
        let dust = Curve<0>(K(1).z * facing, 0.5).x * noise * at.color.w * K(15).x *
                   saturate((at.pos.z - K(16).x) / K(17).x);
        let gap = at.behind - (K(11).x - noise * K(12).x) * K(10).x;
        o.opacity = saturate(K(9).x - exp(K(14).x * gap / K(13).x)) * K(19).x *
                    saturate((dust - at.time * Live(0)) / K(18).x);
    }
}
