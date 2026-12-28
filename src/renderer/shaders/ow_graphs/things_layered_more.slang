// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: gear of heroes with layers over it or under it: frost,
// liquids, streams, pictures that flicker, lights that run along.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.mixed_gear;
import ow_graphs.ow_graph;
import ow_graphs.things_layered;
import ow_graphs.worn_effects;
import ow_graphs.worn_lamps;

// Where GearPlate is given one map twice, its streaks have no strength in any material, and their
// map is not among those of the graph.

// ---- What flickers ---------------------------------------------------------------------------

// A picture that a stirred noise burns into, over gear that glitters and does not shimmer.
// @program 0610abff813a2f5c
// @maps 0 1 2 3 4 5 8 9 10 12 13 14 6
struct OwGearBurntPicture : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static void Glitter(OwAt at, inout GearLook g)
    {
        let mask = M<8>(at.uv0).x;
        let there = saturate(GearRamp<6>(g.facing).x) * mask;
        let spark = M<7>((K(48).xy * at.time + at.pos.xy) * K(48).zw).x * M<7>(K(48).zw * at.uv0).x * K(50).x;
        SparksOnGear(there, mask, spark, K(49).xyz, K(50).y, float3(0.0, 0.0, 0.0), g);
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 15);
        GearPatterns<12>(at, K(16), 17, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 41);
        Glitter(at, g);

        let picture = MBorder<9>(K(0).xy * at.uv0 + K(1).xy).x;
        let heat = Curve<5>(Power(g.lamp, K(2).x), 0.25).xyz;
        let stir = M<11>(at.Moved(at.uv0, 3, 4)).x;
        let noise = M<10>(lerp(at.Moved(at.uv0, 5, 6), stir.xx, K(7).xy)).x;
        let hot = heat * Curve<5>(noise, 0.75).xyz * g.color * K(10).xyz;
        g.color = clamp(g.color - picture + hot, K(9).xyz, K(11).xyz) +
                  noise * picture * K(12).xyz * K(13).xyz;
        g.glow += picture * K(8).x;
        g.Draw(o);
    }
}

// Widowmaker's lamps take their colours from a curve, by two noises and how far toward the edge.
// @program 06109a5bb580218a
struct OwWidowmakerNoisyLamps : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static float2 Slid(OwAt at, int scale, int speed)
    {
        let moved = at.time * K(speed).xy * K(speed + 1).xy * K(speed + 2).xy + at.uv0;
        return moved * K(scale).xy * K(scale + 1).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 14);
        GearPatterns<6>(at, K(15), 16, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 40);
        let noise = M<9>(Slid(at, 1, 3)).x * M<8>(Slid(at, 6, 8)).x;
        let edge = Curve<5>(GearFacing(at, g.normal, 0), 0.5).x;
        let lit = M<7>(at.uv0).x;
        let light = Curve<5>(noise + edge + lit * K(11).x, 0.5);
        g.color = lerp(g.color, light.yzw * g.color * K(12).xyz, saturate(lit));
        g.glow = lerp(g.glow, 1.0, saturate(lit)) * light.y;
        g.Draw(o);
    }
}

// Zenyatta drawn in coarse pixels: some of it beats in the colour of its rim, some glows as it is.
// @program 0610a6310073afef
struct OwZenyattaPixels : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 27);
        GearPatterns<6>(at, K(28), 29, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 53);
        let marks = M<7>(at.uv0).xy;
        let edge = Curve<5>(GearFacing(at, g.normal, 5), 0.5).x;
        let beat = saturate(sin(K(0).x * at.time * K(1).x - K(2).x) * K(3).x + K(4).x) - K(5).x;
        let wave = sin(K(16).xyz * at.time * K(17).xyz - K(18).xyz) * K(19).xyz + K(20).xyz;
        let rim = Power(K(12).xyz - edge, K(13).xyz) * (beat * K(6).xyz + K(7).xyz) * K(14).xyz * K(15).xyz;
        let light = wave * K(21).xyz * Power(g.color, K(22).xyz) + rim;
        g.color = lerp(g.color, light, Power(marks.x, K(23).xyz)) + Power(marks.y, K(25).xyz) * K(24).xyz;
        g.glow += Power(K(8).x - edge, K(9).x) * K(10).x * Power(marks.x, K(11).x) + marks.y;
        g.Draw(o);
    }
}

