// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: heroes' gear, machines and things of the maps, solid
// and lit, that glow by the angle, as light runs through them or as the game says.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.ow_graph;
import ow_inputs;
import ow_light;

// ---- Blades and grenades -------------------------------------------------------------

// Genji's short sword, of streams of light alone.
// @program 0610b5af63e62558
struct OwGenjiShortSword : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let streams = M<4>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        let edge = Power(K(3).x - saturate(GearFacing(at, o.normal, 4)), K(5).x);
        o.color = Power(K(7).xyz - saturate(GearFacing(at, o.normal, 8)), K(9).xyz) * streams;
        o.reflectance = M<3>(at.uv0).x;
        o.gloss = K(4).x;
        o.occlusion = K(2).x;
        o.glow = streams * edge * K(6).x;
    }
}

// Sierra's grenade: a pattern that pulses along it, brightest in the middle, and in
// another colour once it is thrown.
// @program 0610e67c6f160b3d
struct OwSierraGrenade : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 15);
        let pulse = Curve<4>(frac(at.time * K(1).x + K(2).x * at.uv1.y), 0.5).x;
        let light = M<5>(K(0).xy * at.uv1.yx).x * pulse * K(5).x * K(8).x;
        let level = light * Power(GearFacing(at, g.normal, 6), K(7).x) + K(9).x -
                    Power(GearFacing(at, g.normal, 10), K(11).x) * K(12).x;
        g.glow += M<6>(at.uv0).x * K(4).x * level;
        g.color = lerp(g.color, g.color * K(3).xyz, Live(0));
        g.Draw(o);
    }
}

// Venture's drill, whose lamps two noises stir where a map says.
// @program 0610a272b6b996c1
struct OwVentureDrill : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 9);
        let uv = at.uv0 + Same(K(2).y, K(0).x) * at.uv1 + Same(K(2).y, K(2).x) * at.uv2;
        let noise = M<5>(uv * K(0).xy + at.time * K(1).xy).x * M<4>(at.time * K(4).xy + uv * K(3).xy).x;
        g.glow = Power(lerp(g.glow, g.glow * noise * K(5).x, M<6>(at.uv0).x * K(6).x), K(7).x);
        g.Draw(o);
    }
}

// Reaper of eight bits, whose lamps are stirred so too.
// @program 0610bdd35d32066a
struct OwReaperEightBit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(9).w)).x < 0.5)
            discard;
        var g = GearMaps<3, 4>(at, 9);
        GearPatterns<6>(at, float4(K(10).yzw, K(11).x), 12, 1.0, g);
        g.Tints(M<5>(at.uv0).xy, 36);
        let uv = at.Sets(K(2).y, K(0).x, K(2).x);
        let noise = M<8>(uv * K(0).xy + at.time * K(1).xy).x * M<7>(at.time * K(4).xy + uv * K(3).xy).x;
        g.glow = Power(max(lerp(g.glow, g.glow * noise * K(5).x, M<9>(at.uv0).x * K(6).x), 1e-6), K(7).x);
        g.Draw(o);
    }
}

// Ramattra's arms: a skin of light that a noise from the world stirs, and dark metal which
// shows toward the edge.
float3 RamattraEdge(OwAt at, float3 normal, int row)
{
    let inner = saturate(Power(GearFacing(at, normal, row + 1), K(row + 2).xyz));
    return Power(K(row).xyz - saturate(inner * K(row + 3).xyz), K(row + 4).xyz);
}

// @program 061087cecd28f7b5
struct OwRamattraArms : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        let facing = Curve<4>(GearFacing(at, o.normal, 11), 0.25);
        let around = lerp(at.uv0, at.place.xy, K(0).xy);
        let noise = M<6>(around * float2(K(3).x, K(2).x) + float2(K(4).x, K(1).x) * at.time).x;
        let bend = Curve<4>(at.uv0.y, 0.25).y * noise * K(10).xy;
        let waves = (sin(K(5).xy * at.uv0) * K(6).xy + K(7).xy) * K(8).xy;
        let streams = M<5>(at.time * K(9).xy + bend + waves).x;
        let light = Curve<4>(lerp(facing.z, (streams + facing.z) * K(12).x, facing.z), 0.75).xyz;
        o.color = K(29).xyz * K(30).xyz * RamattraEdge(at, o.normal, 24) + light;
        o.reflectance = K(23).x;
        o.gloss = K(21).x - facing.z * K(22).x;
        o.occlusion = M<0>(GearUv(at, K(32).y)).w;
        o.glow = facing.x * K(20).x + light.x + RamattraEdge(at, o.normal, 13).x * K(18).x * K(19).x;
    }
}

// ---- As the game says ------------------------------------------------------------------

// The fire in the block Junkrat throws, which beats, cut as it goes.
// @program 0610f1bba96a6097
struct OwJunkratBlock : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<5>(K(1).xy * at.uv0).x - Live(3) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 3);
        g.glow *= Curve<4>(fmod(K(0).x * at.time, K(0).x), 0.5).x;
        g.color = lerp(g.color, Curve<4>(Live(0), 0.5).yzw, saturate(g.glow));
        g.Draw(o);
    }
}

