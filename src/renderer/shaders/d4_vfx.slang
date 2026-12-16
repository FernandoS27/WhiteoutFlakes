// ============================================================================
// WhiteoutFlakes Renderer — Diablo IV route A: the VFX family on meshes.
//
// `vfx_actor_blend_uber_unlit`'s pass-0 programs, ported term by term as
// d4_standard.slang ports the opaque families. Its four pixel permutations are
// one program here, switched by the material's noise-2 and distortion bits
// (material.v[21]). Unlit and forward: a coloured, dissolving, fresnel-faded
// surface the pass blends by its own factors. The `vNNN` names are the base
// permutation's SSA values.
//
// What the game feeds from the scene reads as nothing there: no fog or
// volumetrics, no helltide, recolor or damage tint (gameplay), and the scene's
// depth behind at the far plane, so the soft terms see open space. The actor
// is at rest: CBActor [0].x 1 and [58] (1, 1, 1, 0), the no-actor values of
// sub_140C91140.
//
// The vertex stage and the maps are d4_standard's, plus the game's samplers per
// map and what its programs interpolate: the fresnel, the vertex colour and
// each map's UV (per pixel, the UVs' rounding moves a texel's filter weights).
// ============================================================================

import d4_standard;

// The VFX maps (d4_material_block.cpp's kVfxSlots).
static const int kVColor = 0;    // 11
static const int kVAlpha = 1;    // 12: the shape
static const int kVNoise1 = 2;   // 97
static const int kVNoise2 = 3;   // 98: permutation bit 0x10
static const int kVDissolve = 4; // 94
static const int kVDistort = 5;  // 105: permutation bit 0x20
static const int kVGradMask = 6; // 93: the gradient's V
static const int kVEmissive = 7; // 86
static const int kVRemap = 8;    // 91: the damage remap, by saturation and value

// The engine samplers the programs read each map with (0x1425B82A0): s0 is
// d4_standard's anisotropic wrap (7).
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState sampTrilinearWrap : register(s1);  // 5
[[vk::binding(WF_PS_BIND_OFFSET + 2, 2)]] SamplerState sampTrilinearClamp : register(s2); // 4
[[vk::binding(WF_PS_BIND_OFFSET + 3, 2)]] SamplerState sampAnisoClamp : register(s3);     // 6

static const float kActorAlpha = 1.0;                      // CBActor [0].x
static const float4 kActor58 = float4(1.0, 1.0, 1.0, 0.0); // CBActor [58]
// The scene's depth behind, as the programs linearise it: the far plane.
static const float kSceneFar = 100000.0;

// The program's CBMaterial row r: scalars from row 10, its one vector at 36.
float4 Cb1(int r)
{
    return material.v[r < 36 ? r - 10 : r - 16];
}

// ---- Vertex side -----------------------------------------------------------

struct VSInputVfxRigid
{
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float2 uv       : TEXCOORD0;
    float4 tangent  : TANGENT;
    float2 uv1      : TEXCOORDB;
    float4 color    : COLOR;
}

struct VSInputVfx
{
    float3 position    : POSITION;
    float3 normal      : NORMAL;
    float2 uv          : TEXCOORD0;
    float4 tangent     : TANGENT;
    float2 uv1         : TEXCOORDB;
    float4 color       : COLOR;
    float4 boneWeights : BLENDWEIGHT;
    uint4  boneIndices : BLENDINDICES;
}

struct VfxPSInput
{
    float4 position : SV_POSITION;
    float3 worldPos : TEXCOORD1;
    float4 color    : COLOR0;    // rgb ^ 2.2
    float2 fresnel  : TEXCOORD6; // the alpha's and the emissive's (TEXCOORD12)
    // Each map's UV, interpolated as the program's TEXCOORD8..12 are.
    float4 uvDistortNoise2  : TEXCOORD7;
    float4 uvNoise1Dissolve : TEXCOORD8;
    float4 uvShapeGradMask  : TEXCOORD9;
    float4 uvEmissiveColor  : TEXCOORD10;
}

