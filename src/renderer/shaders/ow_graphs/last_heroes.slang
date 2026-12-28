// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: heroes' gear and skin again, each with one step more
// than the ordinary ones: lamps that change, streams, paint, glitter.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.mixed_gear;
import ow_graphs.ow_graph;
import ow_graphs.plain_by_state;
import ow_graphs.plain_heroes;
import ow_graphs.worn_glitter;
import ow_graphs.worn_lamps;
import ow_inputs;
import ow_light;

// ---- Nothing but what others have ------------------------------------------------------------

// Roadhog as a butcher: skin of two pictures added.
// @program 0610acb673c493bd
struct OwRoadhogButcher : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        HeroSkin(at, K(0).y, o).Draw(o);
    }
}

// @program 0610cbfb831f3d49
struct OwGenjiGlitterDragon : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearAddGlitter<4>(at, 1, g);
        g.Draw(o);
    }
}

// Illari at the pool, cut out, painted with what glows in the shade or everywhere, as
// OwIllariWinter.
// @program 0610b48d26d5582d
struct OwIllariPoolside : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(5).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 5);
        let sunlit = HeroSunlit(at);
        let paint = M<5>(at.uv0);
        g.color = lerp(g.color, paint.xyz, paint.w * lerp(K(3).xyz - sunlit, float3(1.0, 1.0, 1.0), Live(0)));
        g.glow = lerp(max(paint.x * (K(0).x - sunlit) * K(1).x, g.glow), paint.x * K(2).x, Live(0));
        g.Draw(o);
    }
}

// ---- Lamps -----------------------------------------------------------------------------------

// Venture's in large pixels flicker with a noise where a map says.
// @program 0610c3a519e43359
struct OwVenturePixels : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 7);
        let uv = at.Sets(K(0).z, K(0).y, K(0).x);
        let noise = M<4>(at.time * K(2).xy + uv * K(1).xy).x;
        let flickering = g.glow * noise * noise * K(3).x;
        g.glow = Power(lerp(g.glow, flickering, M<5>(at.uv0).x * K(4).x), K(5).x);
        g.Draw(o);
    }
}

// Lucio's go through the colours of his two songs. The same as OwLucioRibbit.
// @program 0610d4d17afc4971
struct OwLucioAllStars : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        HeroEdges(M<5>(at.uv0).xy, 1, g);
        g.color = lerp(g.color, LucioSong<4>(g.glow, kLucioDice), g.lamp);
        g.Draw(o);
    }
}

// Orisa's javelin as OwOrisaJavelin, but both its lights are of two numbers a colour.
// @program 06109ba3763b79b9
struct OwOrisaJavelinOfTwo : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 7);
        GearPatterns<5>(at, K(8), 9, 1.0 - GearPlated<6>(at, 33), g);
        GearPlate<6, 7>(at, 33, g);
        let glow = saturate(g.glow);
        let past = glow - K(0).x;
        let light = lerp(past * K(2).xyz + K(3).xyz, past * K(0).yzw + K(1).xyz, Live(0));
        let around = g.color * Power(K(5).xyz - glow, K(6).xyz);
        g.color = lerp(g.color, light + around, g.bare);
        g.Draw(o);
    }
}

// The cartridge of Juno's weapon glitters, has a second coat where map 5 says, and a number
// turns up its lamps. While another is 3 the game draws a stream of light in place of all its
// colours, which ours never is.
// @program 0610d35432e0f2bc
struct OwJunoCartridgeGlitter : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 7);
        GearAddGlitter<7>(at, 10, g);
        g.coat = M<5>(at.uv0).x;
        g.glow = g.lamp * lerp(K(4).x, K(5).x, saturate(Live(0)));
        g.Draw(o);
    }
}

