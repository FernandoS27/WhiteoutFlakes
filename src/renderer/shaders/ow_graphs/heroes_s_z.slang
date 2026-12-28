// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: what glows on the heroes and their gear, Sigma to
// Zenyatta.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.heroes_mi_r;

// ---- Sigma -------------------------------------------------------------------------

// Noise in a curve's colours, brighter toward the edge: how bright it is, and its glow.
float2 SigmaNoise(OwAt at, float2 uv, float row)
{
    static const float kBends = 0.5429;
    let edge = Curve<0>(at.Facing(K(0).xyz), row);
    let life = Curve<0>(0.0, row);
    let bend = (life.y + life.z * kBends) * (M<1>(at.Moved(uv, 1, 2)).x - K(5).xy);
    let noise = M<3>(bend + at.Moved(uv, 3, 4)).x * M<2>(at.Moved(uv, 7, 8)).x;
    return float2(edge.w * noise * K(9).x, edge.x * K(10).x);
}

float3 SigmaColor(float level)
{
    static const float3 kDice = float3(0.28569, 0.11201, 0.19938);
    return Curve<0>(level, 0.5).xyz + Curve<0>(level, 0.83333).xyz * kDice;
}

// @program 06108cddc2d5115a
struct OwSigmaProphet : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = SigmaNoise(at, at.Sets(K(0).x, K(2).x, K(6).x), 0.16667);
        o.color = SigmaColor(noise.x);
        o.reflectance = K(2).x;
        o.gloss = K(5).x;
        o.glow = noise.y;
    }
}

// @program 0610cb2e3aae60de
struct OwSigmaOracle : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = SigmaNoise(at, at.Sets(K(0).x, K(4).x, K(6).x), 0.16667);
        o.color = SigmaColor(noise.x);
        o.reflectance = K(4).x;
        o.gloss = K(2).x;
        o.glow = noise.y;
    }
}

// @program 061097e6f2c3c4a5
struct OwSigmaBeholder : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = SigmaNoise(at, at.Sets(K(0).x, K(2).x, K(6).x), 0.25);
        o.color = Curve<0>(noise.x, 0.75).xyz;
        o.reflectance = K(2).x;
        o.gloss = K(6).y;
        o.glow = noise.y;
    }
}

// Comes up over its first second, and stays.
// @program 0610f8381456730b
struct OwSigmaCards : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float kDie = 0.75376;
        let picture = M<1>(at.uv0);
        if (picture.w < 0.001)
            discard;
        let life = Curve<0>(0.0, 0.5);
        o.color = Curve<0>(at.time, 0.5).x * (life.y + life.z * kDie) * picture.xyz * at.Facing(K(0).xyz);
    }
}

// ---- Sojourn and Soldier: 76 -------------------------------------------------------------

// The charge of her railgun: a digit of a number, whose maps are one behind the other. At
// rest it is the first. From a charge on it is in another colour.
void DrawCharge(OwAt at, bool charged, float dim, float3 color, inout OwDrawn o)
{
    o.color = charged ? color : K(2).xyz;
    o.opacity = (charged ? K(1).x : dim) * MClamp<1>(at.uv0).x;
}

// @program 061082aa9bd2daf3
struct OwSojournChargeBeside : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawCharge(at, Live(1) >= K(0).y, Curve<0>(0.0, 0.5).x, K(3).xyz, o);
    }
}

// @program 0610c3464de41a7a
struct OwSojournCharge : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawCharge(at, Live(0) >= K(0).y, Curve<0>(0.0, 0.5).x, K(3).xyz, o);
    }
}

// @program 0610a9bb84a4e0d4
struct OwSojournChargeDiced : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.33226, 0.28826, 0.38272);
        let life = Curve<0>(0.0, 0.25);
        DrawCharge(at, Live(0) >= K(0).y, life.x, life.yzw + Curve<0>(0.0, 0.75).xyz * kDice, o);
    }
}

// How many shots are left, and it blinks when they are few (OwSoldierShots).
// @program 06109104aa6ae979
struct OwSoldierShotsFramed : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let frame = MClamp<4>(at.uv0).x;
        let line = MBorderV<1>(at.uv0 - float2(0.0, Live(0))).x;
        let many = Live(2) > K(0).w ? 1.0 : 0.0;
        let blink = Curve<0>((fmod(at.time, K(0).x) - K(0).y) * K(0).z, 0.5).x;
        o.color = 2.0 * frame * lerp(M<2>(at.uv0).xyz, M<3>(at.uv0).xyz, many) * K(1).xyz;
        o.opacity = (lerp(K(2).x, K(3).x, Live(1)) * line * frame * lerp(K(4).x, blink, many) + frame) *
                    K(5).x;
    }
}

