// ============================================================================
// WhiteoutFlakes Renderer — WMO liquids (World of Warcraft MLIQ).
//
// 12.1's liquid programs (WMO_RENDER_RE.md part 9). At `waterDetail` 0 (§7-8):
// the `water` VS/PS, an animated frame over the DayNight's water colours, and
// the `magma` VS/PS, a scrolled frame. At 1 (§2, §6): `procwater`, the bump
// and foam UVs, and `mediumwater`, a bumped, lit body leaning toward a
// constant reflection colour. Reconstructed against retail DXBC in
// Wc3Shaders/wow_re_shaders/{vertex,pixel}/{water,magma,procwater,mediumwater}.
// The pass constants are the WMO program's (wmo_uber.slang); as there, 12.1's
// view space is world space here, in renderer units.
// ============================================================================

import wow_light;
import wmo_uber;

struct LiquidDrawData
{
    float4x4 world;
    // TEXCOORD0's matrix (12.1's vc13, vc14, vc16) and TEXCOORD1's (detail 0
    // vc17, vc18, vc20; detail 1 vc21, vc22, vc24), rows 0, 1 and 3:
    // uv' = x·r0.xy + y·r1.xy + r3.xy. At detail 1 uvRows is the first bump
    // set's, scale(F3).
    float4 uvRows[3];
    float4 depthRows[3];
    // vc29: .y the scroll added to the texture's u; at detail 1
    // ((ms % 10000)·π/10000, the two bump sets' scrolls, F8)
    float4 anim;
    float4 colorA;     // c20: the water colour and opacity at depth weight 0
    float4 colorB;     // c21: at weight 1
    float4 sunToward;  // c0: the direction toward the sun; .z its elevation
    float4 sunPos;     // c1: a positional sun, world
    float4 sunFalloff; // c2: (start, 1/range, on, -) in renderer units
    float4 ambient;    // c3
    float4 direct;     // c4
    float4 specular;   // c5: .rgb colour, .w exponent
    // .x fog: 0 none, 1 the zone's list, 3 the interior record; .y 12.1's
    // c44.w, which leaves the alpha unscaled when set
    float4 params;
    // Detail 1: the second bump set's matrix (vc17, vc18, vc20, scale(F4)),
    // the flow matrix (vc25, vc26, vc28), the reflection colour (c31), the
    // bump terms (c32: F13, F14, F15, F6) and the gains (c36: F12, F11, F9, F10).
    float4 bumpRows[3];
    float4 flowRows[3];
    float4 reflection;
    float4 bump;
    float4 gains;
}

[[vk::binding(2, 0)]] ConstantBuffer<LiquidDrawData> liquid : register(b2);

// Format 13 / 18 as the adapter uploads them; magma reads no colour.
struct LiquidVSInput
{
    float3 position : POSITION;
    float4 color    : COLOR0;
    float2 uv       : TEXCOORD0;
    float2 weight   : BLENDWEIGHT; // (colour weight, depth weight)
}

struct LiquidPSInput
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;
    float4 worldPos : TEXCOORD0; // 12.1's view position
    float4 depthUv  : TEXCOORD1; // .xy TEXCOORD1 through depthRows, .zw the texture's UV
    float4 raw      : TEXCOORD2; // .xy TEXCOORD1 as uploaded
}

float2 LiquidXform(float4 rows[3], float2 p)
{
    return p.x * rows[0].xy + p.y * rows[1].xy + rows[2].xy;
}

float4 LiquidFog(float4 color, float3 worldPos)
{
    if (liquid.params.x < 0.5)
        return color;
    if (liquid.params.x > 2.5)
        return WowApplyFog(pass.interiorFog, color, worldPos, 1.0, false, true, 1.0);
    return WowApplyFog(pass.fog, color, worldPos, 1.0, false, true, 1.0);
}

// `vertex/water`.
[shader("vertex")]
LiquidPSInput vsLiquidWater(LiquidVSInput input)
{
    LiquidPSInput o;
    let worldPos = mul(float4(input.position, 1.0), liquid.world);
    o.position = mul(mul(worldPos, pass.view), pass.projection);
    o.color = input.color;
    o.worldPos = float4(worldPos.xyz, 1.0);
    let uv = LiquidXform(liquid.uvRows, input.uv);
    o.depthUv = float4(LiquidXform(liquid.depthRows, input.weight), uv.x + liquid.anim.y, uv.y);
    o.raw = float4(input.weight, 0.0, 0.0);
    return o;
}

// `pixel/water`: the frame added to the lit water colour, a flat-normal
// specular, and the opacity ×1.25.
[shader("fragment")]
float4 psLiquidWater(LiquidPSInput i) : SV_Target
{
    let tex = tex0.Sample(samp0, i.depthUv.zw);
    let wc = lerp(liquid.colorA, liquid.colorB, i.depthUv.y);
    float fadeL = 1.0;
    if (0.0 < liquid.sunFalloff.z)
        fadeL = 1.0 - saturate(liquid.sunFalloff.y * (length(liquid.sunPos.xyz - i.worldPos.xyz) - liquid.sunFalloff.x));
    let sunK = saturate(liquid.sunToward.z) * fadeL;
    let lit = i.color * float4(liquid.direct.rgb * sunK + liquid.ambient.rgb, 1.0);
    float4 col = float4(lit.rgb * wc.rgb + tex.rgb, lit.a * wc.a);
    let H = normalize(liquid.sunToward.xyz - normalize(i.worldPos.xyz - pass.cameraPosWS.xyz));
    let spec = exp2(liquid.specular.w * log2(saturate(H.z))) * fadeL;
    col.rgb += (liquid.specular.rgb * spec + 0.25) * tex.a;
    if (liquid.params.y == 0.0)
        col.a *= 1.25;
    return LiquidFog(col, i.worldPos.xyz);
}

