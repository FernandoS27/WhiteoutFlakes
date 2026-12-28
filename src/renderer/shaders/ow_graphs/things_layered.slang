// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: things and suits with layers under their surface: space
// that is seen into, floors and railings with pictures below the pane, balls, lanterns, blocks.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.mixed_gear;
import ow_graphs.ow_graph;
import ow_graphs.plain_by_state;
import ow_inputs;

// ---- Space inside --------------------------------------------------------------------------
//
// Sigma's suit, a ring, dice and more are full of space. Clouds and stars lie on cards that go
// through where the thing stands and face the eye, so they keep still as it turns. The clouds are
// two looks at one picture, as bright as a third that drifts over the surface; the stars, near and
// far, are two looks each and shine where both do. A map says where any of it is seen, mostly
// toward the edge, and it may begin some way up.
//
// The game knows where the thing is. Ours is where the model stands.

// Where the look through the point meets a card, whose rows are a point of it, twice the way it
// faces, its middle and its scale.
float2 CosmosCard(OwAt at, int row)
{
    let toThing = OwGameView((-at.place).zxy);
    let far = dot(K(row + 1).xyz, toThing + K(row).xyz) / dot(K(row + 2).xyz, -at.v);
    return (-at.v.xy * far - toThing.xy - K(row + 3).xy) * K(row + 4).xy;
}

// An offset, the card, two rows of speed and two of scale.
float2 CosmosCloudsUv(OwAt at, int row)
{
    let moved = CosmosCard(at, row + 1) + K(row + 6).xy * at.time * K(row + 7).xy;
    return moved * K(row + 8).xy * K(row + 9).xy + K(row).xy;
}

// Two rows of scale, three of speed, and the card.
float2 CosmosStarsUv(OwAt at, int row)
{
    let moved = CosmosCard(at, row + 5) + K(row + 2).xy * at.time * K(row + 3).xy * K(row + 4).xy;
    return moved * K(row).xy * K(row + 1).xy;
}

struct Cosmos
{
    float clouds;
    float near; // The near stars
    float far;  // and the far ones.
    float3 rim; // What it is where there is neither.
    float mask;
    float seen; // The mask, and how far toward the edge it is.

    // How bright it is, by seven rows: the mask, each kind of stars twice, how they add up, and
    // the clouds.
    float Glow(int row)
    {
        let stars = near * K(row + 1).x * K(row + 2).x + far * K(row + 3).x * K(row + 4).x;
        return rim.x + mask * K(row).x + Power(stars, K(row + 5).x) + clouds * K(row + 6).x;
    }

    // Its colour, by as many, but three for the mask.
    float3 Color(int row)
    {
        let stars = near * K(row + 3).xyz * K(row + 4).xyz + far * K(row + 5).xyz * K(row + 6).xyz;
        let ground = mask * K(row).xyz * K(row + 1).xyz * K(row + 2).xyz;
        return rim + ground + Power(stars, K(row + 7).xyz) + clouds * K(row + 8).xyz;
    }

    // How much of it there is so far up the thing.
    float3 Share(OwAt at, int row)
    {
        return saturate(seen * K(row).xyz * Power(at.place.y + K(row + 1).xyz, K(row + 2).xyz));
    }
}

// The clouds' two cards and the map that drifts, whose four rows are before them. Their picture is
// turned over at every other repeat along V; @p mixed says that of the first it is along U.
[ForceInline]
float CosmosClouds<let kDrift : int, let kClouds : int>(OwAt at, int row, bool mixed)
{
    let one = CosmosCloudsUv(at, row + 4);
    let other = CosmosCloudsUv(at, row + 14);
    let turned = mixed ? float2(Turned(one.x), one.y) : float2(one.x, Turned(one.y));
    let both = M<kClouds>(turned).x + M<kClouds>(float2(other.x, Turned(other.y))).x;
    let drift = at.time * K(row).xy * K(row + 1).xy + at.uv0;
    return both * M<kDrift>(drift * K(row + 2).xy + K(row + 3).xy).x;
}

