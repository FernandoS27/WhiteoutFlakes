// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: what glows on the heroes and their gear, D.Va to
// Genji.
// ============================================================================

import ow_graphs.ow_graph;

// ---- D.Va and Doomfist ----------------------------------------------------------------

// Lines on D.Va's nocturnal suit, which go out from their dimmest on.
// @program 0610ee935734836a
struct OwDvaNightLines : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let lit = saturate(M<1>(K(0).xy * at.uv0).x - Live(0));
        o.color = lit * M<0>(at.uv0).xyz * K(1).xyz *
                  Power(saturate(at.Facing(K(2).xyz)) + K(3).xyz, K(4).xyz);
    }
}

// @program 0610fc46589716da
struct OwWhitePane : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = float3(1.0, 1.0, 1.0);
        o.opacity = K(0).x;
    }
}

// Turned about a middle that @p from is measured from. The game has the angle four
// times, in rows of three each.
float2 DoomfistTurned(OwAt at, float2 from, int row)
{
    let sinY = sin(K(row).x * at.time + K(row + 1).x * K(row + 2).x);
    let cosY = cos(K(row + 3).x * at.time + K(row + 4).x * K(row + 5).x);
    let cosX = cos(K(row + 6).x * at.time + K(row + 7).x * K(row + 8).x);
    let sinX = sin(K(row + 9).x * at.time + K(row + 10).x * K(row + 11).x);
    return float2(from.x * cosX - from.y * sinX, from.x * sinY + from.y * cosY);
}

// @program 061081287e26a50e
struct OwDoomfistEddies : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let sway = M<4>(at.Moved(at.uv0, 36, 35)).x * K(38).xy * abs(sin(at.time * K(37).xy));
        let shape = M<2>(sway + at.uv0).x;
        let eddy = M<3>(DoomfistTurned(at, K(17).xy + K(20).xy + at.Moved(at.uv0, 18, 19) - K(21).xy, 22) +
                        K(34).xy).x;
        let cloud = M<1>(DoomfistTurned(at, at.Moved(at.uv0, 1, 2) + K(0).xy - K(3).xy, 4) + K(16).xy).x;
        o.color = Curve<0>(shape * eddy * (shape * K(39).x + K(40).x), 0.5).xyz;
        o.opacity = K(41).x * K(50).x *
                    saturate((eddy * K(47).x * K(48).x + K(49).x) * shape * K(42).x * K(46).x *
                             (cloud * (abs(sin(at.time * K(44).x)) + K(45).x) + K(43).x));
    }
}

// Flakes that come off a shape a noise eats at.
// @program 061085c09bf056c2
struct OwDoomfistFlakes : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = M<1>(at.time * K(5).xy + K(4).xy * at.uv0).x;
        let push = smoothstep(K(5).x, K(0).y, first) * K(6).xy;
        let shape = MBorder<3>(at.Moved(at.uv0, 7, 8) + push + K(9).xy).x;
        let noise = first * M<2>(at.time * K(3).xy + K(2).xy * at.uv0).x;
        if (smoothstep(K(0).w, K(0).z, shape) < 0.001)
            discard;
        let wide = K(1).x - K(0).x;
        o.color = lerp(Curve<0>(shape, 0.75).xyz, Curve<0>(smoothstep(K(7).x, K(0).w, noise), 0.25).xyz,
                       shape);
        o.reflectance = K(7).x;
        o.gloss = K(1).x;
        o.glow = smoothstep(0.0, wide, noise - shape + wide) * K(10).x;
    }
}

// ---- Emre's rifle and hands --------------------------------------------------------------

// Lamps that breathe, or beat while a number is up.
float EmreShare(OwAt at, float mask, float row)
{
    let beat = Curve<0>((fmod(at.time, K(0).y) - K(0).z) * K(0).w, row).x;
    return (Live(3) > K(0).x ? beat : K(6).x) * mask * Curve<0>(Live(0), row).y * K(7).x *
           lerp(Live(2), K(5).x, Live(1));
}

