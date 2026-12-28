// ============================================================================
// WhiteoutFlakes Renderer — Overwatch graphs that are lit in their own shader, on heroes
// from Ana to Juno: liquids, ink, embers and screens.
// ============================================================================

import ow_graphs.lit_liquids;
import ow_graphs.ow_graph;

// ---- Liquids (OwSlime) ---------------------------------------------------------------

// A slime whose second colour comes by a throw of dice.
void ThrownSlime(OwAt at, float2 uv, inout OwDrawn o)
{
    static const float3 kDice = float3(0.45083, 0.68916, 0.83524);
    let along = Slime(at, uv, 0.25, o);
    o.color = Curve<0>(along, 0.25).yzw + Curve<0>(along, 0.75).xyz * kDice;
}

// The brews of the witch and celestial looks.
// @program 06109ddba3309d2a
// @over
struct OwWitchBrew : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        ThrownSlime(at, at.Sets(K(0).x, K(4).x, K(0).z), o);
        o.reflectance = K(1).z;
        o.gloss = K(1).y;
    }
}

// @program 061090f803a76787
// @over
struct OwEmreLiquid : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        ThrownSlime(at, at.Sets(K(0).x, K(1).y, K(0).z), o);
        o.reflectance = K(1).w;
        o.gloss = K(1).z;
    }
}

// What is in Ashe's dynamite at the pool.
// @program 06109418622b784a
// @over
struct OwPoolsideDynamite : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = Curve<0>(Slime(at, at.Sets(K(0).x, K(1).z, K(1).y), 0.5, o), 0.5).yzw;
        o.reflectance = K(20).x;
        o.gloss = K(1).w;
    }
}

// Echo's as a vampire bat: as see-through toward its edge as in its middle.
// @program 0610a21a6161892f
// @over
struct OwVampireBatLiquid : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(0).z, K(0).w);
        let stir = M<1>(at.Moved(uv, 6, 7)).xx;
        let noise = LiquidNoise<3, 2>(at, uv, stir, 2, 4, 8, 10);
        let facing = at.Facing(K(1).xyz);
        o.color = Curve<0>(noise * Curve<0>(facing, 0.5).x * K(12).x, 0.5).yzw;
        o.reflectance = K(20).y;
        o.gloss = K(20).x;
        o.glow = LiquidGlow(at, K(18).x, K(19).x) * ((saturate(facing) - K(0).x) * K(0).y + K(0).z);
        o.opacity = saturate(noise * K(13).x + abs(K(14).x - K(15).x)) * K(16).x * K(17).x;
    }
}

// Jetpack Cat's as a witch.
// @program 0610e7a6b2b95b8e
// @over
struct OwCatWitchBrew : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(3).x, K(0).w);
        let stir = M<1>(at.Moved(uv, 6, 7)).xx;
        let noise = LiquidNoise<3, 2>(at, uv, stir, 2, 4, 8, 10);
        // By the angle: opacity, and how far along the colours.
        let facing = at.Facing(K(1).xyz);
        let edge = Curve<0>(facing, 0.25);
        o.color = Curve<0>(noise * edge.y * K(12).x, 0.75).xyz;
        o.reflectance = K(4).x;
        o.gloss = K(19).x;
        o.glow = LiquidGlow(at, K(17).x, K(18).x) * ((saturate(facing) - K(0).x) * K(0).y + K(0).z);
        o.opacity = edge.x * K(16).x * saturate(noise * K(13).x + abs(K(14).x - K(15).x));
    }
}

// ---- Ana and Ashe --------------------------------------------------------------------

// The light on Ana's rifle: a metal in a colour that the angle fades.
// @program 0610d04eccace16c
// @over
struct OwOniRifle : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let packed = M<1>(at.uv0);
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.5).x;
        o.color = edge * K(6).xyz * K(7).xyz + K(5).xyz;
        o.reflectance = packed.x * K(4).x;
        o.gloss = packed.y * K(3).x;
        o.glow = edge * K(2).x;
        o.opacity = K(1).x;
        o.sun = 0.0;
    }
}

// How much of a line of the clock on Ashe's dynamite is at @p v: from below row @p row on
// to where its last two rows say.
float ClockLine(float v, int row)
{
    return step(v, abs(K(row + 1).x * K(row + 2).x) + K(row).x) - step(v, abs(K(row + 3).x * K(row + 4).x));
}