// All of it, by 64 rows from @p row on.
[ForceInline]
Cosmos LookIntoCosmos<let kDrift : int, let kClouds : int, let kNear : int, let kFar : int>(
    OwAt at, float mask, int row)
{
    Cosmos c;
    c.clouds = CosmosClouds<kDrift, kClouds>(at, row, false);
    c.far = M<kFar>(CosmosStarsUv(at, row + 24)).x * M<kFar>(CosmosStarsUv(at, row + 34)).x;
    c.near = M<kNear>(CosmosStarsUv(at, row + 44)).x * M<kNear>(CosmosStarsUv(at, row + 54)).x;
    c.rim = float3(0.0, 0.0, 0.0);
    c.mask = mask;
    c.seen = mask;
    return c;
}

// Two curves by the angle: how much is seen, and the colour of the rim.
[ForceInline]
void CosmosRim<let kCurves : int>(OwAt at, inout Cosmos c)
{
    let edge = Curve<kCurves>(at.Facing(K(0).xyz), 0.25).xy;
    c.rim = Curve<kCurves>(edge.x, 0.75).xyz;
    c.seen = c.mask * edge.y;
}

// Where the picture of its torn edge is looked up, which two noises stir. The edge glows, and past
// it the thing is gone.
[ForceInline]
float2 CosmosTornUv<let kOne : int, let kOther : int>(OwAt at, int row)
{
    let one = M<kOne>(at.Moved(at.uv0, row, row + 1) + K(row + 2).xy).x;
    let other = M<kOther>(at.Moved(at.uv0, row + 3, row + 4) + K(row + 5).xy).x;
    return at.Moved(at.uv0, row + 6, row + 7) + K(row + 8).xy +
           (one + other - K(row + 9).xy) * K(row + 10).xy;
}

// The plain surface under it. No lamps: every material has them at 0.
void DrawCosmosSurface(OwAt at, int row, inout OwDrawn o)
{
    let uv = PlainUv(at, row);
    let packed = M<3>(uv);
    o.normal = at.Bend(Bump(M<2>(uv)));
    o.color = M<1>(uv).xyz;
    o.reflectance = packed.x;
    o.gloss = OwGloss(packed.xyz);
    o.occlusion = M<0>(PlainStill(at, row)).x;
}

// A flat ring.
// @program 06109dcc3db8e3ab
// @maps 0 1 3 4 5 7 8 9 11 13 16 17 18
struct OwCosmosRing : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let tornUv = CosmosTornUv<12, 11>(at, 77);
        let torn = M<10>(tornUv).x;
        if (MClampV<5>(tornUv).x < 0.001)
            discard;
        var c = LookIntoCosmos<7, 9, 7, 8>(at, M<6>(at.uv0).x, 1);
        CosmosRim<4>(at, c);
        DrawCosmosSurface(at, 101, o);
        o.color = lerp(o.color, c.Color(65), c.Share(at, 74));
        o.glow = c.Glow(88) * c.Share(at, 95).x * Live(0) + torn * K(98).x;
    }
}

// Sigma, the ring's numbers in another order.
// @program 06109566ff6f988b
// @maps 0 1 3 4 5 7 8 9 11 13 16 17
struct OwCosmosSigma : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let tornUv = CosmosTornUv<8, 11>(at, 65);
        let torn = M<10>(tornUv).x;
        if (MClampV<5>(tornUv).x < 0.001)
            discard;
        var c = LookIntoCosmos<8, 9, 7, 8>(at, M<6>(at.uv0).x, 1);
        CosmosRim<4>(at, c);
        DrawCosmosSurface(at, 100, o);
        o.color = lerp(o.color, c.Color(87), c.Share(at, 96));
        o.glow = c.Glow(76) * c.Share(at, 83).x * Live(0) + torn * K(86).x;
    }
}

// One of the tints of gear whose last rows are past the 132 a graph has: @p least is what is added
// to its weight. It makes no glow, and no cloth.
void CosmosTint(float mask, int row, float least, inout GearLook g)
{
    let power = K(row).w;
    let fade = g.facing > 0.0 ? pow(g.facing, abs(power) * g.gloss) : 0.0;
    g.color = lerp(g.color, K(row).xyz, mask * saturate(least - sign(power) * fade));
}

