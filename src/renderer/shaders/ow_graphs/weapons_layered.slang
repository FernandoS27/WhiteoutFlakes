// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: weapons and suits with several layers on top of
// ordinary gear: streams on cards, a night, glitter, lamps in other colours.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.ow_graph;
import ow_graphs.plain_by_state;
import ow_graphs.worn_effects;
import ow_graphs.worn_glitter;
import ow_graphs.worn_lamps;
import ow_inputs;
import ow_light;

// The plating of a weapon whose streaks the game has at 0, so their map is not bound.
[ForceInline]
void PlateNoStreaks<let kMask : int>(OwAt at, int row, inout GearLook g)
{
    GearPlate<kMask, kMask>(at, row, g);
}

// The plating where its rows are past the 132 a graph has. They are all 0: the metal is black,
// and worn wherever it is bent or turned up at all.
[ForceInline]
void PlateBlack(float plated, inout GearLook g)
{
    let hollow = 1.0 - saturate(1.2 * (g.bump.x + g.bump.y + g.bump.z));
    let worn = hollow > 0.0 || OwGameWorld(g.normal).y > -0.5;
    g.color = lerp(g.color, float3(0.0, 0.0, 0.0), plated);
    g.reflectance = lerp(g.reflectance, 1.0, plated);
    g.gloss = lerp(g.gloss, worn ? 0.65 : 0.2 * saturate(g.gloss) + 0.45, plated);
    g.bare = 1.0 - plated;
}

// WornGlitter where what says where it is does not lie among its maps, or where the rows of
// its sparks are past those a graph has. @p strength is how bright they are and how sharp.
[ForceInline]
void GlitterWhere<let kColors : int, let kNoise : int>(OwAt at, int row, float mask, float3 color,
                                                       float2 strength, inout GearLook g)
{
    let curve = saturate(GearRamp<kColors + 1>(g.facing).x);
    let there = curve * mask;
    let still = M<kColors + 2>(K(row + 1).zw * at.uv0).x;
    let other = M<kColors + 2>((K(row + 1).xy * at.time + at.pos.xy) * K(row + 1).zw).x;
    let spark = still * other * strength.x;
    let sharp = there * spark * strength.y;
    let glitter = lerp(g.color, spark * color, saturate(sharp));
    let level = dot(glitter, float3(1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0));
    g.glow = lerp(g.glow, level, saturate(sharp * mask) * g.bare);
    g.color += (GearShimmer<kColors, kNoise>(at, curve, row) + glitter - g.color) * there * g.bare;
}

// ---- Plated gear, and one thing more ---------------------------------------------------------

// The metal hides the lamps under it.
// @program 0610e4abe9a8a785
struct OwPlatedOverLamps : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        let bare = 1.0 - GearPlated<7>(at, 32);
        GearPatterns<6>(at, K(1), 2, bare, g);
        g.glow *= bare;
        GearPlate<7, 8>(at, 32, g);
        g.Tints(M<4>(at.uv0).xy, 26);
        g.Draw(o);
    }
}

// Vendetta's sword, which glows more and more toward one end of the second UV set.
// @program 0610ed19985f3f3a
struct OwVendettaTachySword : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 3);
        GearPatterns<6>(at, K(4), 5, 1.0 - GearPlated<7>(at, 32), g);
        GearPlate<7, 8>(at, 32, g);
        g.Tint(M<4>(at.uv0).x, 29, 30, 31);
        g.glow += Power(K(0).x - at.uv1.x, K(1).x) * K(2).x;
        g.Draw(o);
    }
}

// Lucio's amplifier and others, whose lamps go through the colours of his two songs.
// @program 06109d688b2db9f5
struct OwLucioSongPlated : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPatterns<7>(at, K(1), 2, 1.0 - GearPlated<8>(at, 32), g);
        GearPlate<8, 9>(at, 32, g);
        g.Tints(M<4>(at.uv0).xy, 26);
        g.color = lerp(g.color, LucioSong<5>(g.glow, kLucioDice), g.lamp);
        g.Draw(o);
    }
}

