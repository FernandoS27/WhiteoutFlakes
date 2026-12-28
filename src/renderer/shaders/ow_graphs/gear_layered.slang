// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: ordinary gear with several layers on top: what glitters
// at festivals, reliefs that are looked into, swords and orbs with light of their own.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.heroes_d_g;
import ow_graphs.mixed_gear;
import ow_graphs.ow_graph;
import ow_graphs.worn_effects;
import ow_graphs.worn_glitter;
import ow_graphs.worn_lamps;
import ow_inputs;
import ow_light;
import ow_patterns;

// ---- Shared -----------------------------------------------------------------------------------

// GearAddShimmer where the map that says how much of it there is, @p kMask, and the noise do not
// lie after the colours and their curve. Nothing plated shimmers.
[ForceInline]
void LayeredShimmer<let kColors : int, let kMask : int, let kNoise : int>(OwAt at, int row, inout GearLook g)
{
    let curve = saturate(GearRamp<kColors + 1>(g.facing).x);
    g.color += GearShimmer<kColors, kNoise>(at, curve, row) * curve * M<kMask>(at.uv0).x * g.bare;
}

// WornGlitter, of which the same is true. What glitters is the map after the curve.
[ForceInline]
void LayeredGlitter<let kColors : int, let kMask : int, let kNoise : int>(OwAt at, int row, inout GearLook g)
{
    let curve = saturate(GearRamp<kColors + 1>(g.facing).x);
    let mask = M<kMask>(at.uv0).x;
    let there = curve * mask;
    let still = M<kColors + 2>(K(row + 1).zw * at.uv0).x;
    let other = M<kColors + 2>((K(row + 1).xy * at.time + at.pos.xy) * K(row + 1).zw).x;
    let spark = still * other * K(row + 3).x;
    let sharp = there * spark * K(row + 3).y;
    let glitter = lerp(g.color, spark * K(row + 2).xyz, saturate(sharp));
    let level = dot(glitter, float3(1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0));
    g.glow = lerp(g.glow, level, saturate(sharp * mask) * g.bare);
    g.color += (GearShimmer<kColors, kNoise>(at, curve, row) + glitter - g.color) * there * g.bare;
}

// GearPlate where no material has streaks on the metal, whose map is left out.
[ForceInline]
void PlateLayered<let kMask : int>(OwAt at, int row, inout GearLook g)
{
    GearPlate<kMask, kMask>(at, row, g);
}

// GearLook.Tint by numbers that no rows have as they are.
void LayeredTint(float mask, float4 tint, float4 sheen, float4 how, inout GearLook g)
{
    let there = mask * g.bare;
    let fade = g.facing > 0.0 ? pow(g.facing, abs(tint.w) * g.gloss) : 0.0;
    let share = there * saturate(how.y - sign(tint.w) * fade);
    g.color = lerp(g.color, tint.xyz, share);
    g.glow = lerp(g.glow, max(g.glow, how.x), share);
    if (asint(how.w) != 0 && there >= 0.5)
    {
        g.gloss = lerp(g.gloss, 0.51 * saturate(how.z) + 0.49 * g.gloss, g.bare);
        g.cloth = true;
        g.wraps = sheen.w > 0.0;
        g.sheen = saturate(g.reflectance * sheen.xyz);
    }
}

// ---- Festivals --------------------------------------------------------------------------------

// Ashe, on whose clothes a light runs in a curve's colours. There is no room left for the map of
// her small patterns.
// @program 0610c7d0523dfc4a
// @maps 0 1 2 3 4 5 6 8 9 10 11 12 13
struct OwAsheFestival : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(6).w)).x < 0.5 || M<12>(K(3).xy * at.uv0).x - Live(0) < 0.001)
            discard;
        var g = GearMaps<3, 4>(at, 6);
        g.Tints(M<5>(at.uv0).xy, 33);
        GearAddGlitter<7>(at, 39, g);
        let light = Curve<6>(GearRunningAlong(at), 0.5).xyz;
        g.color += M<1>(GearRunningUv(at)).x * g.glow * K(4).xyz * light;
        g.Draw(o);
    }
}

// Juno, whose running light a noise also makes stronger and weaker.
// @program 0610d0e8331531f1
// @maps 0 1 2 3 4 5 7 8 9 10 11 12 6
struct OwJunoFestival : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<11>(K(4).xy * at.uv0).x - Live(0) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 11);
        GearPatterns<12>(at, K(12), 13, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 37);
        GearAddGlitter<6>(at, 43, g);
        let noise = DragonNoise(float2(K(0).x, K(3).x * at.time));
        let strength = (K(7).xyz - K(8).xyz) * (noise * K(6).xyz + K(5).xyz) + K(9).xyz;
        let light = Curve<5>(GearRunningAlong(at), 0.5).xyz;
        g.color += strength * g.glow * M<1>(GearRunningUv(at)).x * light;
        g.Draw(o);
    }
}

