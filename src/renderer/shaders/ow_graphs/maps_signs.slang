// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: signs, screens and gauges on the maps.
// ============================================================================

import ow_graphs.ow_graph;

// The game throws dice for each thing it draws. Ours always fall the same.
static const float3 kJetDice = float3(0.59773, 0.80624, 0.19632);

// The curves, @p fast times as fast, over and over.
float4 SignLoop(OwAt at, float fast, float end, float row)
{
    return Curve<0>(end != 0.0 ? fmod(fast * at.time, end) : 0.0, row);
}

// ---- Screens -------------------------------------------------------------------------

// A picture with lines that run over it, which the game can turn off.
// @program 0610a7e927e8539a
struct OwScreenScanned : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MClamp<1>(at.uv0);
        let scan = Curve<0>(0.0, 0.5).x * M<2>(at.Moved(at.uv0, 1, 0)).x;
        let on = (scan * K(7).xyz + picture.xyz) * K(6).xyz * K(8).xyz;
        o.color = lerp(on, K(9).xyz, Live(0));
        o.opacity = lerp((picture.x + scan * K(3).x) * K(2).x * K(4).x + picture.w, K(5).x, Live(0));
    }
}

// One of four pictures, by a number.
// @program 0610a46da8eb07a5
struct OwScreenPicked : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = MClamp<3>(at.uv0).xyz;
        let second = MClamp<2>(at.uv0).xyz;
        let third = MClamp<1>(at.uv0).xyz;
        let fourth = MClamp<0>(at.uv0).xyz;
        let which = Live(0);
        if (Same(which, K(0).w) != 0.0)
            o.color = fourth;
        else if (Same(which, K(0).z) != 0.0)
            o.color = third;
        else if (Same(which, K(0).y) != 0.0)
            o.color = second;
        else if (Same(which, K(0).x) != 0.0)
            o.color = first;
        o.opacity = M<4>(at.uv0).x * K(1).x;
    }
}

// A line sweeps over it, in the colours of a ramp.
// @program 0610bd098f367945
struct OwMonitorSweep : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let sweep = MClampV<3>(K(0).xy * Live(0) + at.uv2 + K(1).xy * at.time + K(2).xy).x;
        let level = MClamp<2>(at.uv1).x * MClamp<1>(at.uv0).x * sweep;
        o.color = MClamp<0>(float2(level, 0.0)).xyz * K(3).xyz;
    }
}

// @program 0610d0a449e2fe76
struct OwScreenShaken : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shake = SignLoop(at, K(0).x, K(1).x, 0.5).xy;
        o.color = MBorderU<1>((K(2).xy * at.time * K(3).xy + at.uv0) * K(4).xy + shake).xyz;
    }
}

// Five pictures over each other, two of which the curves shake. The game turns through a
// row of those, of which these are the first.
// @program 0610e6cc9436b2e1
struct OwScreenFivePictures : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shakeOne = SignLoop(at, K(4).x, K(0).x, 0.5).xy;
        let shakeTwo = SignLoop(at, K(4).x, K(0).y, 0.5).zw;
        let uv = (K(1).xy * at.time * K(2).xy + at.uv0) * K(3).xy + shakeOne;
        let one = MClamp<5>(uv).xyz * (uv.y >= 0.0 && uv.y <= 1.0 ? 1.0 : 0.0);
        let two = MClamp<4>((K(5).xy * at.time * K(6).xy + at.uv0) * K(7).xy + shakeTwo).xyz;
        let three = MClamp<3>(at.Moved(at.uv0, 9, 10) + K(8).xy).xyz;
        let four = MBorderU<2>(at.Moved(at.uv0, 12, 13) + K(11).xy).xyz;
        let five = MBorderU<1>(at.Moved(lerp(at.uv0, at.uv1, K(15).xy), 16, 17) + K(14).xy).xyz;
        o.color = (one + two + three + four + five) * K(18).xyz;
    }
}

// The game turns through a row of pictures, each fading into the next. This is the first.
// @program 0610d958daefd9fc
struct OwBeamPictures : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shake = SignLoop(at, K(1).x, K(2).x, 0.5).xy;
        let noise = SignLoop(at, K(4).x, K(4).x, 0.5).w * M<2>(K(3).xy * at.uv0 + shake).x;
        let picture = M<1>(at.uv0).x;
        let share = picture * picture * Curve<0>(at.Facing(K(0).xyz), 0.5).z;
        o.color = (noise * K(6).xyz + picture) * share * K(7).xyz;
    }
}

