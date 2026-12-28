// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: light on the maps' things that a bump map stirs.
//
// The artists' favourite, on clocks, lamps, monitors, railings and billboards alike: a
// scrolling picture and a scrolling share of it, both shoved about by a scrolling bump
// map, behind a mask that stays, and brighter or darker toward the edge. A row of curves
// that runs in a loop says how hard they are shoved, how bright it all is, or both. The
// graphs differ in which of their rows says what.
// ============================================================================

import ow_graphs.ow_graph;

// The game throws dice for each thing it draws. Ours always fall the same.
static const float kStirDice = 0.38741;
static const float kStirDiceGrass = 0.012199;
static const float kStirDiceEmblem = 0.64457;

// The curves, at a time that runs up to @p end over and over, @p slow times slower, and
// that stands still where that is nothing.
float4 StirLoop(OwAt at, float slow, float end)
{
    return Curve<0>(slow != 0.0 && end != 0.0 ? fmod(at.time / slow, end) : 0.0, 0.5);
}

// A row @p scale has the next one for its speed.
float2 StirUv(OwAt at, int scale)
{
    return at.Moved(at.uv0, scale + 1, scale);
}

float2 StirBump(OwAt at, int scale)
{
    return Bump(M<1>(StirUv(at, scale))).xy;
}

// How much there is of the picture, which the mask cuts out.
float StirShare(OwAt at, float2 stir)
{
    return M<3>(StirUv(at, 0) + stir).x * M<4>(at.uv0).x;
}

float3 StirRim(OwAt at, int row)
{
    return Power(saturate(at.Facing(K(row + 1).xyz)) + K(row).xyz, K(row + 2).xyz);
}

// ---- Stirred evenly -----------------------------------------------------------------

// @program 0610951a650ad77e 0610ad49cb846f69
struct OwStirSheet : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<0>(StirUv(at, 3))).xy;
        let picture = M<1>(StirUv(at, 5) + bump * K(7).xy).xyz;
        let share = M<2>(StirUv(at, 0) + bump * K(2).xy).x * M<3>(at.uv0).x;
        o.color = picture * share * StirRim(at, 8) * K(11).xyz * K(12).xyz;
    }
}

// The picture and its share move as one.
// @program 0610afa13eb3f1a2
struct OwStirSheetAsOne : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = StirUv(at, 2) + Bump(M<0>(StirUv(at, 0))).xy * K(4).xy;
        o.color = M<1>(uv).xyz * M<2>(uv).x * M<3>(at.uv0).x * StirRim(at, 5) * K(8).xyz * K(9).xyz;
    }
}

// The same, and it flickers.
// @program 0610c7f4546e211c
struct OwStirFlickerAsOne : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = StirUv(at, 2) + StirBump(at, 0) * K(4).xy;
        let share = M<3>(uv).x * M<4>(at.uv0).x;
        o.color = M<2>(uv).xyz * share * StirLoop(at, K(0).x, K(0).x).x * StirRim(at, 5) * K(8).xyz;
    }
}

float3 StirFlicker(OwAt at, float flicker, int rim)
{
    let bump = StirBump(at, 3);
    let picture = M<2>(StirUv(at, 5) + bump * K(7).xy).xyz;
    return picture * StirShare(at, bump * K(2).xy) * flicker * StirRim(at, rim) * K(rim + 3).xyz;
}

// @program 0610a570d7191a0d
struct OwStirFlicker : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirFlicker(at, StirLoop(at, K(0).x, K(0).x).x, 8);
    }
}

// @program 0610bd4a28c290cc
struct OwStirFlickerModel : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirFlicker(at, StirLoop(at, K(0).x, K(3).x).x, 8);
    }
}

// @program 061089fefbb132b5
struct OwStirFlickerNeon : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirFlicker(at, StirLoop(at, K(3).x, K(3).x).x, 8);
    }
}

// @program 0610d00a049c01a1
struct OwStirFlickerSign : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirFlicker(at, StirLoop(at, K(8).x, K(3).x).x, 9);
    }
}

