// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: what heroes wear, tinted by the angle as ordinary
// gear is (ow_gear.slang), and what artists put on top of that.
// ============================================================================

import ow_graphs.ow_graph;
import ow_inputs;
import ow_light;
import ow_patterns;

// ---- What ordinary gear has ----------------------------------------------------------

// Which of the UV sets a whole number of the family's picks.
float2 GearUv(OwAt at, float which)
{
    let set = asint(which);
    return set == 1 ? at.uv0 : set == 2 ? at.uv1 : set == 3 ? at.uv2 : float2(0.0, 0.0);
}

// A map of one row, which ends at its edges.
[ForceInline]
float4 GearRamp<let n : int>(float x)
{
    return OwMap<n>().SampleLevel(sampClamp, float2(x, 0.0), 0.0);
}

// Between the eye and a normal, which row @p row moves.
float GearFacing(OwAt at, float3 normal, int row)
{
    return dot(K(row).xyz + at.v, normal);
}

struct GearLook
{
    float3 color;
    float reflectance;
    float gloss;
    float occlusion;
    float lamp;    // What the map of its lamps has here,
    float glow;    // and what glows of its colour in all.
    float3 bump;   // The normal in the tangent frame,
    float3 normal; // and as OwAt has it.
    float facing;
    float bare;    // How much the game's plating leaves of it.
    bool cloth;
    bool wraps;    // Cloth: light reaches around it,
    float3 sheen;  // and what it scatters.
    float coat;    // How smooth a second coat over it is, 0 where it has none.

    // One of the two tints: @p row has its colour and the power it fades by, @p sheenRow that
    // of the cloth it makes, and @p how the least it glows, what is added to its weight, and
    // the glossiness of cloth where it makes some.
    [mutating]
    void Tint(float mask, int row, int sheenRow, int how)
    {
        let there = mask * bare;
        let power = K(row).w;
        let fade = facing > 0.0 ? pow(facing, abs(power) * gloss) : 0.0;
        let share = there * saturate(K(how).y - sign(power) * fade);
        color = lerp(color, K(row).xyz, share);
        glow = lerp(glow, max(glow, K(how).x), share);
        if (asint(K(how).w) != 0 && there >= 0.5)
        {
            gloss = lerp(gloss, 0.51 * saturate(K(how).z) + 0.49 * gloss, bare);
            cloth = true;
            wraps = K(sheenRow).w > 0.0;
            sheen = saturate(reflectance * K(sheenRow).xyz);
        }
    }

    // Both, whose rows lie together from @p row on.
    [mutating]
    void Tints(float2 mask, int row)
    {
        Tint(mask.x, row, row + 2, row + 4);
        Tint(mask.y, row + 1, row + 3, row + 5);
    }

    // Cloth has no second coat, and is as dull as the game makes it for its light.
    void Draw(inout OwDrawn o)
    {
        o.normal = normal;
        o.color = color;
        o.reflectance = reflectance;
        o.gloss = cloth ? 0.3 * saturate(gloss) : gloss;
        o.occlusion = occlusion;
        o.glow = glow;
        if (cloth)
        {
            o.model = kOwLightCloth;
            o.sheen = sheen;
            o.held = wraps ? 1.0 : 0.0;
        }
        else if (coat > 0.0)
        {
            o.model = kOwLightCoat;
            o.coat = coat;
            o.coatNormal = normal;
        }
    }
}

// Its plain maps. Row @p row has how strongly its lamps glow, and which UV sets its
// occlusion and its lamps are on.
[ForceInline]
GearLook GearMaps<let kBump : int, let kPacked : int>(OwAt at, int row)
{
    GearLook g;
    let packed = M<kPacked>(at.uv0).xyz;
    g.color = M<0>(at.uv0).xyz;
    g.reflectance = packed.x;
    g.gloss = OwGloss(packed);
    g.occlusion = M<0>(GearUv(at, K(row).y)).w;
    g.lamp = Power(M<1>(GearUv(at, K(row).z)).x, 2.2);
    g.glow = g.lamp * K(row).x;
    g.bump = Bump(M<kBump>(at.uv0));
    g.normal = at.Bend(g.bump);
    g.facing = saturate(dot(at.v, g.normal));
    g.bare = 1.0;
    g.cloth = false;
    g.wraps = false;
    g.sheen = float3(0.0, 0.0, 0.0);
    g.coat = 0.0;
    return g;
}

