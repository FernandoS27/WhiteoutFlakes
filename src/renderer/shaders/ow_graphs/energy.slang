// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: what glows, streams and flickers on things and
// heroes.
//
// Most look a sum of moving noise up in a row of curves, which gives it its colours.
// ============================================================================

import ow_graphs.ow_graph;

// The game throws dice for each thing it draws. Ours always fall the same.
static const float kDice0 = 0.79663;
static const float kDice1 = 0.009302;
static const float kDice2 = 0.25819;

// ---- Moira's arm --------------------------------------------------------------------

// The first noise bends the second, which cuts the third.
float2 MoiraNoise(OwAt at, float slide)
{
    let bend = M<2>(float2(K(4).x, K(3).x * slide) + K(5).xy + (K(6).xy * at.time + at.uv0) * K(7).xy).x;
    let first = M<4>((bend - K(12).xy) * K(13).xy + (K(10).xy * at.time + at.uv0) * K(11).xy +
                     float2(K(4).y, K(8).x * slide) + K(9).xy).x;
    let second = MClamp<3>(K(15).xy + float2(K(4).z, K(14).x * slide) +
                           (K(16).xy * at.time + at.uv0) * K(17).xy).x;
    return float2(bend, first * second);
}

// @program 0610d29c4232238e
struct OwMoiraVeins : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let veins = M<1>(at.uv0).x;
        let noise = MoiraNoise(at, Live(0)).y;
        let life = Curve<0>(0.0, 0.16667);
        let edge = Curve<0>(at.Facing(K(2).xyz), 0.16667);
        let level = saturate(noise * K(1).x + K(0).x);
        let dark = life.z * ((level - K(2).x) * K(22).xyz + K(23).xyz) * edge.w *
                   (noise * K(25).xyz + K(24).xyz);
        let bright = (noise * K(27).xyz + K(26).xyz) * life.y * Curve<0>(level, 0.5).xyz * edge.w;
        let rest = Curve<0>(0.0, 0.5).w *
                   Curve<0>(saturate(noise * K(19).x + K(18).x) *
                            saturate(noise * edge.x * K(20).x * K(21).x), 0.83333).xyz;
        o.color = veins * (bright - dark) * Live(1) + lerp(rest, dark, veins);
        o.glow = K(4).w;
    }
}

// @program 06109e65dffee84f 0610abfb5c272254
struct OwMoiraGrasp : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let slide = Live(0) + Live(1);
        let life = Curve<0>(0.0, 0.125);
        let bend = M<3>(float2(K(6).x, slide * K(5).x) + K(7).xy + (K(8).xy * at.time + at.uv0) * K(9).xy).x;
        let first = M<2>((bend - K(14).xy) * K(15).xy + (K(12).xy * at.time + at.uv0) * K(13).xy + K(11).xy +
                         float2(K(6).y, slide * K(10).x)).x;
        let second = M<1>((K(18).xy * at.time + at.uv0) * K(19).xy + K(17).xy +
                          float2(K(6).z, slide * K(16).x)).x;
        let noise = first * second;
        let edge = Curve<0>(at.Facing(K(4).xyz), 0.125);
        let level = noise * K(20).x * saturate((noise * K(23).x + K(22).x) * edge.y * K(21).x);
        let rest = life.w * Curve<0>(level, 0.875).xyz;
        let healing = life.w * Curve<0>(level, 0.375).xyz;
        let harming = life.z * Curve<0>(saturate((noise * K(3).x + K(2).x) * edge.x * K(1).x) * noise *
                                        K(0).x, 0.625).xyz;
        let share = saturate(Live(2) + Live(3) + K(26).xyz - K(28).xyz + saturate(noise * K(27).xyz));
        o.color = rest + ((healing - K(25).xyz) * Live(2) + K(24).xyz - rest + K(25).xyz +
                          (harming - K(24).xyz) * Live(3)) * share;
        o.glow = lerp(K(29).x, K(30).x, Live(3));
    }
}

// @program 0610b4d689e5e042
struct OwMoiraFade : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = M<1>(float2(K(4).x, K(3).x * Live(1)) + K(5).xy + (K(6).xy * at.time + at.uv0) * K(7).xy).x;
        let first = M<3>((bend - K(12).xy) * K(13).xy + (K(10).xy * at.time + at.uv0) * K(11).xy +
                         float2(K(4).y, K(8).x * Live(1)) + K(9).xy).x;
        let second = MClamp<2>(K(15).xy + float2(K(4).z, K(14).x * Live(1)) +
                               (K(16).xy * at.time + at.uv0) * K(17).xy).x;
        let noise = first * second;
        let level = noise * K(19).x + K(18).x;
        let edge = Curve<0>(at.Facing(K(2).xyz), 0.5).y;
        let sweep = MClampV<4>((bend - K(0).xy) * K(1).xy + at.uv0 - Live(0)).x;
        let healing = Curve<0>(0.0, 0.5).x * noise * Curve<0>(level, 0.83333).xyz * edge * K(20).xyz *
                      (sweep + K(21).xyz) * K(22).xyz;
        let harming = Curve<0>(0.0, 0.16667).x * noise * Curve<0>(level, 0.16667).yzw * edge * K(23).xyz *
                      (sweep + K(24).xyz) * K(25).xyz;
        o.color = lerp(healing, harming, Live(2));
        o.glow = K(4).w;
    }
}