// ---- Juno's cartridges -----------------------------------------------------------------------

// With a shimmer over it.
// @program 0610ab7dc0a7f7fc
struct OwJunoCartridgeShimmer : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 2);
        GearPatterns<6>(at, K(3), 4, 1.0 - GearPlated<7>(at, 34), g);
        GearPlate<7, 8>(at, 34, g);
        g.Tints(M<4>(at.uv0).xy, 28);
        GearAddShimmer<9>(at, 39, g);
        JunoLamps(g);
        g.Draw(o);
    }
}

// @program 0610cf75a20c1b2f
struct OwJunoCartridgeOneTint : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 2);
        GearPatterns<6>(at, K(3), 4, 1.0 - GearPlated<7>(at, 31), g);
        GearPlate<7, 8>(at, 31, g);
        g.Tint(M<4>(at.uv0).x, 28, 29, 30);
        JunoLamps(g);
        g.Draw(o);
    }
}

// Glittering, with a second coat where map 4 says.
// @program 0610d63119b33a17
// @maps 0 1 2 3 5 6 9 11 12 13 15 8
struct OwJunoCartridgeCupid : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 2);
        GearPatterns<11>(at, K(3), 4, 1.0 - GearPlated<6>(at, 34), g);
        PlateNoStreaks<6>(at, 34, g);
        let mask = M<5>(at.uv0).xy;
        g.Tints(mask, 28);
        GlitterWhere<7, 10>(at, 41, mask.x, K(43).xyz, K(44).xy, g);
        g.coat = M<4>(at.uv0).x;
        JunoLamps(g);
        g.Draw(o);
    }
}

// ---- Orisa's javelins ------------------------------------------------------------------------

// The lamps have one of two pairs of colours, by the game's number and by how strongly they
// glow, and darken what is around them, as on OwOrisaJavelinOfTwo.
void JavelinLamps(inout GearLook g)
{
    let glow = saturate(g.glow);
    let past = glow - K(0).x;
    let light = lerp(past * K(2).xyz + K(3).xyz, past * K(0).yzw + K(1).xyz, Live(0));
    let around = g.color * Power(K(5).xyz - glow, K(6).xyz);
    g.color = lerp(g.color, light + around, g.bare);
}

// @program 0610cc24a76948e5
struct OwOrisaJavelinOneTint : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 7);
        GearPatterns<6>(at, K(8), 9, 1.0 - GearPlated<7>(at, 36), g);
        GearPlate<7, 8>(at, 36, g);
        g.Tint(M<4>(at.uv0).x, 33, 34, 35);
        JavelinLamps(g);
        g.Draw(o);
    }
}

// With a second coat where map 5 says.
// @program 0610eb5395e30613
struct OwOrisaJavelinCoated : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 7);
        GearPatterns<8>(at, K(8), 9, 1.0 - GearPlated<9>(at, 39), g);
        GearPlate<9, 10>(at, 39, g);
        g.Tints(M<6>(at.uv0).xy, 33);
        g.coat = M<5>(at.uv0).x;
        JavelinLamps(g);
        g.Draw(o);
    }
}

// ---- Echo's night ----------------------------------------------------------------------------

// The night in her arms, as on OwEchoMagpie: stars, a drifting veil, bands that run along her
// and plumes, by the light around her.
struct EchoSky
{
    float where;
    float hue;   // Where its colour is on the curve,
    float glow;  // and what it glows.
    float shine; // Its glossiness and its reflectance.

    void Cover(float3 color, inout GearLook g)
    {
        g.color = lerp(g.color, color, where);
        g.reflectance = lerp(g.reflectance, shine, where);
        g.gloss = lerp(g.gloss, shine, where);
        g.glow = lerp(g.glow, glow, where);
    }
}