// Picture @p layer of the small patterns (ow_patterns.slang) into its plain maps, by @p counts.
[ForceInline]
void GearAddPattern(float2 from, float4 turn, float layer, float3 counts, float weight, inout GearLook g)
{
    float left;
    let texel = OwPatternAt(from, turn, layer, left);
    OwLayer l = {};
    l.normal = g.bump;
    l.occlusion = g.occlusion;
    l.gloss = g.gloss;
    OwAddTexel(l, texel, counts, weight * left);
    g.bump = l.normal;
    g.occlusion = l.occlusion;
    g.gloss = l.gloss;
}

// Pattern @p i of @p count. From row @p row on lie how each is turned, how much it counts,
// with its place in the stack, and where its middle is; @p set is their UV set.
[ForceInline]
void GearPattern(OwAt at, int i, int count, float set, int row, float weight, inout GearLook g)
{
    let counts = K(row + count + i);
    let from = GearUv(at, set) + K(row + 2 * count + i).xy - 0.5;
    GearAddPattern(from, K(row + i), float(asint(counts.w)), counts.xyz, weight, g);
}

// How well they are seen from the eye, all until depth @p start and none from @p end on.
float GearPatternsSeen(OwAt at, float start, float end)
{
    return 1.0 - smoothstep(0.0, 1.0, saturate((at.pos.z - start) / max(end - start, 1e-6)));
}

// The small patterns on it, where map @p kWhich, seen from @p by, says which of the eight.
// @p how has their UV set and that map's, and from which depth to which they fade; @p bare is
// where nothing is plated.
[ForceInline]
void GearPatternsBy<let kWhich : int>(OwAt at, OwAt by, float4 how, int row, float bare, inout GearLook g)
{
    let mask = M<kWhich>(GearUv(by, how.y));
    let seen = GearPatternsSeen(at, how.z, how.w) * bare;
    GearPattern(at, OwPatternOf(mask.xyz), 8, how.x, row, min(mask.w, seen), g);
    g.normal = at.Bend(g.bump);
    g.facing = saturate(dot(at.v, g.normal));
}

[ForceInline]
void GearPatterns<let kWhich : int>(OwAt at, float4 how, int row, float bare, inout GearLook g)
{
    GearPatternsBy<kWhich>(at, at, how, row, bare, g);
}

// Three on skin, of which the map has a channel each.
[ForceInline]
void SkinPatterns<let kWhich : int>(OwAt at, float4 how, int row, inout GearLook g)
{
    let mask = M<kWhich>(GearUv(at, how.y)).xyz;
    let seen = GearPatternsSeen(at, how.z, how.w);
    [unroll]
    for (int i = 0; i < 3; ++i)
        GearPattern(at, i, 3, how.x, row, min(mask[i], seen), g);
    g.normal = at.Bend(g.bump);
    g.facing = saturate(dot(at.v, g.normal));
}

// The colours of a shimmer, in map @p kColors, which a noise shifts. The maps after the
// colours say how much there is of it by the angle, what glitters in it where something
// does, and where it is; the noise is the last.
[ForceInline]
float3 GearShimmer<let kColors : int, let kNoise : int>(OwAt at, float curve, int row)
{
    let noise = M<kNoise>(K(row).zw * at.uv0).x;
    return GearRamp<kColors>(lerp(curve, (noise + curve) * curve, K(row).y)).xyz * K(row).x;
}

[ForceInline]
void GearAddShimmer<let kColors : int>(OwAt at, int row, inout GearLook g)
{
    let curve = saturate(GearRamp<kColors + 1>(g.facing).x);
    let there = curve * M<kColors + 2>(at.uv0).x * g.bare;
    g.color += GearShimmer<kColors, kColors + 3>(at, curve, row) * there;
}