// A map's UV per vertex, in the program's order (FMad(y, v, x * u) + w).
float2 VUvOf(int k, float2 uv)
{
    let r0 = material.uv[k * 2].xyz;
    let r1 = material.uv[k * 2 + 1].xyz;
    return float2(mad(r0.y, uv.y, r0.x * uv.x) + r0.z, mad(r1.y, uv.y, r1.x * uv.x) + r1.z);
}

VfxPSInput VfxVertex(PSInput v, float4 color)
{
    VfxPSInput o;
    o.position = v.position;
    o.worldPos = v.worldPos;
    o.uvDistortNoise2 = float4(VUvOf(kVDistort, v.uv0), VUvOf(kVNoise2, v.uv0));
    o.uvNoise1Dissolve = float4(VUvOf(kVNoise1, v.uv0), VUvOf(kVDissolve, v.uv0));
    o.uvShapeGradMask = float4(VUvOf(kVAlpha, Cb1(18).y == 1.0 ? v.uv1 : v.uv0), VUvOf(kVGradMask, v.uv0));
    o.uvEmissiveColor = float4(VUvOf(kVEmissive, v.uv0), VUvOf(kVColor, v.uv0));
    o.color = float4(exp2(log2(color.rgb) * 2.2), color.a);
    // N.V per vertex, both normalised twice as the program does (v596).
    let d = pass.cameraPosWS.xyz - v.worldPos;
    let a = d * rsqrt(dot(d, d));
    let ndv = dot(a * rsqrt(dot(a, a)), v.normalWS * rsqrt(dot(v.normalWS, v.normalWS)));
    let x = log2((1.0 - ndv) - (abs(ndv) - ndv) * (Cb1(19).z < 0.5 ? 0.0 : 1.0)); // v604
    let fa = saturate(exp2(x * Cb1(11).x) * Cb1(11).y);                             // v608
    let fe = saturate(exp2(x * Cb1(16).w) * Cb1(17).x);                             // v621
    o.fresnel = float2(Cb1(11).w * (fa * -2.0 + 1.0) + fa, Cb1(17).y * (fe * -2.0 + 1.0) + fe);
    return o;
}

[shader("vertex")]
VfxPSInput vsD4Vfx(VSInputVfxRigid input)
{
    return VfxVertex(D4Vertex(input.position, input.normal, input.tangent.xyz, input.tangent.w, input.uv,
                              input.uv1, input.position),
                     input.color);
}

[shader("vertex")]
VfxPSInput vsD4VfxSkinned(VSInputVfx input)
{
    VSInput v;
    v.position = input.position;
    v.normal = input.normal;
    v.uv = input.uv;
    v.tangent = input.tangent;
    v.uv1 = input.uv1;
    v.boneWeights = input.boneWeights;
    v.boneIndices = input.boneIndices;
    return VfxVertex(D4SkinnedVertex(v), input.color);
}

// ---- Maps ------------------------------------------------------------------

float4 VMap(int k, SamplerState s, float2 uv)
{
    return MapWith(k, s, uv, DdxCoarse(uv), DdyCoarse(uv));
}