// Machines flash when they are hit, in a curve's colour by the angle and as strongly as
// @p level, for which their lamps are turned round.
void MachineFlash(OwAt at, float hit, float of, float level, inout GearLook g)
{
    let edge = Curve<4>(GearFacing(at, g.normal, 0), of).x;
    g.color = lerp(g.color, Curve<4>(Live(0), of).yzw, edge * hit);
    g.glow = lerp(g.glow, level * edge, hit);
}

// Worn paint where a map says.
// @program 0610b2bfe6288e50
struct OwArtillery : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 7);
        GearPatterns<5>(at, K(8), 9, 1.0, g);
        let wear = M<6>(K(1).xy * at.uv0 + K(2).xy).x;
        let worn = M<7>(at.uv0).x;
        g.color = lerp(g.color, g.color * wear, worn);
        g.gloss = lerp(g.gloss, wear * K(5).x, worn);
        MachineFlash(at, Live(1), 0.5, abs(K(3).x - g.glow) * K(4).x, g);
        g.Draw(o);
    }
}

// And an engine that glows.
// @program 06108b20340b449f
struct OwVulture : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 16);
        GearPatterns<5>(at, K(17), 18, 1.0, g);
        let rough = M<9>(K(1).xy * at.uv0 + K(2).xy).x;
        let wear = M<8>(K(3).xy * at.uv0 + K(4).xy).x;
        let worn = M<6>(at.uv0).x;
        let engine = M<7>(at.uv0).x;
        g.color = lerp(g.color, g.color * rough * wear * K(13).xyz, worn);
        g.color = lerp(g.color, Curve<4>(engine, 0.75).xyz, abs(engine * K(14).xyz));
        g.gloss = lerp(g.gloss, wear * K(11).x * K(12).x, worn);
        let turned = abs(K(7).x - (g.glow * K(8).x + engine) * K(9).x) * K(10).x;
        g.glow = (engine + g.glow * K(5).x) * K(6).x;
        MachineFlash(at, Live(1), 0.25, turned, g);
        g.Draw(o);
    }
}

// A turret whose barrels are hot: at rest its paint is worn, and as it is built or taken
// apart a curve says how far it is plain.
// @program 0610fae549e4e2b4
struct OwTwinCannon : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // The paint, by a noise that is stronger the farther it is.
    static float3 Paint(float noise, float far, float3 base, float gloss, int row)
    {
        return abs(lerp(Power(noise, (K(row + 1).xyz - far) * K(row).xyz), base, gloss));
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.54216, 0.062395, 0.97288);
        var g = GearMaps<2, 3>(at, 23);
        GearPatterns<5>(at, K(24), 25, 1.0, g);
        let hot = M<9>(at.uv0).x;
        let noise = M<6>(K(3).xy * at.uv0 + K(4).xy).x;
        let wear = M<7>(K(1).xy * at.uv0 + K(2).xy).x;
        let worn = M<8>(at.uv0).x;
        let far = Curve<4>(K(5).x * Live(1), 0.375).xy;
        let plain = saturate(far.y);
        let lamps = g.glow;
        let lights = hot + lamps;

        let heat = hot * (Curve<4>(hot, 0.875).xyz * kDice + Curve<4>(hot, 0.625).xyz);
        let lit = lerp(K(14).xyz, g.color, plain) * lerp(lights * K(15).xyz, lamps, plain);
        let paint = lerp(Paint(noise, far.x, g.color, g.gloss, 16),
                         wear * K(19).xyz * (K(18).xyz - hot), worn);
        let clean = Paint(noise, far.x, g.color, g.gloss, 20);
        g.color = lerp(heat, lit, plain) + g.color * lerp(paint, clean, plain);
        g.gloss = lerp(g.gloss, wear * K(12).x * K(13).x, worn * (1.0 - plain));
        g.occlusion = lerp(K(6).x, g.occlusion, saturate(far.x * K(7).x));
        g.glow = lerp(lights * K(8).x, lamps, plain);
        let turned = abs(K(9).x - lerp(lights * K(10).x, lamps, plain)) * K(11).x;
        MachineFlash(at, Live(2), 0.125, turned, g);
        g.Draw(o);
    }
}

// ---- Light that spreads over trees and crystals ------------------------------------------

// Two looks at a map. How strong each is a curve says, by a number.
float2 GearSpread<let kMap : int>(OwAt at, int first, int second)
{
    return float2(M<kMap>(at.uv0 * K(first).xy).x, M<kMap>(at.uv0 * K(second).xy + K(second + 1).xy).x);
}

// @program 0610ac00dfac4dcb
struct OwTwistedTree : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let base = M<0>(at.uv0).xyz;
        let packed = M<3>(at.uv0).xyz;
        let spread = dot(GearSpread<5>(at, 0, 1), Curve<4>(Live(0), 0.25).xy);
        let light = Curve<4>(spread, 0.75).xyz;
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        o.color = lerp(base, light, spread);
        o.reflectance = packed.x;
        o.gloss = OwGloss(packed);
        o.occlusion = M<0>(GearUv(at, K(5).y)).w;
        o.glow = o.color.x;
    }
}