// `vertex/procwater` permutation 0, no ripple maps.
struct ProcWaterPSInput
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;    // .rgb COLOR
    float4 worldPos : TEXCOORD0;
    float4 bump0    : TEXCOORD1; // the coarse bump UVs
    float4 bump1    : TEXCOORD2; // the fine ones
    float4 foam     : TEXCOORD3;
    float4 depth    : TEXCOORD4; // .xy TEXCOORD1 through depthRows, .zw as uploaded
}

// The flow matrix on a bump UV. 12.1 reads its rows' .yx, so with the
// identity it swaps the axes.
float2 LiquidFlow(float2 p)
{
    return p.x * liquid.flowRows[0].yx + p.y * liquid.flowRows[1].yx + liquid.flowRows[2].yx;
}

[shader("vertex")]
ProcWaterPSInput vsLiquidProcWater(LiquidVSInput input)
{
    ProcWaterPSInput o;
    let worldPos = mul(float4(input.position, 1.0), liquid.world);
    o.position = mul(mul(worldPos, pass.view), pass.projection);
    o.color = float4(input.color.rgb, 1.0);
    o.worldPos = float4(worldPos.xyz, 1.0);
    let g = input.uv;
    var a = LiquidXform(liquid.bumpRows, (g + 0.5) * -0.03125);
    a.x -= liquid.anim.z;
    let b = LiquidXform(liquid.uvRows, g * 0.03125);
    let bs = float2(b.x + liquid.anim.y, b.y);
    o.bump0 = float4(LiquidFlow(bs), LiquidFlow(a));
    let s = 32.0 * liquid.anim.w;
    o.bump1 = float4(LiquidFlow(s * bs), LiquidFlow(s * a));
    // The foam wobbles by the model-space position.
    let w = float2(sin(liquid.anim.x * 4.0 + input.position.x), cos(liquid.anim.x * 2.0 + input.position.y));
    let f = 228.0 * b;
    o.foam = float4(f + 0.1 * w, (w * 0.05 + f) + 0.5);
    o.depth = float4(LiquidXform(liquid.depthRows, input.weight), input.weight);
    return o;
}

// `pixel/mediumwater` permutation 0: two bump pairs blended by distance, the
// body lit as at detail 0, leaning toward the reflection colour by the
// fresnel, a specular with a 0.2 floor, and the opacity ×1.25. Its normal is
// never renormalised.
[shader("fragment")]
float4 psLiquidMediumWater(ProcWaterPSInput i) : SV_Target
{
    // 12.1's camera-relative world position, in yards.
    let rel = (i.worldPos.xyz - pass.fog.frame.xyz) * pass.fog.frame.w;
    let dist = length(rel);
    let V = rel / dist;
    let n1 = tex0.Sample(samp0, i.bump0.xy).xy + tex0.Sample(samp0, i.bump0.zw).xy - 1.0;
    let n2 = (tex0.Sample(samp0, i.bump1.xy).xy + tex0.Sample(samp0, i.bump1.zw).xy - 1.0) * 1.4;
    let lod = min(1.0, dist * 0.001 + 0.2);
    let nb = liquid.bump.w * (lod * (n1 * 2.0 - n2) + n2);
    let n0 = nb * rsqrt(dot(nb, nb) + 1.0);
    let N = float3(liquid.bump.y * n0, 1.0);
    let fr = 1.0 - saturate(dot(-V, N));
    let fr2 = fr * fr;
    float fadeL = 1.0;
    if (0.0 < liquid.sunFalloff.z)
        fadeL = 1.0 - saturate(liquid.sunFalloff.y * (length(liquid.sunPos.xyz - i.worldPos.xyz) - liquid.sunFalloff.x));
    let lit = i.color.rgb * (liquid.direct.rgb * (saturate(liquid.sunToward.z) * fadeL) + liquid.ambient.rgb);
    let wc = lerp(liquid.colorA, liquid.colorB, i.depth.y + abs(0.1 * n0.y));
    let body = wc.rgb * lit;
    var col = (fr2 * 0.5 + 0.1) * (liquid.reflection.rgb - body) + body;
    let H = normalize(liquid.sunToward.xyz - V);
    let spec = exp2(liquid.specular.w * log2(saturate(dot(H, N)))) * fadeL + 0.199999988;
    col += liquid.gains.w * (liquid.specular.rgb * spec * fr2);
    return LiquidFog(float4(col, 1.25 * wc.a), i.worldPos.xyz);
}

// `vertex/magma`.
[shader("vertex")]
LiquidPSInput vsLiquidMagma(LiquidVSInput input)
{
    LiquidPSInput o;
    let worldPos = mul(float4(input.position, 1.0), liquid.world);
    o.position = mul(mul(worldPos, pass.view), pass.projection);
    o.color = float4(1.0, 1.0, 1.0, 1.0);
    o.worldPos = float4(worldPos.xyz, 1.0);
    o.depthUv = float4(0.0, 0.0, LiquidXform(liquid.uvRows, input.uv));
    o.raw = float4(input.weight, 0.0, 0.0);
    return o;
}

// `pixel/magma`: the frame, opaque, fogged.
[shader("fragment")]
float4 psLiquidMagma(LiquidPSInput i) : SV_Target
{
    return LiquidFog(float4(tex0.Sample(samp0, i.depthUv.zw).rgb, 1.0), i.worldPos.xyz);
}