// Lamps that a noise dims where a map says so, as far as the game has them do it.
// @program 0610860c1427f708
struct OwLampsDimmedByNoise : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 5);
        GearPatterns<5>(at, K(6), 7, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 31);
        let noise = M<6>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        let dimmed = g.glow * lerp(g.lamp, noise, M<7>(at.uv0).x);
        g.glow += (K(2).x - g.lamp) * (dimmed - g.glow) * Live(0) * K(3).x;
        g.Draw(o);
    }
}

// Pharah's enchanted armour, whose lamps take the colours of a curve by two looks at one noise.
// @program 061089f20341ad8f
struct OwPharahEnchanted : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 6);
        HeroEdges(M<6>(at.uv0).xy, 7, g);
        let noise = M<5>(at.Moved(at.uv0, 0, 1)).x * M<5>(at.Moved(at.uv0, 2, 3)).x;
        g.color = lerp(g.color, Curve<4>(fmod(noise, K(4).x), 0.5).xyz, g.lamp * saturate(g.glow));
        g.Draw(o);
    }
}

// ---- What the game changes -------------------------------------------------------------------

// Symmetra's teleporter, whose lamps have one of two colours, as OwSymmetraOasis.
// @program 06109bde37736fbd
struct OwSymmetraRomantic : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 3);
        GearPatterns<5>(at, K(4), 5, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 29);
        g.color = lerp(g.color, lerp(K(1).xyz, K(2).xyz, Same(K(0).x, Live(0))), g.glow);
        g.Draw(o);
    }
}

// A liquid that fills Ana's grenade along the third UV set as the game says, in one of two kinds. It
// shows where the grenade is glass; a second coat lies over all of it. In the game it is a little
// different in the shade, ours is as in the sun.
// @program 0610ffc476f3b243
// @maps 0 1 2 3 5 6 9 11 12 13 15 8
struct OwAnaGrenade : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // How far a point is behind the front that row @p row has, which a noise frays.
    static float3 Behind(OwAt at, float noise, int row)
    {
        return saturate(noise * (K(row).xyz - at.uv2.x));
    }

    // The colours of its two kinds are in one map.
    static float3 OfKind(float along, float one, float other)
    {
        return lerp(Curve<5>(along, one).xyz, Curve<5>(along, other).xyz, Live(2));
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 31);
        GearPatterns<11>(at, K(32), 33, 1.0 - GearPlated<6>(at, 57), g);
        GearPlate<6, 6>(at, 57, g);

        let noise = M<8>(K(7).xy * at.uv2 + at.time * K(8).xy).x;
        let lamp = M<1>(at.uv0).x;
        let charge = (MClamp<9>(at.uv2).x + lamp) * Live(0);
        let stream = OfKind(charge * K(5).x * Behind(at, noise, 4).x, 7.0 / 12.0, 5.0 / 12.0);

        // What was in it goes out from the one end or from the other.
        let leaves = smoothstep(K(9).x, K(0).x, K(10).x - Behind(at, noise, 11).x + Live(2));
        let comes = smoothstep(K(9).x, K(0).x, Behind(at, noise, 6).x + Live(2));
        let inside = lerp(K(26).xyz, K(27).xyz, lerp(leaves, comes, Live(1))) * g.color;
        let glass = (g.color + OfKind(lamp, 11.0 / 12.0, 0.75) * (1.0 - lamp)) * lamp;
        let body = lerp(glass, inside, M<7>(at.uv0).x);
        let filled = lerp(body, stream, saturate(Behind(at, noise, 28) * charge * K(29).xyz));
        let bright = stream.x * saturate(Behind(at, noise, 16).x * charge * K(17).x);

        // The game takes the first axis of its waves for the second too.
        let waves = at.Bend(Bump(MClamp<10>(at.uv2)));
        let wavy = float3(waves.x * K(0).x, waves.x * K(0).x, waves.z);

        let metal = M<6>(at.uv0).x;
        g.color = lerp(filled, g.color, metal);
        g.glow = lerp(lerp(bright, K(18).x, lamp), g.glow, metal);
        g.normal = lerp(g.normal, wavy, Behind(at, noise, 19) * charge * K(20).xyz);
        g.coat = M<4>(at.uv0).x;
        g.Draw(o);
    }
}