// Her mediblaster, whose lamps have two colours besides.
// @program 0610eb2166335970
struct OwJunoFestivalBlaster : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 2);
        GearPatterns<5>(at, K(3), 4, 1.0 - GearPlated<6>(at, 28), g);
        GearPlate<6, 7>(at, 28, g);
        WornGlitter<8, 12>(at, 33, g);
        JunoLamps(g);
        g.Draw(o);
    }
}

// Mercy, cut at the edges of her feathers.
// @program 0610df2f64811bfa
struct OwMercyFestival : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(0).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 0);
        GearPatterns<6>(at, float4(K(1).yzw, K(2).x), 3, 1.0, g);
        g.Tints(M<5>(at.uv0).xy, 27);
        GearAddGlitter<7>(at, 33, g);
        g.Draw(o);
    }
}

// Lamps that show in the sun, less so toward the edge, and never while a number is 0. In the shade
// the game has another light at their place; a graph takes all as sunlit, and its map is left out.
// @program 0610f52f956035e5
// @maps 0 1 2 3 4 5 6 7 8 10 12 13
struct OwGlitterSunlitLamps : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(14).w)).x < 0.5 || M<11>(K(5).xy * at.uv0).x - Live(1) < 0.001)
            discard;
        var g = GearMaps<3, 4>(at, 14);
        g.Tints(M<5>(at.uv0).xy, 16);
        LayeredGlitter<6, 5, 9>(at, 22, g);
        let noise = M<10>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        g.color *= Live(0);
        g.glow *= (noise + K(11).x - GearFacing(at, g.normal, 12)) * g.lamp;
        g.Draw(o);
    }
}

// ---- Freja's hearts ---------------------------------------------------------------------------

// Where they are on the second UV set, in one state of hers and in the other, and when each of them
// begins to beat.
struct FrejaHearts
{
    float there;
    float band;   // Of the hearts, what a second map has.
    float begins;

    // From row @p row on what it beats around, how fast, from where, how far, the middle, and which
    // of the hearts do.
    float3 Beat(OwAt at, int row)
    {
        let turn = (begins + at.time) * K(row + 1).xyz - K(row + 2).xyz;
        let wave = sin(turn) * K(row + 3).xyz + K(row + 4).xyz;
        return K(row).xyz - select(begins >= K(row + 5).xyz, wave, float3(0.0, 0.0, 0.0));
    }

    // Darkens the clothes but for what glows, and lays @p light over them where the band is.
    void Over(OwAt at, float3 light, float3 share, inout GearLook g)
    {
        let lit = saturate(g.glow);
        let beating = K(24).xyz - lit * (K(25).xyz - Beat(at, 26) * Beat(at, 32));
        g.color = lerp(g.color * lerp(K(22).xyz, K(23).xyz, beating), light, band * share);
        let strength = Beat(at, 8).x * Beat(at, 14).x * (K(7).x - K(6).x) + K(6).x;
        g.glow = lit * g.glow * strength + band * K(5).x * (K(4).x * Live(0) + K(3).x) +
                 there * (K(21).x * Live(0) + K(20).x);
    }
}

FrejaHearts FrejaHeartsAt(OwAt at)
{
    let parts = M<12>(at.uv1).xyz;
    FrejaHearts h;
    h.there = lerp(parts.x, parts.y, Live(0));
    h.band = M<11>(at.uv1 * K(1).xy + K(2).xy).x * h.there * h.there;
    h.begins = parts.z;
    return h;
}

// In both there is no room for the map of the small patterns.
// @program 0610e63cbcb4beda
// @maps 0 1 2 3 4 5 7 8 9 10 11 12 13
struct OwFrejaMadeMyNight : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(42).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 42);
        g.Tints(M<5>(at.uv0).xy, 69);
        GearAddGlitter<6>(at, 75, g);
        FrejaHeartsAt(at).Over(at, K(38).xyz, K(40).xyz * Live(0) + K(39).xyz, g);
        g.Draw(o);
    }
}

// @program 0610b176cfe995c2
// @maps 0 1 2 3 5 6 7 9 10 11 13 14 15
struct OwFrejaHeartOfCourage : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.012892, 0.38701, 0.61374);
        var g = GearMaps<2, 3>(at, 41);
        g.Tints(M<5>(at.uv0).xy, 67);
        g.coat = M<4>(at.uv0).x;
        LayeredGlitter<7, 5, 10>(at, 75, g);
        let light = Curve<6>(0.0, 0.25).xyz + Curve<6>(0.0, 0.75).xyz * kDice;
        FrejaHeartsAt(at).Over(at, light, K(39).xyz * Live(0) + K(38).xyz, g);
        g.Draw(o);
    }
}

// ---- What is looked into ----------------------------------------------------------------------

// Gear in a relief, as OwWuyangStaff has it: its rows begin at 1.
[ForceInline]
GearLook LayeredRelief<let kBump : int, let kPacked : int>(OwAt at, WornRelief relief)
{
    return GearInRelief<kBump, kPacked>(at, relief, 0, K(2).y);
}