float EmreBreath(OwAt at, float row)
{
    return Curve<0>((sin(K(1).x * at.time) + K(2).x) / K(3).x, row).z;
}

// @program 061096fdc1613e29
struct OwEmreLamps : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<1>(at.uv0).x;
        o.color = EmreBreath(at, 0.16667) *
                  (Live(3) > K(4).x ? Curve<0>(mask, 0.5) : Curve<0>(mask, 0.83333)).xyz;
        o.opacity = EmreShare(at, mask, 0.16667);
    }
}

// @program 0610ce9c7e5726bd
struct OwEmreLampsDiced : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.33226, 0.28826, 0.38272);
        let mask = M<1>(at.uv0).x;
        let calm = Curve<0>(mask, 0.625).xyz + kDice * Curve<0>(mask, 0.875).xyz;
        o.color = EmreBreath(at, 0.125) * (Live(3) > K(4).x ? Curve<0>(mask, 0.375).xyz : calm);
        o.opacity = EmreShare(at, mask, 0.125);
    }
}

// ---- Emre's eyes ----------------------------------------------------------------------
//
// Two pictures on the lenses, one the eye and one the shine about it. They tremble,
// glance about by a curve and, where the game says so, look at who looks at them.

// The eye that sees it, in the game's world.
float3 EmreSeenFrom(OwAt at)
{
    return at.place - OwGameWorld(at.pos);
}

// Where it looks. The hero stands at the world's origin and unturned here: the game also
// starts the glances of each at another time, by where he is.
float2 EmreGaze(OwAt at, float side, float up)
{
    let toward = normalize(EmreSeenFrom(at)).xy;
    return float2(toward.x * side, toward.y + up) * Live(0);
}

// What changes from the row's third number to its first over a way, by how far off it is.
float3 EmreByDistance(OwAt at, int row)
{
    let far = saturate((length(at.pos) - K(row).xyz) / max(K(row + 1).xyz - K(row + 2).xyz, K(row + 3).xyz));
    return far * (K(row + 4).xyz - K(row + 5).xyz) + K(row + 6).xyz;
}

struct EmreEyes
{
    float eye;
    float shine;

    float Lit(OwAt at, int row)
    {
        return eye + shine * EmreByDistance(at, row).x;
    }
}

// How bright the eyes are, the lines that run over them, and the grain about them.
float3 EmreEyeLevels(OwAt at, float glances)
{
    let glance = Curve<0>(frac(at.time * K(19).x), glances).xy;
    let tremble = float2(sin(at.time * K(17).x), cos(at.time * K(15).x)) / K(33).xy;
    let uv = saturate(((K(23).xy + at.uv0) * K(24).xy / K(25).xy + K(26).xy) * K(27).xy + tremble +
                      EmreGaze(at, K(22).x, K(21).x) * K(28).xy +
                      (glance + K(30).xy) * K(29).xy * K(31).xy * K(32).xy);
    EmreEyes eyes;
    eyes.eye = M<1>(uv).x;
    eyes.shine = M<2>(uv).x;
    let noise = M<3>(at.time * K(13).xy + K(12).xy * at.uv0).x;
    let flicker = M<5>(at.time * K(83).xy + K(82).xy * at.uv0).x;
    let lines = M<6>(K(80).xy * at.uv0 + at.time * K(81).xy).x;
    let grain = M<4>(at.time * K(1).xy + K(0).xy * at.uv0).x;

    let noisy = lerp(K(58).x, eyes.Lit(at, 59), noise);
    let first = Power(flicker, K(56).x) * K(57).x + lerp(noisy, eyes.Lit(at, 66), EmreByDistance(at, 73).x);
    let second = lerp(lerp(K(34).x, eyes.Lit(at, 35), noise), eyes.Lit(at, 42), EmreByDistance(at, 49).x);
    return float3(first * second,
                  EmreByDistance(at, 86).x * Power(Power(flicker, K(84).x), K(85).x) * lines * K(93).x,
                  grain * K(11).x * Power(K(2).x - eyes.Lit(at, 3), K(10).x));
}