// Orisa's sheep has clouds alone, its stars are at 0. Its torn edge does not glow.
// @program 0610c12472c1476e
// @maps 0 1 2 3 4 5 6 8 9 14 16 7 17
struct OwCosmosSheep : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let cut = M<2>(GearUv(at, K(100).w)).x;
        let torn = M<7>(CosmosTornUv<10, 12>(at, 65)).x;
        if (cut < 0.5 || torn < 0.001)
            discard;
        var g = GearMaps<3, 4>(at, 100);
        GearPatterns<11>(at, float4(K(101).yzw, K(102).x), 103, 1.0, g);
        let tints = M<5>(at.uv0).xy;
        g.Tint(tints.x, 127, 129, 131);
        CosmosTint(tints.y, 128, 1.0, g);

        Cosmos c;
        c.clouds = CosmosClouds<10, 9>(at, 1, true);
        c.near = 0.0;
        c.far = 0.0;
        c.mask = M<8>(at.uv0).x;
        CosmosRim<6>(at, c);
        g.color = lerp(g.color, c.Color(87), c.Share(at, 96));
        g.glow = lerp(g.glow, c.Glow(76), c.Share(at, 83).x) * Live(0);
        g.Draw(o);
    }
}

// Dice with twenty sides. Its space has one colour all over, and a curve says how much is seen.
// @program 0610a7d0921a0957
// @maps 0 1 2 3 4 5 6 7 8 12 15
struct OwCosmosDice : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let torn = M<6>(CosmosTornUv<8, 10>(at, 65)).x;
        if (torn < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 102);
        g.Tints(M<4>(at.uv0).xy, 103);
        var c = LookIntoCosmos<8, 9, 8, 8>(at, M<7>(at.uv0).x, 1);
        c.seen = c.mask * Curve<5>(at.Facing(K(0).xyz), 0.5).x;
        g.color = lerp(g.color, c.Color(88) + K(97).xyz, c.Share(at, 98));
        g.glow = lerp(g.glow, c.Glow(76) + K(83).x, c.Share(at, 84).x) * Live(0) + torn * K(87).x;
        g.Draw(o);
    }
}

// Sigma's galactic suit, as the dice. The mask of its tint is also that of its space.
// @program 0610df6a75a06405
// @maps 0 1 2 3 4 5 7 9 13 16 6
struct OwCosmosGalacticSuit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let torn = M<6>(CosmosTornUv<7, 9>(at, 65)).x;
        if (torn < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 102);
        GearPatterns<10>(at, K(103), 104, 1.0, g);
        let tints = M<4>(at.uv0).xy;
        CosmosTint(tints.x, 128, 1.0, g);
        CosmosTint(tints.y, 129, 1.0, g);
        var c = LookIntoCosmos<7, 8, 7, 7>(at, tints.x, 1);
        c.seen = c.mask * Curve<5>(at.Facing(K(0).xyz), 0.5).x;
        g.color = lerp(g.color, c.Color(88) + K(97).xyz, c.Share(at, 98));
        g.glow = lerp(g.glow, c.Glow(76) + K(83).x, c.Share(at, 84).x) * Live(0) + torn * K(87).x;
        g.Draw(o);
    }
}

// Glitter on gear, for what lacks a map or a row GearAddGlitter needs: @p there is how much there is by
// the angle, @p spark how bright it glitters, @p sharp how soon that takes over.
void SparksOnGear(float there, float mask, float spark, float3 color, float sharp, float3 shimmer,
                  inout GearLook g)
{
    let share = there * spark * sharp;
    let glitter = lerp(g.color, spark * color, saturate(share));
    g.glow = lerp(g.glow, dot(glitter, float3(1.0, 1.0, 1.0) / 3.0), saturate(share * mask));
    g.color += (shimmer + glitter - g.color) * there;
}

// A suit that also shimmers and glitters, as GearAddGlitter has it. Those numbers are past the rows a
// graph has and are written out, as are those of its second tint, which makes cloth: of its three
// materials, how sharply that tint fades tells which.
// @program 06108b9035a4261c
// @maps 0 1 2 3 4 6 7 8 9 11 13 17 20
struct OwCosmosGlitter : IOwGraph
{
    static const float3 kSheen = float3(0.23074, 0.020289, 0.023153);
    static const float3 kSheenThird = float3(0.22697, 0.03434, 0.03434);
    static const float2 kSparkSpeed = float2(-0.001, 0.0025);
    static const float kSparkScale = 12.0;
    static const float3 kSparkColor = float3(1.0, 0.56471, 0.77582);
    static const float kSparkStrength = 400.0;

