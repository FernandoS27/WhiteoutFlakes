// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: what glows on the heroes and their gear, Mizuki to
// Reinhardt.
// ============================================================================

import ow_graphs.ow_graph;

// A picture in three colours that come apart toward the edge, each of a map of its own.
// @program 0610b17a0cb60e14
struct OwMizukiSplit : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;

    // How far apart, by the angle.
    static float2 Apart(OwAt at, int row)
    {
        let edge = Power(K(row + 1).xyz - at.Facing(K(row + 2).xyz), K(row + 3).xyz).xy;
        return (edge * K(row + 4).xy + K(row).xy) * K(row + 5).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = (M<3>(at.time * K(17).xy + K(16).xy * at.uv0).x - K(18).xy) * K(19).xy;
        let red = MBorder<0>(at.time * K(27).xy + K(26).xy * at.uv0 + stir + Apart(at, 20)).x;
        let green = MBorder<1>(Apart(at, 8) + K(14).xy * at.uv0 + at.time * K(15).xy).y;
        let blue = MBorder<2>(K(6).xy * at.uv0 + at.time * K(7).xy + Apart(at, 0)).z;
        if (red + green + blue < 0.001)
            discard;
        o.color = float3(red, green, blue) * K(28).xyz;
    }
}

// ---- Moira -------------------------------------------------------------------------
//
// Two noises over each other, the first bent by a third, slide along her arm as it draws
// or gives. Up to three colours are laid over each other: at rest, as it heals and as it
// harms.

// Where a noise is looked up: how far it slides is the first row, and its place, speed
// and scale are the three from @p row on.
float2 MoiraSlideUv(OwAt at, float along, float slid, int far, int row)
{
    return float2(along, K(far).x * slid) + K(row).xy + at.Moved(at.uv0, row + 1, row + 2);
}

// How much of what heals or harms is laid over what is there at rest.
float3 MoiraShare(float healing, float harming, float noise, int row)
{
    return saturate(healing + harming + K(row).xyz - K(row + 2).xyz + saturate(noise * K(row + 1).xyz));
}

// @program 061085ecaf9e6629
struct OwMoiraGlamVeins : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = (M<3>(MoiraSlideUv(at, K(7).x, Live(0), 6, 8)).x - K(15).xy) * K(16).xy;
        let noise = M<2>(MoiraSlideUv(at, K(7).y, Live(0), 11, 12) + bend).x *
                    MClamp<1>(MoiraSlideUv(at, K(7).z, Live(0), 17, 18)).x;
        let veins = M<4>(at.uv0).x;
        let life = Curve<0>(0.0, 0.125);
        let edge = Curve<0>(at.Facing(K(5).xyz), 0.125);
        let level = edge.x * K(2).x * saturate(noise * K(1).x + K(0).x) * (noise * K(4).x + K(3).x);
        let still = saturate(noise * K(22).x + K(21).x) *
                    saturate(edge.y * K(23).x * (noise * K(25).x + K(24).x));
        let lit = lerp(life.w * Curve<0>(level, 0.625).xyz, life.z * Curve<0>(level, 0.375).xyz, Live(1));
        o.color = lerp(Curve<0>(0.0, 0.375).w * Curve<0>(still, 0.875).xyz, lit, veins);
        o.glow = K(7).w;
    }
}

// @program 0610cab1d0f45478
struct OwMoiraKingVeins : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = (M<2>(MoiraSlideUv(at, K(4).x, Live(0), 3, 5)).x - K(12).xy) * K(13).xy;
        let noise = M<4>(MoiraSlideUv(at, K(4).y, Live(0), 8, 9) + bend).x *
                    MClamp<3>(MoiraSlideUv(at, K(4).z, Live(0), 14, 15)).x;
        let veins = M<1>(at.uv0).x;
        let life = Curve<0>(0.0, 0.125);
        let edge = Curve<0>(at.Facing(K(2).xyz), 0.125);
        let level = noise * K(1).x + K(0).x;
        let still = saturate(noise * K(19).x + K(18).x) * saturate(noise * edge.x * K(20).x * K(21).x);
        let dark = (noise * K(23).xyz + K(22).xyz) * life.z * Curve<0>(level, 0.625).xyz * edge.w;
        let bright = (noise * K(25).xyz + K(24).xyz) * life.y * Curve<0>(level, 0.375).xyz * edge.w;
        o.color = lerp(Curve<0>(0.0, 0.375).w * Curve<0>(still, 0.875).xyz, lerp(dark, bright, Live(1)),
                       veins);
        o.glow = K(4).w;
    }
}