// @p shineRow and @p bandsRow are the rows of map 5 which these two are in.
EchoSky EchoSkyOf(OwAt at, float shineRow, float bandsRow)
{
    EchoSky s;
    let around = at.Around().x;
    // Where it is looked up goes by her state, by which her edges shine too. At rest it is one
    // place, and they do not.
    s.shine = Curve<5>(M<9>(K(4).xy).x, shineRow).x;
    let bands = Curve<5>(frac(at.time * K(1).x + K(2).x * at.uv0.x), bandsRow).z * s.shine;
    let stars = M<7>(at.uv0).x;
    let veil = M<8>((at.time * K(7).xy + at.uv0) * K(8).xy + K(6).xy).x;
    let plume = M<11>(at.uv0).x;
    s.where = M<10>(at.uv0).x;

    let level = EchoNight(around, stars, veil, bands, 12) + Power(plume, K(10).x) * K(11).x;
    let inner = EchoNight(around, stars, veil, bands, 19) + Power(plume, K(17).x) * K(18).x;
    s.glow = EchoNight(around, stars, veil, bands, 23) + inner * Power(plume, K(16).x);
    s.hue = level * Power(plume, K(9).x);
    return s;
}

// @program 0610fe9bdc6e8839
// @maps 0 1 2 3 4 5 8 10 11 12 13 14 7
struct OwEchoNightTwoTints : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 30);
        GearPatterns<12>(at, K(31), 32, 1.0 - GearPlated<6>(at, 62), g);
        PlateNoStreaks<6>(at, 62, g);
        g.Tints(M<4>(at.uv0).xy, 56);
        let sky = EchoSkyOf(at, 0.5, 1.0 / 6.0);
        sky.Cover(Curve<5>(sky.hue, 5.0 / 6.0).xyz, g);
        g.Draw(o);
    }
}

// @program 0610e5f54cb57d40
// @maps 0 1 2 3 4 5 8 10 11 12 13 14 7
struct OwEchoNightOneTint : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 30);
        GearPatterns<12>(at, K(31), 32, 1.0 - GearPlated<6>(at, 59), g);
        PlateNoStreaks<6>(at, 59, g);
        g.Tint(M<4>(at.uv0).x, 56, 57, 58);
        let sky = EchoSkyOf(at, 0.5, 1.0 / 6.0);
        sky.Cover(Curve<5>(sky.hue, 5.0 / 6.0).xyz, g);
        g.Draw(o);
    }
}

// Its colours come from two rows of the curves, the second thrown with dice.
// @program 0610d03b382c22a6
// @maps 0 1 2 3 4 5 8 10 11 12 13 14 7
struct OwEchoNightDice : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static const float3 kDice = float3(0.45083, 0.68916, 0.83524);
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 30);
        GearPatterns<12>(at, K(31), 32, 1.0 - GearPlated<6>(at, 62), g);
        PlateNoStreaks<6>(at, 62, g);
        g.Tints(M<4>(at.uv0).xy, 56);
        let sky = EchoSkyOf(at, 0.375, 0.125);
        sky.Cover(Curve<5>(sky.hue, 0.625).xyz + Curve<5>(sky.hue, 0.875).xyz * kDice, g);
        g.Draw(o);
    }
}

// ---- Shimmering, with a light of the game's --------------------------------------------------

// Lucio's amplifier. Map 11 lights it up in the colour of his song once a cycle, and map 12
// says where a second light flashes over it while the game's number has it.
// Its plating, which is off at rest, is left out for want of a map.
// @program 0610ea03f9d84a5a
// @maps 0 1 2 3 4 5 7 10 11 12 13 14 15
struct OwLucioAmplifierLit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 12);
        GearPatterns<6>(at, K(13), 14, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 38);
        GearAddShimmer<7>(at, 49, g);

        // LucioSong, in other rows and by another of the game's numbers.
        let one = Curve<5>(g.glow, 0.875).xyz;
        let other = Curve<5>(g.glow, 0.375).xyz + Curve<5>(g.glow, 0.625).xyz * kLucioDice;
        let song = lerp(one, other, Live(1));
        let lit = floor(M<11>(at.uv0).x + Curve<5>(fmod(at.time * K(1).x, K(2).y), 0.125).w);
        let color = lerp(lerp(g.color, song, g.lamp), lit * song * g.color, lit);

        let where = M<12>(at.uv0).x;
        let on = where * Live(0);
        let flash = Curve<5>(fmod(at.time * K(0).x, K(2).x), 0.125).xyz;
        let rim = Power(K(7).xyz - GearFacing(at, g.normal, 8), K(9).xyz) * K(10).xyz;
        g.color = lerp(color, (color * where + rim) * flash, on);
        let edge = Power(K(3).x - GearFacing(at, g.normal, 4), K(5).x) * K(6).x;
        g.glow += on * flash.x * (1.0 + edge);
        g.Draw(o);
    }
}