// With glitter in it: one map over the surface and once more as it lies on the screen.
[ForceInline]
void GearAddGlitter<let kColors : int>(OwAt at, int row, inout GearLook g)
{
    let curve = saturate(GearRamp<kColors + 1>(g.facing).x);
    let mask = M<kColors + 3>(at.uv0).x;
    let there = curve * mask;
    let still = M<kColors + 2>(K(row + 1).zw * at.uv0).x;
    let other = M<kColors + 2>((K(row + 1).xy * at.time + at.pos.xy) * K(row + 1).zw).x;
    let spark = still * other * K(row + 3).x;
    let sharp = there * spark * K(row + 3).y;
    let glitter = lerp(g.color, spark * K(row + 2).xyz, saturate(sharp));
    g.glow = lerp(g.glow, dot(glitter, float3(1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0)), saturate(sharp * mask) * g.bare);
    g.color += (GearShimmer<kColors, kColors + 4>(at, curve, row) + glitter - g.color) * there * g.bare;
}

// Where the metal of GearPlate is.
[ForceInline]
float GearPlated<let kMask : int>(OwAt at, int row)
{
    return M<kMask>(at.uv0).x * Live(asint(K(row + 4).w));
}

// The metal the running game plates a weapon with where map @p kMask says: from one colour
// where it is smooth and turned down to another where it is hollow or open to the sky, and
// streaks of light on it toward the edge. Nothing is plated at rest, and the colours come
// from the game too.
[ForceInline]
void GearPlate<let kMask : int, let kStreaks : int>(OwAt at, int row, inout GearLook g)
{
    let last = K(row + 4);
    let plated = GearPlated<kMask>(at, row);
    let hollow = 1.5 * (1.0 - saturate(1.2 * (g.bump.x + g.bump.y + g.bump.z)));
    let up = saturate((OwGameWorld(g.normal).y + 0.5) / 1.5);
    let open = saturate(g.occlusion * saturate((g.gloss - 0.078) / 0.27) + 0.5 * up) *
               saturate(2.0 * at.uv1.x * at.uv1.x * up);
    let span = last.z - last.y; // Nothing at rest.
    let worn = saturate((saturate(hollow * hollow + open) - last.y) / (span == 0.0 ? 1e-6 : span));
    let streaks = M<kStreaks>(K(row + 1).zw * at.uv1 + K(row).zw * at.time).x;
    g.color = lerp(g.color, lerp(K(row + 2).xyz, K(row + 3).xyz, worn), plated);
    g.reflectance = lerp(g.reflectance, 1.0, plated);
    g.gloss = lerp(g.gloss, 0.2 * saturate(worn + g.gloss + 0.25 * up) + 0.45, plated);
    g.glow += Power(1.0 - dot(at.v, at.n), last.x) * plated * streaks * K(row + 2).w;
    g.bare = 1.0 - plated;
}

// ---- Shimmer and glitter ---------------------------------------------------------------

// Widowmaker's rifle.
// @program 0610c09df7e28b45
struct OwWidowmakerRifle : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPatterns<6>(at, K(1), 2, 1.0 - GearPlated<7>(at, 32), g);
        GearPlate<7, 8>(at, 32, g);
        g.Tints(M<4>(at.uv0).xy, 26);
        GearAddShimmer<9>(at, 37, g);
        g.Draw(o);
    }
}

// Junkrat dressed as a fox, cut at the edges of the fur.
// @program 0610cc67aa06a112
struct OwJunkratGlitter : IOwGraph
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

// Lifeweaver's suit, with a second coat over it where map 5 says.
// @program 0610f79702a5f90f
struct OwLifeweaverGlitter : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPatterns<7>(at, K(1), 2, 1.0, g);
        g.Tints(M<6>(at.uv0).xy, 26);
        g.coat = M<5>(at.uv0).x;
        GearAddGlitter<8>(at, 34, g);
        g.Draw(o);
    }
}

