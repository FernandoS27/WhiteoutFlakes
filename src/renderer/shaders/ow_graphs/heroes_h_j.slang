// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: what glows on the heroes and their gear, Hazard to
// Juno.
// ============================================================================

import ow_graphs.ow_graph;
import ow_light;

// ---- Hazard ------------------------------------------------------------------------

// His bones: noise runs along the second UV set as the game says, and stands otherwise.
float2 HazardUv(OwAt at, int speed, int scale)
{
    let run = float2(K(11).x, K(8).x * Live(0)) * at.time;
    return (run * K(speed).xy + at.uv1) * K(scale).xy + float2(K(11).x, K(9).y * Live(1) * K(10).x);
}

float HazardStreams(OwAt at)
{
    let bend = (M<3>(HazardUv(at, 2, 3)).x - K(6).xy) * K(7).xy;
    return M<1>(bend + HazardUv(at, 4, 5)).x;
}

void DrawHazardBones(OwAt at, float3 color, float edge, inout OwDrawn o)
{
    o.color = lerp(color, color * Live(2), K(15).xyz);
    o.gloss = K(3).x;
    o.glow = edge * K(0).x;
}

void DrawHazard(OwAt at, inout OwDrawn o)
{
    let edge = Curve<0>(at.Facing(K(1).xyz), 0.16667);
    let marrow = Curve<0>(M<2>(HazardUv(at, 12, 13)).x, 0.5).x;
    let level = edge.y * saturate(marrow * HazardStreams(at) * K(14).x);
    DrawHazardBones(at, Curve<0>(level, 0.83333).xyz, edge.x, o);
}

void DrawHazardDiced(OwAt at, inout OwDrawn o)
{
    static const float kMarrowDie = 0.012892;
    static const float3 kDice = float3(0.80885, 0.73611, 0.73887);
    let edge = Curve<0>(at.Facing(K(1).xyz), 0.1);
    let noise = M<2>(HazardUv(at, 12, 13)).x;
    let marrow = Curve<0>(noise, 0.3).x + Curve<0>(noise, 0.5).x * kMarrowDie;
    let level = edge.y * saturate(marrow * HazardStreams(at) * K(14).x);
    DrawHazardBones(at, Curve<0>(level, 0.7).xyz + Curve<0>(level, 0.9).xyz * kDice, edge.x, o);
}

// @program 0610c9580f472e2d
struct OwHazardGun : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawHazard(at, o);
        o.reflectance = K(9).x;
    }
}

// @program 0610bd493a1f66d2
struct OwHazardBody : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawHazard(at, o);
        o.reflectance = K(13).x;
    }
}

// @program 0610e2ee2c4622b9
struct OwHazardGunDiced : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawHazardDiced(at, o);
        o.reflectance = K(9).x;
    }
}

// @program 0610ca39fa925861
struct OwHazardBodyDiced : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawHazardDiced(at, o);
        o.reflectance = K(13).x;
    }
}

// His summer spikes: a band of light runs along them, as on the others (OwSpike).
// @program 0610c61057f370f9
struct OwSummerSpike : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.54216, 0.062395, 0.97288);
        let mask = M<5>(at.uv0).x;
        let packed = M<1>(at.uv0);
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.16667);
        let run = float2(K(3).x, Live(1) * K(2).x) * at.time * K(4).xy;
        let band = M<2>((run + at.uv1) * K(5).xy + float2(K(3).x, K(1).x * Live(0))).x;
        let level = edge.y * K(7).x * saturate(Power(band, K(6).x));
        o.normal = at.Bend(Bump(M<3>(at.uv0)));
        o.color = mask * (Curve<0>(level, 0.5).xyz + kDice * Curve<0>(level, 0.83333).xyz) * Live(2) *
                  M<4>(at.uv0).xyz;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.glow = mask * edge.x * K(8).x;
    }
}

// ---- Illari, Junker Queen -------------------------------------------------------------