// @program 0610f706cbc30ac1
struct OwMoiraGlamGrasp : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        // A die that falls toward its ends.
        static const float kFall = 0.61733 - 0.5;
        let slid = Live(0) + Live(1);
        let life = Curve<0>(0.0, 0.125);
        let bends = life.y + life.z * (1.0 - 2.0 * kFall * kFall);
        let bend = bends * (M<2>(MoiraSlideUv(at, K(6).x, slid, 5, 7)).x - K(14).xy);
        let noise = M<3>(MoiraSlideUv(at, K(6).z, slid, 15, 16)).x *
                    M<1>(MoiraSlideUv(at, K(6).y, slid, 10, 11) + bend).x;
        let edge = Curve<0>(at.Facing(K(4).xyz), 0.125);
        let level = edge.w * noise * K(19).x * K(20).x * (noise * K(22).x + K(21).x);
        let harm = noise * K(0).x * saturate((noise * K(3).x + K(2).x) * edge.x * K(1).x);
        let bright = Curve<0>(0.0, 0.625).w;
        let harming = lerp(K(25).xyz, Curve<0>(0.0, 0.375).w * Curve<0>(harm, 0.625).xyz, Live(3));
        let healing = lerp(K(26).xyz, bright * Curve<0>(level, 0.375).xyz, Live(2));
        o.color = lerp(bright * Curve<0>(level, 0.875).xyz, healing + harming,
                       MoiraShare(Live(2), Live(3), noise, 27));
        o.glow = lerp(K(23).x, K(24).x, Live(3));
    }
}

// Holes are cut in it where the first noise is dark, and a pattern lies over all.
// @program 0610fec4d525095c
struct OwMoiraCelestialGrasp : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let slid = Live(2) + Live(3);
        let bend = (M<1>(MoiraSlideUv(at, K(10).y, slid, 32, 33)).x - K(40).xy) * K(41).xy;
        let first = M<4>(MoiraSlideUv(at, K(10).z, slid, 36, 37) + bend).x;
        let noise = first * M<2>(MoiraSlideUv(at, K(10).x, slid, 9, 11)).x;
        let uv = K(23).xy * K(24).xy * (K(25).xy * at.time + at.uv0) + K(22).xy;
        let pattern = M<3>(float2(uv.x, Turned(uv.y))).x;
        if (first * K(47).x * Power(at.Facing(K(45).xyz), K(46).x) < 0.001)
            discard;

        let life = Curve<0>(0.0, 0.1);
        let edge = Curve<0>(at.Facing(K(8).xyz), 0.1);
        let harm = noise * K(4).x * saturate(edge.x * K(5).x * (noise * K(7).x + K(6).x)) +
                   Power(K(0).x - at.Facing(K(1).xyz), K(2).x) * K(3).x;
        let level = noise * K(18).x * saturate(edge.y * K(19).x * (noise * K(21).x + K(20).x)) +
                    Power(K(14).x - at.Facing(K(15).xyz), K(16).x) * K(17).x;
        let harming = lerp(K(27).xyz, life.z * Curve<0>(harm, 0.5).xyz, Live(1));
        let healing = lerp(K(28).xyz, life.w * Curve<0>(level, 0.3).xyz, Live(0));
        o.color = lerp(life.w * Curve<0>(level, 0.7).xyz, healing + harming,
                       MoiraShare(Live(0), Live(1), noise, 29)) +
                  Curve<0>(pattern * K(26).x, 0.9).xyz;
        o.glow = lerp(K(42).x, K(43).x, Live(1));
    }
}