// Its small patterns, whose rows lie after the relief's.
[ForceInline]
void ReliefPatterns<let kWhich : int>(OwAt at, WornRelief relief, float plated, inout GearLook g)
{
    GearPatternsBy<kWhich>(at, relief.inside, float4(K(5).zw, K(6).xy), 7, 1.0 - plated, g);
}

// The last step: a tint by the height, and a glow of what is high.
void EndRelief(WornRelief relief, inout GearLook g)
{
    TintRelief(relief.height, K(3).xyz, K(4).xyz, K(5).y, g);
    g.glow += smoothstep(0.0, 1.0, relief.height * K(5).x) * K(4).w * g.bare;
}

// D.Mon.
// @program 0610e1cf6aa25d56
struct OwDmonMadeMyNight : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let relief = LookIntoRelief<10>(at, 0.0, 1);
        var g = LayeredRelief<2, 3>(at, relief);
        ReliefPatterns<5>(at, relief, 0.0, g);
        g.Tints(M<4>(relief.inside.uv0).xy, 31);
        GearAddShimmer<6>(at, 37, g);
        EndRelief(relief, g);
        g.Draw(o);
    }
}

// Ashe's dynamite.
// @program 0610916054920c7a
// @maps 0 1 2 3 5 6 8 9 10 12 13 7
struct OwAsheDynamiteRelief : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let relief = LookIntoRelief<10>(at, 0.0, 1);
        var g = LayeredRelief<2, 3>(at, relief);
        ReliefPatterns<11>(at, relief, 0.0, g);
        g.Tint(M<5>(relief.inside.uv0).x, 31, 32, 33);
        g.coat = M<4>(at.uv0).x;
        LayeredGlitter<6, 5, 9>(at, 36, g);
        EndRelief(relief, g);
        g.Draw(o);
    }
}

// Juno.
// @program 061086a00f12d04b
// @maps 0 1 2 3 5 8 10 11 12 13 14 15 7
struct OwJunoFearless : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let plated = GearPlated<5>(at, 31);
        let relief = LookIntoRelief<11>(at, plated, 1);
        var g = LayeredRelief<2, 3>(at, relief);
        ReliefPatterns<12>(at, relief, plated, g);
        PlateLayered<5>(at, 31, g);
        g.coat = M<4>(at.uv0).x;
        WornGlitter<6, 10>(at, 38, g);
        EndRelief(relief, g);
        g.Draw(o);
    }
}

// Domina and her beam gun, all of whose glow doubles while a number is 1.
// @program 0610c5d0ece4e679
// @maps 0 1 2 3 5 6 9 11 12 14 15 8
struct OwDominaRelief : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let plated = GearPlated<6>(at, 37);
        let relief = LookIntoRelief<10>(at, plated, 1);
        var g = LayeredRelief<2, 3>(at, relief);
        ReliefPatterns<11>(at, relief, plated, g);
        PlateLayered<6>(at, 37, g);
        g.Tints(M<5>(relief.inside.uv0).xy, 31);
        g.coat = M<4>(at.uv0).x;
        LayeredShimmer<7, 5, 9>(at, 44, g);
        EndRelief(relief, g);
        g.glow *= 1.0 + Live(0) * g.bare;
        g.Draw(o);
    }
}

// Mercy's staff.
// @program 0610ea61c88f406f
// @maps 0 1 2 3 5 6 9 11 12 13 15 16 8
struct OwMercyFearlessStaff : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let plated = GearPlated<6>(at, 34);
        let relief = LookIntoRelief<11>(at, plated, 1);
        var g = LayeredRelief<2, 3>(at, relief);
        ReliefPatterns<12>(at, relief, plated, g);
        PlateLayered<6>(at, 34, g);
        g.Tint(M<5>(relief.inside.uv0).x, 31, 32, 33);
        g.coat = M<4>(at.uv0).x;
        LayeredGlitter<7, 5, 10>(at, 41, g);
        EndRelief(relief, g);
        g.Draw(o);
    }
}

// Her blaster, which has no small patterns.
// @program 0610fc68047e2f2b
// @maps 0 1 2 3 5 6 8 10 11 12 14 15
struct OwMercyFearlessBlaster : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let plated = GearPlated<6>(at, 9);
        let relief = LookIntoRelief<11>(at, plated, 1);
        var g = LayeredRelief<2, 3>(at, relief);
        PlateLayered<6>(at, 9, g);
        g.Tint(M<5>(relief.inside.uv0).x, 6, 7, 8);
        g.coat = M<4>(at.uv0).x;
        LayeredGlitter<7, 5, 10>(at, 16, g);
        EndRelief(relief, g);
        g.Draw(o);
    }
}

