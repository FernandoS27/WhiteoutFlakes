// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: ground, walls and roofs of the maps where it rains.
//
// The surface underneath is an ordinary one. The rain on it is the same everywhere, in rows 0
// to 76: puddles where a noise over the world says, with rings of drops in them, and streaks
// that lie on what faces up and run down what does not. What is wet is darker and smoother.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.gear_worn;
import ow_graphs.plain_by_state;
import ow_graphs.solid_surfaces;
import ow_inputs;
import ow_nodes;

// ---- The rain ------------------------------------------------------------------------------

float3 RainPast(float3 level, float3 from)
{
    return select(level >= from, float3(1.0, 1.0, 1.0), float3(0.0, 0.0, 0.0));
}

struct RainOn
{
    static const float kSplashDice = 0.65397;

    float2 puddles;      // Where water stands, and where it is damp.
    float open;          // How far it faces the rain.
    float up;
    float shiny;         // Streaks are seen on what is smooth or metal alone.
    float4 lies;         // The streaks' map as it lies on the ground,
    float liesStirred;   // and what stirs those streaks.
    float3 liesBump;
    float4 runs;         // The same down a wall.
    float runsStirred;
    float3 runsBump;
    float3 drop;
    float2 splash;       // How high a drop's ring stands now, and how far inside it this is.

    // Where streaks are, by the rows from @p row on.
    float3 Lying(int row)
    {
        let here = RainPast(lies.y, K(row).xyz - K(row + 1).xyz) * lies.z * liesStirred;
        return saturate((here + K(row + 2).xyz) * lies.w);
    }

    float3 Running(int row)
    {
        return saturate(RainPast(runs.y, K(row).xyz - K(row + 1).xyz) * runsStirred +
                        RainPast(runs.y, K(row + 3).xyz) * K(row + 2).xyz);
    }

    float3 Shown(int row)
    {
        return RainPast(shiny, K(row).xyz) * (K(row + 1).xyz - open);
    }

    // How wet it is, for the colour and for the glossiness. It is dry beneath.
    float3 Wet(int row)
    {
        let onGround = Lying(row + 7) *
                       (K(row + 4).xyz - puddles.x * K(row + 5).xyz - puddles.y * K(row + 6).xyz);
        let streaks = lerp(onGround, Running(row + 10) * runs.z, Shown(row + 14));
        let wet = puddles.x * K(row).xyz + puddles.y * K(row + 1).xyz +
                  lerp(K(row + 2).xyz, K(row + 3).xyz, streaks);
        return saturate(lerp(wet, K(row + 16).xyz, saturate(up * K(row + 17).xyz)));
    }

    // The bump of the water alone.
    float3 Water()
    {
        let ring = lerp(K(9).xyz, drop, splash.x);
        let puddle = lerp(K(8).xyz, ring, splash.y * K(10).xyz);
        let still = lerp(K(2).xyz, liesBump, Lying(3) * Shown(6));
        let ground = lerp(still, puddle, RainPast(puddles.x * K(11).xyz, K(12).xyz));
        let wall = lerp(K(13).xyz, runsBump, Running(14));
        return lerp(lerp(ground, wall, Shown(18)), K(20).xyz, saturate(up * K(21).xyz));
    }
}