// ---- Light that runs along it ------------------------------------------------------------

// The colours of a light as far along as it is, of which one is thrown with dice.
[ForceInline]
float3 GearRunning<let kCurves : int>(float along)
{
    static const float3 kDice = float3(0.79663, 0.009302, 0.25819);
    return Curve<kCurves>(along, 0.75).xyz * kDice + Curve<kCurves>(along, 0.25).xyz;
}

// Where it is seen is on one choice of UV sets, and how far along it is on another, which
// also says along which axis it runs.
float2 GearRunningUv(OwAt at)
{
    return at.uv0 + Same(K(0).x, K(1).x) * at.uv1 + Same(K(0).x, K(2).x) * at.uv2;
}

float GearRunningAlong(OwAt at)
{
    let first = Same(K(1).x, K(0).x);
    let uv = at.uv1 + first * at.uv0 + Same(K(1).x, K(2).x) * at.uv2 + K(0).xy * at.time * K(1).xy;
    return fmod(first != 0.0 ? uv.x : uv.y, K(1).x);
}

// Genji's sword, the lamps of which it brightens.
// @program 0610d381efc1eb09
struct OwGenjiRunningLight : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<10>(K(3).xy * at.uv0).x - Live(0) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 6);
        GearPatterns<7>(at, K(7), 8, 1.0 - GearPlated<8>(at, 38), g);
        GearPlate<8, 9>(at, 38, g);
        g.Tints(M<4>(at.uv0).xy, 32);
        let uv = at.uv2 + Same(K(2).y, K(1).x) * at.uv1 + Same(K(2).y, K(2).x) * at.uv0;
        let along = fmod(uv.x + K(0).x * at.time * K(1).x, K(1).x);
        g.color += M<11>(uv).x * g.glow * K(4).xyz * GearRunning<5>(along);
        g.Draw(o);
    }
}

// Pharah's festival suit, which shimmers besides.
// @program 0610be9100757d3a
struct OwPharahRunningLight : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<10>(K(3).xy * at.uv0).x - Live(0) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 6);
        GearPatterns<5>(at, K(7), 8, 1.0, g);
        GearAddShimmer<6>(at, 32, g);
        g.color += M<11>(GearRunningUv(at)).x * g.glow * K(4).xyz * GearRunning<4>(GearRunningAlong(at));
        g.Draw(o);
    }
}

// Sojourn's suit fills with it from one end as a number goes up. Map 5 has the second
// coat over it.
// @program 0610838aad9cdb12
struct OwSojournFilling : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<8>(K(3).xy * at.uv0).x - Live(1) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 6);
        g.Tints(M<6>(at.uv0).xy, 7);
        g.coat = M<5>(at.uv0).x;
        let filled = saturate((Live(0) + at.uv0.y) * M<9>(GearRunningUv(at)).x);
        g.color += filled * g.glow * K(4).xyz * Curve<7>(GearRunningAlong(at), 0.5).xyz;
        g.Draw(o);
    }
}

// ---- Light in patterns -------------------------------------------------------------------

// The lines on Lucio's suit, which a picture goes through while he plays: in two colours
// or, by a number, in those of curves, and dark around them.
// @program 0610ea0c5eac2ac5
struct OwLucioLinesLit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.19356, 0.82541, 0.75336);
        var g = GearMaps<2, 3>(at, 10);
        GearPatterns<6>(at, K(11), 12, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 36);
        let beat = M<8>(at.uv0).x * M<7>((at.time * Live(0) * K(2).xy + at.uv0) * K(3).xy + K(4).xy).x;
        let heat = beat * K(6).x + g.glow * K(5).x;
        let byCurve = Curve<5>(heat, 0.75).xyz * kDice + Curve<5>(heat, 0.25).xyz;
        let light = lerp((saturate(heat) - K(0).x) * K(0).yzw + K(1).xyz, byCurve, Live(1));
        let around = saturate(g.color - g.glow * K(7).xyz - beat * K(8).xyz);
        g.color = lerp(light + around, g.color, g.lamp);
        g.glow = heat;
        g.Draw(o);
    }
}