// ---- What is looked into -----------------------------------------------------------------

// Down through the layers of a relief until one is under it, then between that and the last,
// as OwLookInto does. @p uv is where the look begins, @p layers how many there are seen from
// the side and straight on, @p depth how deep it is in @p uv.
[ForceInline]
float2 GearLookInto<let kHeight : int>(OwAt at, float2 uv, float2 layers, float depth)
{
    let way = normalize(float3(dot(at.t, at.v), dot(at.b, at.v), dot(at.n, at.v)));
    let layer = 1.0 / lerp(clamp(layers.x, 1.0, 100.0), clamp(layers.y, 1.0, 50.0), saturate(way.z));
    let step = float2(way.x, -way.y) * layer * depth;
    let dx = ddx(uv);
    let dy = ddy(uv);
    var found = uv;
    var height = M<kHeight>(uv).x;
    float down = 0.0;
    [loop]
    for (int i = 0; i < 100; ++i)
    {
        if (down >= height)
            break;
        found -= step;
        down += layer;
        height = OwMap<kHeight>().SampleGrad(sampWrap, found, dx, dy).x;
    }
    let before = OwMap<kHeight>().SampleGrad(sampWrap, found + step, dx, dy).x;
    return found + step * ((height - down) / (height - layer - before));
}

// Crystals, in whose depth a picture and a light lie, with veins that light up as the tree
// does.
// @program 0610a0cf8215748d
struct OwCrystalCluster : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float2 kDice = float2(0.8425, 0.69814);
        let scale = K(1).x;
        let found = GearLookInto<10>(at, scale * at.uv0, K(0).xx, K(1).y * scale);
        let deep = M<6>(at.uv0).x * M<10>(found).x;
        let picture = M<11>(lerp(at.uv0, found / scale, saturate(deep * K(2).xy)));
        let inner = Curve<4>(M<10>(found).x, 0.625).xyz;
        let drift = Curve<4>(0.0, 0.125);
        let noise = M<7>(((drift.xy + drift.zw * kDice) * at.time + at.uv1) * K(0).xy).x;

        let spread = GearSpread<8>(at, 3, 4) * Curve<4>(Live(0), 0.375).xy;
        let level = Power(spread.y, K(6).x) * K(7).x + Power(spread.x, K(8).x) * K(9).x;
        let veins = Curve<4>(level * K(10).x, 0.875).xyz;
        let stirred = lerp(picture.xyz, inner, saturate(deep * K(14).xyz)) * noise * K(15).xyz;
        let steady = lerp(picture.xyz, inner, saturate(deep * K(12).xyz)) * K(13).xyz;
        let packed = M<5>(at.uv0).xy;
        o.normal = at.Bend(Bump(M<9>(at.uv0)));
        o.color = veins + (stirred + veins + steady) * K(11).xyz;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = picture.w;
        o.glow = veins.x + Power(M<1>(GearUv(at, K(18).z)).x, 2.2) * K(18).x;
    }
}

// Hazard's spikes: what lies in them glows, and each half of him, by the second UV set, is
// brighter or goes out by a number of its own. A line of light goes along the edge where he
// is cut away.
float3 HazardHalf(OwAt at, int row)
{
    return Ge(K(row).xyzz, at.uv1.xxxx).xyz;
}

float3 HazardHalves(OwAt at, float3 color, int row)
{
    let one = color * lerp(float3(1.0, 1.0, 1.0), K(1).xyz, HazardHalf(at, 2) * Live(0));
    let other = lerp(color, color * Live(1), K(5).xyz - HazardHalf(at, 6));
    return lerp(other, one, HazardHalf(at, row));
}

// @program 0610c2d95c74ce08
struct OwHazardSpikes : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let slide = at.uv1 * K(9).xy + Curve<4>(0.0, 0.75).xy;
        let shape = MClamp<7>(slide).x * (slide.y >= 0.0 && slide.y <= 1.0 ? 1.0 : 0.0);
        let left = M<6>(at.uv1 * K(11).xy + K(12).xy).x * shape - Live(2);
        if (saturate(left) + HazardHalf(at, 23).x < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 25);
        let scale = K(0).w;
        let found = GearLookInto<5>(at, scale * at.uv0, K(0).yz, K(3).x * scale);
        let height = M<5>(found).x;
        let color = g.color + g.color * Curve<4>(height * K(4).x, 0.25).xyz;
        let line = saturate(K(20).xyz - Power(abs(left - K(0).x) / K(21).xyz, K(22).xyz));
        g.color = lerp(HazardHalves(at, color, 16), K(17).xyz, (K(18).xyz - HazardHalf(at, 19)) * line);
        g.glow = HazardHalves(at, color, 14).x + K(15).x;
        g.occlusion += height * K(13).x;
        g.Draw(o);
    }
}