// The maps are five in a row from @p first on, and the curves in @p curves.
RainOn RainOf<let curves : int, let first : int>(OwAt at, OwDrawn o)
{
    let place = at.place - K(35).xyz;
    let normal = OwGameWorld(o.normal);
    // A wall has them along the axis it runs along.
    let side = float2(lerp(place.x, place.z, floor(abs(normal.x) + K(28).x)), place.y);
    let sideToo = float2(lerp(place.x, place.z, floor(abs(normal.x) + K(24).x)), place.y);

    RainOn rain;
    let faces = clamp(dot(K(34).xyz, normal), K(21).x, K(2).z);
    rain.open = saturate(Curve<curves>((faces - K(21).x) * K(24).x, 0.5).z);
    rain.up = normal.y;
    rain.shiny = max(o.reflectance, o.gloss);
    rain.lies = M<first>(place.xz * K(33).xy);
    rain.liesStirred = M<first>(place.xz * K(30).xy * K(31).xy + rain.lies.y * at.time * K(32).xy).x;
    rain.liesBump = Bump(M<first + 4>(place.xz * K(33).xy));
    rain.runs = M<first>(side * K(29).xy);
    rain.runsStirred = M<first>(rain.runs.y * at.time * K(27).xy + sideToo * K(25).xy * K(26).xy).x;
    rain.runsBump = Bump(M<first + 4>(side * K(29).xy));
    rain.puddles = M<first + 1>(place.xz * K(36).xy).xy * rain.open;

    // Each drop falls at a time of its own.
    let falls = M<first + 3>(place.xz * K(1).xy).xy;
    let life = Curve<curves>(fmod(falls.x * K(0).x + at.time, K(0).x) - 1.0 + falls.y, 0.5);
    rain.drop = Bump(M<first + 2>(place.xz * K(1).xy));
    rain.splash = float2(falls.y * (life.x + life.y * RainOn::kSplashDice), saturate(3.0 * falls.y - 2.0));
    return rain;
}

// Over what @p o has of the dry surface.
void DrawInRain<let curves : int, let first : int>(OwAt at, inout OwDrawn o)
{
    let rain = RainOf<curves, first>(at, o);
    let flat = at.Bend(K(0).yzw);
    let under = lerp(o.normal, flat, RainPast(rain.puddles.x * K(22).xyz, K(23).xyz));
    o.normal = CliffBump(under, rain.Water());
    o.color *= lerp(K(57).xyz, K(58).xyz, rain.Wet(59));
    o.gloss = clamp(o.gloss + rain.Wet(38).x, K(37).x, K(56).x);
}

// ---- What it falls on ------------------------------------------------------------------------

// A surface with finer maps over it, as DrawFiner has it, whose five maps begin at @p first and
// whose rows at @p row; its finer maps may be in the third UV set.
void DrawWallFiner<let first : int>(OwAt at, int row, inout OwDrawn o)
{
    let uv = PlainStill(at, row);
    let finer = GearUv(at, K(row + 2).z) * K(row + 1).xy + K(row + 1).zw;
    let packed = M<first + 4>(uv);
    o.normal = at.Bend(OwNormalOver(Bump(M<first + 1>(uv)), Slope(M<first + 2>(finer)) * K(row + 2).x));
    o.color = 2.0 * M<first>(uv).xyz * M<first + 3>(finer).xyz;
    o.reflectance = packed.x;
    o.gloss = OwGloss(packed.xyz);
}

// @program 06109525f5692e1f 0610d811337553b7 0610a8738dc0e8f0
struct OwPavingInRain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawWallFiner<1>(at, 78, o);
        o.occlusion = M<0>(GearUv(at, K(80).w)).x;
        DrawInRain<6, 7>(at, o);
    }
}

// Without shade.
// @program 0610a9b5c76c5061 0610da895f62d9fd 0610d05c80776b27
struct OwPylonInRain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawWallFiner<0>(at, 78, o);
        DrawInRain<5, 6>(at, o);
    }
}

// The vertices have its shade.
// @program 061080c07f586ece 0610f8f8a156aec1
struct OwPlazaInRain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawWallFiner<0>(at, 78, o);
        o.occlusion = at.color.x;
        DrawInRain<5, 6>(at, o);
    }
}

// @program 0610f816b6bf0886
struct OwRoofTilesInRain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 78, at.uv1, o);
        o.color = M<1>(PlainUv(at, 78)).xyz;
        o.glow = PlainGlow(at, 78);
        DrawInRain<5, 7>(at, o);
    }
}

// @program 0610b441e742b0a2
struct OwGroundInRain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 78, PlainStill(at, 78), o);
        o.color = M<1>(PlainUv(at, 78)).xyz;
        o.glow = PlainGlow(at, 78);
        DrawInRain<5, 7>(at, o);
    }
}