// @program 0610b756cb6e9801
struct OwStirFlickerEngine : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirFlicker(at, StirLoop(at, K(8).x, K(0).x).x, 9);
    }
}

// Around a sphere, in one colour, and it ends softly at what it touches.
// @program 06108759afa0e861
struct OwStirFlickerSoft : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = StirBump(at, 3);
        let noise = M<2>(StirUv(at, 5) + bump * K(7).xy).x * StirShare(at, bump * K(2).xy);
        o.color = noise * StirLoop(at, K(0).x, K(0).x).x * at.Soft(K(12).x) * StirRim(at, 8) * K(11).xyz;
    }
}

// ---- Stirred now more and now less ----------------------------------------------------

float3 StirredLight(OwAt at, int bump, float by, int picture, int rim)
{
    let stir = StirBump(at, bump) * by;
    return M<2>(StirUv(at, picture) + stir).xyz * StirShare(at, stir) * StirRim(at, rim) * K(rim + 3).xyz;
}

// In one colour.
float3 StirredGlow(OwAt at, int bump, float by, int picture, int rim)
{
    let stir = StirBump(at, bump) * by;
    return M<2>(StirUv(at, picture) + stir).x * StirShare(at, stir) * StirRim(at, rim) * K(rim + 3).xyz;
}

// @program 0610cd5d02ee0c9f 0610c31761918c27 06109138ac569eed
struct OwStirredTrim : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredLight(at, 3, StirLoop(at, K(2).x, K(0).x).x, 5, 7) * K(11).xyz;
    }
}

// @program 0610803366875ecf
struct OwStirredTower : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredLight(at, 3, StirLoop(at, K(2).x, K(0).x).x, 5, 7) * at.Soft(K(2).y) * K(11).xyz;
    }
}

// @program 0610c1a1baa5163c 06109cc6ae3ef9d7
struct OwStirredStand : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredLight(at, 3, StirLoop(at, K(2).x, K(3).x).x, 5, 7) * K(11).xyz;
    }
}

// Its maps end at their edges.
// @program 0610e4c05a161f77
struct OwStirredStandOnce : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(MClamp<1>(StirUv(at, 3))).xy * StirLoop(at, K(2).x, K(3).x).x;
        let share = MClamp<3>(StirUv(at, 0) + stir).x * MClamp<4>(at.uv0).x;
        o.color = MClamp<2>(StirUv(at, 5) + stir).xyz * share * StirRim(at, 7) * K(10).xyz * K(11).xyz;
    }
}

// How hard is by a die, within what two curves say.
// @program 0610dd9e1ad25594
struct OwStirredBus : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(2).x, K(3).x);
        o.color = StirredLight(at, 3, loop.x + loop.y * kStirDice, 5, 7) * K(11).xyz;
    }
}

// @program 0610d3d7755e464e 0610f8b74e398080
struct OwStirredLeaves : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(2).x, K(3).x);
        o.color = StirredGlow(at, 3, loop.x + loop.y * kStirDice, 5, 7) * K(11).xyz;
    }
}

// ---- And brighter or darker with it ----------------------------------------------------

// @program 06109f196cf1a123
struct OwStirPulse : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(0).x, K(0).x);
        o.color = StirredLight(at, 2, loop.x, 4, 6) * loop.y;
    }
}

// @program 0610b124d246c6d5
struct OwStirPulseSoft : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(0).x, K(0).x);
        o.color = StirredLight(at, 2, loop.x, 4, 6) * loop.y * at.Soft(K(10).x);
    }
}

// @program 0610ef2f35fbbb35
struct OwStirPulseArch : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(2).x, K(2).x);
        o.color = StirredLight(at, 2, loop.x, 4, 6) * loop.y;
    }
}

// @program 0610f8c58c9b9143
struct OwStirPulseCorner : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(2).x, K(2).x);
        o.color = StirredLight(at, 2, loop.x, 4, 6) * loop.y * at.Soft(K(10).x);
    }
}

