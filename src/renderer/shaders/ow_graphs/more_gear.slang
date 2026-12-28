// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: more of the light on heroes, their weapons, shields
// and small things, drawn over what is behind.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.gear_light;
import ow_graphs.heroes_a_c;

// ---- Ashe --------------------------------------------------------------------------

// @program 061095fdb5c6d3a9
struct OwAsheCozyHeat : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let heat = AsheHeat(M<3>(at.Moved(at.uv0, 1, 2) + K(0).xy).x, M<4>(at.uv0).x, K(3).x);
        DrawAsheHeat(heat, Curve<0>(heat, 0.5).xyz, o);
    }
}

// @program 0610f186f3a38b8b
struct OwAsheGhostlyHeat : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.80885, 0.73611, 0.73887);
        let heat = AsheHeat(M<3>(at.Moved(at.uv0, 1, 2) + K(0).xy).x, M<2>(at.uv0).x, K(3).x);
        DrawAsheHeat(heat, Curve<0>(heat, 0.25).xyz + Curve<0>(heat, 0.75).xyz * kDice, o);
    }
}

// ---- Baptiste ----------------------------------------------------------------------

// The screens on two of his launchers: the shots, what else is loaded, and the cross.
float BaptisteShown(BaptisteScreen s)
{
    return saturate(s.cross + s.Shown((K(14).x - Live(1)) * K(15).x) * s.frame.y +
                    s.Shown(Live(0) / K(13).x) * s.shots + s.frame.x);
}

// @program 0610e7aa67610196
struct OwBaptisteBounty : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.21279, 0.1925, 0.71391);
        BaptisteScreen s = ReadBaptisteScreen(at);
        s.round = Curve<0>(0.0, 0.1).w;
        let healing = Live(1);
        let shots = Curve<0>(s.Shown(Live(0) / K(11).x) * s.shots, 0.7).xyz *
                    Curve<0>(Live(0) / K(12).x, 0.9).xyz;
        let loaded = Curve<0>(healing, 0.5).xyz * s.frame.y * s.Shown((K(17).xyz - healing) * K(18).xyz);
        let cross = Curve<0>(healing, 0.1).xyz + Curve<0>(healing, 0.3).xyz * kDice;
        o.color = lerp(loaded + shots + s.frame.x * K(16).xyz, cross, s.cross);
        o.opacity = BaptisteShown(s);
    }
}

// @program 0610a567ec5ef009
struct OwBaptisteChampion : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let s = ReadBaptisteScreen(at);
        let loaded = s.Shown((K(16).xyz - Live(1)) * K(17).xyz) * s.frame.y * K(18).xyz;
        o.color = s.Color(Curve<0>(s.frame.x, 0.375).xyz + s.ShotsColor() + loaded);
        o.opacity = BaptisteShown(s);
    }
}

// ---- D.Va, Genji, Moira, Tracer --------------------------------------------------------

// Two noises shove a band about, which burns brighter where two more cross.
// @program 0610b66ba37a693a
struct OwMekaFlames : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;

    static float2 Streamed(OwAt at, int speed)
    {
        return at.Moved(at.uv0, speed, speed + 1) + K(speed + 2).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.59773, 0.80624, 0.19632);
        let shove = M<5>(Streamed(at, 7)).x + M<4>(Streamed(at, 10)).x;
        let band = MClampV<1>(Streamed(at, 13) + (shove - K(16).xy) * K(17).xy).x;
        let noise = M<2>(at.time * K(3).xy + K(2).xy * at.uv0).x *
                    M<3>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        if (band < 0.001)
            discard;
        let heat = (noise * K(4).x + Power(band, K(6).x) * K(5).x) * band;
        o.color = Curve<0>(heat, 0.25).xyz + Curve<0>(heat, 0.75).xyz * kDice;
        o.opacity = band * K(21).x * (noise * K(18).x + Power(band, K(20).x) * K(19).x);
    }
}