// The light gun of D.Va's: it can be plated, vanishes along a noise, and the game darkens it.
// Its lamps grow brighter, and beat, as she fires.
// @program 0610d2a371c44624
struct OwDvaMelodyGun : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (saturate(M<4>(K(0).xy * at.uv0).x - Live(3)) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 6);
        GearPatterns<5>(at, K(7), 8, 1.0 - GearPlated<6>(at, 32), g);
        GearPlate<6, 7>(at, 32, g);
        WornGlitter<8, 12>(at, 37, g);
        let beat = 1.0 + Live(1) * K(2).x * abs(sin(K(1).x * at.time));
        g.glow = lerp(g.glow, g.glow * beat * lerp(K(3).x, K(4).x, Live(0)), g.lamp);
        g.color *= Live(2);
        g.Draw(o);
    }
}

// ---- Bolts, petals, a hologram -----------------------------------------------------------------

// Freja's bolts have a band of light, which breaks up in two noises when the game has it so,
// as OwFrejaArchangelBolt. Its numbers are rows @p row and the next.
float FrejaCharge(float lamps, float band, float noise, int row)
{
    return (lamps + band * lerp(K(row).x, noise * K(row + 1).x, Live(1))) * Live(0);
}

// How the game's dice fell, of where a noise may be.
static const float2 kFrejaDice = float2(0.0197766, 0.0098056);

// @program 0610adea61a8a208
struct OwFrejaFlareBolt : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float2 kDiceTwo = float2(0.9933206, 0.9958922);
        static const float3 kColorDice = float3(0.21279, 0.1925, 0.71391);
        let placeOne = Curve<4>(0.0, 0.375);
        let placeTwo = Curve<4>(0.0, 0.125);
        let band = MClamp<5>(at.uv0 * K(6).xy + K(4).xy).x;
        let noise = M<6>(at.uv0 * K(3).xy + placeOne.xy + kFrejaDice * placeOne.zw).x *
                    M<7>(at.uv0 * K(1).xy + placeTwo.xy + kDiceTwo * placeTwo.zw).x;
        var g = GearMaps<2, 3>(at, 12);
        g.color = g.color * K(7).xyz + Curve<4>(0.0, 0.625).xyz + Curve<4>(0.0, 0.875).xyz * kColorDice;
        g.glow = FrejaCharge(g.glow, band, noise, 8);
        g.Draw(o);
    }
}

// @program 0610d426d98a4316
struct OwFrejaScarlettBolt : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let place = Curve<4>(0.0, 0.5);
        let band = MClamp<7>(at.uv0 * K(7).xy + K(5).xy).x;
        let noise = M<5>(at.uv0 * K(4).xy + K(2).xy).x *
                    M<6>(at.uv0 * K(1).xy + place.xy + kFrejaDice * place.zw).x;
        var g = GearMaps<2, 3>(at, 14);
        g.color = g.color * K(9).xyz + K(8).xyz;
        g.glow = FrejaCharge(g.glow, band, noise, 10);
        g.Draw(o);
    }
}

// Lifeweaver's platform: veins from both ends, which come and go by a number, and lamps
// brighter toward one side.
// @program 0610ccb7a6a05dcb
struct OwLifeweaverPlatform : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 6);
        GearPatterns<5>(at, K(7), 8, 1.0, g);
        let shown = Curve<4>(Live(1), 0.25).xy;
        let veins = M<6>(at.uv0 * K(0).xy).x * shown.x + M<6>(at.uv0 * K(1).xy + K(2).xy).x * shown.y;
        g.color = lerp(g.color, Curve<4>(veins, 0.75).xyz, veins);
        g.glow *= K(3).x * Live(0) + at.uv0.x;
        g.Draw(o);
    }
}