// The noise of Moira's arm (heroes_mi_r.slang), on others.
void DrawSlidingNoise(OwAt at, float3 dice, inout OwDrawn o)
{
    let slid = Live(0) + Live(1);
    let bend = (M<3>(MoiraSlideUv(at, K(6).x, slid, 5, 7)).x - K(14).xy) * K(15).xy;
    let noise = M<2>(MoiraSlideUv(at, K(6).y, slid, 10, 11) + bend).x *
                M<1>(MoiraSlideUv(at, K(6).z, slid, 16, 17)).x;
    let life = Curve<0>(0.0, 0.1);
    let edge = Curve<0>(at.Facing(K(4).xyz), 0.1);
    let level = noise * K(20).x * saturate((noise * K(23).x + K(22).x) * edge.y * K(21).x);
    let harm = noise * K(0).x * saturate((noise * K(3).x + K(2).x) * edge.x * K(1).x);
    let still = life.w * (Curve<0>(level, 0.7).xyz + dice * Curve<0>(level, 0.9).xyz);
    let harming = lerp(K(24).xyz, life.z * Curve<0>(harm, 0.5).xyz, Live(3));
    let healing = lerp(K(25).xyz, life.w * Curve<0>(level, 0.3).xyz, Live(2));
    o.color = lerp(still, healing + harming, MoiraShare(Live(2), Live(3), noise, 26));
    o.glow = lerp(K(29).x, K(30).x, Live(3));
}

// @program 0610f19f541d8aa3
struct OwSoldierMagepunk : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawSlidingNoise(at, float3(0.75376, 0.27506, 0.59054), o);
    }
}

// On Wuyang's staff, Ana and Mercy.
// @program 0610c00a9ce7a085
struct OwWuyangJoker : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawSlidingNoise(at, float3(0.28569, 0.11201, 0.19938), o);
    }
}

// ---- Sombra ------------------------------------------------------------------------

// The screen on her pistol: a film, two lines that run over it, and flakes. The game
// shows one picture of the film after another; ours is the first.
// @program 0610e21a19cfc4b9
struct OwSombraFilm : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;

    // Ends beside, and is turned over above and below.
    static float2 Once(float2 uv)
    {
        return float2(uv.x, Turned(uv.y));
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let film = MClamp<4>(Once(K(10).xy * at.uv0 + K(11).xy)).x * M<5>(at.uv0).x;
        let lines = MClamp<1>(Once(K(5).xy * at.time + K(3).xy * at.uv0 + K(4).xy)).x *
                    MClamp<1>(Once(K(8).xy * at.time + K(6).xy * at.uv0 + K(7).xy)).x;
        let flakes = MMirror<2>(K(0).xy * at.uv0 + K(1).xy + K(2).xy * at.time).x;
        o.opacity = saturate(lines * K(12).x + Curve<0>(0.0, 0.25).x * flakes + film);
        o.color = Curve<0>(film, 0.75).xyz + Curve<0>(o.opacity, 0.25).yzw * M<3>(at.uv0).xyz;
    }
}

// Rain on her pistol, and Ashe's rifle.
// @program 0610adf9018606f3
struct OwSombraRain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(8).x, K(0).w);
        let edge = saturate(at.Facing(K(1).xyz)) - K(0).x;
        let bend = (M<1>(at.Moved(uv, 2, 3)).x - K(6).xy) * K(7).xy;
        let noise = M<2>(at.Moved(uv, 9, 10)).x * M<3>(bend + at.Moved(uv, 4, 5)).x;
        o.color = Curve<0>(noise * K(11).x * (edge * K(8).y + K(8).z), 0.5).xyz;
        o.reflectance = K(13).x;
        o.gloss = K(8).w;
        o.glow = (edge * K(0).y + K(0).z) * K(12).x;
    }
}

// Lights on her festival dress, which a line sweeps over: all but one part of it, and
// then another part alone.
// @program 0610ea986fd14216
struct OwSombraFestivalLights : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;

    // Past the corner two rows give.
    static float3 Past(float2 uv, int row)
    {
        return Ge(uv.xxxx, K(row)).xyz * Ge(uv.yyyy, K(row + 1)).xyz;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let beat = fmod(at.time, K(2).x) - K(2).y;
        let swept = at.uv0.x >= Curve<0>(K(2).z * beat, 0.75).y ? 1.0 : 0.0;
        let share = Curve<0>(K(2).w * beat, 0.75).x;
        let lamps = MClamp<1>(K(1).xy * at.uv0 + K(0).xy).x;
        o.color = lerp(K(3).xyz - Past(at.uv0, 4) * swept, Past(at.uv0, 6) * swept, share) *
                  Curve<0>(lamps, 0.25).yzw * Curve<0>(K(2).z * beat, 0.25).x * K(8).xyz;
    }
}