// Noises that sparkle over what the second tint marks, more of them by the angle: they colour it, make
// it glow, and make it as glossy and as reflecting as they say.
// @program 06109ede8fa1af40
// @maps 0 1 2 3 4 5 6 9 12 13 8
struct OwGearNoiseSparkle : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(14).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 14);
        GearPatterns<10>(at, float4(K(15).yzw, K(16).x), 17, 1.0 - GearPlated<7>(at, 47), g);
        GearPlate<7, 7>(at, 47, g);
        let tints = M<5>(at.uv0).xy;
        g.Tints(tints, 41);

        let uv = at.Sets(K(6).z, K(6).y, K(6).x);
        let once = M<9>(uv * K(4).xy + at.time * K(5).xy).x;
        let twice = M<9>(at.time * K(2).xy * K(3).xy + (uv + K(0).xy) * K(1).xy).x;
        let sparkle = tints.y * M<8>(uv * K(7).xy).x * once * twice;
        let edge = Curve<6>(GearFacing(at, g.normal, 8), 0.5).x;
        g.color = lerp(g.color, K(8).xyz + (saturate(edge) - K(8).x) * K(9).xyz, sparkle * edge);
        g.glow += sparkle * edge * K(10).x;
        g.gloss = lerp(g.gloss, K(11).x, sparkle * edge);
        g.reflectance = lerp(g.reflectance, sparkle * edge * K(12).x, sparkle);
        g.Draw(o);
    }
}

// Mei's blaster: a relief under its surface, as OwSojournRelief, over which frost grows on the third
// UV set as the game says. The game lights it as something that light spreads in, and packs with
// its gloss how far; ours is ordinary there.
// @program 0610995b78aa3564
// @maps 0 1 2 3 4 6 9 12 13 14 8
struct OwMeiLichQueen : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // Colour, gloss and the rest freeze at paces of their own.
    static float3 Frozen(float frost, int row)
    {
        return saturate(frost - saturate(K(row).xyz - (Live(0) + Live(1)) * K(row + 1).xyz));
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let plated = GearPlated<6>(at, 46);
        let relief = LookIntoRelief<4>(at, plated, 16);
        var g = GearInRelief<2, 3>(at, relief, 15, K(17).y);
        GearPatternsBy<10>(at, relief.inside, float4(K(20).zw, K(21).xy), 22, 1.0 - plated, g);
        GearPlate<6, 6>(at, 46, g);
        TintRelief(relief.height, K(18).xyz, K(19).xyz, K(20).y, g);
        g.glow += smoothstep(0.0, 1.0, relief.height * K(20).x) * K(19).w * g.bare;

        let grown = M<8>(at.uv2).x;
        let picture = M<9>(at.uv2).x;
        let frost = grown * picture;
        let ice = frost * Curve<5>(dot(K(0).xyz + at.v, at.uv2.xyy), 0.5).x * K(10).xyz * K(11).xyz;
        g.color = lerp(g.color, ice, Frozen(frost, 12));
        g.reflectance = lerp(g.reflectance, K(7).x, Frozen(frost, 8).x);
        g.gloss = lerp(g.gloss, K(4).x, Frozen(frost, 5).x);
        g.normal = normalize(g.normal + saturate(Frozen(frost, 2) * K(1).xyz) * at.Bend(Bump(M<7>(at.uv2))));
        // There its colour has the occlusion in it.
        if (M<4>(at.uv0).x * g.bare * K(51).z > 0.0)
        {
            g.color *= g.occlusion;
            g.occlusion = 1.0;
        }
        g.Draw(o);
    }
}

// Echo's arms at the beach: two streams, one along the second UV set, and her suit over them. She
// burns away along the third.
// @program 06109c91c4c19904
// @maps 0 1 2 4 5 6 7 8 9 10 11 13
struct OwEchoSurfsUpArms : IOwGraph
{
    // How the game's dice fell, of what the paces of the noises may differ by.
    static const float2 kArmDice = float2(0.0019034, 0.276932);
    static const float2 kBodyDice = float2(0.0197767, 0.0098056);

    static const bool kLit = true;
    static const bool kDepth = false;

    static float2 Pace(float2 dice, float least, float most)
    {
        return Curve<3>(0.0, least).zw + dice * Curve<3>(0.0, most).xy;
    }