// Juno's blaster: a film of light by the angle on a print whose red, green and blue lie a
// little apart.
// @program 06109a6c34a1e15a
struct OwJunoSpaceStar : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static float Printed(OwAt at, float2 apart, int scale)
    {
        return MBorder<5>(K(scale).xy * at.uv0 + K(scale + 1).xy + apart).x;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 16);
        let print = saturate(float3(Printed(at, K(6).xy * K(7).xy, 8), Printed(at, float2(0.0, 0.0), 4),
                                    Printed(at, K(0).xy * K(1).xy, 2)));
        let edge = Curve<4>(at.Facing(K(10).xyz), 0.5).x;
        let film = saturate(edge + edge * M<6>(at.time * K(12).xy + K(11).xy * at.uv0).x);
        g.color = lerp(g.color, Curve<4>(film, 0.5).yzw, print);
        g.glow = lerp(K(13).x, K(14).x, film);
        g.Draw(o);
    }
}

// ---- Lit from within ---------------------------------------------------------------------------

// The Uprising wrecking ball: where a map says it shines at the edge in a colour of dice.
// @program 0610a8633476bf80
struct OwWreckingBallUprising : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.54216, 0.062395, 0.97288);
        var g = GearMaps<2, 3>(at, 4);
        HeroEdges(M<6>(at.uv0).xy, 5, g);
        let shine = Curve<4>(GearFacing(at, g.normal, 0), 0.25).x * M<5>(at.uv0).x;
        let light = Curve<4>(0.0, 0.25).yzw + Curve<4>(0.0, 0.75).xyz * kDice;
        g.color = lerp(g.color, light, shine * K(2).xyz);
        g.glow += shine * K(1).x;
        g.Draw(o);
    }
}

// Mercy's staff: one noise against itself, in the colour of what she gives.
// @program 0610da52557f3a97
struct OwMercyMedicStaff : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 8);
        let streams = M<4>(at.Moved(at.uv0, 0, 1)).x * M<4>(at.Moved(at.uv0, 2, 3)).x;
        g.color = streams * K(6).xyz * lerp(K(4).xyz, K(5).xyz, Live(0));
        g.Draw(o);
    }
}

// Lucio's amplifier: its lamps have the colour of his song, and while he turns it up they and
// a film over all of it sparkle, one map across the surface and once more across the screen.
// @program 0610c8929931cca2
struct OwLucioAmplifierSparks : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 17);
        // The streaks of its plating, map 8, only count in the glow, which it does not keep.
        GearPlate<7, 8>(at, 21, g);
        g.Tint(M<4>(at.uv0).x, 18, 19, 20);
        let lit = M<9>(at.uv0).x;
        let sparks = M<10>((at.time * K(1).xy * K(2).xy + at.pos.xy) * K(3).xy).x * M<10>(K(0).xy * at.uv0).x;
        let loud = (sparks * K(14).xyz * K(15).xyz + K(13).xyz) * (lit + K(12).xyz);
        let rim = Power(K(5).x - GearFacing(at, g.normal, 6), K(7).x) * K(8).x;
        g.color = lerp(lerp(g.color, Curve<5>(Live(0), 0.5).xyz, lit), loud, Live(1));
        g.glow = lerp(K(4).x, sparks * K(10).x * K(11).x + K(9).x + rim, Live(1));
        g.Draw(o);
    }
}

// A stalker, as OwVulture: worn paint, an engine that glows, and a flash when it is hit.
// @program 0610d1d91557db01
struct OwStalkerWorn : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 16);
        GearPatterns<6>(at, K(17), 18, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 42);
        let rough = M<10>(K(1).xy * at.uv0 + K(2).xy).x;
        let wear = M<9>(K(3).xy * at.uv0 + K(4).xy).x;
        let worn = M<7>(at.uv0).x;
        let engine = M<8>(at.uv0).x;
        g.color = lerp(g.color, g.color * rough * wear * K(13).xyz, worn);
        g.color = lerp(g.color, Curve<5>(engine, 0.75).xyz, abs(engine * K(14).xyz));
        g.gloss = lerp(g.gloss, wear * K(11).x * K(12).x, worn);

        let hit = Live(1);
        let edge = Curve<5>(GearFacing(at, g.normal, 0), 0.25).x;
        let turned = abs(K(7).x - (engine + g.glow * K(8).x) * K(9).x) * K(10).x;
        g.color = lerp(g.color, Curve<5>(Live(0), 0.25).yzw, edge * hit);
        g.glow = lerp((engine + g.glow * K(5).x) * K(6).x, turned * edge, hit);
        g.Draw(o);
    }
}