// Pixels that jump along a picture.
// @program 0610d5dfd8c72e81
struct OwSombraPixels : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let across = ceil(at.time * K(6).x * K(7).x * K(8).x) / K(9).x + K(5).x;
        let along = ceil(at.time * K(1).x * K(2).x * K(3).x) / K(4).x;
        let pixels = pow(M<2>(K(10).xy * at.uv0 + float2(across, along)).x, 2.2);
        o.color = Curve<0>(pixels * pow(M<1>(at.uv0).x, 2.2), 0.5).xyz;
        o.opacity = smoothstep(K(0).y, K(0).x, pixels) * K(11).x;
    }
}

// ---- Symmetra ------------------------------------------------------------------------

// Her projector's lamps, each of which goes on with a number of its own, by the vertices.
// @program 0610f65d53de0e53 061093e7dd3a92c0
struct OwSymmetraLamps : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let which = at.color.x;
        let on = which > K(1).x ? (Live(0) >= K(0).x * which ? 1.0 : 0.0) : Live(1);
        o.color = on * M<0>(at.uv0).xyz;
    }
}

// How full it is: three bars that slide, and blink from a charge on.
// @program 0610a2a70ace015e
struct OwSymmetraCharge : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let charge = Live(0);
        let moved = Live(2) < K(4).x ? K(0).z : (Live(2) > K(4).x ? K(4).y : 0.0);
        let inner = at.uv1 * K(3).xy + float2(K(6).x, moved + Live(1) + K(1).x);
        let outer = at.uv0 * K(8).xy + float2(K(6).x, moved + Live(3) + K(5).x);
        let first = MClamp<2>(inner).x + MClamp<1>(inner).x;
        let second = MClamp<2>(outer).x;
        let blink = Curve<0>((fmod(at.time, K(0).y) - K(0).z) * K(0).w, 0.25).x;
        o.color = first * Curve<0>(charge, 0.25).yzw + second * Curve<0>(charge, 0.75).xyz;
        o.opacity = (first + second) * (charge > K(0).x ? blink : K(9).x);
    }
}

// @program 0610ab1993149c69
struct OwSymmetraStreams : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = M<1>(at.time * K(4).xy + K(3).xy * at.uv0).x + K(5).x;
        let second = M<1>(at.time * K(2).xy + K(1).xy * at.uv1).x + K(6).x;
        o.color = Curve<0>(Curve<0>(at.Facing(K(0).xyz), 0.5).x * first * second, 0.5).yzw;
    }
}

// ---- Tracer and Widowmaker ---------------------------------------------------------------

// Her spellcaster's cloth: seen through, lit all the same, and a light of its own. The sun
// does not reach it and it mirrors nothing.
// @program 0610f12220e190e8
// @over
struct OwTracerSpellcloth : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let base = M<1>(at.uv0).xyz;
        let packed = M<2>(at.uv0);
        let mask = M<5>(at.uv0).x;
        let noise = M<4>(at.time * K(2).xy + K(1).xy * at.uv0).x;
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.5).x;
        // Below a height only its edge is seen.
        let shown = saturate(Ge(at.uv0.yyyy, float4(K(3).x, K(4).x, K(5).x, 0.0)).xyz + edge);
        o.normal = at.Bend(Bump(M<3>(at.uv0)));
        o.color = base * K(7).x;
        o.light = base * K(7).y;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.sun = 0.0;
        o.mirrors = 0.0;
        o.opacity = lerp(shown.x * mask * noise, mask * (shown.z + noise * shown.y), K(6).x);
    }
}

// Flames on her body: two noises move the edge of a shape, the higher the more.
// @program 0610a5885bfd256e
struct OwWidowFlames : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = float2(M<1>((K(4).xy + at.uv0) * K(5).xy + at.time * K(3).xy).x,
                           M<2>(at.time * K(2).xy + (K(0).xy + at.uv0) * K(1).xy).x);
        let mask = MClamp<3>(at.uv0).w;
        let moves = mask * at.uv0.y * K(7).xy * K(8).xy * K(9).xy;
        let flame = MClamp<3>((noise + K(6).xy) * moves + at.uv0).xyz;
        let level = lerp(flame.x, dot(K(12).xyz, flame), K(13).x) * Power(at.uv0.y, K(10).x) * K(11).x;
        o.color = Curve<0>(level, 0.5).xyz;
        o.opacity = mask * (K(14).x - flame.z) * K(15).x;
    }
}

