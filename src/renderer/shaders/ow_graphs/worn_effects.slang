// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: gear and skin with an effect of its own: what is looked
// into, streams, charges, dyes.
// ============================================================================

import ow_graphs.gear_glowing;
import ow_graphs.gear_worn;
import ow_graphs.lit_liquids;
import ow_graphs.mixed_gear;
import ow_graphs.ow_graph;
import ow_inputs;
import ow_light;
import ow_patterns;

// ---- What is looked into ---------------------------------------------------------------------

// A relief under the surface, map @p kHeight, whose rows begin at @p row: how deep it is, its
// scale, in how many layers from the side and straight on, and whether the normal is that of
// what is seen in it. What is plated has none. The game may also store the depth of what is
// seen, ours is always the surface's.
struct WornRelief
{
    OwAt inside;  // The point that is seen, by its first UV set.
    float height; // How high the relief is there.
}

[ForceInline]
WornRelief LookIntoRelief<let kHeight : int>(OwAt at, float plated, int row)
{
    let scale = K(row).yz;
    let found = GearLookInto<kHeight>(at, at.uv0 * scale, float2(K(row).w, K(row + 1).x), K(row).x * scale.x);
    let there = M<kHeight>(found).x;
    WornRelief r;
    r.inside = at;
    if (plated <= 0.5)
        r.inside.uv0 += (found - at.uv0 * scale) / scale;
    r.height = plated > 0.5 ? 0.0 : there;
    return r;
}

// The plain maps of what is seen in it.
[ForceInline]
GearLook GearInRelief<let kBump : int, let kPacked : int>(OwAt at, WornRelief relief, int row, float bends)
{
    var g = GearMaps<kBump, kPacked>(relief.inside, row);
    if (bends == 0.0)
    {
        g.bump = Bump(M<kBump>(at.uv0));
        g.normal = at.Bend(g.bump);
        g.facing = saturate(dot(at.v, g.normal));
    }
    return g;
}

// Tints it by its height, from @p low to @p high: the colour, or by @p how the high part is
// that colour itself.
void TintRelief(float height, float3 low, float3 high, float how, inout GearLook g)
{
    let times = (asint(how) & 2) != 0;
    let tinted = times ? g.color * lerp(low, high, height) : lerp(g.color * low, high, height);
    g.color = lerp(g.color, tinted, g.bare);
}

// Wuyang's staff, which shimmers besides.
// @program 0610e022ad980a84
struct OwWuyangStaff : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let plated = M<7>(at.uv0).x * Live(asint(K(41).w));
        let relief = LookIntoRelief<5>(at, plated, 1);
        var g = GearInRelief<2, 3>(at, relief, 0, K(2).y);
        GearPatternsBy<6>(at, relief.inside, float4(K(5).zw, K(6).xy), 7, 1.0 - plated, g);
        GearPlate<7, 8>(at, 37, g);
        g.Tints(M<4>(relief.inside.uv0).xy, 31);
        GearAddShimmer<9>(at, 42, g);
        TintRelief(relief.height, K(3).xyz, K(4).xyz, K(5).y, g);
        g.glow += smoothstep(0.0, 1.0, relief.height * K(5).x) * K(4).w * g.bare;
        g.Draw(o);
    }
}

// Sojourn's railgun, whose lamps are on while the game says so and whose colour it changes, in
// some of whose states the parts map 11 marks are gone. Where map 4 says, the game lights it as
// something that light spreads in, by the thickness maps 5 and 4 have: of ours that is ordinary.
// @program 06108f73619c191e
struct OwSojournRelief : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let plated = M<8>(at.uv0).x * Live(asint(K(13).w));
        let relief = LookIntoRelief<10>(at, plated, 4);
        let state = Live(2);
        let whole = Same(state, K(0).x) * K(1).x;
        let some = Same(state, K(0).y) + Same(state, K(0).z) + Same(state, K(0).w);
        if ((some > 0.0 ? K(1).x - M<11>(relief.inside.uv0).x : whole) < 0.001)
            discard;
        var g = GearInRelief<2, 3>(at, relief, 3, K(5).y);
        // Its rows begin in the middle of row 8. What that moves is at rest and 0.
        GearPlate<8, 9>(at, 9, g);
        TintRelief(relief.height, K(6).xyz, K(7).xyz, K(8).y, g);
        g.color *= Curve<6>(Live(1), 0.5).xyz;
        g.glow += smoothstep(0.0, 1.0, relief.height * K(8).x) * K(7).w * g.bare;
        g.glow *= Live(0);
        // There its colour has the occlusion in it.
        if (M<4>(at.uv0).x * g.bare * K(14).z > 0.0)
        {
            g.color *= g.occlusion;
            g.occlusion = 1.0;
        }
        g.Draw(o);
    }
}