// Fire in large pixels on Reaper's arms, which jump from one place to the next.
//
// How bright it is, from row @p row on: what glows and an edge around it, or both of
// other rows and where the fire is, and another edge over that where the fire is strong.
float3 ReaperRim(float facing, int row)
{
    return Power(K(row).xyz - facing, K(row + 1).xyz) * K(row + 2).xyz;
}

float3 ReaperBurn(float glow, float fire, float facing, int row)
{
    let outer = lerp(glow + ReaperRim(facing, row),
                     (glow + ReaperRim(facing, row + 3)) * Power(fire, K(row + 6).xyz), K(row + 7).xyz);
    let strong = Power(K(row + 14).xyz - facing, K(row + 15).xyz) * Power(fire, K(row + 13).xyz) *
                 K(row + 12).xyz * K(row + 16).xyz;
    return lerp(outer, ReaperRim(facing, row + 9) + K(row + 8).xyz, saturate(strong));
}

// @program 0610ef5eba1c285f
struct OwReaperPixelFire : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.54216, 0.062395, 0.97288);
        var g = GearMaps<2, 3>(at, 51);
        g.Tints(M<4>(at.uv0).xy, 52);
        GearAddShimmer<6>(at, 58, g);
        let fire = M<11>(at.uv0).x;
        let facing = Curve<5>(GearFacing(at, g.normal, 0), 0.25).x;
        let noise = M<10>(ceil(at.time * K(2).xy) / K(3).xy * K(4).xy + K(1).xy * at.uv0).x;
        let life = Curve<5>(0.0, 0.25).yzw + Curve<5>(0.0, 0.75).xyz * kDice;
        let steps = floor(noise * K(26).xyz * Power(fire, K(27).xyz)) / (Power(fire, K(29).xyz) * K(28).xyz);
        let flame = lerp(K(23).xyz, life, Power(fire, K(25).xyz) * K(24).xyz * steps + noise);
        g.color += (flame * Power(fire, K(30).xyz) - g.color) * Power(fire, K(31).xyz) * K(49).xyz *
                   ReaperBurn(g.glow, fire, facing, 32);
        g.glow = lerp(g.glow, ReaperBurn(g.glow, fire, facing, 5).x, K(22).x);
        g.Draw(o);
    }
}

// Illari's winter dress, painted with what glows in the dark: by its numbers it is seen in
// the sun's shadow alone. A graph does not know that shadow and takes all as sunlit, so of
// ours the paint does not show.
// @program 0610c323cd85ae7f
struct OwIllariGlowInShade : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(4).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 4);
        GearPatterns<6>(at, float4(K(5).yzw, K(6).x), 7, 1.0, g);
        g.Tints(M<5>(at.uv0).xy, 31);
        let sunlit = 1.0;
        let paint = M<7>(at.uv0);
        g.color = lerp(g.color, paint.xyz, paint.w * (K(2).xyz - sunlit));
        g.glow = lerp(g.glow, paint.x * K(0).x, paint.w * (K(1).x - sunlit));
        g.Draw(o);
    }
}

// ---- Vendetta's sword ----------------------------------------------------------------------
//
// Streams of light turn and swing over it where a map has them, a core glows, and while a
// number is 1 a sheen sweeps across. How strong all of it is comes out of the same steps
// for its colours, its glow and, oddly, its occlusion, each with rows of its own.

struct VendettaLight
{
    float core;
    float phase;   // The streams swing by it.
    float streams;
    float there;   // Where they are, and with the sheen.
    float sheen;

    // To and fro, @p row says how fast, how far and what the middle is.
    [ForceInline]
    float3 Swing(OwAt at, int row)
    {
        return abs(fmod(phase + K(row).xyz * at.time, K(row + 1).xyz) - K(row + 2).xyz);
    }