// Brigitte's flail. A light by the angle, which a noise shifts, lies on it where map 11 says
// until the game puts it out; at rest its lamps are out as well.
// Left out: the plating, whose mask the game has at 0; a sparkle, which every material has
// at 0; and its small patterns, for whose mask there is no room.
// @program 0610a8fbae7be4e4
// @maps 0 1 2 3 4 5 10 11 12 13 14 17 18
struct OwBrigitteFlailHeart : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        // The game makes it vanish by a map, which is 1 here: it is there or it is not.
        if (Live(2) >= 1.0)
            discard;
        var g = GearMaps<2, 3>(at, 19);
        g.Tints(M<4>(at.uv0).xy, 45);
        WornGlitter<6, 10>(at, 56, g);
        let facing = lerp(K(5).x, saturate(GearFacing(at, g.normal, 5)), K(7).x);
        let noise = M<12>(K(4).xy * at.uv1).x;
        let place = lerp(facing, facing * (noise + facing), saturate(K(6).x));
        let light = Curve<5>(place, 0.5).xyz * K(13).xyz;
        g.color += light * saturate(facing * M<11>(at.uv0).x) * (1.0 - Live(1));
        g.glow *= lerp(Live(0), 1.0, Live(1));
        g.Draw(o);
    }
}

// Glittering gear whose lamps go by the angle and a drifting noise, and which the game's
// number darkens and another makes vanish.
// It is drawn as in the sun. In the shade of the game's sun it has another light over it, by
// a curve and a mask, which a graph has no way to ask for.
// @program 06109791edaade6f
// @maps 0 1 2 3 5 7 8 9 10 11 13 14
struct OwGlitterVanishing : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (saturate(M<11>(K(4).xy * at.uv0).x - Live(1)) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 13);
        g.coat = M<4>(at.uv0).x;
        WornGlitter<5, 9>(at, 16, g);
        let noise = M<10>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        g.glow *= (noise + K(10).x - GearFacing(at, g.normal, 11)) * g.lamp;
        g.color *= Live(0);
        g.Draw(o);
    }
}

// ---- Streams on cards ------------------------------------------------------------------------

// Where a look at the surface meets a card that hangs at the thing and faces the eye: what is
// on it stays where it is as the surface turns. From row @p row on lie a point of the card's
// plane, its normal twice, where its picture begins and how large that is.
// The card hangs at the thing's own place in the game. A graph does not know that place, so
// here it is the middle of the world, where a model stands.
float2 CardUv(OwAt at, int row)
{
    let toIt = OwGameView((-at.place).zxy);
    let far = dot(K(row + 1).xyz, toIt + K(row).xyz) / dot(K(row + 2).xyz, -at.v);
    return (-at.v.xy * far - toIt.xy - K(row + 3).xy) * K(row + 4).xy;
}

// One stream on its card, from map @p kMap.
[ForceInline]
float CardStream<let kMap : int>(OwAt at, int row)
{
    let uv = CardUv(at, row + 5) + K(row + 2).xy * at.time * K(row + 3).xy * K(row + 4).xy;
    return M<kMap>(uv * K(row).xy * K(row + 1).xy).x;
}