// Roadhog's hook. Where map 4, which the relief is as well, says so the game lights it as something
// that light spreads in; of ours that is ordinary, and what it packs beside the gloss for it is out.
// @program 0610f9ed0419e162
// @maps 0 1 2 3 4 6 9 11 12 13 14 8
struct OwRoadhogHookRelief : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let plated = GearPlated<6>(at, 37);
        let relief = LookIntoRelief<4>(at, plated, 1);
        var g = LayeredRelief<2, 3>(at, relief);
        ReliefPatterns<11>(at, relief, plated, g);
        PlateLayered<6>(at, 37, g);
        g.Tints(M<5>(relief.inside.uv0).xy, 31);
        LayeredShimmer<7, 9, 10>(at, 42, g);
        EndRelief(relief, g);
        // There its colour has the occlusion in it.
        if (M<4>(at.uv0).x * g.bare * K(43).z > 0.0)
        {
            g.color *= g.occlusion;
            g.occlusion = 1.0;
        }
        g.Draw(o);
    }
}

// ---- Vendetta's swords ------------------------------------------------------------------------

// As on OwVendettaSocietySword only plating glows with the streams, and only what is not plated has
// @p light, their colours.
void VendettaBareLight(OwAt at, VendettaLight l, float3 light, inout GearLook g)
{
    g.color = lerp(g.color, l.Over(at, g.color, light), g.bare);
    g.glow = lerp(max(g.glow, l.Glow(at)), g.glow, g.bare);
    g.occlusion *= l.Occlusion(at);
}

// @program 0610a8e9e3861d99
struct OwVendettaPlainSword : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 65);
        GearPlate<7, 8>(at, 72, g);
        g.Tints(M<4>(at.uv0).xy, 66);
        let l = ReadVendettaLight<9>(at, M<12>(VendettaSheenUv(at)).x);
        VendettaBareLight(at, l, VendettaColors<5>(at, l), g);
        g.Draw(o);
    }
}

// ReadVendettaLight where the core is the map of the lamps and has no place after the streams'.
[ForceInline]
VendettaLight VendettaLampLight<let kStreams : int, let kPlace : int>(OwAt at, float sheen)
{
    VendettaLight l;
    let place = M<kPlace>(K(24).xy * at.uv1 + K(25).xy);
    let from = at.uv1 - K(3).xy;
    let turned = float2(from.x * cos(K(11).x * K(12).x + K(10).x * at.time) -
                            sin(K(14).x * K(15).x + K(13).x * at.time) * from.y,
                        sin(K(4).x * at.time + K(5).x * K(6).x) * from.x +
                            cos(K(7).x * at.time + K(8).x * K(9).x) * from.y);
    l.phase = place.x;
    l.there = place.y;
    l.core = M<1>(at.uv0).x;
    let still = (turned + K(16).xy) * K(17).xy + at.time * K(18).xy + K(19).xy;
    l.streams = M<kStreams>(still + l.Swing(at, 21).xy * K(20).xy).x;
    l.sheen = sheen * place.y * Live(1);
    return l;
}

// Her greatsword at the beach, which shimmers besides.
// @program 0610a409cd63cb37
// @maps 0 1 2 3 4 5 7 9 10 12 13 15 16
struct OwVendettaBeachSword : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 65);
        PlateLayered<6>(at, 72, g);
        g.Tints(M<4>(at.uv0).xy, 66);
        LayeredShimmer<7, 4, 9>(at, 77, g);
        let l = VendettaLampLight<10, 11>(at, M<12>(VendettaSheenUv(at)).x);
        let streams = Curve<5>(l.Level(at, 26).x, 0.75).xyz;
        VendettaBareLight(at, l, lerp(streams, Curve<5>(l.sheen, 0.25).xyz, l.core * l.sheen), g);
        g.Draw(o);
    }
}

// ---- Plated, with one thing more --------------------------------------------------------------

// What most weapons and much of a hero's gear are.
// @program 06109643a19b190e
struct OwGearPlatedPlain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPlate<5, 6>(at, 1, g);
        g.Draw(o);
    }
}

// Zenyatta's orbs: their lamps have one end of a curve's colours or, by a number, the other.
[ForceInline]
void ZenyattaLamps<let kCurves : int>(inout GearLook g)
{
    g.color = lerp(g.color, Curve<kCurves>(Live(0), 0.5).xyz, saturate(g.lamp) * g.bare);
}

// @program 0610fd2fbd81c30e
struct OwZenyattaOrb : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPlate<6, 7>(at, 1, g);
        ZenyattaLamps<4>(g);
        g.Draw(o);
    }
}

// The one that glitters, whose lamps the metal hides.
// @program 0610c984ea9b4798
struct OwZenyattaCelestialOrb : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        g.glow *= 1.0 - GearPlated<6>(at, 1);
        GearPlate<6, 7>(at, 1, g);
        WornGlitter<8, 12>(at, 6, g);
        ZenyattaLamps<4>(g);
        g.Draw(o);
    }
}