// Holes are cut in it where it is dark and looked at straight.
// @program 0610dcf37abf80a6
struct OwMoiraBansheeGrasp : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let slid = Live(2) + Live(3);
        let facing = at.Facing(K(28).xyz);
        let bend = (M<1>(MoiraSlideUv(at, K(5).y, slid, 18, 19)).x - K(26).xy) * K(27).xy;
        let first = M<3>(MoiraSlideUv(at, K(5).z, slid, 22, 23) + bend).x;
        let noise = first * M<2>(MoiraSlideUv(at, K(5).x, slid, 4, 6)).x;
        if (first + Curve<0>(facing, 0.375).w - K(32).x < 0.001)
            discard;
        let life = Curve<0>(0.0, 0.125);
        let edge = Curve<0>(facing, 0.125);
        let level = noise * K(9).x * saturate((noise * K(12).x + K(11).x) * edge.y * K(10).x);
        let harm = noise * K(0).x * saturate((noise * K(3).x + K(2).x) * edge.x * K(1).x);
        let harming = lerp(K(13).xyz, life.z * Curve<0>(harm, 0.625).xyz, Live(1));
        let healing = lerp(K(14).xyz, life.w * Curve<0>(level, 0.375).xyz, Live(0));
        o.color = lerp(life.w * Curve<0>(level, 0.875).xyz, healing + harming,
                       MoiraShare(Live(0), Live(1), noise, 15));
        o.glow = lerp(K(29).x, K(30).x, Live(1));
    }
}

// @program 0610f7106f9f1608
struct OwMoiraWearablesGrasp : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kStillDice = float3(0.28569, 0.11201, 0.19938);
        static const float3 kHarmDice = float3(0.80885, 0.73611, 0.73887);
        let slid = Live(0) + Live(1);
        let bend = (M<3>(MoiraSlideUv(at, K(6).x, slid, 5, 7)).x - K(14).xy) * K(15).xy;
        let noise = M<2>(MoiraSlideUv(at, K(6).y, slid, 10, 11) + bend).x *
                    M<1>(MoiraSlideUv(at, K(6).z, slid, 16, 17)).x;
        let life = Curve<0>(0.0, 0.083333);
        let edge = Curve<0>(at.Facing(K(4).xyz), 0.083333);
        let level = noise * K(20).x * saturate((noise * K(23).x + K(22).x) * edge.y * K(21).x);
        let harm = noise * K(0).x * saturate((noise * K(3).x + K(2).x) * edge.x * K(1).x);
        let still = life.w * (Curve<0>(level, 0.75).xyz + kStillDice * Curve<0>(level, 0.91667).xyz);
        let bad = life.z * (Curve<0>(harm, 0.41667).xyz + kHarmDice * Curve<0>(harm, 0.58333).xyz);
        let harming = lerp(K(24).xyz, bad, Live(3));
        let healing = lerp(K(25).xyz, life.w * Curve<0>(level, 0.25).xyz, Live(2));
        o.color = lerp(still, healing + harming, MoiraShare(Live(2), Live(3), noise, 26));
        o.glow = lerp(K(29).x, K(30).x, Live(3));
    }
}

// Drawn over the arm: its rim in a curve's colours.
// @program 0610cceb17181af1
struct OwMoiraBansheeRim : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let slid = Live(0) + Live(1);
        let bend = (M<1>(MoiraSlideUv(at, K(1).x, slid, 0, 2)).x - K(9).xy) * K(10).xy;
        let first = M<3>(MoiraSlideUv(at, K(1).y, slid, 5, 6) + bend).x;
        let second = M<2>(MoiraSlideUv(at, K(1).z, slid, 11, 12)).x;
        let rim = Curve<0>(at.Facing(K(15).xyz), 0.25).x;
        let still = Curve<0>(rim, 0.75).xyz;
        let harming = lerp(K(17).xyz, Curve<0>(rim, 0.25).yzw * K(18).xyz, Live(3));
        let healing = lerp(K(19).xyz, still * K(20).xyz, Live(2));
        o.color = lerp(still * K(16).xyz, healing + harming,
                       MoiraShare(Live(2), Live(3), first * second, 21));
        o.opacity = rim * second;
    }
}