// That clock. Its signs are one above the other in one picture, a sixteenth each: two that
// stay, points that blink, and two digits that Live(0) counts.
// @program 0610d3eecaa83fb5
// @over
struct OwDynamiteClock : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let v = at.uv0.y;
        let blink = (sin(at.time * K(23).x) + K(24).x) * K(25).x >= K(26).x ? K(22).x : K(21).x;
        let ones = floor(fmod(K(43).x * Live(0), K(44).x));
        var sign = ClockLine(v, 4) * (v + K(0).x * K(1).x + K(2).x * K(3).x);
        sign += ClockLine(v, 13) * (v + K(9).x * K(10).x + K(11).x * K(12).x);
        sign += ClockLine(v, 27) * (v + K(18).x * K(19).x + blink * K(20).x);
        sign += ClockLine(v, 35) * (v + K(32).x * K(33).x + floor(Live(0)) * K(34).x);
        sign += ClockLine(v, 45) * (v + K(40).x * K(41).x + ones * K(42).x);
        let lit = MBorder<0>(K(50).xy * float2(at.uv0.x, sign)).x;
        o.color = lit * K(55).xyz;
        o.glow = lit * K(53).x * K(54).x;
        o.opacity = lit * K(51).x * K(52).x;
        o.mirrors = 0.0;
    }
}

// ---- D.Mon, and Shion's embers that are as hers --------------------------------------

// Where Live(0) is on, @p lit, and toward the edges @p sweep: from row @p row how bright
// that is by the angle, from the sixth on how far it reaches, then how it comes on.
float3 SwordSwept(OwAt at, float3 still, float3 lit, float3 sweep, int row)
{
    let rim = sweep * K(row).xyz * K(row + 4).xyz *
              Power(K(row + 1).xyz - at.Facing(K(row + 2).xyz), K(row + 3).xyz);
    let edge = saturate(Power(K(row + 5).xyz - at.Facing(K(row + 6).xyz), K(row + 7).xyz) * K(row + 8).xyz);
    let on = saturate(saturate(ceil(K(row + 10).xyz)) + Power(Live(0), K(row + 9).xyz));
    return lerp(still, lerp(lit, rim, edge), on);
}

// The light in her sword: sparks where two noises meet, and a bent one under a painted
// picture. Live(1) lets a stream run through it, Live(2) uncovers it.
// @program 0610a494ca8ab285
// @over
struct OwDmonSword : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (MBorderU<1>(at.uv0 + Live(2)).x < 0.001)
            discard;
        let packed = M<3>(at.uv0);
        let sparks = M<2>(at.time * K(19).xy + K(18).xy * at.uv0).x *
                     M<2>(at.time * K(17).xy + K(16).xy * at.uv0).x;
        let stream = MBorder<8>(at.time * K(4).xy + K(3).xy * at.uv0).x;
        let running = Curve<0>(stream, 0.75).xyz * Live(1);
        let bend = M<5>(K(7).xy * at.uv0 + at.time * K(8).xy).x;
        let noise = M<5>(bend * K(11).xy + K(9).xy * at.uv0 + at.time * K(10).xy).x;
        let grain = M<6>(K(5).xy * at.uv0 + at.time * K(6).xy).x;
        let paint = M<4>(at.uv0).xyz;
        let sweep = Curve<0>(fmod(at.time * K(1).x * K(2).x + at.uv0.x, K(2).x), 0.25).xyz;
        let base = running + float3(noise * paint.x * K(14).x * K(15).x,
                                    grain * K(13).x + noise * paint.y * K(12).x, paint.z);
        o.color = SwordSwept(at, sparks * K(42).xyz * K(43).xyz + base, sparks * K(44).xyz * K(45).xyz + base,
                             sweep, 46);

        let veins = M<11>(at.uv0).x;
        let still = floor((K(26).x - at.Facing(K(27).xyz)) * K(28).x) + M<9>(at.uv0).x + noise * veins +
                    grain * K(23).x + sparks * K(21).x * K(22).x +
                    Power(noise * M<10>(K(0).xy + at.uv0).x, K(24).x) * K(25).x;
        let lit = sparks * K(29).x * K(30).x + base.x;
        o.glow = SwordSwept(at, still.xxx, lit.xxx, sweep.xxx, 31).x;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.normal = at.Bend(Bump(M<7>(at.uv0)));
        o.opacity = stream + veins + K(20).x;
    }
}

// Embers in the shape @p shape, which a noise that drifts lights up. Live(0) burns it in.
void EmberLight(OwAt at, float shape, inout OwDrawn o)
{
    let dust = Curve<0>(M<1>(K(10).xy * K(9).xy * (K(11).xy * at.time * K(12).xy + at.uv0)).x, 0.5).x;
    let burn = Curve<0>(shape, 0.5).y;
    let on = saturate((Power(Live(0), K(1).x) - K(2).x) / max(K(3).x - K(4).x, K(5).x));
    let level = (K(6).x - K(7).x) * on + K(8).x;
    let there = level >= K(0).y ? Power(smoothstep(K(0).x, K(3).x, level), K(15).x) : 0.0;
    o.color = lerp(K(21).xyz, burn * K(22).xyz, burn);
    o.glow = Power(dust, K(18).x) * burn * K(19).x * K(20).x;
    o.opacity = lerp(there, K(16).x, K(17).x) * Power(dust, K(13).x) * shape * K(14).x;
    o.mirrors = 0.0;
}