// The shape's SampleBias at cb0[107].w - 2: the hardware's own derivatives.
float4 VMapBias(int k, SamplerState s, float2 uv, float bias)
{
    float4 r = material.absent[k];
    switch (material.binding[k >> 2][k & 3])
    {
    case 0: r = map0.SampleBias(s, uv, bias); break;
    case 1: r = map1.SampleBias(s, uv, bias); break;
    case 2: r = map2.SampleBias(s, uv, bias); break;
    case 3: r = map3.SampleBias(s, uv, bias); break;
    case 4: r = map4.SampleBias(s, uv, bias); break;
    case 5: r = map5.SampleBias(s, uv, bias); break;
    case 6: r = map6.SampleBias(s, uv, bias); break;
    case 7: r = map7.SampleBias(s, uv, bias); break;
    case 8: r = map8.SampleBias(s, uv, bias); break;
    case 9: r = map9.SampleBias(s, uv, bias); break;
    case 10: r = map10.SampleBias(s, uv, bias); break;
    case 11: r = map11.SampleBias(s, uv, bias); break;
    case 12: r = map12.SampleBias(s, uv, bias); break;
    case 13: r = map13.SampleBias(s, uv, bias); break;
    case 14: r = map14.SampleBias(s, uv, bias); break;
    case 15: r = map15.SampleBias(s, uv, bias); break;
    default: break;
    }
    return r;
}

// A map's top mip in texels; an engine constant is a solid 4x4.
float2 VMapSize(int k)
{
    uint w = 4, h = 4;
    switch (material.binding[k >> 2][k & 3])
    {
    case 0: map0.GetDimensions(w, h); break;
    case 1: map1.GetDimensions(w, h); break;
    case 2: map2.GetDimensions(w, h); break;
    case 3: map3.GetDimensions(w, h); break;
    case 4: map4.GetDimensions(w, h); break;
    case 5: map5.GetDimensions(w, h); break;
    case 6: map6.GetDimensions(w, h); break;
    case 7: map7.GetDimensions(w, h); break;
    case 8: map8.GetDimensions(w, h); break;
    case 9: map9.GetDimensions(w, h); break;
    case 10: map10.GetDimensions(w, h); break;
    case 11: map11.GetDimensions(w, h); break;
    case 12: map12.GetDimensions(w, h); break;
    case 13: map13.GetDimensions(w, h); break;
    case 14: map14.GetDimensions(w, h); break;
    case 15: map15.GetDimensions(w, h); break;
    default: break;
    }
    return float2(float(w), float(h));
}

// The two noises' blend by "Noise Uber Blend Mode" (v207, v632): 0 add,
// 2 subtract, 4 overlay, else multiply.
float NoiseBlend(float n1, float n2)
{
    let m1 = Cb1(19).x * n1;   // v131
    let m2 = Cb1(19).y * n2;   // v177
    let o = (n2 * 2.0) * m1;   // v136
    let mul = (n1 * n2) * Cb1(12).w;
    let mode = Cb1(29).y;
    return mode == 0.0 ? m2 + m1
         : mode == 2.0 ? m1 - m2
         : mode == 4.0 ? (((o - m1) + (((1.0 - ((1.0 - n2) * 2.0) * (1.0 - n1)) - o) * m1)) * Cb1(19).y) + m1
                       : mul;
}

// ---- The program -----------------------------------------------------------