// @program 0610d7487a698eb4
struct OwMoiraLines : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Moved(at.uv0, 2, 3) + float2(K(0).x, (Live(0) + Live(1)) * K(1).x);
        let lines = M<3>(at.uv0).x;
        let bright = Curve<0>(0.0, 0.83333).x;
        let harming = lerp(K(5).xyz, Curve<0>(0.0, 0.5).x * Curve<0>(M<1>(uv).x * lines, 0.5).yzw, Live(3));
        let healing = lerp(K(6).xyz, bright * Curve<0>(M<2>(uv).x * lines, 0.16667).yzw, Live(2));
        o.color = lerp(bright * Curve<0>(lines, 0.83333).yzw, healing + harming, Live(2) + Live(3));
        o.opacity = Curve<0>(at.Facing(K(0).xyz), 0.16667).x * lines * K(4).x;
    }
}

// ---- Null Sector and Orisa ------------------------------------------------------------

// Null Sector's trooper: the game may flash its rim in one colour or another. At rest it
// is white.
// @program 0610a4d158a8791e 0610a3ad880292f8
struct OwTrooperFlash : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = float3(1.0, 1.0, 1.0);
    }
}

// Noise in a curve's colours, brighter toward the edge.
// @program 06109888c985772a
struct OwOrisaRim : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float kRimDie = 0.28569;
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.25);
        let rim = saturate(edge.x + edge.y * kRimDie);
        let bend = (M<1>(at.Moved(at.uv0, 1, 2)).x - K(5).xy) * K(6).xy;
        let noise = M<2>(at.Moved(at.uv0, 7, 8)).x * M<3>(bend + at.Moved(at.uv0, 3, 4)).x;
        o.color = rim * Curve<0>(0.0, 0.25).z * Curve<0>(rim * noise * K(9).x, 0.75).xyz;
        o.glow = rim * K(10).x;
    }
}

// The screen on her gun: by a number a picture, or one that noise runs over in colours
// that change.
// @program 061097c1912f77fb
struct OwOrisaScreen : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        // The first three fall toward the middle.
        static const float3 kFirstDice = float3(0.133742, 0.404786, 0.929943);
        static const float3 kSecondDice = float3(0.61733, 0.30871, 0.48491);
        let picture = M<2>(at.uv0).xyz;
        let masked = M<1>(at.uv0).x * picture;
        let noise = M<3>(at.time * K(9).xy + K(8).xy * at.uv0).x;
        let stripes = M<4>(at.time * K(2).xy + K(1).xy * at.uv0).xyz;
        let which = Live(0);
        if (Same(which, K(0).y) != 0.0)
            o.color = masked;
        else if (Same(which, K(4).x) != 0.0)
        {
            let beat = fmod(at.time * K(7).x, K(0).z);
            o.color = (Curve<0>(beat, 0.875).xyz * kFirstDice + Curve<0>(beat, 0.625).xyz) *
                      (Power(masked * noise, K(10).xyz) * noise + masked * K(11).xyz);
        }
        else if (Same(which, K(1).x) != 0.0)
        {
            let beat = fmod(at.time * K(3).x, K(0).y);
            o.color = (picture * K(5).xyz + Power(picture * noise, K(4).xyz) * noise) * stripes *
                      (Curve<0>(beat, 0.125).xyz + Curve<0>(beat, 0.375).xyz * kSecondDice) * K(6).xyz;
        }
        else if (Same(which, K(0).x) != 0.0)
            o.color = masked;
    }
}