// ---- Noise in a curve's colours, brighter toward the edge ------------------------------

// @program 0610ad50fdafacb7 0610fd4138b51a05
struct OwRimNoise : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(7).x, K(2).y);
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.25);
        let bend = M<1>((uv + K(1).xy * at.time) * K(2).xy).x;
        let noise = M<2>((uv + K(8).xy * at.time) * K(9).xy).x *
                    M<3>((bend - K(5).xy) * K(6).xy + (uv + K(3).xy * at.time) * K(4).xy).x;
        o.color = Curve<0>(edge.y * noise * K(10).x, 0.75).xyz;
        o.reflectance = K(7).x;
        o.gloss = K(7).y;
        o.glow = edge.x * K(11).x;
    }
}

// Sigma's spheres.
// @program 06109f3b85842652
struct OwSigmaSphere : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(6).y, K(6).x);
        // How strongly one bends the other, by a die that falls toward its ends.
        static const float kFall = 0.5429 - 0.5;
        let life = Curve<0>(0.0, 0.25);
        let bends = life.y + life.z * (1.0 - 2.0 * kFall * kFall);
        let bend = M<1>((uv + K(1).xy * at.time) * K(2).xy).x;
        let noise = M<2>((uv + K(7).xy * at.time) * K(8).xy).x *
                    M<3>(bends * (bend - K(5).xy) + (uv + K(3).xy * at.time) * K(4).xy).x;
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.75).x;
        let base = Curve<0>(at.Facing(K(0).xyz), 0.25);
        o.color = Curve<0>(noise * K(9).x * (kDice0 * edge + base.w), 0.75).yzw;
        o.reflectance = K(0).x;
        o.gloss = K(6).z;
        o.glow = base.x * Live(0) * K(10).x;
    }
}

// @program 061083116a7a78c9
struct OwDicedNoise : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(0).z, K(0).w);
        let bend = M<1>((uv + K(2).xy * at.time) * K(3).xy).x;
        let noise = M<3>((bend - K(6).xy) * K(7).xy + (uv + K(4).xy * at.time) * K(5).xy).x *
                    M<2>((uv + K(8).xy * at.time) * K(9).xy).x;
        let level = noise * Curve<0>(at.Facing(K(1).xyz), 0.25).x * K(10).x;
        o.color = Curve<0>(level, 0.25).yzw + Curve<0>(level, 0.75).xyz * float3(0.28569, 0.11201, 0.19938);
        o.reflectance = K(12).y;
        o.gloss = K(12).x;
        o.glow = ((saturate(at.Facing(K(1).xyz)) - K(0).x) * K(0).y + K(0).z) * K(11).x;
    }
}

// Hazard's spikes: a band of light runs along the second UV set.
// @program 0610b3bf4d4e117b
struct OwSpike : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<5>(at.uv0).x;
        let packed = M<1>(at.uv0);
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.25);
        let band = M<2>(float2((K(3).x * at.time * K(4).x + at.uv1.x) * K(5).x + K(3).x,
                               K(1).x * Live(0) + (at.time * Live(1) * K(2).x * K(4).y + at.uv1.y) *
                                   K(5).y)).x;
        o.normal = at.Bend(Bump(M<3>(at.uv0)));
        o.color = mask * Curve<0>(edge.y * K(7).x * saturate(Power(band, K(6).x)), 0.75).xyz * Live(2) *
                  M<4>(at.uv0).xyz;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.glow = mask * edge.x * K(8).x;
    }
}

// Mei's gun: a gauge in one curve's colours, or, as it fires, another's.
// @program 0610e8328d315de2
struct OwMeiGauge : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<5>(K(2).xy * at.uv0).x;
        let around = OwGameWorld(at.n).xy * K(5).xy * K(6).xy + at.Aside() * float2(1.0, K(3).x) * K(4).xy;
        let shine = M<1>((around * K(7).xy + at.uv0) * K(8).xy).x;
        let level = lerp(shine * K(10).x * at.Facing(K(11).xyz) + K(9).x, K(12).x, M<2>(at.uv0).x * K(13).x);
        let least = Curve<0>(level, 0.16667);
        let more = Curve<0>(level, 0.5);
        let firing = least.yzw + more.xyz * float3(kDice0, kDice1, kDice2);
        let still = lerp(Curve<0>(level, 0.83333).xyz,
                         (picture * K(15).xyz + K(16).xyz - K(17).xyz) * K(14).xyz, saturate(K(18).xyz));
        let fired = lerp(firing, (picture * K(20).xyz + K(21).xyz - K(22).xyz) * K(19).xyz,
                         saturate(K(23).xyz));
        o.normal = lerp(at.Bend(Bump(M<3>(at.uv0))), at.Bend(Bump(M<4>(K(1).xy * at.uv0))),
                        saturate(K(26).xyz));
        o.color = lerp(still, fired, Same(K(0).x, Live(0)));
        o.reflectance = K(30).x;
        o.gloss = lerp(K(27).x, picture * K(28).x, saturate(K(29).x));
        o.glow = lerp(Curve<0>(at.Facing(K(0).xyz), 0.16667).x, K(24).x, saturate(K(25).x));
    }
}