float4 VfxColor(VfxPSInput i)
{
    let noise2 = material.v[21].x != 0.0;
    let distort = material.v[21].y != 0.0;

    // The distortion offset (v88, v90), scaled per map.
    let dm = VMap(kVDistort, sampTrilinearWrap, i.uvDistortNoise2.xy);
    let dU = ((Cb1(13).x * (dm.x * 2.0 + -1.0)) * Cb1(10).w) * kActor58.y;
    let dV = (((dm.y * 2.0 + -1.0) * Cb1(13).y) * Cb1(10).w) * kActor58.y;
    let dUV = float2(dU, dV);
    let uvNoise2 = i.uvDistortNoise2.zw + (distort ? Cb1(16).z * dUV : float2(0.0, 0.0));
    let uvNoise1 = i.uvNoise1Dissolve.xy + (distort ? Cb1(16).y * dUV : float2(0.0, 0.0));
    let uvDissolve = i.uvNoise1Dissolve.zw + (distort ? Cb1(16).x * dUV : float2(0.0, 0.0));
    let uvShape = i.uvShapeGradMask.xy + (distort ? Cb1(13).w * dUV : float2(0.0, 0.0));

    // Every map but the colour's up front: their derivatives need uniform control flow.
    let n2 = VMap(kVNoise2, sampTrilinearWrap, uvNoise2).x;     // v114
    let n1 = VMap(kVNoise1, sampTrilinearWrap, uvNoise1).x;     // v134
    let dn = VMap(kVDissolve, sampTrilinearWrap, uvDissolve).x; // v123
    let shape = VMapBias(kVAlpha, sampTrilinearClamp, uvShape, -2.0).x; // v147
    let gradMask = VMap(kVGradMask, sampWrap, i.uvShapeGradMask.zw).x; // v188
    let emMask = VMap(kVEmissive, sampWrap, i.uvEmissiveColor.xy).x;   // v637

    // Soft terms against the scene's depth (v566): open space behind.
    let viewZ = -(dot(i.worldPos, pass.depthAxis.xyz) + pass.depthAxis.w);
    let behind = viewZ + kSceneFar;
    let soft2 = Cb1(21).x > 0.5 ? saturate(behind * (1.0 / Cb1(20).w)) : 1.0; // v89

    // The dissolve (v169).
    let h = Cb1(21).w;
    let dissolve = saturate(h * ((((Cb1(14).y * kActorAlpha) * (Cb1(23).x > 0.5 ? 1.0 - soft2 : soft2)) *
                                  ((1.0 / h) + 1.0)) + -1.0 + saturate(Pow(dn, Cb1(10).z))));

    // The gradient's coordinates (v193, v196) and the colour's UV.
    let noiseC = noise2 ? Cb1(13).z * saturate(NoiseBlend(n1, n2)) : Cb1(13).z * n1; // v152
    let shapeC = saturate(Cb1(22).z * ((shape * noiseC) - noiseC) + noiseC);        // v170
    let gradU = Cb1(14).x * ((shapeC * dissolve) - shapeC) + shapeC;
    let v190 = 1.0 - Cb1(11).z * kActor58.z;
    let gradV = ((gradMask - v190) * Cb1(28).z) + v190;
    let size = VMapSize(kVColor);
    let g = float2(gradU, gradV);
    let gx = DdxCoarse(g) * size;
    let gy = DdyCoarse(g) * size;
    let halfTexel = mad(max(0.0, log2(max(dot(gx, gx), dot(gy, gy))) * 0.5), 4.0, 1.0) * 0.5; // v219
    let hx = halfTexel * (1.0 / size.x);
    let hy = halfTexel * (1.0 / size.y);
    let uvColor = Cb1(15).y == 2.0 ? float2(min(1.0 - hx, max(hx, gradU)), min(1.0 - hy, max(hy, gradV)))
                                   : i.uvEmissiveColor.zw + (distort ? Cb1(14).w * dUV : float2(0.0, 0.0));
    let tex = VMap(kVColor, sampTrilinearWrap, uvColor).rgb; // v248

    // Tint, hue shift, saturation and intensity (v265..v342).
    let vc = Cb1(22).y > 0.5;
    let tinted = float3((vc ? tex.r * i.color.r : tex.r) * Cb1(36).x, (vc ? tex.g * i.color.g : tex.g) * Cb1(36).y,
                        (vc ? tex.b * i.color.b : tex.b) * Cb1(36).z);
    let hsv = RgbToHsv(tinted);
    let shifted = HsvToRgb(frac(hsv.x + Cb1(18).x) * 6.0, hsv.y, hsv.z);
    let l1 = dot(shifted, float3(0.2126, 0.7152, 0.0722));
    let c340 = saturate(saturate(((shifted - l1) * Cb1(21).y) + l1) * Cb1(10).x);

    // The armour dye's three-colour gradient by luminance (v375..v498).
    let l2 = dot(c340, float3(0.2126, 0.7152, 0.0722));
    let region = uint(clamp(Cb1(24).x, 0.0, 1.0) + 8.5) * 3;
    let d0 = draw.dye[region].rgb;
    let d1 = draw.dye[region + 1].rgb;
    let d2 = draw.dye[region + 2].rgb;
    let dye = l2 > 0.5 ? ((d2 - d1) * (l2 * 2.0 + -1.0)) + d1 : ((d1 - d0) * (l2 * 2.0)) + d0;
    let ld = dot(dye, float3(0.2126, 0.7152, 0.0722));
    let dyed = Cb1(23).y > 0.5 ? (ceil(ld) * ((ld - c340) + (Cb1(24).y * ((Cb1(24).z * dye) - ld)))) + c340 : c340;

    // The damage remap by saturation and value (v503..v589).
    let gb = dyed.g < dyed.b;
    let mgb = gb ? dyed.b : dyed.g;
    let rm = dyed.r < mgb;
    let vmax = rm ? mgb : dyed.r;
    let sat = (vmax - min(rm ? dyed.r : mgb, gb ? dyed.g : dyed.b)) / (vmax + 1.1920929e-07);
    let lut = VMap(kVRemap, sampAnisoClamp, float2(sat, vmax));
    let remapped = Cb1(29).z > 0.5 ? ((lut.rgb - dyed) * lut.a) + dyed : dyed;

    // The alpha (v521..v601): the shape, the noises and the dissolve.
    let a1 = (Cb1(15).z * (1.0 - n1)) + n1;
    let a2 = (Cb1(15).w * (1.0 - n2)) + n2;
    let noiseA = noise2 ? saturate(NoiseBlend(a1, a2)) : saturate(a1);
    let alphaN = saturate((shape * Cb1(13).z) * noiseA) * dissolve;
    let alphaF = alphaN * (Cb1(15).x == 0.0 ? 1.0 : i.fresnel.x); // v570
    let soft = saturate(behind * (1.0 / Cb1(14).z));             // v569
    let a601 = (Cb1(22).x > 0.5 ? alphaF * i.color.a : alphaF) * (Cb1(19).w > 0.5 ? 1.0 - soft : soft);

    // Back through HSV: the recolor's identity (v611..v764).
    let fin = RgbToHsv(remapped);
    let rgb = HsvToRgb(fin.x * 6.0, fin.y, fin.z);

    // Emission (v658..v844).
    let em = emMask * kActor58.x;
    let fa = Cb1(17).w + i.fresnel.y;
    let blended = Cb1(23).w == 0.0 ? fa * em : (Cb1(23).w == 1.0 ? fa + em : 0.0);
    let emSel = Cb1(17).z == 0.0 ? em : (Cb1(17).z == 2.0 ? blended : 0.0);
    let emissive = (emSel * Cb1(10).y) * Cb1(27).w;

    // Exposure: the alpha's low-to-high lerp and the colour's compensation.
    let e = pass.exposure.x;
    let fadeOut = Cb1(29).x > 0.5 ? (1.0 - saturate(behind * (1.0 / Cb1(28).w))) * a601 : a601;
    let a791 = (saturate((Cb1(12).x * Cb1(23).z) * fadeOut) * draw.params0.y) *
               (((Cb1(20).z - Cb1(20).y) * saturate((min(max(e, 0.125), 2.0) + -0.125) * 0.53333336)) + Cb1(20).y);
    let a798 = saturate(a791);
    let alpha = ((a798 < Cb1(21).z ? 0.0 : 1.0) * a798) * Cb1(27).w; // v835
    let c = Cb1(20).x > 0.5 ? rgb / e : rgb;                          // v819

    // The program's early cut, then its alpha test, here together.
    if (shape + -0.001 < 0.0 || !(alpha > max(material.family.y, 0.0)))
        discard;
    return float4((emissive * c) + c, alpha);
}

[shader("fragment")]
float4 psD4Vfx(VfxPSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    return VfxColor(input);
}