// @program 0610b131b8120e51
// @over
struct OwDmonEmbers : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        EmberLight(at, MClampV<2>(at.uv0).x * M<3>(at.uv0).x, o);
    }
}

// @program 061085ccbb94feda
// @over
struct OwShionEmbers : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        EmberLight(at, M<2>(at.uv0).x * M<3>(at.uv0).x, o);
    }
}

// ---- Genji -----------------------------------------------------------------------------
//
// Ink that flows over his blades and shuriken. By a number it is drawn in one of four
// ways; the third alone has a colour.

// Fades both ends of @p along.
float InkEnds(float along, int row)
{
    return saturate(K(row).x * along) * saturate((K(row + 1).x - along) * K(row + 2).x);
}

struct GenjiInk
{
    float level;
    float3 bump;

    // Two streams, each from a place its own @p dice throw, move the picture of the ink.
    static GenjiInk Of(OwAt at, float4 dice)
    {
        let one = Curve<0>(0.0, 0.16667);
        let two = Curve<0>(0.0, 0.5);
        let uv = at.time * K(21).xy + K(20).xy * at.uv0 + one.xy + one.zw * dice.xy;
        let other = at.time * K(23).xy + K(22).xy * at.uv0 + two.xy + two.zw * dice.zw;
        GenjiInk ink;
        ink.bump = Bump(M<4>(uv));
        ink.level = MClampV<1>(M<2>(other).x * M<3>(uv).x * K(24).xy + at.uv0).x;
        return ink;
    }

    float Mask(float along, int row, int ends, int gain)
    {
        return saturate(saturate(level - K(row).x) * K(row + 1).x) * InkEnds(along, ends) * K(gain).x;
    }
}

// @program 0610de23791b4fb0
// @over
struct OwGenjiBladeInk : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let ink = GenjiInk::Of(at, float4(0.20039, 0.12928, 0.36467, 0.85414));
        let along = at.uv0.x;
        let heat = saturate(ink.level - K(26).x) * Power(at.uv0.y, K(25).x) * K(27).x;
        let glowing = Curve<0>(heat, 0.83333).xyz;
        let which = Live(0);
        o.opacity = 0.0;
        if (Same(which, K(5).x) != 0.0)
            o.opacity = ink.Mask(along, 14, 16, 19);
        else if (Same(which, K(7).x) != 0.0)
            o.opacity = ink.Mask(along, 8, 11, 10);
        else if (Same(which, K(0).x) != 0.0)
        {
            o.color = glowing * K(28).xyz;
            o.opacity = saturate(ink.level - K(1).x) * Power(at.uv0.y, K(0).x) * ink.level * K(2).x * K(3).x *
                        Power(InkEnds(along, 4), K(7).x);
        }
        o.reflectance = K(5).x;
        o.gloss = K(29).x;
        o.normal = at.Bend(ink.bump);
    }
}

// @program 0610dfc92f5f6977
// @over
struct OwGenjiShurikenInk : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let ink = GenjiInk::Of(at, float4(0.79525, 0.57828, 0.34235, 0.88247));
        let along = at.uv1.x;
        let heat = saturate(ink.level - K(26).x) * Power(at.uv0.y, K(25).x) * K(27).x;
        let glowing = Curve<0>(heat * Power(InkEnds(along, 28), K(31).x), 0.83333).xyz;
        let which = Live(1);
        o.opacity = 0.0;
        if (Same(which, K(4).x) != 0.0)
            o.opacity = ink.Mask(along, 14, 16, 19);
        else if (Same(which, K(6).x) != 0.0)
            o.opacity = ink.Mask(along, 8, 10, 13);
        else if (Same(which, K(0).x) != 0.0)
        {
            o.color = glowing * K(32).xyz;
            o.opacity = saturate(ink.level - K(1).x) * Power(at.uv0.y, K(0).x) * K(2).x *
                        Power(InkEnds(along, 3), K(6).x) * K(7).x;
        }
        o.opacity *= K(34).x - Live(0);
        o.reflectance = K(4).x;
        o.gloss = K(33).x;
        o.normal = at.Bend(ink.bump);
    }
}

// The edge of the blade.
// @program 0610dbf9e5f072b8
// @over
struct OwGenjiEdge : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shape = M<1>(at.uv0).x;
        let hilt = saturate(K(0).x - floor(saturate(K(1).x * at.uv0.x)));
        let fade = Curve<0>(K(2).x - at.uv0.y, 0.5).xyz;
        let which = Live(0);
        o.opacity = 0.0;
        if (Same(which, K(0).x) + Same(which, K(1).y) != 0.0)
        {
            o.color = K(5).xyz;
            o.opacity = hilt * shape;
        }
        else if (Same(which, K(3).y) != 0.0)
        {
            o.color = K(4).xyz;
            o.opacity = hilt * shape;
        }
        else if (Same(which, K(3).x) != 0.0)
        {
            o.color = fade;
            o.opacity = shape;
        }
        o.glow = o.color.x;
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        o.mirrors = 0.0;
    }
}