// Genji's dragon: a picture runs along it, seen at the edge and, by a second one, where it
// is looked at straight; how gray it is is said for each.
// @program 0610bbe28a4fab66
struct OwGenjiDragonGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;

    static float3 Grayed(float3 picture, int row)
    {
        let gray = dot(K(row).xyz, picture);
        return lerp(picture, float3(gray, gray, gray), K(row + 1).xyz);
    }

    static float3 Edge(OwAt at, int row)
    {
        return Power(K(row).xyz - at.Facing(K(row + 1).xyz), K(row + 2).xyz) * K(row + 3).xyz;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<2>(at.time * K(2).xy + K(1).xy * at.uv1).xyz;
        let scales = M<3>(K(0).xy * at.uv1).x;
        let straight = Power(at.Facing(K(17).xyz), K(18).xyz) * scales * K(19).xyz;
        let body = Grayed(picture, 11) * K(20).xyz * (Edge(at, 13) + straight);
        o.color = (body + Edge(at, 23) * Grayed(picture, 21) * K(27).xyz) * K(28).xyz +
                  M<1>(at.uv0).x * K(10).xyz;
        o.opacity = (Edge(at, 3).x + Power(at.Facing(K(7).xyz), K(8).x) * scales * K(9).x) *
                    saturate(M<0>(at.uv0).x + Live(0));
    }
}

// Moira's lines in the colours of what she does: healing, harming or nothing.
// @program 0610ebfad6f6599d
struct OwMoiraLinesDiced : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kStillDice = float3(0.33226, 0.28826, 0.38272);
        static const float3 kHealDice = float3(0.54216, 0.062395, 0.97288);
        let uv = at.Moved(at.uv0, 2, 3) + float2(K(0).x, (Live(0) + Live(1)) * K(1).x);
        let lines = M<3>(at.uv0).x;
        let bright = Curve<0>(0.0, 0.5).w;
        let harm = M<1>(uv).x * lines;
        let heal = M<2>(uv).x * lines;
        let still = bright * (Curve<0>(lines, 0.7).xyz + kStillDice * Curve<0>(lines, 0.9).xyz);
        let good = bright * (Curve<0>(heal, 0.1).yzw + kHealDice * Curve<0>(heal, 0.3).xyz);
        let harming = lerp(K(5).xyz, Curve<0>(0.0, 0.3).w * Curve<0>(harm, 0.5).xyz, Live(3));
        let healing = lerp(K(6).xyz, good, Live(2));
        o.color = lerp(still, healing + harming, Live(2) + Live(3));
        o.opacity = Curve<0>(at.Facing(K(0).xyz), 0.1).x * lines * K(4).x;
    }
}

// @program 06109da8539b0b00
struct OwTracerNoise : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.59773, 0.80624, 0.19632);
        let first = M<3>(at.time * K(2).xy + K(1).xy * at.uv0).x + K(6).x;
        let second = M<2>(at.time * K(4).xy + K(3).xy * at.uv0).x + K(5).x;
        let level = first * second * Curve<0>(at.Facing(K(0).xyz), 0.25).x;
        o.color = (Curve<0>(level, 0.25).yzw + Curve<0>(level, 0.75).xyz * kDice) * M<1>(at.uv0).xyz;
    }
}

// ---- Counters on guns ---------------------------------------------------------------

// Soldier: 76's: when few shots are left the frame blinks in another picture's colours.
// @program 061081feb74aa8a4
struct OwSoldierHeistShots : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let few = Live(2) > K(0).w ? 1.0 : 0.0;
        let bar = MClamp<4>(at.uv0).x;
        let frame = MClamp<5>(at.uv0).x;
        let line = MBorderV<1>(at.uv0 - float2(0.0, Live(0))).x;
        let blink = Curve<0>((fmod(at.time, K(0).x) - K(0).y) * K(0).z, 0.5).x;
        o.color = lerp(bar, frame, few) * lerp(M<2>(at.uv0).xyz, M<3>(at.uv0).xyz, few) * K(1).xyz;
        o.opacity = (lerp(K(2).x, K(3).x, Live(1)) * line * bar * lerp(K(4).x, blink, few) + frame) * K(5).x;
    }
}

// Sombra's: the two digits of how many shots are left, each a map of a stack. At rest both
// are the first.
// @program 0610f97997d1fe87 0610ee6b4b4b79e5
struct OwSombraFusionDigit : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let few = (K(1).x - Live(0)) * K(2).x >= K(0).y ? 1.0 : 0.0;
        o.color = lerp(K(3).xyz, K(4).xyz, few);
        o.opacity = lerp(Curve<0>(0.0, 0.5).x, K(5).x, few) * MClamp<1>(at.uv0).x;
    }
}