// Two noises, one of which moves a shape, and the vertices fade it.
// @program 0610ccefb20649b7
struct OwWaveringSheet : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waver = M<5>(K(5).xy * at.uv0 + at.time * K(6).xy).x;
        let shape = MBorder<3>(at.Moved(at.uv0, 9, 10) + waver * K(7).xy + K(8).xy).x;
        let bend = M<1>(at.time * K(1).xy + K(0).xy * at.uv0).x;
        let noise = M<4>(at.time * K(4).xy + K(3).xy * at.uv0 + bend * K(2).xy).x;
        o.color = Curve<0>(shape * noise, 0.5).xyz;
        o.opacity = shape * noise * at.color.w * MBorder<2>(at.uv0).x * K(11).x;
    }
}

// Widow's Kiss: its rim glows, more where the place is brighter.
// @program 0610da3fc6966c8d
struct OwWidowRim : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = M<1>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        let rim = Curve<0>(noise * K(5).x * Power(K(2).x - at.Facing(K(3).xyz), K(4).x), 0.5).xyz;
        o.color = rim;
        o.glow = lerp(K(6).x, K(7).x, saturate(at.Around().x)) * rim.x;
    }
}

// ---- Wrecking Ball, Zarya, Zenyatta --------------------------------------------------------

// The core on his arms (OwWreckingBallCore), its streams in a curve's colours.
// @program 0610d1f8a4a5ec29
struct OwWreckingBallArms : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.75376, 0.27506, 0.59054);
        let glass = M<3>(at.uv0).x;
        let veins = M<1>(at.uv0).x;
        let spin = Curve<0>(Live(0), 0.25).w;
        let bend = veins * M<2>(at.Moved(at.uv0, 1, 2) + K(0).xy).x * spin;
        let streams = veins * MBorderV<4>(at.Moved(at.uv0, 4, 5) + bend + K(3).xy).x;
        let shown = (glass - K(0).x) * K(6).xyz + K(0).xyz + Curve<0>(streams, 0.25).xyz +
                    kDice * Curve<0>(streams, 0.75).xyz;
        o.color = shown * lerp(spin * K(7).xyz + K(8).xyz, K(9).xyz, saturate(glass * K(10).xyz));
    }
}

// @program 0610f1d80d1f891e
struct OwZaryaGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(K(0).xy * at.uv0).x * K(1).xyz;
    }
}

// The arms of his Transcendence: six of them on one mesh, each where a map's picture is
// laid over the second UV set, and each let through by a number of its own.
// @program 06109c06c0286c57
struct OwZenyattaArms : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;

    static float Arm(OwAt at, int row)
    {
        return MBorder<3>(at.Moved(at.uv1, row + 2, row + 3) + K(row).xy * K(row + 1).xy).x;
    }

    static float Shown(float arm, float light, int number, int row)
    {
        let on = saturate(ceil(K(row + 1).x)) + Live(6);
        return saturate(saturate(Live(number)) * on * arm * light * K(row).x);
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let bent = at.Bend(Bump(M<2>(at.uv0)));
        let light = Curve<0>(dot(K(24).xyz + at.v, bent), 0.25).x * M<1>(at.uv1).x;
        o.color = lerp(Curve<0>(light, 0.75).xyz, Curve<0>(light, 0.25).yzw, Live(7)) * K(25).xyz;

        let left = float3(Arm(at, 20), Arm(at, 16), Arm(at, 12));
        let right = float3(Arm(at, 8), Arm(at, 4), Arm(at, 0));
        let leftShown = lerp(lerp(Shown(left.x, light, 4, 26), Shown(left.y, light, 3, 28), left.y),
                             Shown(left.z, light, 5, 30), left.z);
        let rightShown = lerp(lerp(Shown(right.x, light, 1, 32), Shown(right.y, light, 0, 34), right.y),
                              Shown(right.z, light, 2, 36), right.z);
        o.opacity = lerp(leftShown, rightShown, right.x + right.y + right.z);
    }
}

// @program 061086da3a2011d3
struct OwZenyattaRim : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.Moved(at.uv0, 1, 2) + K(0).xy).xyz * K(6).xyz *
                  Power(saturate(at.Facing(K(4).xyz)) + K(3).xyz, K(5).xyz);
    }
}