    [ForceInline]
    float3 Level(OwAt at, int row)
    {
        let pulse = Swing(at, row) * K(row + 3).xyz * Power(streams, K(row + 4).xyz);
        return max(max(pulse, there * streams), core);
    }

    [ForceInline]
    float3 Fade(int row)
    {
        return saturate(K(row).xyz - core + K(row + 1).xyz - K(row + 2).xyz);
    }

    // What it makes of the colour where @p light is its own.
    [ForceInline]
    float3 Over(OwAt at, float3 color, float3 light)
    {
        let steady = lerp(color, light, max(Level(at, 47), sheen) * Fade(52));
        let charged = lerp(color, light, max(Level(at, 55), sheen) * Fade(60)) * K(63).xyz;
        return lerp(steady, charged, Live(0));
    }

    [ForceInline]
    float Glow(OwAt at)
    {
        return Fade(39).x * (Level(at, 42).x + sheen);
    }

    [ForceInline]
    float Occlusion(OwAt at)
    {
        return saturate(max(Level(at, 31).x, sheen) * Fade(36).x);
    }
}

// Where the sheen is looked up.
float2 VendettaSheenUv(OwAt at)
{
    return at.time * K(1).xy + K(0).xy * at.uv1 + K(2).xy;
}

// @p kStreams is the streams' map, and the core's and where they are the next. @p sheen
// is what the sheen's has.
[ForceInline]
VendettaLight ReadVendettaLight<let kStreams : int>(OwAt at, float sheen)
{
    VendettaLight l;
    let place = M<kStreams + 2>(K(24).xy * at.uv1 + K(25).xy);
    let from = at.uv1 - K(3).xy;
    let turned = float2(from.x * cos(K(11).x * K(12).x + K(10).x * at.time) -
                            sin(K(14).x * K(15).x + K(13).x * at.time) * from.y,
                        sin(K(4).x * at.time + K(5).x * K(6).x) * from.x +
                            cos(K(7).x * at.time + K(8).x * K(9).x) * from.y);
    l.phase = place.x;
    l.there = place.y;
    l.core = M<kStreams + 1>(at.uv0).x;
    l.streams = M<kStreams>((turned + K(16).xy) * K(17).xy + at.time * K(18).xy + K(19).xy +
                            l.Swing(at, 21).xy * K(20).xy).x;
    l.sheen = sheen * place.y * Live(1);
    return l;
}

// The colours of the core and the streams by two curves, and of the sheen by a third.
[ForceInline]
float3 VendettaColors<let kCurves : int>(OwAt at, VendettaLight l)
{
    static const float3 kDice = float3(0.28569, 0.11201, 0.19938);
    let level = l.Level(at, 26).x;
    let light = Curve<kCurves>(level, 0.5).xyz + Curve<kCurves>(level, 5.0 / 6.0).xyz * kDice;
    return lerp(light, Curve<kCurves>(l.sheen, 1.0 / 6.0).xyz, l.core * l.sheen);
}

// @program 0610a4e7206ca557
struct OwVendettaFitnessSword : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 65);
        GearPlate<7, 8>(at, 72, g);
        g.Tints(M<4>(at.uv0).xy, 66);
        let light = ReadVendettaLight<9>(at, M<12>(VendettaSheenUv(at)).x);
        g.color = light.Over(at, g.color, VendettaColors<5>(at, light));
        g.glow = max(g.glow, light.Glow(at));
        g.occlusion *= light.Occlusion(at);
        g.Draw(o);
    }
}

// On these two only plating glows with the streams, and only what is not plated has their
// colours. The first one's sheen is map 13 of the game's, which comes in the empty place 6.
// @program 0610f21d6ec01908
struct OwVendettaSocietySword : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 65);
        GearPatterns<7>(at, K(66), 67, 1.0 - GearPlated<8>(at, 97), g);
        GearPlate<8, 9>(at, 97, g);
        g.Tints(M<4>(at.uv0).xy, 91);
        let light = ReadVendettaLight<10>(at, M<6>(VendettaSheenUv(at)).x);
        g.color = lerp(g.color, light.Over(at, g.color, VendettaColors<5>(at, light)), g.bare);
        g.glow = lerp(max(g.glow, light.Glow(at)), g.glow, g.bare);
        g.occlusion *= light.Occlusion(at);
        g.Draw(o);
    }
}