// @program 0610ebc0f2793354
struct OwStirPulseBall : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(0).x, K(0).x);
        o.color = StirredGlow(at, 2, loop.x, 4, 6) * loop.y * at.Soft(K(1).y);
    }
}

// @program 0610ac90f07e5db0
struct OwStirPulseBallToo : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(0).x, K(0).x);
        o.color = StirredGlow(at, 2, loop.x, 4, 6) * loop.y * at.Soft(K(3).y);
    }
}

// @program 0610cb9f14577698
struct OwStirPulseSnow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(6).x, K(2).x);
        o.color = StirredLight(at, 2, loop.x, 4, 7) * loop.y;
    }
}

// @program 0610ea772e27cc46
struct OwStirPulseStrip : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(4).y, K(4).x);
        o.color = StirredLight(at, 2, loop.x, 5, 7) * loop.y;
    }
}

// @program 0610f2236444efa5
struct OwStirPulseGrass : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(6).x, K(2).x);
        o.color = StirredLight(at, 2, loop.x + loop.y * kStirDiceGrass, 4, 7) * loop.z * at.Soft(K(0).x);
    }
}

// @program 0610d27c8a936b7a
struct OwStirPulseEmblem : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loop = StirLoop(at, K(6).x, K(2).x);
        o.color = StirredLight(at, 2, loop.x + loop.y * kStirDiceEmblem, 4, 7) * loop.z;
    }
}

// ---- As bright all over ------------------------------------------------------------------

// The game turns through a row of pictures, of which this is the first.
// @program 0610cee1334cbd1d
struct OwStirredKiosk : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<3>(StirUv(at, 2))).xy * StirLoop(at, K(1).x, K(2).x).x;
        o.color = M<1>(StirUv(at, 4) + stir).xyz * M<2>(StirUv(at, 0) + stir).x * K(7).xyz * K(8).xyz;
    }
}

// @program 0610bc62d316acc7
struct OwStirredPlane : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<3>(StirUv(at, 2))).xy * StirLoop(at, K(1).x, K(4).x).x;
        o.color = M<1>(StirUv(at, 5) + stir).xyz * M<2>(StirUv(at, 0) + stir).x * K(7).xyz * K(8).xyz;
    }
}

// @program 0610ff5812c53ad8
struct OwStirredSwitch : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<4>(K(3).xy * at.time + at.uv0)).xy * StirLoop(at, K(2).x, K(2).y).x;
        let noise = M<1>(StirUv(at, 4) + stir).x * M<2>(StirUv(at, 0) + stir).x;
        o.color = noise * M<3>(at.uv0).x * Live(0) * K(6).xyz * K(7).xyz;
    }
}

// Over a light that stays.
// @program 0610c6dfb654b581
struct OwStirredPanel : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<4>(StirUv(at, 5))).xy;
        let still = MClamp<2>(K(4).xy * at.uv0 + K(3).xy).x * Curve<0>(0.0, 0.5).x;
        let picture = M<1>(StirUv(at, 7) + bump * K(9).xy).xyz;
        let share = M<3>(StirUv(at, 0) + bump * K(2).xy).x;
        o.color = (still + picture) * share * K(10).xyz * K(11).xyz;
    }
}

// It is let in behind a front that the game moves along the second UV set.
// @program 0610806cb2903d00
struct OwStirredOpening : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<0>(K(5).xy * at.time + at.uv0)).xy;
        let noise = M<1>(StirUv(at, 6) + bump * K(8).xy).x * M<2>(StirUv(at, 2) + bump * K(4).xy).x;
        let front = M<4>(StirUv(at, 0)).x * MClamp<5>(float2(at.uv1.x, at.uv1.y - Live(0))).x;
        o.color = noise * M<3>(at.uv0).x * Live(2) * lerp(K(14).xyz, float3(front, front, front), Live(1)) *
                  StirRim(at, 9) * K(12).xyz * K(13).xyz;
    }
}