// ---- Screens and signs --------------------------------------------------------------

// Two pictures that a third stirs, flickering, brighter toward the edge.
void DrawFlicker(OwAt at, float every, inout OwDrawn o)
{
    let bump = Bump(M<1>((K(4).xy * at.time + at.uv0) * K(3).xy));
    let share = M<3>((K(1).xy * at.time + at.uv0) * K(0).xy + bump.xy * K(2).xy).x;
    let picture = M<2>((K(6).xy * at.time + at.uv0) * K(5).xy + bump.xy * K(7).xy).xyz;
    o.color = Power(saturate(at.Facing(K(10).xyz)) + K(9).xyz, K(11).xyz) * share * picture *
              Curve<0>(fmod(at.time / every, every), 0.5).x;
    o.glow = K(8).x;
}

// @program 0610fadef21702f8
struct OwFlicker : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawFlicker(at, K(3).x, o);
    }
}

// @program 0610ac09aa2519b5
struct OwFlickerByShare : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawFlicker(at, K(0).x, o);
    }
}

// Shion's pistols: bands run along them up to where they are loaded.
// @program 0610817ee28e3037
struct OwLoadedBands : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let loaded = Live(0);
        let color = Curve<0>(loaded, 0.5).xyz;
        let from = K(2).x - at.uv0.x;
        let share = smoothstep(0.0, 1.0, ((K(4).x + K(5).x) * (K(3).x - loaded) - from) /
                               (K(0).x - at.uv0.x + K(1).x - from));
        let first = M<1>(K(9).xy * at.uv0 + at.time * K(10).xy).x;
        let noise = first * M<2>(K(7).xy * at.uv0 + first * K(6).xy + at.time * K(8).xy).x;
        let v = at.uv0.y;
        let wide = Power(sin(K(26).xyz * v - K(27).xyz) * K(28).xyz + K(29).xyz, K(30).xyz) * noise *
                   K(31).xyz;
        let fine = Power(sin(K(21).xyz * v - K(22).xyz) * K(23).xyz + K(24).xyz, K(25).xyz) * noise;
        let bands = wide + (fine * (K(20).xyz - K(19).xyz) + K(19).xyz - K(18).xyz) * color;
        let pulse = sin(K(33).xyz * at.time * K(34).xyz - K(35).xyz) * K(36).xyz + K(37).xyz;
        o.color = color * K(18).xyz + share * bands *
                  max(Ge(K(32), float4(loaded, loaded, loaded, loaded)).xyz, pulse);
        o.glow = share * K(11).x *
                 max(sin(K(13).x * at.time * K(14).x - K(15).x) * K(16).x + K(17).x, K(12).x >= loaded ? 1.0 :
                     0.0);
    }
}

// ---- Gauges --------------------------------------------------------------------------

// Ashe's dynamite: its fuse burns down.
// @program 0610c0c60f1f1286
struct OwDynamiteFuse : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = float2(K(2).x + at.uv0.x, K(1).x + at.uv0.y + abs(K(0).x - Live(1)));
        if (MBorderV<0>(uv).x < 0.001)
            discard;
        o.color = lerp(K(3).xyz, K(4).xyz, Live(0));
        o.glow = K(2).y;
    }
}

// Lucio's amplifier and its like: how full it is cuts it, in one song's colours or the
// other's.
// @program 0610c6e2bfc99a26
struct OwAmplifier : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<0>(at.uv0).x;
        let bend = M<3>((K(0).xy * at.time + at.uv0) * K(1).xy).x;
        let noise = M<1>((bend - K(2).xy) * K(3).xy + at.uv0).x;
        let full = MClamp<2>(float2(at.uv0.x, at.uv0.y - Live(0))).x;
        let level = float2((mask + noise * K(4).x) * mask * full, 0.0);
        o.color = lerp(MClamp<4>(level).xyz, MClamp<5>(level).xyz, Live(1));
        o.glow = (mask + noise * K(5).x) * mask * full;
    }
}

// @program 0610c357d6137970
struct OwAmplifierMasked : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<3>(at.uv0).x * MClamp<2>(float2(at.uv0.x, at.uv0.y - Live(0))).x;
        let base = M<0>(at.uv0).x;
        let bend = M<4>((K(0).xy * at.time + at.uv0) * K(1).xy).x;
        let noise = MClamp<1>((bend - K(2).xy) * K(3).xy + at.uv0).x;
        let level = float2(mask * (base + noise * K(4).x), 0.0);
        o.color = lerp(MClamp<5>(level).xyz, MClamp<6>(level).xyz, Live(1));
        o.glow = (base + noise * K(5).x) * mask;
    }
}