// Where a set of stars is looked up on its card.
float2 CardStarsUv(OwAt at, int row)
{
    let uv = CardUv(at, row + 1) + K(row + 6).xy * at.time * K(row + 7).xy;
    return uv * K(row + 8).xy * K(row + 9).xy + K(row).xy;
}

// The noise on the surface itself by which the stars twinkle.
[ForceInline]
float CardTwinkle<let kMap : int>(OwAt at, int row)
{
    let uv = K(row).xy * at.time * K(row + 1).xy + at.uv0;
    return M<kMap>(uv * K(row + 2).xy + K(row + 3).xy).x;
}

struct CardSky
{
    float near;  // Two streams of one colour,
    float far;   // two of another,
    float stars; // and what twinkles over them.

    // From row @p row on: two factors of each colour, the power of both, and the stars' own.
    float3 Color(int row)
    {
        let streams = near * K(row).xyz * K(row + 1).xyz + far * K(row + 2).xyz * K(row + 3).xyz;
        return Power(streams, K(row + 4).xyz) + stars * K(row + 5).xyz;
    }

    // Over a look where map 4 says, in colour from row @p colorRow on and in glow from
    // @p glowRow. Both get weaker with the height on the thing by a power, which every
    // material has at 0, so that is left out.
    void Cover(float there, int colorRow, int glowRow, inout GearLook g)
    {
        let color = Color(colorRow + 3) + K(colorRow + 9).xyz +
                    there * K(colorRow).xyz * K(colorRow + 1).xyz * K(colorRow + 2).xyz;
        let share = saturate(there * K(colorRow + 10).xyz * K(colorRow + 11).xyz);
        g.color = lerp(g.color, color, share);
        let glow = Color(glowRow + 1).x + K(glowRow + 7).x + there * K(glowRow).x;
        g.glow = lerp(g.glow, glow, saturate(there * K(glowRow + 8).x * K(glowRow + 9).x));
    }
}

// Whether map @p kCut has nothing here. Two streams push the place it is looked up at.
[ForceInline]
bool CardCut<let kCut : int, let kPush : int, let kOther : int>(OwAt at, int row)
{
    let push = M<kPush>(at.Moved(at.uv0, row + 3, row + 4) + K(row + 5).xy).x +
               M<kOther>(at.Moved(at.uv0, row, row + 1) + K(row + 2).xy).x;
    let uv = (push - K(row + 9).xy) * K(row + 10).xy + at.Moved(at.uv0, row + 6, row + 7) + K(row + 8).xy;
    return M<kCut>(uv).x < 0.001;
}

// Sigma's spheres and what he wears with them. How its tints lie on it is past the rows a
// graph has: the first adds 1 to its weight, the second has no colour but makes a cloth.
// @program 0610ab7fc06274a3
// @maps 0 1 2 3 4 7 9 11 15 6 18
struct OwSigmaCardStreams : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static const float3 kClothSheen = float3(0.10462, 0.89627, 0.0);
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (CardCut<6, 10, 7>(at, 64))
            discard;
        var g = GearMaps<2, 3>(at, 103);
        let plated = M<5>(at.uv0).x * Live(1);
        GearPatterns<9>(at, K(104), 105, 1.0 - plated, g);
        PlateBlack(plated, g);
        let tints = M<4>(at.uv0).xy;
        let fade = g.facing > 0.0 ? pow(g.facing, K(129).w * g.gloss) : 0.0;
        g.color = lerp(g.color, K(129).xyz, tints.x * g.bare * saturate(1.0 - fade));
        if (tints.y * g.bare >= 0.5)
        {
            g.gloss = lerp(g.gloss, 0.49 * g.gloss, g.bare);
            g.cloth = true;
            g.wraps = true;
            g.sheen = saturate(g.reflectance * kClothSheen);
        }

        CardSky sky;
        sky.near = CardStream<7>(at, 44) * CardStream<7>(at, 54);
        sky.far = CardStream<7>(at, 24) * CardStream<7>(at, 34);
        let one = CardStarsUv(at, 4);
        let other = CardStarsUv(at, 14);
        sky.stars = (M<8>(float2(one.x, Turned(one.y))).x + M<8>(float2(other.x, Turned(other.y))).x) *
                    CardTwinkle<7>(at, 0);
        sky.Cover(tints.x, 88, 75, g);
        g.glow *= Live(0);
        g.Draw(o);
    }
}