// Glitter whose lamps, once it is plated, are stronger and beat. What glows on it in the sun's shadow
// alone is left out with its maps: a graph takes all as sunlit.
// @program 0610c56e8ab20a0c
// @maps 0 1 2 3 5 7 9 10 11 12 13 16
struct OwGlitterBeatingLamps : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<11>(K(2).xy * at.uv0).x - Live(2) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 11);
        PlateLayered<5>(at, 12, g);
        g.coat = M<4>(at.uv0).x;
        WornGlitter<6, 10>(at, 19, g);
        let beat = abs(sin(K(6).x * at.time)) * Live(1) * K(7).x;
        let lamps = lerp(K(8).x, K(9).x, Live(0)) * (g.glow + beat * g.glow);
        g.glow += lerp(g.glow, lamps, g.lamp) * (1.0 - g.bare);
        g.Draw(o);
    }
}

// ---- Streams that show toward the edge --------------------------------------------------------

// Where @p stream runs it is of one colour as far as @p edge is lit, and shines by the numbers of
// three rows from @p row on: how it glows, how glossy it is and what it reflects.
void EdgeStream(float stream, float edge, float3 light, int row, inout GearLook g)
{
    let lit = stream * edge;
    g.color = lerp(g.color, light, lit);
    g.reflectance = lerp(g.reflectance, lit * K(row + 2).x, stream);
    g.gloss = lerp(g.gloss, K(row + 1).x, lit);
    g.glow += lit * K(row).x * g.bare;
}

// D.Va by night, and Reinhardt in northern lights.
// @program 0610e1e2ef1b36ef
struct OwDvaNocturna : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<11>(K(11).xy * at.uv0).x - Live(0) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 16);
        GearPatterns<6>(at, K(17), 18, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 42);
        let uv = at.Sets(K(6).z, K(6).y, K(6).x);
        let stream = M<9>(at.time * K(2).xy * K(3).xy + (uv + K(0).xy) * K(1).xy).x * M<7>(uv * K(7).xy).x *
                     M<8>(uv * K(4).xy + at.time * K(5).xy).x * M<10>(at.uv0).y;
        let edge = Curve<5>(GearFacing(at, g.normal, 8), 0.5).x;
        EdgeStream(stream, edge, (edge - K(8).x) * K(9).xyz + K(10).xyz, 12, g);
        g.Draw(o);
    }
}

// Lucio's amplifier of a snow fox, whose lamps have the colours of the song he plays.
// @program 0610d6a213a83bad
struct OwLucioSnowFox : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 13);
        GearPlate<6, 7>(at, 14, g);
        let metal = g.color;
        let song = lerp(Curve<4>(g.glow, 0.75).xyz, Curve<4>(g.glow, 0.25).xyz, Live(0));
        g.color = song + saturate(g.color - g.glow);
        let edge = Curve<4>(GearFacing(at, g.normal, 7), 0.25).w;
        let stream = M<8>(K(6).xy * at.uv0).x * M<9>(at.time * K(5).xy + K(4).xy * at.uv0).x *
                     M<10>((K(0).xy + at.uv0) * K(1).xy + at.time * K(2).xy * K(3).xy).x * M<11>(at.uv0).y;
        EdgeStream(stream, edge, (edge - K(7).x) * K(8).xyz + K(7).xyz, 9, g);
        g.color = lerp(metal, g.color, g.bare);
        g.Draw(o);
    }
}

// ---- Widowmaker -------------------------------------------------------------------------------

// The dyes of her cape are those of WornDyes from row 17 on, but for the kinks of their ramps, which
// are in row 55: rows 49 to 54 have what each dye makes of the two tints.
float3 CapeDye(int i, float3 shades)
{
    let past = shades.x > K(55)[i] ? 3 : 0;
    let offset = K(28 + i + past);
    let slope = K(34 + i + past);
    let ramp = saturate(shades.x * slope.w + offset.w) * slope.xyz + offset.xyz;
    let shaded = lerp(ramp, K(22 + i).xyz, shades.y * K(22 + i).w);
    return lerp(shaded, K(25 + i).xyz, shades.z * K(25 + i).w);
}

void CapeDyes(float3 mask, float3 shades, inout GearLook g)
{
    float2 made = float2(g.gloss, g.reflectance);
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        let factor = K(43 + i) - K(40 + i) * shades.yzyz;
        let share = K(46 + i) * mask[i];
        g.color = lerp(g.color, CapeDye(i, shades), mask[i]);
        made = lerp(made, float2(K(17)[i], K(18)[i]), mask[i] * K(19 + i).xy);
        made *= lerp(float2(1.0, 1.0), factor.xz, share.xz);
        made *= lerp(float2(1.0, 1.0), factor.yw, share.yw);
    }
    g.gloss = made.x;
    g.reflectance = made.y;
}

// Tint @p row of hers, whose colour and sheen are where there are dyes theirs, from row @p dyed on.
void CapeTint(float mask, float3 dyes, int row, int dyed, inout GearLook g)
{
    float3 tint = K(row).xyz;
    float3 sheen = K(row + 2).xyz;
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        tint = lerp(tint, K(dyed + i).xyz, dyes[i]);
        sheen = lerp(sheen, K(dyed + i).xyz, dyes[i]);
    }
    LayeredTint(mask, float4(tint, K(row).w), float4(sheen, K(row + 2).w), K(row + 4), g);
}