// ---- Charged ---------------------------------------------------------------------------------

// The magazine of D.Va's gun, of which more and more is lit as a number goes up. The noise of
// its shimmer is map 13 of the game's, which comes in the empty place 6.
// @program 0610c46935d6ef0c
struct OwDvaCyberMagazine : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 5);
        GearPatterns<7>(at, K(6), 7, 1.0 - GearPlated<8>(at, 37), g);
        GearPlate<8, 9>(at, 37, g);
        g.Tints(M<4>(at.uv0).xy, 31);
        let curve = saturate(GearRamp<11>(g.facing).x);
        g.color += GearShimmer<10, 6>(at, curve, 42) * curve * M<12>(at.uv0).x * g.bare;

        let along = Curve<5>(at.uv1.x, 0.75).xyz;
        let light = Curve<5>(Power(GearFacing(at, g.normal, 0), K(1).x) + along.x, 0.25).yzw;
        let charged = Curve<5>(Live(0), 0.25).x;
        g.color = lerp(g.color, K(4).xyz, along * Live(0));
        g.color = lerp(g.color, light, along * charged);
        g.glow = lerp(g.glow, Power(GearFacing(at, g.normal, 2), K(3).x) + along.x, along.x * charged);
        g.Draw(o);
    }
}

// Vendetta's sword of the new empire, whose light OwVendettaPixelSword has as well.
// @program 06109541fb3bbc72
struct OwVendettaEmpireSword : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 65);
        GearPlate<7, 8>(at, 72, g);
        g.Tints(M<4>(at.uv0).xy, 66);
        let l = ReadVendettaLight<9>(at, M<12>(VendettaSheenUv(at)).x);
        let streams = Curve<5>(l.Level(at, 26).x, 0.75).xyz;
        let light = lerp(streams, Curve<5>(l.sheen, 0.25).xyz, l.core * l.sheen);
        g.color = lerp(g.color, l.Over(at, g.color, light), g.bare);
        g.glow = lerp(max(g.glow, l.Glow(at)), g.glow, g.bare);
        g.occlusion *= l.Occlusion(at);
        g.Draw(o);
    }
}

// ---- Night and streams -----------------------------------------------------------------------

// Echo as a magpie: where a map says her plumage is a night, whose stars, veil and wandering
// bands are the colours of one curve. The bands are brighter where it is light around.
//
// How bright all of it is, from row @p row on: the stars and the veil, then the bands in the
// dark and in the light.
float EchoNight(float around, float stars, float veil, float bands, int row)
{
    return stars * K(row).x + veil * K(row + 1).x + lerp(K(row + 2).x, K(row + 3).x, around) * bands;
}

// @program 0610a49980c2b68f
struct OwEchoMagpie : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(30).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 30);
        GearPlate<7, 8>(at, 32, g);
        let around = at.Around().x;
        // Where it is looked up goes by her state, by which her edges shine too. At rest it is one
        // place, and they do not.
        let shine = Curve<5>(M<11>(K(4).xy).x, 0.5).x;
        let bands = Curve<5>(frac(at.time * K(1).x + K(2).x * at.uv0.x), 1.0 / 6.0).z * shine;
        let stars = M<9>(at.uv0).x;
        let veil = M<10>((at.time * K(7).xy + at.uv0) * K(8).xy + K(6).xy).x;
        let plume = M<6>(at.uv0).x;
        let night = M<12>(at.uv0).x;

        let level = EchoNight(around, stars, veil, bands, 12) + Power(plume, K(10).x) * K(11).x;
        let inner = EchoNight(around, stars, veil, bands, 19) + Power(plume, K(17).x) * K(18).x;
        let glow = EchoNight(around, stars, veil, bands, 23) + inner * Power(plume, K(16).x);
        g.color = lerp(g.color, Curve<5>(level * Power(plume, K(9).x), 5.0 / 6.0).xyz, night);
        g.reflectance = lerp(g.reflectance, shine, night);
        g.gloss = lerp(g.gloss, shine, night);
        g.glow = lerp(g.glow, glow, night);
        g.Draw(o);
    }
}