// ---- Gauges --------------------------------------------------------------------------

// A bar of steps, lit up to a number of the game's.
// @program 0610c2b88dbb788f
struct OwSolarGauge : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let level = ceil(K(1).xyz * Live(0)) / K(2).xyz + K(0).xyz;
        let lit = select(level >= K(3).xyz - at.uv0.y, float3(1.0, 1.0, 1.0), float3(0.0, 0.0, 0.0));
        o.color = (lit * K(4).xyz + K(5).xyz) * M<0>(at.uv0).xyz;
    }
}

// The one step it stands at.
// @program 061085ac0fa1c1a1
struct OwSolarMark : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let height = K(0).y - at.uv0.y;
        let one = float3(1.0, 1.0, 1.0);
        let top = select(floor(K(1).xyz * Live(0)) / K(2).xyz >= height, one, 0.0 * one);
        let bottom = select(floor(K(3).xyz * Live(0)) / K(4).xyz + K(5).xyz >= height, one, 0.0 * one);
        o.color = (ceil(abs(top - bottom)) * K(6).xyz + K(7).xyz) * M<0>(at.uv0).xyz;
    }
}

// @program 0610ef5e62b61bb1
struct OwPeacekeeperCount : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<0>(at.uv0).xyz;
        let lit = select(Live(0) >= K(3).xyz - K(4).xyz, float3(1.0, 1.0, 1.0), float3(0.0, 0.0, 0.0));
        o.color = lerp(picture * K(0).xyz, picture * K(1).xyz * K(2).xyz, lit);
    }
}

// @program 0610abe034ac7b6b
struct OwPeacekeeperGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = MClamp<1>(at.Moved(at.uv0, 5, 6) + K(4).xy).x;
        let noise = M<2>(at.Moved(at.uv0, 2, 3) + K(1).xy).x;
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.5).x;
        o.color = lerp(K(7).xyz, mask * edge * K(8).xyz * K(10).xyz * (mask + noise * K(9).xyz), Live(0));
    }
}

// ---- A dropship's jets ---------------------------------------------------------------

// Where a picture is over a thing's first UV set, from row @p row on.
float2 JetUv(OwAt at, float2 stir, int row)
{
    return (stir * K(row).xy + K(row + 1).xy + at.uv0 - K(row + 2).xy) / K(row + 3).xy + K(row + 4).xy;
}

float2 JetStream(OwAt at, float2 stir, int row)
{
    return at.time * K(row + 6).xy + JetUv(at, stir, row) * K(row + 5).xy;
}

// Three small ones and the main one, each a shape with a stream in it, over a haze. They are
// as a curve and the dice say, or beat in another's colours.
// @program 0610d9429edf18be
struct OwDropshipJets : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<4>(K(60).xy * at.uv0 + at.time * K(61).xy)).xy * Live(0);
        let jets = MBorder<3>(JetUv(at, stir, 5)).x * MBorderV<2>(JetStream(at, stir, 10)).x +
                   MBorder<3>(JetUv(at, stir, 17)).x * MBorderV<2>(JetStream(at, stir, 22)).x +
                   MBorder<3>(JetUv(at, stir, 29)).x * MBorderV<2>(JetStream(at, stir, 34)).x;
        let main = MBorder<3>(JetUv(at, stir, 41)).x *
                   (MBorderV<1>(JetStream(at, stir, 46)).x + MBorderV<2>(JetStream(at, stir, 53)).x);
        let haze = M<6>(stir * K(62).xy + at.uv0).x * M<5>(K(63).xy * at.uv0 + at.time * K(64).xy).x;

        let level = saturate(jets * K(67).x + main + haze * K(66).x) * at.Facing(K(65).xyz);
        let still = Curve<0>(level, 0.83333).xyz * kJetDice + Curve<0>(level, 0.5).xyz;
        let beat = SignLoop(at, K(0).x, K(1).x, 0.16667).x;
        let share = saturate(main + haze * K(3).x + jets * K(4).x);
        let beating = Curve<0>(beat * at.Facing(K(2).xyz) * share, 0.16667).yzw;
        o.color = lerp(still, beating, Live(1));
    }
}

// ---- The map of Toronto's subway -----------------------------------------------------

// Every line is a strip of lamps: V of the second UV set says how many, and U runs along
// it. A train goes there and back; the lamp it is at blinks, and while it moves arrows run
// on toward the next, the way it goes.