// ---- Bodies of streams and of curves -------------------------------------------------------------

// Ramattra as Poseidon, his streams in a colour of dice.
// @program 0610a28e5a4a2cd0
struct OwRamattraPoseidonDiced : IOwGraph
{
    static const float3 kThrown = float3(0.28569, 0.11201, 0.19938);
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<1>(at.Facing(K(0).xyz), 1.0 / 6.0);
        let level = BodyStreams(at, BodyUvFromSecond(at)) * edge.y * K(10).x;
        o.normal = at.Bend(StilledBump(at, 13));
        o.color = Curve<1>(level, 0.5).xyz + Curve<1>(level, 5.0 / 6.0).xyz * kThrown;
        o.reflectance = K(7).w;
        o.gloss = K(7).z;
        o.glow = edge.x * K(11).x;
    }
}

// Doctrine's winged blade: a dark stream, and two rims, of which the stream breaks one.
// @program 0610e2032708e84b
struct OwDoctrineBlade : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static float3 Rim(OwAt at, int row)
    {
        let away = Power(K(row + 1).xyz - at.Facing(K(row + 2).xyz), K(row + 3).xyz);
        return away * K(row).xyz * K(row + 4).xyz;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let stream = M<4>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        let body = saturate(stream * K(4).x * K(5).x * Power(at.Facing(K(2).xyz), K(3).x)) - K(1).x;
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        o.color = body * K(6).xyz + K(7).xyz + Rim(at, 18) * stream + Rim(at, 23);
        o.reflectance = K(7).w;
        o.gloss = K(6).w;
        o.occlusion = M<0>(GearUv(at, K(29).y)).w;
        o.glow = saturate(Rim(at, 8).x * stream + Rim(at, 13).x);
    }
}

// Genji's dragon: its picture and a noise under it each choose a colour from curves, by the
// angle more of the one or of the other; a number changes all of them.
// @program 0610e64a92c7cbc6
struct OwGenjiCurvedDragon : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.80885, 0.73611, 0.73887);
        static const float kGlowDice = 0.5429;
        var g = GearMaps<2, 3>(at, 5);
        let picture = g.color.x;
        let noise = M<5>(at.uv1 * K(3).xy + K(1).xy).x;
        let other = Curve<4>(noise, 0.6875).xyz + Curve<4>(noise, 0.8125).xyz * kDice;
        let under = lerp(Curve<4>(noise, 0.9375).xyz, other, Live(0));
        let scales = lerp(Curve<4>(picture, 0.5625).xyz, Curve<4>(picture, 0.4375).xyz, Live(0));
        let edge = Curve<4>(GearFacing(at, g.normal, 0), 0.1875).w;
        g.color = lerp(under, scales, Curve<4>(edge, 0.3125).xyz);
        let life = Curve<4>(0.0, 0.0625).xy;
        g.glow += life.x * (kGlowDice * Curve<4>(0.0, 0.1875).x + life.y);
        g.Draw(o);
    }
}

// The colours of a curve by the angle alone, of which one is thrown with dice.
// @program 0610932be3312938
struct OwCurvedByAngle : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.28894, 0.077442, 0.83009);
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        let edge = Curve<4>(GearFacing(at, o.normal, 0), 1.0 / 6.0).xy;
        o.color = Curve<4>(edge.y, 0.5).xyz + Curve<4>(edge.y, 5.0 / 6.0).xyz * kDice;
        o.reflectance = K(4).x;
        o.gloss = K(2).x - edge.y * K(3).x;
        o.occlusion = M<0>(GearUv(at, K(5).y)).w;
        o.glow = edge.x * K(1).x;
    }
}