// Her cape, where a map has it full of light that streams, stronger toward the edge.
// @program 06108f3be26e04dd
struct OwWidowmakerCape : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 16);
        let dyes = M<7>(at.uv0).xyz;
        CapeDyes(dyes, M<8>(at.uv0).xyz, g);
        GearPatterns<6>(at, K(56), 57, 1.0, g);
        let tints = M<4>(at.uv0).xy;
        CapeTint(tints.x, dyes, 81, 49, g);
        CapeTint(tints.y, dyes, 82, 52, g);

        let there = saturate(M<9>(at.uv0).x);
        let moved = at.time * K(3).xy * K(4).xy * K(5).xy + at.uv0;
        let other = at.time * K(8).xy * K(9).xy * K(10).xy + at.uv0;
        let stream = M<11>(moved * K(1).xy * K(2).xy).x * M<10>(K(6).xy * K(7).xy * other).x;
        let edge = Curve<5>(GearFacing(at, g.normal, 0), 0.5).x;
        let light = (saturate(there * K(11).x + stream + edge) - K(0).x) * K(12).xyz + K(13).xyz;
        g.color = lerp(g.color, light * g.color * K(14).xyz, there);
        g.glow = light.x * lerp(g.glow, 1.0, there);
        g.Draw(o);
    }
}

// Her arms, over which a print and streams appear behind a front that goes round a point of the
// second UV set and which a noise frays; while a number is 1 all is behind it and gone. Two more noises
// move the front a little: there is no room for their maps, and they are taken at their middle.
// @program 0610c3a5b9d90e32
// @maps 0 1 2 3 4 5 6 9 12 13 14 7 8
struct OwWidowmakerArmsPrint : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // How far the second picture is turned, which goes by a number too.
    static float Turn(OwAt at, int row)
    {
        return K(row).x * at.time + lerp(K(row + 1).x, K(row + 2).x, Live(0)) * K(row + 3).x;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let from = at.uv1 - K(44).xy;
        let side = MClamp<7>(IllariTurned(at, from, 10) + K(22).xy).x;
        let turned = float2(from.x * cos(Turn(at, 53)) - from.y * sin(Turn(at, 57)),
                            from.x * sin(Turn(at, 45)) + from.y * cos(Turn(at, 49)));
        let ring = Curve<6>(MClamp<7>(turned + K(61).xy).x, 0.25);
        let far = ring.w - lerp(K(10).x, 0.5, K(2).y);
        let fine = K(23).xy * at.uv1 + at.time * K(24).xy - K(25).xy;
        let noise = M<12>(IllariTurned(at, fine, 26) + K(38).xy).x;
        let reach = saturate(lerp(Curve<6>(far - noise, 0.75).w, far, ring.z)) + Live(1);
        let gone = smoothstep(K(0).x, K(2).z, reach) * (side >= K(71).x ? 1.0 : 0.0);
        if (M<2>(GearUv(at, K(73).w)).x < 0.5 || K(70).x - gone < 0.001)
            discard;

        var g = GearMaps<3, 4>(at, 73);
        GearPatterns<11>(at, float4(K(74).yzw, K(75).x), 76, 1.0, g);
        g.Tints(M<5>(at.uv0).xy, 100);

        let shove = M<10>((at.time * K(5).xy + at.uv0) * K(6).xy).x;
        let shoved = lerp((at.time * K(7).xy + at.uv0) * K(8).xy, shove, K(9).xy);
        let streams = Curve<6>(M<9>(shoved).x, 0.75).xyz;
        let print = MBorder<8>(K(3).xy * at.uv0 + K(4).xy).x;
        let streamed = streams * g.color * print;
        let passed = smoothstep(K(0).x, K(2).x, reach);
        let front = Curve<6>(((reach >= K(0).x ? 1.0 : 0.0) - passed) * (side >= K(1).x ? 1.0 : 0.0), 0.25);
        let edge = Ge(float4(reach, reach, reach, 0.0), K(68)).xyz - passed;
        let light = K(66).xyz + (K(67).xyz - K(66).xyz) * Ge(float4(side, side, side, 0.0), K(69)).xyz * edge;
        g.color = lerp(g.color + streamed * K(64).xyz * K(65).xyz, light, front.y);
        g.glow = front.x * K(63).x + streamed.x * K(62).x + g.glow * g.lamp;
        g.Draw(o);
    }
}

// ---- Shion -------------------------------------------------------------------------------------