// What drifts off the blade.
// @program 0610b937dd264423
// @over
struct OwGenjiBladeSmoke : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let smoke = M<2>(at.time * K(4).xy + K(3).xy * at.uv0).x *
                    M<1>(at.time * K(6).xy + K(5).xy * at.uv0).x;
        let glowing = Curve<0>((smoke - K(8).x) * K(7).x, 0.5).xyz;
        let which = Live(0);
        let colored = Same(which, K(2).y) != 0.0;
        if (colored)
            o.color = glowing;
        let there = colored || Same(which, K(2).z) != 0.0;
        o.opacity = there ? saturate((smoke - K(0).x) * K(1).x) : 0.0;
        o.glow = o.color.x;
        o.mirrors = 0.0;
    }
}

// @program 0610b89d3c459af9
// @over
struct OwGenjiShurikenEdge : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shape = M<0>(at.uv0).x;
        let which = Live(0);
        o.opacity = 0.0;
        if (Same(which, K(0).w) + Same(which, K(0).z) != 0.0)
        {
            o.color = float3(1.0, 1.0, 1.0);
            o.opacity = K(2).x;
        }
        else if (Same(which, K(0).y) != 0.0)
        {
            o.color = K(2).xyz;
            o.opacity = shape;
        }
        else if (Same(which, K(0).x) != 0.0)
        {
            o.color = K(1).xyz;
            o.opacity = shape;
        }
        o.mirrors = 0.0;
    }
}

// ---- Juno, and Sojourn's as hers -------------------------------------------------------

// How much of a body is there: where it turns away, and what is below a line of its map,
// under a noise.
float HologramShare(OwAt at, float mask, float noise)
{
    let edge = Curve<0>(at.Facing(K(0).xyz), 0.5).x;
    let one = saturate(step(K(3).x, at.uv0.y) + edge) * noise;
    let two = saturate(step(K(5).x, at.uv0.y) + edge) + noise * saturate(step(K(4).x, at.uv0.y) + edge);
    return mask * lerp(one, two, K(6).x);
}

void HologramSurface(OwAt at, inout OwDrawn o)
{
    let packed = M<2>(at.uv0);
    o.color = M<1>(at.uv0).xyz;
    o.reflectance = packed.x;
    o.gloss = packed.y;
    o.normal = at.Bend(Bump(M<3>(at.uv0)));
}

// @program 0610acf1950cde4f
// @over
struct OwJunoHologram : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        HologramSurface(at, o);
        o.glow = K(1).x;
        o.opacity = HologramShare(at, M<5>(at.uv0).x, M<4>(at.time * K(2).xy + K(1).xy * at.uv0).x);
    }
}

// @program 0610cdea7f49cdd1
// @over
struct OwPolarisHologram : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        HologramSurface(at, o);
        o.glow = K(7).x;
        o.opacity = HologramShare(at, M<5>(at.uv0).x, M<4>(at.time * K(2).xy + K(1).xy * at.uv0).x);
    }
}

// The stars that run over Juno's mediblaster: by a number, none, in colours of a curve, or
// a picture with sparks in it.
// @program 0610e5b882baf474
// @over
struct OwJunoStars : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = M<1>(at.time * K(17).xy + K(16).xy * at.uv0).x;
        let curved = Curve<0>(bend, 0.5).xyz;
        let sky = M<2>(K(12).xy * at.uv0 + at.time * K(13).xy + bend * K(14).xy).xyz;
        let sparks = M<3>(at.time * K(11).xy + K(10).xy * at.uv0).x *
                     M<3>(at.time * K(9).xy + K(8).xy * at.uv0).x;
        let sweep = MClampU<5>(bend * K(0).xy + (K(1).xy + at.uv0) * K(2).xy + at.time * K(3).xy).x;
        let mask = saturate(saturate(sweep * K(4).x) - K(5).x) * M<4>(at.uv0).x;
        let which = Live(0);
        o.opacity = 0.0;
        if (which <= K(2).y)
        {
            o.color = K(18).xyz;
            o.glow = K(18).x;
            o.opacity = K(18).x;
        }
        else if (Same(which, K(6).w) != 0.0)
        {
            o.color = curved;
            o.glow = K(7).x;
            o.opacity = mask;
        }
        else if (Same(which, K(4).x) != 0.0)
        {
            o.color = sky * sparks * K(15).xyz + sky;
            o.glow = K(6).x;
            o.opacity = mask;
        }
        o.mirrors = 0.0;
    }
}