float3 SubwayStations(OwAt at, int row)
{
    return ceil((at.uv1.y - K(row).xyz) * K(row + 1).xyz);
}

float3 SubwayBlink(OwAt at, float3 which, int row)
{
    let own = sin(which * K(row).xyz) * K(row + 1).xyz;
    let beat = sin((own + at.time) * K(row + 2).xyz) + K(row + 3).xyz;
    return K(row + 4).xyz * K(row + 5).xyz * beat + K(row + 6).xyz;
}

// How far the train is from this lamp, along the line.
float3 SubwayAway(OwAt at, float3 when, int row)
{
    let along = at.uv1.x / (SubwayStations(at, row + 1) * K(row).xyz);
    return abs(when - K(row + 8).xyz) * K(row + 9).xyz +
           floor(along * SubwayStations(at, row + 3)) / SubwayStations(at, row + 5) - K(row + 7).xyz;
}

// 0 at the lamp the train has come to, 1 at the others. @p onward is how far it is on the
// way to the next.
float3 SubwayElsewhere(OwAt at, float3 when, float onward, int row)
{
    let along = at.uv1.x / (SubwayStations(at, row + 1) * K(row).xyz);
    let there = K(row + 3).xyz - abs(when - K(row + 4).xyz) * K(row + 5).xyz;
    let last = floor(there * SubwayStations(at, row + 6)) + onward;
    return saturate(floor(abs(along - last / SubwayStations(at, row + 8)) * K(row + 10).xyz));
}

float SubwayStep(float x)
{
    return smoothstep(K(7).x, K(2).x, x);
}

float SubwayFall(float off, int row)
{
    return (K(row).x - saturate(off * K(row + 1).x)) * K(row + 2).x;
}

// @program 0610c4df461733b7
struct OwSubwayMap : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let which = frac(at.color.x + at.color.y + at.color.z + SubwayStations(at, 41));
        let when = frac(K(45).xyz * K(46).xyz * (sin(which * K(43).xyz) * K(44).xyz + at.time));

        // How far between two lamps the train is, and whether it moves.
        let next = frac((K(14).x - abs(when.x - K(15).x) * K(16).x) * SubwayStations(at, 12).x);
        let moves = SubwayStep(saturate((K(17).x - K(20).x - abs(next - K(18).x) * K(19).x) * K(21).x));
        let on = frac(SubwayStations(at, 37).x * (K(34).x - abs(when.x - K(35).x) * K(36).x));
        let onward = SubwayStep(saturate((on - K(39).x) * K(40).x));

        // The lamp is round, and brightest in the middle.
        let off = length(at.uv0 - K(0).xy);
        let shine = SubwayFall(off, 22) * SubwayFall(off, 25) * SubwayFall(off, 28) * SubwayFall(off, 31);
        let lamp = SubwayStep(shine);
        let blink = SubwayBlink(at, which, 61) * lamp * (K(60).xyz - moves);
        let close = K(79).xyz / SubwayStations(at, 80) * K(82).xyz;
        let stands = blink * (K(68).xyz - ceil(abs(SubwayAway(at, when, 69)) - close));

        let way = Ge(float4(when.xy - K(6).xy, 0.0, 0.0), float4(K(7).xy, 0.0, 0.0)).xy - K(8).xy;
        let arrows = M<0>(K(9).xy * at.uv2 * way * K(10).xy + K(11).xy * at.time).x;
        let away = abs((at.uv0 - K(0).xy) * K(1).xy);
        let window = SubwayStep(saturate((K(4).x - away.y) * K(5).x) * saturate((K(2).x - away.x) * K(3).x));
        let further = K(106).xyz / SubwayStations(at, 107) * K(109).xyz;
        let closeNext = K(110).xyz / SubwayStations(at, 111) * K(113).xyz;
        let between = K(95).xyz - ceil(abs(further + SubwayAway(at, when, 96)) - closeNext);
        let runs = moves * arrows * window * between * SubwayBlink(at, which, 114);

        let lit = K(83).xyz - stands - SubwayElsewhere(at, when, onward, 84) + runs;
        let white = (K(48).xyz - SubwayElsewhere(at, when, onward, 49)) * at.color.w;
        let tint = lerp(K(47).xyz, white + normalize(at.color.xyz), at.color.w);
        o.color = (stands + lit * at.color.w) * tint;
    }
}