// Zenyatta's celestial body: two streams behind a surface, whose colours go by the angle too.
// @program 0610f067db85fa5c
struct OwZenyattaCelestial : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let packed = M<3>(at.uv0).xyz;
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        let edge = Curve<4>(GearFacing(at, o.normal, 4), 0.25).xy;
        let streams = M<5>(at.time * K(3).xy + K(2).xy * at.uv0).x *
                      M<6>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        o.color = Curve<4>(lerp(edge.y, (edge.y + streams) * K(5).x, edge.y), 0.75).xyz;
        o.reflectance = packed.x;
        o.gloss = OwGloss(packed);
        o.occlusion = K(3).x;
        o.glow = edge.x * K(6).x;
    }
}

// ---- Fire in Illari --------------------------------------------------------------------------
//
// Three pictures that turn and tremble lie on cards which go through where she stands and face
// the eye: streams, what is deep below them, and a noise.

// How far the turning whose rows begin at @p row is: its speed, and where it starts, in degrees.
float IllariAngle(OwAt at, int row)
{
    return K(row).x * at.time + K(row + 1).x * K(row + 2).x;
}

float2 IllariTurned(OwAt at, float2 p, int row)
{
    return float2(p.x * cos(IllariAngle(at, row + 6)) - p.y * sin(IllariAngle(at, row + 9)),
                  p.x * sin(IllariAngle(at, row)) + p.y * cos(IllariAngle(at, row + 3)));
}

float2 IllariTrembling(OwAt at, float2 uv, float waves, float speed, float far)
{
    let turn = 3.1415 * sin(uv.x * waves + at.time * speed) * cos(uv.y * waves + at.time * speed);
    return uv + float2(sin(turn), cos(turn)) * far;
}

// Where the look through the point meets a card, seen from her. She stands in the middle of
// the world: where the game has her a graph does not know.
float2 IllariCard(OwAt at, int row, int middle)
{
    let toHer = OwGameView((-at.place).zxy);
    let far = dot(K(row + 1).xyz, toHer + K(row).xyz) / dot(K(row + 2).xyz, -at.v);
    return (-at.v.xy * far - toHer.xy - K(row + 3).xy) * K(row + 4).xy - K(middle).xy;
}

struct IllariFire
{
    float streams;
    float noise;
    float3 deep;
    float ahead; // How far along the world's Z the point is from where she stands, in metres.

    // Two powers of the streams, the second less the stronger they are.
    float3 Swell(int row)
    {
        let first = saturate(Power(streams, K(row).xyz) * K(row + 1).xyz);
        let second = saturate(Power(streams, K(row + 3).xyz) * K(row + 4).xyz);
        return saturate(first + second * (K(row + 2).xyz - streams));
    }

    // Stronger on that side of her, and with the noise in the streams.
    float3 Front(int row)
    {
        return Power(ahead, K(row).xyz) * K(row + 1).xyz +
               Power(ahead, K(row + 2).xyz) * K(row + 3).xyz * streams * streams * noise;
    }
}

float3 IllariRim(OwAt at, float3 normal, int row)
{
    return Power(K(row).xyz - GearFacing(at, normal, row + 1), K(row + 2).xyz) * K(row + 3).xyz;
}