float3 EmreEyeColor(float3 levels)
{
    return Curve<0>(levels.x, 0.625).xyz + Curve<0>(levels.y, 0.875).xyz + Curve<0>(levels.z, 0.375).xyz;
}

// @program 0610f40230d9ff9e
struct OwEmreEyes : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = EmreEyeColor(EmreEyeLevels(at, 0.125));
        o.opacity = K(0).y;
    }
}

// @program 0610bf4c32395a6e
struct OwEmreEyesStill : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = EmreEyeColor(EmreEyeLevels(at, 0.125));
        o.opacity = K(2).x;
    }
}

// @program 0610937ca53316bb
struct OwEmreEyesDiced : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kEyeDice = float3(0.75376, 0.27506, 0.59054);
        static const float3 kLineDice = float3(0.33226, 0.28826, 0.38272);
        static const float3 kGrainDice = float3(0.28569, 0.11201, 0.19938);
        let levels = EmreEyeLevels(at, 0.071429);
        o.color = Curve<0>(levels.x, 0.5).xyz + Curve<0>(levels.x, 0.64286).xyz * kEyeDice +
                  Curve<0>(levels.y, 0.78571).xyz + Curve<0>(levels.y, 0.92857).xyz * kLineDice +
                  Curve<0>(levels.z, 0.21429).xyz + Curve<0>(levels.z, 0.35714).xyz * kGrainDice;
        o.opacity = K(0).y;
    }
}

// Where a look through the lens meets a plane that faces the screen, behind a point of
// the hero's.
float2 EmreSkyUv(OwAt at, float3 middle, int row)
{
    let far = dot(K(row + 6).xyz, middle - at.pos + K(row + 5).xyz) / dot(K(row + 7).xyz, -at.v);
    let met = (at.pos - at.v * far - middle).xy;
    return K(row).xy * K(row + 1).xy *
           ((met - K(row + 8).xy) * K(row + 9).xy + K(row + 2).xy * at.time * K(row + 3).xy * K(row + 4).xy);
}

// The same eyes before a sky of stars, three pictures deep.
// @program 0610b24e8defefd6
struct OwEmreEyesInSky : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.45083, 0.68916, 0.83524);
        let glance = Curve<0>(frac(at.time * K(16).x), 0.125).yz;
        let tremble = float2(sin(at.time * K(14).x), cos(at.time * K(12).x)) / K(30).xy;
        let uv = saturate(((K(20).xy + at.uv0) * K(21).xy / K(22).xy + K(23).xy) * K(24).xy + tremble +
                          EmreGaze(at, K(19).x, K(18).x) * K(25).xy +
                          (glance + K(27).xy) * K(26).xy * K(28).xy * K(29).xy);
        EmreEyes eyes;
        eyes.eye = M<3>(uv).x;
        eyes.shine = M<4>(uv).x;

        let middle = OwGameView((K(52).xyz - EmreSeenFrom(at)).zxy);
        let near = Curve<0>(M<1>(EmreSkyUv(at, middle, 53)).x, 0.625).w;
        let stars = Curve<0>(M<1>(EmreSkyUv(at, middle, 32)).x * M<1>(EmreSkyUv(at, middle, 42)).x, 0.375).w;
        let sky = smoothstep(K(8).x, K(0).x, K(31).x - Curve<0>(eyes.shine, 0.125).w) * K(68).xyz *
                  Power(near * K(63).xyz * K(64).xyz + stars * K(65).xyz * K(66).xyz, K(67).xyz);

        let grain = Curve<0>(M<2>(at.time * K(1).xy + K(0).xy * at.uv0).x, 0.125).x;
        let spark = Curve<0>((eyes.eye >= K(2).x ? grain : 0.0) * K(3).x, 0.375).xyz;
        let level = eyes.Lit(at, 4);
        let lit = Curve<0>(level, 0.625).xyz + Curve<0>(level, 0.875).xyz * kDice;
        o.color = lerp(sky, lit, eyes.shine * EmreByDistance(at, 69) + eyes.eye) + spark;
        o.opacity = K(0).x;
    }
}