    // A noise that another stirs: the middle of that, and its strength.
    static float2 Stirred(float stir, int row)
    {
        return (stir - K(row).xy) * K(row + 1).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let gone = saturate((K(34).x - at.uv2.x - Live(0)) / K(35).x);
        let burning = MClampU<11>(at.uv2).x;
        if (lerp(K(33).x, gone, burning) < 0.001)
            discard;

        let stir = M<6>((Pace(kArmDice, 0.1, 0.3) * at.time + at.uv1) * K(5).xy).x;
        let streams = M<7>((Stirred(stir, 6) + at.uv1) * K(8).xy + at.time * K(9).xy).x +
                      M<7>((Stirred(stir, 1) + at.uv1) * K(3).xy + at.time * K(4).xy).x;
        let flow = streams * M<8>(at.time * K(0).xy + at.uv1).x;
        let shore = MClamp<10>(at.uv1).x;
        let there = MClamp<9>(at.uv1).x;
        let arm = Curve<3>(lerp(shore, K(11).x, flow * K(10).x) * there, 0.7).xyz;

        let stirBody = M<6>(at.Moved(at.uv0, 17, 18)).x;
        let first = M<5>(Stirred(stirBody, 15) + at.Moved(at.uv0, 13, 14)).x;
        let paced = Pace(kBodyDice, 0.3, 0.5) * at.time + at.uv0;
        let second = M<4>(Stirred(stirBody, 20) + paced * K(19).xy).x;
        let facing = at.Facing(K(12).xyz);
        let body = Curve<3>(Curve<3>(facing, 0.5).z * first * second * K(22).x, 0.9).xyz;

        let edge = Curve<3>(facing, 0.1).xy;
        let lamps = Power(M<1>(GearUv(at, K(37).z)).x, 2.2) * K(37).x;
        let front = lerp(K(23).x, K(24).x, saturate((K(25).x - at.uv2.x - Live(0)) / K(26).x));
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        o.color = lerp(arm + body, M<0>(at.uv0).xyz, K(32).xyz);
        o.reflectance = edge.y * K(31).x;
        o.gloss = K(30).x;
        o.occlusion = M<0>(GearUv(at, K(37).y)).w;
        o.glow = there * lerp(shore, K(28).x, flow * K(27).x) + burning * front + edge.x + lamps * K(29).x;
    }
}

// ---- Along a blade ---------------------------------------------------------------------------

// Genji's sword, as OwGenjiRunningLight without its dice.
// @program 0610c4d379ec5917
struct OwGenjiRunningCurve : IOwGraph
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
        g.color += M<11>(uv).x * g.glow * K(4).xyz * Curve<5>(along, 0.5).xyz;
        g.Draw(o);
    }
}

// Another of his, untinted.
// @program 061083c64e74a2d8
struct OwGenjiRunningStar : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<9>(K(3).xy * at.uv0).x - Live(0) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 6);
        GearPatterns<6>(at, K(7), 8, 1.0 - GearPlated<7>(at, 32), g);
        GearPlate<7, 8>(at, 32, g);
        let uv = GearRunningUv(at);
        g.color += M<10>(uv).x * g.glow * K(4).xyz * GearRunning<4>(WornAlong(at, uv));
        g.Draw(o);
    }
}

// Mizuki's glaive. A light sweeps over it as far as the game says, and uncovers it.
// @program 0610e6dce7e2373c
struct OwMizukiSweep : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let slid = Curve<5>(Live(0), 0.25);
        if (MBorderU<10>(at.uv2 * K(3).xy + slid.zw).x < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 6);
        GearPatterns<7>(at, K(7), 8, 1.0 - GearPlated<8>(at, 38), g);
        GearPlate<8, 9>(at, 38, g);
        g.Tints(M<4>(at.uv0).xy, 32);
        let sweepUv = at.uv2 * K(1).xy + slid.xy;
        let sweep = MClamp<11>(sweepUv).x * (sweepUv.x >= 0.0 && sweepUv.x <= 1.0 ? 1.0 : 0.0);
        g.color = lerp(g.color, Curve<5>(sweep, 0.75).xyz, sweep);
        g.glow += sweep * K(4).x;
        g.Draw(o);
    }
}