// Her second look, which burns where map 7 says, and is painted with what glows in the shade, or
// everywhere when the game has it so, as OwIllariWinter.
//
// Its program has 276 rows and a graph 132 of them. The rows of its colours are the same as those
// of its glow, and only the ones after them that differ are written out: one material alone has it.
// @program 06109462c72d7670
struct OwIllariFire : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static const float3 kEdge = float3(0.42327, 0.012983, 0.0);
    static const float3 kTint = float3(0.0097212, 0.0097212, 0.012286);
    static const float kTintPower = 4.0;
    static const float kLamps = 1.5;
    // Its small patterns, whose pictures are all but the first and the last in their order.
    static const float4 kTurns[8] = {
        float4(0.0, 0.0, 0.0, 0.0),
        float4(30.0, 0.0, 0.0, 30.0),
        float4(12.855752, -15.320889, 15.320889, 12.855752),
        float4(127.27922, -127.27922, 127.27922, 127.27922),
        float4(40.0, 0.0, 0.0, 40.0),
        float4(40.0, 0.0, 0.0, 40.0),
        float4(25.0, 0.0, 0.0, 25.0),
        float4(0.0, 0.0, 0.0, 0.0),
    };
    static const float3 kCounts[8] = {
        float3(0.0, 0.0, 0.0),
        float3(0.1, 0.1, 1.0),
        float3(0.0, 0.1, -0.3),
        float3(0.0, 0.0, 0.2),
        float3(0.5, 0.3, 1.0),
        float3(0.2, 0.1, 0.1),
        float3(0.0, 0.1, -0.5),
        float3(0.0, 0.0, 0.0),
    };

    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.012892, 0.38701, 0.61374);
        var g = GearMaps<2, 3>(at, 0);
        g.occlusion = M<0>(at.uv0).w;
        let which = M<6>(at.uv0);
        let i = OwPatternOf(which.xyz);
        GearAddPattern(at.uv0 - 0.5, kTurns[i], float(max(i - 1, 0)), kCounts[i],
                       min(which.w, GearPatternsSeen(at, 5.0, 10.0)), g);
        g.normal = at.Bend(g.bump);
        g.facing = saturate(dot(at.v, g.normal));
        g.glow = Power(M<1>(at.uv2).x, 2.2) * kLamps;
        let faced = g.facing > 0.0 ? pow(g.facing, kTintPower * g.gloss) : 0.0;
        g.color = lerp(g.color, kTint, M<4>(at.uv0).x * saturate(1.0 - faced));

        let card = IllariCard(at, 25, 31);
        let streaming = IllariTurned(at, card, 32) + K(45).xy;
        let deep = IllariTurned(at, card, 9) + K(22).xy;
        let noisy = IllariTurned(at, IllariCard(at, 46, 51), 52) + K(65).xy;
        IllariFire f;
        f.streams = M<10>(IllariTrembling(at, streaming, K(25).z, K(44).x, K(33).x)).x;
        f.deep = M<11>(IllariTrembling(at, deep, K(6).x, K(21).x, K(32).x)).xyz;
        f.noise = M<9>(IllariTrembling(at, noisy, K(0).x, K(64).x, K(32).x)).x;
        f.ahead = at.place.z;

        let level = f.Swell(4).x;
        let hue = Curve<5>(level, 0.25).yzw + Curve<5>(level, 0.75).xyz * kDice;
        let life = Curve<5>(fmod(at.time * K(3).x, K(6).x), 0.25).x;
        let strong = f.streams * f.streams;
        let ground = f.deep.x * K(74).xyz + f.deep.z * K(75).xyz;
        let fire = lerp(ground, hue, f.Swell(76)) + f.Front(70) * K(69).xyz +
                   f.Swell(82) * K(81).xyz * life * f.deep.y * strong;
        let edge = (IllariRim(at, g.normal, 96) + IllariRim(at, g.normal, 104) * K(116).xyz * f.Front(112)) *
                   f.streams;

        // A wave that runs down her makes it glow.
        let crest = saturate(sin(at.time * K(1).y + K(0).y * at.uv1.y));
        let wave = smoothstep(K(2).x, K(6).x, crest * crest);
        let below = f.deep.x + f.deep.z;
        let lit = saturate(f.streams * (K(90).x - below)) * K(89).x + saturate(below * strong) * K(88).x +
                  f.Front(92).x * K(91).x;
        let glow = (fire.x * K(87).x + lit * wave + edge.x) *
                   lerp(K(67).x, K(68).x, saturate(at.Around().x)) * g.occlusion;

        let burning = M<7>(at.uv0).x;
        let paint = M<8>(at.uv0);
        let shade = 1.0 - HeroSunlit(at);
        g.color = lerp(g.color, lerp(fire, kEdge, saturate(edge)), burning);
        g.color = lerp(g.color, paint.xyz, paint.w * lerp(shade, 1.0, Live(1)));
        g.glow = lerp(g.glow, glow, burning);
        g.glow = lerp(max(g.glow, shade * paint.x * K(118).x), paint.x * K(119).x, Live(1));
        g.reflectance = lerp(g.reflectance, f.deep.z * K(121).x, burning);
        g.gloss = lerp(g.gloss, f.deep.z * K(120).x, burning);
        g.occlusion *= lerp(1.0, K(66).x, burning);
        g.Draw(o);
    }
}

