// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: more light on the maps' things that a bump map stirs,
// as in maps_light_stirred.slang: planes, tanks, robots, and the panels of the lunar colony
// with a second picture on top.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.maps_light_stirred;

// The time StirLoop looks at, for the curves in the other rows.
float StirTime(OwAt at, float slow, float end)
{
    return slow != 0.0 && end != 0.0 ? fmod(at.time / slow, end) : 0.0;
}

// ---- Stirred now more and now less ----------------------------------------------------

// The game turns through a row of pictures, of which this is the first.
// @program 0610d45d3a090d7b
struct OwStirredLunarPanel : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredLight(at, 2, StirLoop(at, K(1).x, K(2).x).x, 4, 7) * K(11).xyz;
    }
}

// @program 0610830144223eee
struct OwStirredNumbani : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredLight(at, 2, StirLoop(at, K(0).x, K(2).x).x, 4, 6) * K(10).xyz;
    }
}

// @program 06108f3fba779f3b
struct OwStirredOneColour : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredGlow(at, 3, StirLoop(at, K(2).x, K(3).x).x, 5, 7) * K(11).xyz;
    }
}

// @program 061097cd19dc08bf
struct OwStirredOneColourSoft : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredGlow(at, 3, StirLoop(at, K(2).x, K(3).x).x, 5, 7) * at.Soft(K(3).x) * K(11).xyz;
    }
}

// @program 0610e4581b6f5e7d
struct OwStirredOneColourDiced : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(2).x, K(0).x);
        o.color = StirredGlow(at, 3, loop.x + loop.y * kStirDice, 5, 7) * K(11).xyz;
    }
}

// The mask alone ends at its edges.
// @program 061095c941c1f621
struct OwStirredMaskOnce : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = StirBump(at, 3) * StirLoop(at, K(2).x, K(3).x).x;
        let share = M<3>(StirUv(at, 0) + stir).x * MClamp<4>(at.uv0).x;
        o.color = M<2>(StirUv(at, 5) + stir).xyz * share * StirRim(at, 7) * K(10).xyz * K(11).xyz;
    }
}

// The vertices say how much there is of it.
// @program 0610e34ce0a0e746
struct OwStirredBandedCylinder : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = StirBump(at, 3) * StirLoop(at, K(2).x, K(0).x).x;
        let share = M<3>(StirUv(at, 0) + stir).x * at.color.w;
        o.color = M<2>(StirUv(at, 5) + stir).xyz * share * StirRim(at, 7) * K(10).xyz * K(11).xyz;
    }
}

// ---- And brighter or darker with it ----------------------------------------------------

// @program 0610c81a6ae5257a
struct OwStirPulseOneColour : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(0).x, K(0).x);
        o.color = StirredGlow(at, 2, loop.x, 4, 6) * loop.y;
    }
}

// @p loop with how hard it is stirred thrown by a die.
float3 StirPulseDiced(OwAt at, float4 loop)
{
    return StirredGlow(at, 2, loop.x + loop.y * kStirDiceEmblem, 4, 6) * loop.z;
}

// @program 061092b2c0637fc1
struct OwStirPulseDicedPlane : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirPulseDiced(at, StirLoop(at, K(0).x, K(0).x));
    }
}

// @program 0610ed2e138e1229
struct OwStirPulseDicedRobot : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirPulseDiced(at, StirLoop(at, K(2).x, K(2).x));
    }
}

// Its tint and its brightness are thrown by dice too.
// @program 0610bb6218d034dd
struct OwStirPulseSpikedBall : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float kBrightDice = 0.28569;
        static const float3 kTintDice = float3(0.80885, 0.73611, 0.73887);
        let time = StirTime(at, K(4).y, K(4).x);
        let stir = StirBump(at, 2) * Curve<0>(time, 0.16667).x;
        let bright = Curve<0>(time, 0.5).w + Curve<0>(time, 0.83333).x * kBrightDice;
        let tint = Curve<0>(0.0, 0.16667).yzw + Curve<0>(0.0, 0.5).xyz * kTintDice;
        o.color = M<2>(StirUv(at, 5) + stir).xyz * tint * bright * StirShare(at, stir) * StirRim(at, 7);
    }
}

// ---- On a tank, each map with a place of its own ------------------------------------------

// Scaled by row @p by + 2, scrolled by the row before, moved by the one after, and scaled
// again by row @p by.
float2 TankUv(OwAt at, int by)
{
    return (K(by + 2).xy * at.uv0 + K(by + 1).xy * at.time + K(by + 3).xy) * K(by).xy;
}

// @program 0610c44e7c2e0e5b
struct OwStirPulseTank : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(14).x, K(0).y);
        let stir = Bump(M<1>(TankUv(at, 6))).xy * loop.x;
        let share = M<3>(TankUv(at, 2) + stir).x * M<4>(K(0).xy * at.uv0 + K(1).xy).x;
        o.color = M<2>(TankUv(at, 10) + stir).xyz * share * loop.y * K(15).xyz;
    }
}

// @program 0610b9860a9cf10c
struct OwStirTank : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<3>(TankUv(at, 7))).xy;
        let share = M<1>(TankUv(at, 2) + bump * K(6).xy).x * M<2>(K(0).xy * at.uv0 + K(1).xy).x;
        o.color = M<0>(TankUv(at, 11) + bump * K(15).xy).xyz * share * K(16).xyz * K(17).xyz;
    }
}

// ---- Panels of the lunar colony ------------------------------------------------------------
//
// Their first picture is one of a stack that the game turns through; we have the first.

// A picture that stays, in a frame of its own.
// @program 0610b6a245dd258a
struct OwLunarPanelInset : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<5>(StirUv(at, 5))).xy * StirLoop(at, K(1).x, K(5).x).z;
        let inset = MClamp<2>(Curve<0>(0.0, 0.5).xy + K(4).xy * at.uv0).xyz;
        let frame = MBorder<3>(K(2).xy * at.uv0 + K(3).xy).x;
        let picture = lerp(M<1>(StirUv(at, 7) + stir).xyz, inset, frame);
        o.color = M<4>(StirUv(at, 0) + stir).x * picture * K(10).xyz * K(11).xyz;
    }
}

// Two noises run through a mark on it.
// @program 0610863e37b9724b
struct OwLunarPanelMark : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<6>(StirUv(at, 10))).xy * StirLoop(at, K(1).x, K(10).x).x;
        let picture = MClamp<1>(StirUv(at, 12) + stir).xyz;
        let noise = M<3>(at.Moved(at.uv0, 4, 5) + K(6).xy).x + M<2>(at.Moved(at.uv0, 7, 8) + K(9).xy).x;
        let mark = MBorder<4>(K(2).xy * at.uv0 + K(3).xy).x * noise * K(15).xyz;
        o.color = (picture + mark) * M<5>(StirUv(at, 0) + stir).x * K(14).xyz * K(16).xyz;
    }
}

// Two spots of light go where the curves say, inside a frame.
// @program 0610eea34a0e4e58
struct OwLunarPanelSpots : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<5>(StirUv(at, 4))).xy * Curve<0>(StirTime(at, K(1).x, K(2).y), 0.75).x;
        let place = Curve<0>(0.0, 0.25);
        let spots = MBorder<2>(place.xy + K(2).xy * at.uv0).x + MBorder<2>(place.zw + K(3).xy * at.uv0).x;
        let picture = M<1>(StirUv(at, 6) + stir).xyz + spots * MBorder<3>(at.uv0).x * K(10).xyz;
        o.color = picture * M<4>(StirUv(at, 0) + stir).x * K(9).xyz * K(11).xyz;
    }
}
