// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: gear whose lamps change their colour or strength, and
// light that runs along it.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.mixed_gear;
import ow_graphs.ow_graph;
import ow_inputs;
import ow_light;

// ---- Lamps in the colours of a curve ---------------------------------------------------------

// Lucio's two songs, which a number of the game's chooses between. The colours go by how
// strongly it glows, and one of the second's is thrown with dice.
[ForceInline]
float3 LucioSong<let kCurves : int>(float glow, float3 dice)
{
    let one = Curve<kCurves>(glow, 5.0 / 6.0).xyz;
    let other = Curve<kCurves>(glow, 1.0 / 6.0).xyz + Curve<kCurves>(glow, 0.5).xyz * dice;
    return lerp(one, other, Live(0));
}

static const float3 kLucioDice = float3(0.28569, 0.11201, 0.19938);

// The battery of his weapon, plated.
// @program 0610b7d5370e8ce7
struct OwLucioBattery : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPlate<6, 7>(at, 1, g);
        g.color = lerp(g.color, LucioSong<4>(g.glow, kLucioDice), g.lamp);
        g.Draw(o);
    }
}

// His arms, with a second coat where map 5 says.
// @program 0610bfb47cb6deb7
struct OwLucioCoated : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPatterns<8>(at, K(1), 2, 1.0, g);
        g.Tints(M<6>(at.uv0).xy, 26);
        g.color = lerp(g.color, LucioSong<7>(g.glow, kLucioDice), g.lamp);
        g.coat = M<5>(at.uv0).x;
        g.Draw(o);
    }
}

// Orisa's javelin. Its lamps go from one colour to another by how strongly they glow, by the
// game's number instead of along a curve, and darken what is around them.
// @program 0610936cdeb73060
struct OwOrisaJavelin : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 5);
        GearPlate<7, 8>(at, 9, g);
        g.Tint(M<4>(at.uv0).x, 6, 7, 8);
        let glow = saturate(g.glow);
        let light = lerp(Curve<5>(glow, 0.5).xyz, (glow - K(0).x) * K(0).yzw + K(1).xyz, Live(0));
        let around = g.color * Power(K(3).xyz - glow, K(4).xyz);
        g.color = lerp(g.color, light + around, g.bare);
        g.Draw(o);
    }
}

// ---- Lamps the game turns up -----------------------------------------------------------------

// The cartridge of Juno's weapon: a number goes from one strength of its lamps to another,
// except of what is plated.
void JunoLamps(inout GearLook g)
{
    g.glow = lerp(g.glow, g.lamp * lerp(K(0).x, K(1).x, saturate(Live(0))), g.bare);
}

// @program 06108b35016a661d
struct OwJunoCartridge : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 2);
        GearPatterns<5>(at, K(3), 4, 1.0 - GearPlated<6>(at, 28), g);
        GearPlate<6, 7>(at, 28, g);
        JunoLamps(g);
        g.Draw(o);
    }
}

// With a second coat where map 5 says.
// @program 0610c1c2b18b5a03
struct OwJunoCartridgeCoated : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 2);
        GearPatterns<7>(at, K(3), 4, 1.0 - GearPlated<8>(at, 28), g);
        GearPlate<8, 9>(at, 28, g);
        g.coat = M<5>(at.uv0).x;
        JunoLamps(g);
        g.Draw(o);
    }
}

// Reinhardt's lamps are on while the game says so.
// @program 0610c3e7f27fe798
struct OwReinhardtColdhardt : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        HeroEdges(M<4>(at.uv0).xy, 1, g);
        g.glow *= Live(0);
        g.Draw(o);
    }
}

// ---- Light that runs along it ----------------------------------------------------------------

// How far along the light is on @p uv, in the first axis or the second: by row 1, which also
// says how long it is.
float WornAlong(OwAt at, float2 uv)
{
    let moved = uv + K(0).xy * at.time * K(1).xy;
    return fmod(Same(K(1).x, K(0).x) != 0.0 ? moved.x : moved.y, K(1).x);
}

// @program 06108f61abde071b
struct OwRunningOneTint : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<6>(K(3).xy * at.uv0).x - Live(0) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 6);
        g.Tint(M<4>(at.uv0).x, 7, 8, 9);
        let uv = GearRunningUv(at);
        g.color += M<7>(uv).x * g.glow * K(4).xyz * GearRunning<5>(WornAlong(at, uv));
        g.Draw(o);
    }
}

// @program 0610852bf7f18834
struct OwRunningTwoTints : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<7>(K(3).xy * at.uv0).x - Live(0) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 6);
        GearPatterns<6>(at, K(7), 8, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 32);
        let uv = GearRunningUv(at);
        g.color += M<8>(uv).x * g.glow * K(4).xyz * GearRunning<5>(WornAlong(at, uv));
        g.Draw(o);
    }
}

// The magazine of Sojourn's gun. The light runs on other UV sets than where it is seen.
// @program 0610c7522e6f4f6c
struct OwSojournMagazine : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<10>(K(3).xy * at.uv0).x - Live(0) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 6);
        GearPatterns<7>(at, K(7), 8, 1.0 - GearPlated<8>(at, 35), g);
        GearPlate<8, 9>(at, 35, g);
        g.Tint(M<4>(at.uv0).x, 32, 33, 34);
        let uv = at.uv2 + Same(K(2).x, K(1).x) * at.uv1 + Same(K(2).x, K(0).x) * at.uv0;
        let light = Curve<5>(WornAlong(at, uv), 0.5).xyz * M<11>(GearRunningUv(at)).x;
        g.color += light * g.glow * K(4).xyz;
        g.Draw(o);
    }
}

// ---- Next to nothing on top ------------------------------------------------------------------

// A second coat where map 5 says.
// @program 0610f7de3d40c4bf
struct OwCoatedGear : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPatterns<6>(at, K(1), 2, 1.0, g);
        g.coat = M<5>(at.uv0).x;
        g.Draw(o);
    }
}

// Lit as if it leaned more or less to the side and up than it does, by a number each. Its
// tints go by the normal as it is.
// @program 0610fde8e4928a38
struct OwLeaningTwoTints : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 2);
        g.Tints(M<4>(at.uv0).xy, 3);
        g.normal = normalize(g.normal * float3(K(1).x, K(0).x, 1.0));
        g.Draw(o);
    }
}