// ---- Pharah, Reaper, Reinhardt -----------------------------------------------------------

// The screen on her rocket launcher: in another colour while few are left, and it blinks
// while there are more. The game shows the picture of a number; ours is the first.
// @program 06108b3462bf8f9e
struct OwPharahRockets : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let number = MClamp<4>(at.uv0).x;
        let frame = MClamp<3>(at.uv0).x;
        let one = M<1>(at.uv0).xyz;
        let other = M<2>(at.uv0).xyz;
        let steady = Live(1) > K(0).w;
        let blink = Curve<0>((fmod(at.time, K(0).x) - K(0).y) * K(0).z, 0.5).x;
        o.color = (number + frame) * (steady ? other : one) * K(4).xyz;
        o.opacity = (frame + (steady ? K(2).x : blink) * number) * K(3).x;
    }
}

// Light on her festival dress: a picture that beats.
// @program 0610d826d6e880c6
struct OwPharahFestivalLights : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let beat = fmod(at.time, K(0).x) - K(0).y;
        let scale = Curve<0>(K(0).z * beat, 0.16667).xy;
        let offset = Curve<0>(K(0).w * beat, 0.16667).zw;
        let picture = MBorderV<1>((at.time * K(1).xy + at.uv0) * scale + offset).x;
        o.color = lerp(Curve<0>(picture, 0.83333).xyz, Curve<0>(picture, 0.5).yzw,
                       Curve<0>(K(0).z * beat, 0.5).x) *
                  K(2).xyz * saturate(Power(at.Facing(K(3).xyz), K(4).xyz));
    }
}

// Where a noise starts, by a curve and two dice.
float2 DicedPlace(float row, float2 dice)
{
    let place = Curve<0>(0.0, row);
    return place.xy + place.zw * dice;
}

// Smoke out of Reaper's shotgun, by a number: none, some, or in two colours.
// @program 0610a3d658f0f6b8
struct OwReaperSmoke : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = DicedPlace(0.25, float2(0.5429, 0.17567));
        let second = DicedPlace(0.75, float2(0.40056, 0.42998));
        let stir = M<4>(at.time * K(12).xy + first + K(11).xy * at.uv0).x *
                   M<3>(at.time * K(14).xy + second + K(13).xy * at.uv0).x;
        let stirToo = M<7>(at.time * K(3).xy + first + K(2).xy * at.uv0).x *
                      M<6>(at.time * K(5).xy + second + K(4).xy * at.uv0).x;
        let smoke = MClampV<1>(stir * K(15).xy + at.uv0).x;
        let smokeToo = MClampV<5>(stirToo * K(6).xy + at.uv0).x;
        let mask = MClampV<2>(K(10).xy * at.uv0).x;
        let which = Live(0);
        let plain = Same(which, K(9).y) != 0.0;
        let some = Same(which, K(10).y) != 0.0;
        let burning = Same(which, K(9).w) != 0.0;
        if (plain || some)
            o.color = K(16).xyz;
        else if (burning)
            o.color = lerp(K(16).xyz, K(17).xyz, Power(saturate(smoke - K(18).xyz), K(19).xyz) * mask);
        if (plain)
            o.opacity = K(9).x;
        else if (some)
            o.opacity = saturate(smokeToo - K(7).x) * K(8).x;
        else
            o.opacity = burning ? saturate(smoke - K(0).x) * K(1).x : 0.0;
    }
}

// @program 06109be6dcf9d453
struct OwReinhardtLines : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let place = DicedPlace(0.25, float2(0.387415, 0.03085));
        let drift = DicedPlace(0.75, float2(0.212793, 0.192495));
        let noise = M<1>(place + (drift * at.time + at.uv0) * K(1).xy).x;
        let lines = M<2>(at.uv0).x;
        let level = saturate((lines + M<3>(at.uv0).x * K(2).x) * noise);
        o.color = (level - K(0).z) * K(4).xyz + K(5).xyz;
        o.opacity = lines * K(3).x;
    }
}