// ---- Brigitte's shield, which adds light and dims what is behind by one number --------------

// @p ground is what stays, @p noise what runs over it; @p solid how much it hides.
void DrawNoiseShield(float level, float shown, float near, float solid, inout OwDrawn o)
{
    let color = lerp(Curve<0>(level, 0.16667).yzw, Curve<0>(level, 0.5).xyz, Live(0));
    o.color = max(color * near * (saturate(solid) + shown * near), 0.0);
    o.through = float3(1.0, 1.0, 1.0) * (1.0 - saturate(solid));
}

// It flashes when it is hit.
// @program 0610a5d9c755d24b
struct OwBrigitteShieldLight : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let facing = at.Facing(K(5).xyz);
        let tiles = M<6>(K(4).xy * at.uv0).x * (Curve<0>(facing, 0.83333).y + M<4>(at.uv0).x);
        let ground = M<1>(at.uv0).x + tiles + Curve<0>(at.behind - K(3).x, 0.83333).x;
        let noise = M<2>(K(2).xy * at.time + at.uv0).x * M<5>(K(4).xy * at.uv0).x;
        let hit = saturate(abs(Live(1) - K(7).x)) * K(8).x;
        DrawNoiseShield(ground + Curve<0>(facing, 0.16667).x + noise * K(0).x,
                        (hit + ground + noise * K(9).x) * Live(2) * K(10).x,
                        Curve<0>(at.behind - K(3).x, 0.5).w, K(2).y, o);
    }
}

// A scrolling noise bends all that runs over these two, by a die within what a curve says.
// @p marks is a map's that is over all.
void DrawBentShield(OwAt at, float marks, inout OwDrawn o)
{
    static const float kDice = 0.40056;
    let life = Curve<0>(0.0, 0.83333);
    let bends = life.x + life.y * kDice;
    let bend = M<3>(at.Moved(at.uv0, 5, 6)).x;
    let uv = K(8).xy * at.uv0 + bends * (bend - K(7).xy);
    let facing = at.Facing(K(9).xyz);
    let tiles = M<9>(uv).x * (M<6>(at.uv0).x + Curve<0>(facing, 0.83333).w);
    let ground = M<1>(at.uv0).x + tiles + marks + Curve<0>(at.behind - K(4).x, 0.83333).z;
    let noise = M<7>(uv).x * M<2>(K(3).xy * at.time + at.uv1 + bends * (bend - K(2).xy)).x;
    DrawNoiseShield(ground + Curve<0>(facing, 0.16667).x + noise * K(0).x,
                    (ground + noise * K(11).x) * K(12).x, Curve<0>(at.behind - K(4).x, 0.5).w, K(3).y, o);
}

// @program 0610a78a080c1f13
struct OwBentShieldBowl : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawBentShield(at, M<8>(at.uv0).x, o);
    }
}

// @program 0610ee9b9debc2cc
struct OwBentShieldCone : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawBentShield(at, M<8>(at.uv0).y, o);
    }
}

// @program 0610ea3ee5ad3285
struct OwWedgeLight : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let solid = saturate(K(1).x);
        let color = Curve<0>(at.Facing(K(0).xyz), 0.5).x + M<4>(at.uv0).xyz;
        o.color = max(color * (solid + M<3>(at.uv0).x * K(2).x), 0.0);
        o.through = float3(1.0, 1.0, 1.0) * (1.0 - solid);
    }
}

// ---- Tiles that flash, each when a map says ---------------------------------------------

struct TileShield
{
    float still; // What is always there.
    float edge;  // How strongly the tiles flash.
    float cells; // Their borders.
    float grain; // When each of them flashes.
    float flow;
    float noise;

    float Blink(OwAt at, int row)
    {
        return abs(abs(sin(K(row).x * at.time)) - grain) + K(row + 1).x;
    }

    // The noise and the tiles by the numbers from row @p row on.
    float Lines(int row)
    {
        return cells * noise * K(row).x;
    }

    float Tiles(OwAt at, int row)
    {
        return (abs(K(row + 1).x - cells) * flow + K(row + 2).x) * Blink(at, row + 3);
    }

    float Level(OwAt at, int row)
    {
        return still + Lines(row) + edge * K(row + 5).x * Tiles(at, row);
    }
}