// ---- Freja and Genji --------------------------------------------------------------------

// Smoke on Freja, Genji and Wuyang: two ways of scrolling one picture, one of them
// stirred, and a share between them.
// @program 0610c01024a6a8d2
struct OwStirredSmoke : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = M<3>((at.time * K(3).xy * K(4).xy + at.uv0) * K(5).xy + K(2).xy).x;
        let straight = (at.time * K(7).xy * K(8).xy + at.uv0) * K(9).xy + K(6).xy;
        let stirred = (at.time * K(11).xy * K(12).xy + at.uv0) * K(13).xy + K(10).xy + stir;
        let smoke = M<2>(lerp(straight, stirred, K(14).xy)).x;
        let mask = MBorder<1>(K(1).xy * at.uv1 + K(0).xy).x;
        o.color = Curve<0>(Power(smoke, K(15).x), 0.5).xyz;
        o.opacity = saturate(Power(at.Facing(K(18).xyz), K(19).x)) * mask * K(17).x * Power(smoke, K(16).x);
    }
}

// Flames on Genji, Cassidy, Roadhog and Reaper: noise moves the edge of a shape and eats
// it away.
// @program 0610f0fa5f893f76
struct OwGenjiFlames : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waver = (M<2>(at.Moved(at.uv1, 9, 10)).x - K(11).xy) * K(12).xy;
        let flame = MBorder<3>(waver + at.uv0).x;
        let bend = (M<2>(at.Moved(at.uv1, 3, 4)).x - K(5).xy) * K(6).xy;
        let noise = M<1>(at.Moved(at.uv1, 7, 8) + bend).x * M<1>(at.Moved(at.uv1, 1, 2)).x;
        o.color = Curve<0>(flame, 0.5).yzw;
        o.opacity = (flame * noise - K(13).x) * Curve<0>(at.Facing(K(0).xyz), 0.5).x * K(14).x;
    }
}

// The crowd's: two shapes, one over the other, in a mask.
// @program 0610e2479fa65cea
struct OwCrowdFlames : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = (M<5>(at.Moved(at.uv0, 6, 7) + K(5).xy).x - K(8).xy) * K(9).xy;
        let uv = bend + K(10).xy + at.Moved(at.uv0, 11, 12);
        let flame = MBorderV<2>(uv).x * MBorderV<1>(uv).x * K(13).x + Curve<0>(at.Facing(K(1).xyz), 0.5).x;
        let mask = MBorder<4>(K(0).xy * at.uv0).x * M<3>(at.Moved(at.uv0, 3, 4) + K(2).xy).x;
        o.opacity = saturate((mask * flame - K(14).x) * K(15).x);
        o.color = Curve<0>(o.opacity, 0.5).yzw;
    }
}

float3 DragonPermuted(float3 x)
{
    x = (x * 34.0 + 1.0) * x;
    return x - floor(x / 289.0) * 289.0;
}

// Simplex noise over a plane.
float DragonNoise(float2 p)
{
    static const float kSkew = 0.366025403784439;
    static const float kBack = 0.211324865405187;
    let cell = floor(p + dot(p, float2(kSkew, kSkew)));
    let a = p - cell + dot(cell, float2(kBack, kBack));
    let step = a.y >= a.x ? float2(0.0, 1.0) : float2(1.0, 0.0);
    let b = a + kBack - step;
    let c = a + 2.0 * kBack - 1.0;
    let from = cell - floor(cell / 289.0) * 289.0;
    let hash = DragonPermuted(DragonPermuted(from.y + float3(0.0, step.y, 1.0)) + from.x +
                              float3(0.0, step.x, 1.0));
    let x = 2.0 * frac(hash / 41.0) - 1.0;
    let h = abs(x) - 0.5;
    let g = x - floor(x + 0.5);
    float3 fall = max(0.5 - float3(dot(a, a), dot(b, b), dot(c, c)), 0.0);
    fall *= fall;
    fall *= fall * (1.79284291400159 - 0.85373472095314 * (g * g + h * h));
    return 130.0 * dot(fall, g * float3(a.x, b.x, c.x) + h * float3(a.y, b.y, c.y));
}