// @program 061099434d7c0b73
struct OwVendettaPixelSword : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 65);
        GearPlate<6, 7>(at, 66, g);
        let l = ReadVendettaLight<8>(at, M<11>(VendettaSheenUv(at)).x);
        let streams = Curve<4>(l.Level(at, 26).x, 0.75).xyz;
        let light = lerp(streams, Curve<4>(l.sheen, 0.25).xyz, l.core * l.sheen);
        g.color = lerp(g.color, l.Over(at, g.color, light), g.bare);
        g.glow = lerp(max(g.glow, l.Glow(at)), g.glow, g.bare);
        g.occlusion *= l.Occlusion(at);
        g.Draw(o);
    }
}

// ---- Plated, and little else -----------------------------------------------------------------

// Hanzo's arrow, brighter than its map. The game darkens it and has two streams of light
// on it while a number is 3, which ours is never.
// @program 06108289a679d4db
struct OwHanzoArrow : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 19);
        GearPlate<6, 7>(at, 20, g);
        g.color += g.color * K(17).xyz * g.bare;
        g.Draw(o);
    }
}

// Kiriko's lamps flicker as a picture goes past, until she is plated.
// @program 0610d2a04b10f3ae
struct OwKirikoFlicker : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 3);
        GearPatterns<5>(at, K(4), 5, 1.0 - GearPlated<6>(at, 29), g);
        GearPlate<6, 7>(at, 29, g);
        let flicker = M<8>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        g.glow = lerp(g.glow * g.lamp * flicker, g.glow, Live(0));
        g.Draw(o);
    }
}

// ---- Dyed --------------------------------------------------------------------------------------

// The colour of one of three dyes, as OwDyeColor has it: a ramp by the grey of a map, with
// another past a kink, and what the two shades beside it go over to.
float3 GearDye(int i, float3 shades)
{
    let past = shades.x > K(42)[i] ? 3 : 0;
    let offset = K(18 + i + past);
    let slope = K(24 + i + past);
    let ramp = saturate(shades.x * slope.w + offset.w) * slope.xyz + offset.xyz;
    let shaded = lerp(ramp, K(12 + i).xyz, shades.y * K(12 + i).w);
    return lerp(shaded, K(15 + i).xyz, shades.z * K(15 + i).w);
}

// Shion's suit, whose dyes are brighter or darker by the angle.
// @program 0610a0657ee5ec67
struct OwShionDyed : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<5>(at.uv0).xyz;
        let shades = M<6>(at.uv0).xyz;
        let base = M<0>(at.uv0);
        let packed = M<3>(at.uv0).xyz;
        float3 color = base.xyz;
        float2 made = float2(OwGloss(packed), packed.x); // The glossiness and the reflectance.
        [unroll]
        for (int i = 0; i < 3; ++i)
        {
            let factor = K(33 + i) - K(30 + i) * shades.yzyz;
            let share = K(36 + i) * mask[i];
            color = lerp(color, GearDye(i, shades), mask[i]);
            made = lerp(made, float2(K(7)[i], K(8)[i]), mask[i] * K(9 + i).xy);
            made *= lerp(float2(1.0, 1.0), factor.xz, share.xz);
            made *= lerp(float2(1.0, 1.0), factor.yw, share.yw);
        }
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        let facing = Curve<4>(GearFacing(at, normalize(o.normal * K(0).xyz), 1), 0.5).x;
        o.color = Power(Power(color, lerp(K(2).xyz, K(3).xyz, facing)), lerp(K(4).xyz, K(5).xyz, facing));
        o.reflectance = made.y;
        o.gloss = made.x;
        o.occlusion = base.w;
        o.glow = Power(M<1>(at.uv0).x, 2.2) * K(6).x;
    }
}