float3 TileColor(float level, float which)
{
    return lerp(Curve<0>(level, 0.83333).xyz, Curve<0>(level, 0.5).xyz, which);
}

// It is as large as two of the game's numbers say, and takes the light around it.
// @program 0610b04997c10564
struct OwBrigitteBoston : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let large = Live(1) * Live(2);
        let edge = Curve<0>(at.Facing(K(3).xyz), 0.16667);
        TileShield s;
        s.edge = edge.z;
        s.still = M<6>(lerp(K(0).xy, K(1).xy, large) * at.uv0).x + M<5>(at.uv0).x + edge.x +
                  Curve<0>(at.behind - K(2).x, 0.16667).y;
        s.cells = MMirror<2>(K(7).xy * at.uv0 * lerp(K(8).xy, K(9).xy, large)).x;
        s.grain = M<4>(lerp(K(4).xy, K(5).xy, large) * at.uv0).x;
        s.flow = MMirror<3>(K(6).xy * at.time + at.uv0).x;
        s.noise = M<1>(lerp(K(12).xy, K(13).xy, large) * (K(11).xy * at.time + at.uv0) + K(10).xy).x;
        o.color = TileColor(s.Level(at, 14), Live(3)) + at.Around() * K(20).xyz * K(21).xyz;
        o.opacity = s.Level(at, 22) * K(28).x * Live(0);
    }
}

// @p marks is what the maps say of what is always there.
TileShield ReadTileShield(OwAt at, float marks)
{
    let edge = Curve<0>(at.Facing(K(1).xyz), 0.16667);
    TileShield s;
    s.edge = edge.z;
    s.still = marks + edge.x + Curve<0>(at.behind - K(0).x, 0.16667).y;
    s.cells = MMirror<3>(K(4).xy * at.uv0 * K(5).xy).x;
    s.grain = M<5>(K(2).xy * at.uv0).x;
    s.flow = MMirror<4>(K(3).xy * at.time + at.uv1).x;
    s.noise = M<2>(at.Moved(at.uv1, 7, 8) + K(6).xy).x;
    return s;
}

// @program 0610dee10f06c583
struct OwTileBarrier : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(10).xy * at.uv0 + K(9).xy;
        let s = ReadTileShield(at, M<6>(at.uv0).x + M<7>(uv).x * M<1>(uv).x);
        o.color = TileColor(s.Level(at, 11), Live(0));
        o.opacity = s.Level(at, 17) * K(23).x;
    }
}

// All of it flashes, the tiles besides.
// @program 06108cf07eb30854
struct OwTileBarrierDisc : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;

    static float Level(OwAt at, TileShield s, int row)
    {
        let flash = s.Blink(at, row + 5) + s.Tiles(at, row);
        return s.still + s.Lines(row) + Curve<0>(0.0, 0.16667).w * s.edge * flash;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let s = ReadTileShield(at, M<6>(at.uv0).x + M<1>(K(10).xy * at.uv0 + K(9).xy).x);
        o.color = TileColor(Level(at, s, 11), Live(0)) + at.Around() * K(18).xyz * K(19).xyz;
        o.opacity = Level(at, s, 20) * K(27).x;
    }
}

// ---- With a hole that opens in it --------------------------------------------------------

// Reinhardt's and Brigitte's kind (gear_light.slang), whose cracks are turned over from
// one repeat to the next. @p untouched is what is where the hole does not reach.
struct HoledShield
{
    float still; // What is always there.
    float edge;  // How strongly the tiles flash.
    float cells;
    float grain;
    float along; // Where the flashes are,
    float scan;  // and the scan line.
    float hole;  // How far the hole has come here.
    float hurt;

    float Level(OwAt at, int row)
    {
        let tiles = Wave(along, row + 31) * abs(K(row + 30).x - cells) * Wave(along, row + 35) +
                    K(row + 39).x;
        let blink = abs(abs(sin(K(row + 40).x * at.time)) - grain) + K(row + 41).x;
        let line = Power(Wave(scan, row + 15), K(row + 19).x) * cells * K(row + 20).x;
        let rim = saturate(hole + K(row + 44).x - K(row + 45).x) * K(row + 46).x;
        return still + blink * edge * K(row + 42).x * tiles + line +
               ShieldSeams(at, row + 21) * K(row + 29).x + lerp(K(row + 43).x, rim, hurt);
    }
}