// @program 0610fa61b9f3e8eb
struct OwIllariPoolWater : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(8).x, K(0).w);
        let facing = at.Facing(K(1).xyz);
        let bend = (M<1>(at.Moved(uv, 2, 3)).x - K(6).xy) * K(7).xy;
        let noise = M<2>(at.Moved(uv, 9, 10)).x * M<3>(bend + at.Moved(uv, 4, 5)).x;
        o.color = Curve<0>(Curve<0>(facing, 0.5).x * noise * K(11).x, 0.5).yzw;
        o.reflectance = K(8).z;
        o.gloss = K(8).y;
        o.glow = ((saturate(facing) - K(0).x) * K(0).y + K(0).z) * K(12).x;
    }
}

// Where a bump map's direction, taken as one of the world's, points to in the view: what
// is looked up there moves as the head turns.
float2 GemUv(float3 bump)
{
    return OwGameView(bump.zxy).xy;
}

// Gems that sparkle as one walks around them, on Junker Queen, Junkrat and Mercy, in the
// light of the place.
// @program 0610cd45a9234686
struct OwSparklingGems : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let eye = at.place - OwGameWorld(at.pos);
        let sparkle = M<3>(GemUv(Bump(M<2>(K(1).xy * at.uv0))) + K(0).xy * eye.xz).x;
        o.color = lerp(K(3).xyz, at.Around(), K(4).xyz) * Curve<0>(sparkle, 0.5).xyz *
                  M<1>(K(1).xy * at.uv0).x * K(2).xyz;
    }
}

// ---- Junkrat -------------------------------------------------------------------------

// The same gems on his king's trap, each moved by a number of its own.
// @program 0610aece8431a5c1
struct OwTrapGems : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(1).xy * at.uv0;
        let gems = M<1>(uv).xy;
        o.color = Curve<0>(M<3>(GemUv(Bump(M<2>(uv))) + gems.y * K(0).xy).x, 0.5).xyz * gems.x;
    }
}

// His trap: a lamp that blinks, in a colour the game sets.
// @program 0610d2cc463aa383
struct OwTrapLamp : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(2).xy * at.uv0 + K(3).xy;
        let blink = Curve<0>(fmod(K(1).x * at.time, K(2).x), 0.5).x;
        let lit = pow(M<5>(K(0).y == 0.0 ? uv : at.uv1).x, 2.2) * blink;
        let packed = M<1>(uv);
        o.normal = at.Bend(Bump(M<2>(uv)));
        o.color = lerp(M<4>(uv).xyz, Curve<0>(Live(0), 0.5).yzw, saturate(lit));
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<3>(K(0).x == 0.0 ? uv : at.uv1).x;
        o.glow = lit;
    }
}

// Flames: two noises, each from a place and with a speed the dice give, move the edge of
// a shape.
// @program 0610957b9a32781d
struct OwJunkratFlames : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float2 kPlaceDice = float2(0.917052, 0.341996);
        static const float2 kFirstDice = float2(0.012199, 0.313416);
        static const float2 kSecondDice = float2(0.387415, 0.03085);
        let place = Curve<0>(0.0, 0.375);
        let first = Curve<0>(0.0, 0.125);
        let second = Curve<0>(0.0, 0.625);
        let uv = at.uv0 + place.xy + place.zw * kPlaceDice;
        let noise = M<3>(uv * K(0).xy + (first.xy + first.zw * kFirstDice) * at.time).x +
                    M<2>(uv * K(1).xy + (second.xy + second.zw * kSecondDice) * at.time).x;
        let moves = MClamp<1>(at.uv0).w * K(2).xy * K(4).xy * K(5).xy * K(6).xy;
        let flame = MClamp<1>((noise + K(3).xy) * moves + at.uv0).x;
        o.color = Curve<0>(flame, 0.875).xyz;
        o.opacity = flame * K(7).x;
    }
}

// Turned about a middle that @p from is measured from. The game has the angle four
// times, in rows of three each.
float2 TireTurned(OwAt at, float2 from, int row)
{
    let sinY = sin(K(row).x * at.time + K(row + 1).x * K(row + 2).x);
    let cosY = cos(K(row + 3).x * at.time + K(row + 4).x * K(row + 5).x);
    let cosX = cos(K(row + 6).x * at.time + K(row + 7).x * K(row + 8).x);
    let sinX = sin(K(row + 9).x * at.time + K(row + 10).x * K(row + 11).x);
    return float2(from.x * cosX - from.y * sinX, from.x * sinY + from.y * cosY);
}