// He changes from one skin into another as OwShionChange does: some parts behind a ring that grows from
// a point of the second UV set, others behind a front that goes round it as a picture has it. Map 10
// marks two things besides its small patterns. Where it is plain red two clouds are seen in the depth,
// on cards that go through where he stands, and burst into light by a number; where it is plain green
// lines run out from a point of the third UV set over the second skin.
//
// His program has 202 rows and a graph 132 of them, so the last are written out: one material alone
// has it. The rows from 30, 87 and 131 on hold the same numbers, as do those from 55, 59, 123, 157 and
// 165. There is no room for the map of one more noise in the front that goes round.
// @program 0610d7a5db639066
// @maps 0 1 2 3 4 5 7 9 10 15 11 12 13
struct OwShionClouds : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static const float kEdge = 0.1; // From where on the parts' map has a part.
    static const float kPassed = 1.02;
    static const float kOther = 0.5; // The middle of the noise that is left out.
    static const float3 kCloudTint = float3(0.85882, 0.10196, 0.0);
    static const float3 kCloudLeast = float3(0.52941, 0.043137, 0.043137);
    static const float kCloudPower = 2.5;
    static const float kBurstPower = 3.0;
    static const float kLamps = 3.0;
    static const float4 kFirstTint = float4(0.36625, 0.33245, 0.59062, 2.0);
    static const float4 kFirstSheen = float4(0.015996, 0.0185, 0.042311, 1.0);
    static const float4 kFirstHow = float4(0.0, 0.0, 1.0, 1.0);
    static const float4 kSecondTint = float4(0.0080232, 0.0065121, 0.017642, 5.0);
    static const float4 kSecondSheen = float4(0.026241, 0.028426, 0.045186, 1.0);
    static const float4 kSecondHow = float4(0.0, 1.0, 1.0, 1.0);
    // His small patterns: how each is turned, how much it counts, and its place in the stack.
    static const float4 kTurns[8] = {
        float4(0.0, 0.0, 0.0, 0.0),
        float4(0.0, 0.0, 0.0, 0.0),
        float4(0.0, 0.0, 0.0, 0.0),
        float4(19.996954, -0.34904814, 0.34904814, 19.996954),
        float4(21.130913, -45.315392, 45.315392, 21.130913),
        float4(35.0, 0.0, 0.0, 35.0),
        float4(8.0, 0.0, 0.0, 8.0),
        float4(0.0, 0.0, 0.0, 0.0),
    };
    static const float4 kCounts[8] = {
        float4(0.0, 0.0, 0.0, 0.0),
        float4(0.0, 0.0, 0.0, 0.0),
        float4(0.0, 0.0, 0.0, 0.0),
        float4(0.1, 0.2, 0.3, 0.0),
        float4(0.1, 0.1, 0.1, 1.0),
        float4(0.2, 0.1, 0.2, 0.0),
        float4(0.3, 0.3, 0.6, 2.0),
        float4(0.0, 0.0, 0.0, 0.0),
    };

    static float Over(float x, float edge)
    {
        return x >= edge ? 1.0 : 0.0;
    }

    // How far the change is on what the ring goes over, whose edge a noise frays.
    static float Ring(OwAt at)
    {
        let along = K(85).x - length(K(83).xy + at.uv1 - K(84).xy) * K(86).x;
        let ring = Curve<5>(along, 11.0 / 14.0).w;
        let noise = saturate(M<7>(at.time * K(82).xy + K(81).xy * at.uv1).x) * K(53).w *
                    Curve<5>(along, 9.0 / 14.0).w;
        let reach = saturate(ring - noise + Curve<5>(ring, 0.5).w * noise);
        let grown = (Power(Live(1), K(87).x) * K(88).x + reach - K(89).x) / max(K(90).x - K(91).x, K(92).x);
        return saturate(grown) * (K(93).x - K(94).x) + K(95).x;
    }

    // And on what the front of the picture goes over.
    static float Round(OwAt at)
    {
        let turned = IllariTurned(at, at.uv1 - K(67).xy, 68) + K(80).xy;
        let one = M<7>(at.time * K(62).xy + K(61).xy * at.uv1).x;
        let noise = saturate((K(65).x - one - kOther) * K(66).x + kOther);
        let reach = saturate(Curve<5>(MClamp<6>(turned).x, 13.0 / 14.0).x - noise * K(96).x);
        return reach + K(60).x + Power(Live(1), K(59).x);
    }

    // The lines, by the angle and how far out they are.
    static float Lines(OwAt at)
    {
        let from = K(44).xy - at.uv2 - K(45).xy;
        let out = Power(length(from), K(46).x) / K(47).x;
        let uv = float2(atan2(from.x, from.y) / K(50).x + at.time * K(51).x, at.time * K(48).x + out);
        return Curve<5>(M<12>(uv * float2(K(52).x, K(49).x)).x, 3.0 / 14.0).w;
    }

    // Where a cloud is looked up, on the card whose rows begin at @p card: how fast it drifts lies in the
    // three rows before those, and its scale in the two before them.
    static float2 CloudUv(OwAt at, int card)
    {
        let drift = at.time * K(card - 3).xy * K(card - 2).xy * K(card - 1).xy;
        return (IllariCard(at, card, 1) + drift) * K(card - 5).xy * K(card - 4).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.24407, 0.86319, 0.51719);
        let ring = Ring(at);
        let round = Round(at);
        let late = smoothstep(K(39).x, K(0).x, ring);

        // The first of the parts' map is which of the two goes over them; the next two are there in one
        // of the skins alone.
        let parts = M<9>(at.uv0);
        let byPicture = Over(parts.x, kEdge);
        let done = lerp(late, Over(round, kPassed), byPicture);
        if (1.0 - Over(parts.y, kEdge) * done - Over(parts.z, kEdge) * (1.0 - done) < 0.001)
            discard;

        var g = GearMaps<2, 3>(at, 0);
        g.occlusion = M<0>(at.uv0).w;
        g.glow = Power(M<1>(at.uv0).x, 2.2) * kLamps;
        let marks = M<10>(at.uv0);
        let which = OwPatternOf(marks.xyz);
        let seen = min(marks.w, GearPatternsSeen(at, 5.0, 10.0));
        GearAddPattern(at.uv0 - 0.5, kTurns[which], kCounts[which].w, kCounts[which].xyz, seen, g);
        g.normal = at.Bend(g.bump);
        g.facing = saturate(dot(at.v, g.normal));
        let tints = M<4>(at.uv0).xy;
        LayeredTint(tints.x, kFirstTint, kFirstSheen, kFirstHow, g);
        LayeredTint(tints.y, kSecondTint, kSecondSheen, kSecondHow, g);
        let second = M<8>(at.uv0);
        g.occlusion = lerp(second.w, g.occlusion, K(97).x - late);

        // The two fronts, each with a light of its own.
        let ringPassed = smoothstep(K(53).z, K(53).x, ring);
        let ringFront = saturate(Over(ring, K(39).x) - ringPassed);
        let ringShine = Curve<5>(ringFront, 1.0 / 14.0);
        let ringThere = Curve<5>(ringFront, 3.0 / 14.0).z * Over(ringFront, 0.001);
        let changed = smoothstep(K(39).x, K(53).y, ring);
        let green = marks.y > K(0).w && marks.x < K(0).z && marks.z < K(0).z ? 1.0 : 0.0;
        let lines = green * Lines(at);
        let lined = changed * saturate(marks.w) * lines;
        let ringSkin = lerp(g.color, lerp(second.xyz, K(129).xyz, lined * K(130).xyz), changed);
        let ringed = lerp(ringSkin, Curve<5>(ringFront, 9.0 / 14.0).xyz, ringThere);

        let roundFront = saturate(smoothstep(K(39).x, K(53).x, round) - Over(round, K(57).x));
        let roundShine = Curve<5>(roundFront, 1.0 / 14.0);
        let roundThere = Curve<5>(roundFront, 5.0 / 14.0).w * Over(roundFront, K(127).x);
        let roundSkin = lerp(g.color, second.xyz, smoothstep(K(53).z, K(53).y, round));
        let rounded = lerp(roundSkin, Curve<5>(roundFront, 11.0 / 14.0).xyz, roundThere);

        g.color = lerp(ringed, rounded, byPicture);
        let plain = lerp(parts.w * K(98).x, g.glow, K(99).x - late);
        let ringGlow = lerp(plain, lines * K(102).x * K(103).x + ringShine.z * K(104).x,
                            ringShine.x + lined * K(110).x);
        g.glow = lerp(ringGlow, lerp(plain, roundShine.w * K(101).x, roundShine.y), byPicture);

        // The clouds, and what bursts out of them toward the edge and around a point.
        let red = marks.x > K(0).w && marks.y < K(0).z && marks.z < K(0).z ? 1.0 : 0.0;
        let far = M<12>(CloudUv(at, 15)).x;
        let near = M<11>(CloudUv(at, 25)).x;
        let power = float3(kCloudPower, kCloudPower, kCloudPower);
        let clouds = (Power(far * kCloudTint, power) + kCloudLeast) * near;
        let edge = Curve<5>(GearFacing(at, g.normal, 1), 3.0 / 14.0).y;
        let around = Curve<5>(K(4).x - length(K(2).xy + at.uv1 - K(3).xy) * K(5).x, 3.0 / 14.0).x;
        let life = saturate((Live(0) - K(9).x) * K(6).x / (K(7).x - K(8).x));
        let light = Curve<5>(life, 5.0 / 14.0).xyz + Curve<5>(life, 0.5).xyz * kDice;
        let burst = Power(Power(far, kCloudPower) + near, kBurstPower) * edge *
                    smoothstep(K(3).x, K(0).y, around) * Power(Live(0), kBurstPower);
        g.color = lerp(g.color, clouds + (light - clouds) * burst, red);
        let glowing = (Power(far * K(111).x, K(112).x) * K(113).x + K(114).x * K(115).x) * near;
        let bursting = burst * K(118).x * lerp(K(120).x, K(121).x, smoothstep(K(3).x, K(0).x, edge));
        g.glow += max(bursting, glowing) * red;
        g.Draw(o);
    }
}