    static const bool kLit = true;
    static const bool kDepth = false;

    static void Tint(float2 mask, inout GearLook g)
    {
        CosmosTint(mask.x, 129, 1.0, g);
        CosmosTint(mask.y, 130, K(130).w == 2.0 ? 0.0 : 1.0, g);
        if (mask.y >= 0.5)
        {
            g.gloss = 0.51 + 0.49 * g.gloss;
            g.cloth = true;
            g.wraps = true;
            g.sheen = saturate(g.reflectance * (K(130).w > 2.0 ? kSheenThird : kSheen));
        }
    }

    // There is no map left for the noise that shifts the colours of the shimmer a little, nor for the
    // small patterns: it is taken at its middle.
    static void Glitter(OwAt at, inout GearLook g)
    {
        let curve = saturate(GearRamp<6>(g.facing).x);
        let mask = M<8>(at.uv0).x;
        let spark = M<7>((kSparkSpeed * at.time + at.pos.xy) * kSparkScale).x *
                    M<7>(at.uv0 * kSparkScale).x * kSparkStrength;
        let shimmer = GearRamp<5>(lerp(curve, (0.5 + curve) * curve, 0.2)).xyz;
        SparksOnGear(curve * mask, mask, spark, kSparkColor, 1.0, shimmer, g);
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let torn = M<9>(CosmosTornUv<10, 12>(at, 64)).x;
        if (torn < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 103);
        let tints = M<4>(at.uv0).xy;
        Tint(tints, g);
        Glitter(at, g);
        let c = LookIntoCosmos<10, 11, 10, 10>(at, tints.x, 0);
        g.color = lerp(g.color, c.Color(88), c.Share(at, 99));
        g.glow = lerp(g.glow, c.Glow(75), c.Share(at, 84).x) * Live(0) + torn * K(87).x;
        g.Draw(o);
    }
}

// ---- A night on a dress ----------------------------------------------------------------------

// A light toward the edge or away from it, where there are stars.
float3 NightRim(OwAt at, float3 normal, float stars, int row)
{
    return Power(K(row).xyz - GearFacing(at, normal, row + 1), K(row + 2).xyz) * stars * K(row + 3).xyz;
}

// What lies between two of them, the second of which begins four rows on.
float3 NightBetween(OwAt at, float3 normal, float stars, int row)
{
    return saturate(saturate(NightRim(at, normal, stars, row)) -
                    saturate(NightRim(at, normal, stars, row + 4)));
}

// Widowmaker's body when the game lights it up: one picture of stars on a card as those above, a ring
// around them, a band that grows along the UVs, and lines that glow. It shimmers besides; its glitter
// every material has at 0.
// @program 0610901ee55a3ee6
// @maps 0 1 2 3 4 6 7 8 9 13 14 15 5
struct OwWidowmakerNight : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 72);
        GearPatterns<12>(at, K(73), 74, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 98);
        GearAddShimmer<5>(at, 104, g);

        let stars = M<11>(at.time * K(11).xy + CosmosCard(at, 5) * K(10).xy).x;
        let parts = M<7>(at.uv0).xy;
        let trim = M<9>(at.uv0).x * saturate(NightRim(at, g.normal, stars, 12).x);
        g.color += trim * K(18).xyz;

        let plain = saturate(stars) * K(16).xyz + K(17).xyz +
                    NightRim(at, g.normal, stars, 48) * parts.x * K(52).xyz;
        let ring = parts.x * lerp(K(61).xyz, K(62).xyz, stars) * NightBetween(at, g.normal, stars, 53);
        let sky = lerp(plain, ring, NightBetween(at, g.normal, stars, 63));

        let along = (Power(at.uv0.x, K(40).xyz) * at.uv0.y - K(41).xyz) /
                    max(K(42).xyz - K(43).xyz, K(44).xyz);
        let band = Power(NightRim(at, g.normal, stars, 35) * K(34).xyz, K(39).xyz) *
                   (saturate(along) * (K(45).xyz - K(46).xyz) + K(47).xyz);
        let lines = Power(M<10>(at.uv0).x, K(30).xyz) * K(31).xyz * K(32).xyz;
        g.color += (lines + band * parts.y + (sky - g.color) * parts.x) * Live(0);
        g.glow += (NightRim(at, g.normal, stars, 19).x + stars) * parts.x * Live(0) * K(23).x;
        g.Draw(o);
    }
}