// The sides of his tire: a ring of noise that runs around the hub, and two pictures of
// flames that turn, the further out the more they waver.
// @program 06109fabcfd7f54e
struct OwRipTireFlames : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.uv0;
        let off = length(uv - K(46).xy);
        let ring = smoothstep(K(2).x, K(1).x, off) * smoothstep(K(4).x, K(3).x, off);
        let across = K(9).xy - uv;
        let angle = atan2(across.x, across.y);
        let around = float2(length(uv - K(7).xy) * K(8).x + angle / K(12).x,
                            sqrt(dot(K(5).xy - uv, K(6).xy - uv)) + K(0).x);
        let runs = (around + float2(K(13).x, K(10).x) * at.time) * float2(K(14).x, K(11).x);
        // The angle jumps where it closes: how small the map is seen comes from the UVs.
        let run = OwMap<2>().SampleGrad(sampWrap, runs, ddx(uv), ddy(uv)).x;

        let waver = M<2>(TireTurned(at, K(47).xy * uv - K(48).xy, 49) + K(61).xy).x;
        let push = (waver + K(62).xy) * K(63).xy * K(64).xy * K(65).xy * saturate(Power(off, K(66).xyz).xy);
        let pull = (waver + K(27).xy) * K(28).xy * K(29).xy * K(30).xy * saturate(Power(off, K(31).xyz).xy);
        let flames = MClamp<1>(push + TireTurned(at, uv - K(33).xy, 34) + K(67).xy).x +
                     MClamp<1>(pull + TireTurned(at, uv - K(33).xy, 15) + K(32).xy).x;

        let corner = Ge(uv.xxxx, K(81)).xyz * Ge(uv.yyyy, K(82)).xyz;
        o.color = corner * Curve<0>(at.Facing(K(0).xyz), 0.16667).xyz * K(80).xyz +
                  saturate(ring * K(79).xyz) * Curve<0>(run, 0.5).xyz +
                  Curve<0>(Power(flames, K(68).x), 0.83333).xyz;
        let rim = Ge(uv.xxxx, K(77)).x * Ge(uv.yyyy, K(78)).x * K(76).x *
                  Power(at.Facing(K(74).xyz), K(75).x);
        o.opacity = rim + saturate(run * K(70).x * saturate(ring * K(69).x) +
                                   at.Facing(K(71).xyz) * K(73).x * Power(flames, K(72).x));
    }
}

// @program 0610d13a4f1c101e
struct OwJunkratBeatingFlames : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let beat = abs(sin(at.time));
        let first = M<2>(at.Moved(at.uv1, 1, 2) + K(0).xy).x;
        let second = M<4>((at.Moved(at.uv1, 4, 5) + K(3).xy + K(6).xy).yx).x;
        let bent = at.Bend(Bump(M<1>(K(8).xy * at.uv1 + at.time * K(7).xy)));
        let shape = M<3>(bent.xy * K(9).xy * K(10).xy * beat + at.uv0).x;
        let color = Curve<0>((second + K(11).x) * shape * at.uv0.y, 0.5).xyz;
        o.color = color + color * first * (beat + K(14).xyz);
        o.opacity = (first * (beat + K(13).x) + K(12).x) * shape;
    }
}

// ---- Juno ---------------------------------------------------------------------------