// Genji's and Hanzo's dragons: they flicker, and come out of a plane the game sets,
// whose edge is smoke.
// @program 0610ccf8476e6cd0
struct OwDragon : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bent = at.Bend(Bump(M<5>(at.uv0)));
        let scales = Curve<0>(dot(K(2).xyz + at.v, bent), 0.25).x + M<4>(at.uv0).x;
        let flicker = DragonNoise(float2(K(1).x, K(0).x * at.time));
        let body = M<6>(at.uv0).x;

        let bump = Bump(M<3>(at.uv1));
        let stir = bump.xy * bump.z;
        let smoke = M<2>(K(14).xy * at.uv1 + stir * K(12).xy * K(13).xy + at.time * K(15).xy + K(16).xy).x *
                    M<1>(stir * K(20).xy * K(21).xy + K(17).xy * at.uv1 + at.time * K(18).xy + K(19).xy).x;
        let past = dot(at.place - float3(Live(0), Live(1), Live(2)), float3(Live(3), Live(4), Live(5)));
        if (saturate((past - smoke * K(34).x) / K(35).x) * (body - K(33).x) < 0.001)
            discard;

        let level = scales * ((K(6).x - K(7).x) * (flicker * K(5).x + K(4).x) + K(8).x) +
                    body * Curve<0>(at.Facing(K(3).xyz), 0.25).y + K(9).x -
                    saturate((past - smoke * K(10).x) / K(11).x);
        let light = scales * ((flicker * K(25).x + K(24).x) * (K(26).x - K(27).x) + K(28).x) + smoke +
                    K(29).x -
                    saturate((past - smoke * K(30).x) / K(31).x);
        o.normal = bent;
        o.color = Curve<0>(level, 0.75).xyz;
        o.reflectance = K(7).x;
        o.gloss = K(1).y;
        o.glow = light * K(23).x + K(22).x;
    }
}

// @program 061093f5ecda1a98
struct OwDragonVeil : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = M<1>(at.Moved(at.uv1, 2, 3) + K(1).xy).x;
        let level = saturate(noise + K(4).x) - K(0).x;
        o.color = lerp(level * K(7).xyz + K(8).xyz, level * K(5).xyz + K(6).xyz, Live(0)) * K(13).xyz;
        o.opacity = (noise + K(11).x) * Curve<0>(at.Facing(K(0).xyz), 0.5).x * K(10).x *
                    saturate(K(12).x - at.uv1.y);
    }
}

// His oni blades, bright toward the edge.
// @program 0610f527a8535101
struct OwOniBlade : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.5).x;
        let packed = M<1>(at.uv0);
        o.color = edge * K(5).xyz * K(6).xyz + K(4).xyz;
        o.reflectance = packed.x * K(3).x;
        o.gloss = packed.y * K(2).x;
        o.glow = edge * K(1).x;
    }
}

// @program 0610e12570da3865
struct OwGenjiSakura : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float kRimDie = 0.28569;
        static const float3 kDice = float3(0.33226, 0.28826, 0.38272);
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.16667);
        let rim = saturate(edge.x + edge.y * kRimDie);
        let bend = (M<1>(at.Moved(at.uv0, 1, 2)).x - K(5).xy) * K(6).xy;
        let noise = M<2>(at.Moved(at.uv0, 7, 8)).x * M<3>(bend + at.Moved(at.uv0, 3, 4)).x;
        let level = rim * noise * K(9).x;
        o.color = rim * Curve<0>(0.0, 0.16667).z *
                  (Curve<0>(level, 0.5).xyz + kDice * Curve<0>(level, 0.83333).xyz);
        o.glow = rim * K(10).x;
    }
}