// ---- Below the pane --------------------------------------------------------------------------

// A dance floor. Two pictures lie at their depths under the tiles, and light up more as the game
// says; one of the lights flashes with a noise that jumps a few times a second.
// @program 0610a5b679534424
struct OwFloorFlashing : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static float2 Below(OwAt at, float3 bump, int row)
    {
        let aside = at.Aside() * float2(1.0, K(26).x);
        return (bump.xy * K(row).xy + aside) * K(row + 1).xy * K(row + 2).xy;
    }

    // Of what is not covered by the tiles' own picture, by the angle.
    static float Shine(OwAt at, float covered, float deep, float upper, int row)
    {
        let faced = saturate(Power(at.Facing(K(row).xyz), K(row + 1).x));
        let level = lerp(deep * K(row + 3).x, upper * K(row + 4).x, upper);
        return faced * (K(row + 2).x - covered) * level * K(row + 5).x *
               max(K(row + 6).x * Live(0), K(row + 7).x);
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Pick(34, 35) * K(36).xy;
        let bump = Bump(M<8>(uv));
        let packed = M<7>(uv);
        let tiles = M<11>(uv);
        let upper = M<1>((at.Pick(23, 24) + K(25).xy) * K(22).xy + Below(at, bump, 19));
        let deep = M<12>((at.Pick(31, 32) + K(33).xy) * K(30).xy + Below(at, bump, 27));
        let litUv = (K(6).xy + at.Pick(4, 5)) * K(3).xy + Below(at, bump, 0);
        let lit = M<10>(lerp(litUv, at.Pick(7, 8), Ge(K(9), K(10)).xy) * K(11).xy).x;
        let jump = float2(ceil(at.time * K(15).x * K(16).x) / K(17).x,
                          ceil(at.time * K(12).x * K(13).x) / K(14).x);
        let flash = M<9>(jump + K(18).xy * at.uv1).x * K(37).x;

        let faced = saturate(Power(at.Facing(K(54).xyz), K(55).xyz));
        o.normal = at.Bend(bump);
        o.color = lerp(tiles.xyz, lerp(deep.xyz, upper.xyz, upper.w), faced * (K(56).xyz - tiles.w));
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<0>(at.uv1).x;
        o.glow = lit * (Shine(at, tiles.w, deep.x, upper.w, 46) +
                        Shine(at, tiles.w, deep.x, upper.w, 38) * flash);
    }
}

// A railing of two panes with pictures behind each other, and its frame before them, which is dark
// from the side. A map says which of the panes it is.
// @program 0610c4225b3dd375
struct OwRailingPanes : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static float2 Behind(OwAt at, float3 bump, int row)
    {
        return K(row + 4).xy * at.uv0 +
               (at.Aside() + bump.xy * K(row + 1).xy) * K(row).xy * K(row + 2).xy * K(row + 3).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<9>(at.uv0));
        let backUv = Behind(at, bump, 8);
        let middleUv = Behind(at, bump, 3);
        let second = M<1>(at.uv0).x;
        let back = lerp(M<11>(backUv).xyz, M<12>(backUv).xyz, second);
        let middle = lerp(M<2>(middleUv), M<3>(middleUv), second);
        let frame = M<8>(at.uv0);
        let packed = M<7>(at.uv0);
        let faced = Power(saturate(at.Facing(K(1).xyz)), K(2).xyz);
        o.normal = at.Bend(bump);
        o.color = lerp(lerp(back, middle.xyz, middle.w), frame.xyz, 1.0 - (1.0 - frame.w) * faced);
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<0>(at.uv1).x;
        o.glow = M<10>(K(0).xy * at.uv0).x * K(13).x;
    }
}

// ---- Balls -----------------------------------------------------------------------------------

// Its lamps shine through a black ball, more of them where it faces the eye, as the game says.
// @program 0610a2da4d1cdd33
struct OwBallColoredLights : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let lamps = PlainGlow(at, 2);
        DrawOrdinary(at, 2, PlainStill(at, 2), o);
        o.color = M<1>(PlainUv(at, 2)).xyz + Curve<5>(at.Facing(K(0).xyz), 0.5).x * lamps * Live(0);
        o.glow = lamps * (K(1).x + Live(0));
    }
}