// The cloak about her body: how bright it is, and in @p share how much there is.
float JunoCloak(OwAt at, out float share)
{
    let sway = abs(sin(at.time * K(12).xy)) * M<6>(at.Moved(at.uv0, 11, 10)).x * K(13).xy;
    let shape = M<4>(sway + at.uv0).x;
    let noise = M<5>(K(6).xy + K(9).xy + at.Moved(at.uv0, 7, 8)).x;
    let clouds = M<1>(at.Moved(at.uv0, 4, 5) + K(3).xy).x;
    let grain = M<3>(at.Moved(at.uv0, 1, 2) + K(0).xy).x;
    let mask = M<2>(at.uv0).x;
    let inside = ((abs(sin(at.time * K(19).x)) + K(20).x) * clouds + K(18).x) * shape * K(17).x * K(21).x;
    let sparks = K(24).x * K(26).x * abs(grain - abs(sin(at.time * K(25).x))) + K(23).x;
    share = K(27).x * Live(0) * saturate(inside + sparks * (K(22).x - shape) * mask);
    return shape * (noise + K(14).x) * (noise + K(16).x + shape * (noise + K(15).x));
}

// @program 0610f9421c4f5b34
struct OwJunoCloak : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = Curve<0>(JunoCloak(at, o.opacity), 0.5).xyz;
    }
}

// @program 0610c977d287e490
struct OwJunoCloakDiced : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.75376, 0.27506, 0.59054);
        let level = JunoCloak(at, o.opacity);
        o.color = Curve<0>(level, 0.25).xyz + Curve<0>(level, 0.75).xyz * kDice;
    }
}

// A ring that runs up her body.
float2 JunoRing(OwAt at)
{
    let picture = MClampU<2>(float2(Live(1), K(0).y) + at.uv0).x;
    let band = MBorderV<1>(lerp(K(0).xy, K(1).xy, Live(2)) + at.uv0).x;
    return float2(picture * band * K(2).x, band * Live(0));
}

// @program 06109a4c21687cda
struct OwJunoRing : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let ring = JunoRing(at);
        o.color = Curve<0>(ring.x, 0.5).xyz;
        o.opacity = ring.y;
    }
}

// @program 0610b8b9f9e695d0
struct OwJunoRingDiced : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.28569, 0.11201, 0.19938);
        let ring = JunoRing(at);
        o.color = Curve<0>(ring.x, 0.25).xyz + Curve<0>(ring.x, 0.75).xyz * kDice;
        o.opacity = ring.y;
    }
}

// The screens on her other guns: one of three pictures, by a number (OwJunoScreen).
void DrawJunoPicture(float picture, float3 second, float3 third, inout OwDrawn o)
{
    let which = Live(0);
    if (Same(which, K(0).y) != 0.0)
        o.color = picture * K(1).xyz;
    else if (Same(which, K(0).z) != 0.0)
        o.color = second;
    else if (Same(which, K(0).x) != 0.0)
        o.color = third;
    o.opacity = K(0).z;
}

// @program 0610dc414b588717
struct OwJunoScreenEmber : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.54216, 0.062395, 0.97288);
        let picture = M<1>(at.uv0).xyz;
        let third = Curve<0>(picture.z, 0.16667).xyz + Curve<0>(picture.z, 0.5).xyz * kDice;
        DrawJunoPicture(picture.x, Curve<0>(picture.y, 0.83333).xyz, third, o);
    }
}

// @program 0610a0622095e92a
struct OwJunoScreenKitty : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.45083, 0.68916, 0.83524);
        let picture = M<1>(at.uv0).xyz;
        let second = Curve<0>(picture.y, 0.5).xyz + Curve<0>(picture.y, 0.83333).xyz * kDice;
        DrawJunoPicture(picture.x, second, Curve<0>(picture.z, 0.16667).xyz, o);
    }
}

// Lights on her festival dress, as on Ashe's: a spot of light goes from one to the next.
// @program 0610d30de9c1eaec
struct OwJunoFestivalLights : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let beat = fmod(at.time, K(0).x) - K(0).y;
        let scale = Curve<0>(K(0).z * beat, 0.25).xy;
        let offset = Curve<0>(K(0).w * beat, 0.25).zw;
        let spot = MClamp<2>(offset + scale * at.uv1).x;
        let lamps = MClamp<1>(at.uv0).xy;
        o.color = lerp(lamps.y * K(2).xyz + lamps.x * K(1).xyz, lamps.y * K(3).xyz,
                       Curve<0>(K(0).z * beat, 0.75).x) *
                  spot * K(4).xyz;
    }
}