// The same over a glitter, and never cut. Its plating, which is off at rest, is left out for
// want of a map.
// @program 0610c99b45c53bb4
// @maps 0 1 2 3 4 6 9 10 11 12 13 14 15
struct OwGlitterCardStreams : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 93);
        GearPatterns<5>(at, K(94), 95, 1.0, g);
        let tints = M<4>(at.uv0).xy;
        g.Tints(tints, 119);
        GlitterWhere<6, 10>(at, 130, M<9>(at.uv0).x, float3(1.0, 0.56471, 0.77582), float2(400.0, 1.0), g);

        CardSky sky;
        sky.near = CardStream<12>(at, 44) * CardStream<12>(at, 54);
        sky.far = CardStream<12>(at, 24) * CardStream<12>(at, 34);
        let one = CardStarsUv(at, 4);
        let other = CardStarsUv(at, 14);
        sky.stars = (M<11>(float2(one.x, Turned(one.y))).x + M<11>(float2(other.x, Turned(other.y))).x) *
                    CardTwinkle<12>(at, 0);
        sky.Cover(tints.x, 78, 64, g);
        g.glow *= Live(0);
        g.Draw(o);
    }
}

// Venture's excavator. The streams are seen at its edges alone, in a colour that goes by the
// angle, and weaken with the height on it. Two more streams have the colour 0.
// @program 0610c0363f9d326a
// @maps 0 1 2 3 4 5 8 10 12 16 19 7
struct OwVentureCardStreams : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (CardCut<7, 10, 8>(at, 65))
            discard;
        var g = GearMaps<2, 3>(at, 100);
        let plated = M<6>(at.uv0).x * Live(1);
        GearPatterns<11>(at, K(101), 102, 1.0 - plated, g);
        PlateBlack(plated, g);
        let tints = M<4>(at.uv0).xy;
        g.Tints(tints, 126);

        CardSky sky;
        sky.near = CardStream<8>(at, 45) * CardStream<8>(at, 55);
        sky.far = 0.0;
        let one = CardStarsUv(at, 5);
        let other = CardStarsUv(at, 15);
        sky.stars = (M<9>(float2(Turned(one.x), one.y)).x + M<9>(float2(other.x, Turned(other.y))).x) *
                    CardTwinkle<8>(at, 1);

        let edge = Curve<5>(at.Facing(K(0).xyz), 0.25).xy;
        let hue = Curve<5>(edge.x, 0.75).xyz;
        let there = tints.x * edge.y;
        let height = at.place.y;
        let color = sky.Color(90) + tints.x * K(87).xyz * K(88).xyz * K(89).xyz + hue;
        g.color = lerp(g.color, color, saturate(Power(height + K(97).xyz, K(98).xyz) * there * K(96).xyz));
        let glow = sky.Color(77).x + tints.x * K(76).x + hue.x;
        g.glow = lerp(g.glow, glow, saturate(Power(height + K(84).x, K(85).x) * there * K(83).x));
        g.glow *= Live(0);
        g.Draw(o);
    }
}

// ---- Not gear --------------------------------------------------------------------------------

// A ball whose lamps beat, in the colour of the team that has it.
// @program 0610b4926069bde3
struct OwBeatingBall : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 5);
        let beat = Curve<4>(fmod(K(0).x * at.time, K(0).x), 0.5).x;
        let light = beat * lerp(K(1).xyz, K(2).xyz, Live(0));
        g.color = lerp(g.color, light, saturate(g.lamp * K(4).xyz));
        g.Draw(o);
    }
}

// Floors and walls with a finer picture and bump all over.
// @program 06108c0c9616d877
struct OwFinerSurface : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawFiner(at, 0, o);
    }
}