// Where the stripes of a ball are not, it has worn spots: a picture in grey or colour that fades
// around a point of the third UV set, and is dull there.
// @program 0610d5da14a968fe
struct OwBallStriped : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // How worn it is: more by one picture, less by a curve of its coarser copy.
    static float3 Worn(float fine, float coarse, int row)
    {
        return Power(fine, K(row).xyz) - Power(coarse, K(row + 1).xyz);
    }

    static float3 Plain(float stripes, int row)
    {
        return Ge(stripes.xxxx, K(row)).xyz;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 39);
        GearPatterns<6>(at, K(40), 41, 1.0 - GearPlated<7>(at, 65), g);
        GearPlate<7, 8>(at, 65, g);
        let stripes = M<12>(at.uv0).x;
        let rim = Curve<4>(at.Facing(K(6).xyz), 0.75).xyz;
        g.color = lerp(g.color, K(29).xyz, Plain(stripes, 30) * rim);
        g.glow += Plain(stripes, 7).x * rim.x * K(8).x;

        let fine = M<11>(K(1).xy * at.uv2).x;
        let coarse = Curve<4>(M<11>(K(0).xy * at.uv2).x, 0.25).x;
        let away = smoothstep(K(2).y, K(2).x, length(K(1).xy - at.uv2));
        let level = Curve<4>(Power(M<10>(K(4).xy * at.uv2).x, K(5).x), 0.25).y;
        let picture = MMirror<9>(K(3).xy * at.uv2).xyz;
        let spots = K(33).xyz + level * lerp(dot(picture, K(31).xyz).xxx, picture, K(32).xyz);

        g.color = lerp(g.color, spots, Plain(stripes, 37) * (K(34).xyz - away) * Worn(fine, coarse, 35));
        g.glow = lerp(g.glow, level * K(9).x,
                      Plain(stripes, 13).x * (K(10).x - away) * Worn(fine, coarse, 11).x);
        g.normal = lerp(g.normal, K(14).xyz,
                        Plain(stripes, 18) * (K(15).xyz - away) * Worn(fine, coarse, 16));
        g.gloss = lerp(g.gloss, K(19).x,
                       saturate(Plain(stripes, 23).x * K(22).x * Worn(fine, coarse, 20).x));
        g.reflectance = lerp(g.reflectance, K(24).x,
                             saturate(Plain(stripes, 28).x * K(27).x * Worn(fine, coarse, 25).x));
        g.Draw(o);
    }
}

// ---- With the maps of gear -------------------------------------------------------------------

// Its lamps beat, in a colour the game changes along a curve, and it burns away.
// @program 0610c7c725fb34ee
struct OwPyramidBeating : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (saturate(M<5>(K(1).xy * at.uv0).x - Live(3)) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 3);
        HeroEdges(M<6>(at.uv0).xy, 4, g);
        g.glow *= Curve<4>(fmod(K(0).x * at.time, K(0).x), 0.5).x;
        g.color = lerp(g.color, Curve<4>(Live(0), 0.5).yzw, saturate(g.glow));
        g.Draw(o);
    }
}

// Paper lanterns: what is lit is in the first UV set, and how the light falls on it in the second.
// @program 061090c0e9f590b7
struct OwPaperLanterns : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 2);
        HeroEdges(M<6>(at.uv0).xy, 3, g);
        g.glow = M<5>(at.uv1).x * M<4>(at.uv0).x * K(0).x;
        g.Draw(o);
    }
}

// A block of Junkrat's, whose lamps take one of two colours and leave the rest dark.
// @program 06109ab62caefaab
struct OwJunkratBlockOfTwo : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 6);
        HeroEdges(M<5>(at.uv0).xy, 7, g);
        let past = saturate(g.glow) - K(0).x;
        let light = lerp(past * K(2).xyz + K(3).xyz, past * K(0).yzw + K(1).xyz, Live(0));
        g.color = g.color * abs(K(4).xyz - saturate(g.glow * K(5).xyz)) + light;
        g.glow *= Curve<4>(0.0, 0.5).x;
        g.Draw(o);
    }
}