// ---- Skin ------------------------------------------------------------------------------------

// The Junker Queen's cherry blossoms: light of a curve's colours by the angle, which moves over
// her where a map says.
// @program 0610ac72382a0ca7
struct OwJunkerQueenBlossom : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = HeroSkin(at, K(7).w, o);
        SkinPatterns<8>(at, K(8), 9, g);
        let light = Curve<7>(GearFacing(at, g.normal, 2), 0.5).xyz;
        let there = MMirror<10>(K(0).xy * at.uv0 + at.time * K(1).xy).x * M<11>(at.uv0).x;
        let lamps = Power(M<9>(GearUv(at, K(7).y)).x, 2.2) * K(7).x;
        g.color = lerp(g.color, light, saturate(there * K(5).xyz));
        g.glow = lerp(lamps, K(3).x, saturate(there * K(4).x));
        g.Draw(o);
    }
}

// Hair with light running through it, which beats, and is of one colour toward the edge.
// @program 06109f255bf409d9
struct OwWarriorBlueHair : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = HeroSkin(at, K(8).w, o);
        SkinPatterns<8>(at, K(9), 10, g);
        let mask = M<11>(at.uv0).xy;
        let noise = M<10>((K(3).xy * at.time + at.uv0) * K(4).xy + K(2).xy).x;
        let beat = Curve<7>(fmod(K(1).x * at.time, K(5).x), 0.25).y;
        let edge = Curve<7>(abs(GearFacing(at, g.normal, 0)), 0.25).x;
        g.color += lerp(beat * Curve<7>(mask.y * noise, 0.75).xyz, mask.x * K(6).xyz, edge);
        g.glow = Power(M<9>(GearUv(at, K(8).y)).x, 2.2) * K(8).x;
        g.Draw(o);
    }
}

// ---- Dyed ------------------------------------------------------------------------------------

// Three dyes, as OwShionDyed has them: their colours, and how glossy and reflecting they are,
// all of it lighter or darker by two shades. The rows begin at @p row.
float3 WornDye(int i, float3 shades, int row)
{
    let past = shades.x > K(row + 35)[i] ? 3 : 0;
    let offset = K(row + 11 + i + past);
    let slope = K(row + 17 + i + past);
    let ramp = saturate(shades.x * slope.w + offset.w) * slope.xyz + offset.xyz;
    let shaded = lerp(ramp, K(row + 5 + i).xyz, shades.y * K(row + 5 + i).w);
    return lerp(shaded, K(row + 8 + i).xyz, shades.z * K(row + 8 + i).w);
}

void WornDyes(float3 mask, float3 shades, int row, inout GearLook g)
{
    float2 made = float2(g.gloss, g.reflectance);
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        let factor = K(row + 26 + i) - K(row + 23 + i) * shades.yzyz;
        let share = K(row + 29 + i) * mask[i];
        g.color = lerp(g.color, WornDye(i, shades, row), mask[i]);
        made = lerp(made, float2(K(row)[i], K(row + 1)[i]), mask[i] * K(row + 2 + i).xy);
        made *= lerp(float2(1.0, 1.0), factor.xz, share.xz);
        made *= lerp(float2(1.0, 1.0), factor.yw, share.yw);
    }
    g.gloss = made.x;
    g.reflectance = made.y;
}

// The robot that throws grenades.
// @program 0610def21d806a57
struct OwGrenadierDyed : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let packed = M<3>(at.uv0).xyz;
        GearLook g = {};
        g.color = M<0>(at.uv0).xyz;
        g.gloss = OwGloss(packed);
        g.reflectance = packed.x;
        WornDyes(M<4>(at.uv0).xyz, M<5>(at.uv0).xyz, 1, g);
        o.color = g.color;
        o.reflectance = g.reflectance;
        o.gloss = g.gloss;
        o.occlusion = M<0>(at.uv0).w;
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        o.glow = Power(M<1>(at.uv0).x, 2.2) * K(0).x;
    }
}