void DrawHoledShield(OwAt at, float untouched, inout OwDrawn o)
{
    let stretch = float2(Live(4), Live(5));
    let edge = Curve<0>(at.Facing(K(0).xyz), 0.16667);
    let still = lerp(at.uv1, at.uv0, K(10).xy) * K(11).xy;
    let stretched = lerp(at.uv1, at.uv0, K(12).xy) * K(13).xy * stretch;
    let crackUv = lerp(still, stretched, K(14).xy) + K(9).xy;
    let cracks = M<1>(float2(crackUv.x, Turned(crackUv.y))).xy;
    let scan = (at.time + K(6).xy) * K(5).xy + abs(lerp(at.uv1, at.uv0, K(7).xy) + K(8).xy);

    let off = length(K(57).xy * at.uv0 - K(17).xy);
    float hole = untouched;
    if (K(58).x - off * K(59).x / K(60).x > K(0).x)
        hole = K(47).x / Power(K(48).x, (K(53).x - off * K(54).x / K(55).x) * K(52).x * K(56).x *
                                            (K(49).x - off * K(50).x / K(51).x));
    HoledShield s;
    s.hole = hole - Curve<0>(Live(7), 0.16667).w;
    s.hurt = Curve<0>(Live(0), 0.16667).x;
    s.still = edge.y + M<4>(at.uv0).x + cracks.x * Live(1) * saturate(cracks.y + Live(2));
    s.edge = edge.z;
    s.cells = MMirror<2>(stretch * at.uv0 * K(3).xy * K(4).xy).x;
    s.grain = M<3>(stretch * at.uv0 * K(1).xy).x;
    s.along = K(2).x * at.time + at.uv1.x;
    s.scan = scan.x + scan.y;
    if (s.hole - K(95).x + 0.001 > 0.0)
        discard;
    o.color = TileColor(s.Level(at, 0), Live(6));
    o.opacity = s.Level(at, 46) * K(93).x;
}

// Brigitte's many shields.
// @program 0610c1a58c0e9529
struct OwBrigitteHoledShield : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawHoledShield(at, K(7).x, o);
    }
}

// @program 0610db0fefed3c0c
struct OwHoledShieldPanel : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawHoledShield(at, K(10).x, o);
    }
}

// ---- Small things ---------------------------------------------------------------------

// A hooded bust, which comes where a map says and the game's number has passed.
// @program 0610acc5f300959b
struct OwHoodedBust : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let straight = at.Moved(at.uv0, 2, 3) + K(1).xy;
        let bent = M<2>(at.uv0).x + K(4).xy + at.Moved(at.uv0, 5, 6);
        let noise = M<1>(lerp(straight, bent, K(7).xy)).x;
        let height = K(8).y * at.uv0.y;
        let color = Curve<0>(height * (noise * K(9).x + 1.0), 0.25).xyz;
        let shade = Curve<0>(M<4>(at.uv1).x, 0.25).w;
        let tint = lerp(K(10).xyz, Curve<0>(at.uv1.y, 0.75).xyz * shade * K(11).xyz, at.color.w);
        o.color = lerp(color * K(12).xyz, color, tint);
        o.opacity = smoothstep(0.0, 1.0, (M<3>(at.uv0).x - Live(0)) / K(0).x);
    }
}

// A heart of large pixels that fills up. The game sets it off by where it is, which we do
// not have.
// @program 06108cd4ba3b96dc
struct OwPixelHeart : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let filled = MBorder<2>(at.uv0 * K(2).xy + float2(K(0).x, Live(0))).x * MClamp<1>(at.uv0).x;
        o.color = filled * MClamp<0>(at.uv1).x * Live(1) * K(3).xyz;
        o.opacity = filled;
    }
}

// @program 06108b207d7c940b
struct OwOrbRobotRing : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = M<3>(at.Moved(at.uv0, 1, 2) + K(0).xy).x;
        let noise = M<1>(at.Moved(at.uv0, 7, 8) + K(6).xy).x * M<2>(at.Moved(at.uv0, 4, 5) + K(3).xy).x;
        o.color = (light + noise) * Curve<0>(at.Facing(K(9).xyz), 0.5).x * K(11).xyz * K(12).xyz;
        o.opacity = light * noise * K(10).x;
    }
}
