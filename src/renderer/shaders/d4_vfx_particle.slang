// ============================================================================
// WhiteoutFlakes Renderer — Diablo IV route A: particles.
//
// `vfx_particle_blend_uber_unlit`'s and `_lit`'s pass-0 programs
// (D4_SUPPORT_PLAN.md §9, P6.7), ported term by term. Their twelve pixel
// permutations are one program here, switched by the material's distortion,
// noise-method, dissolve and lit bits (material.v[17]). The `vNNN` names are
// the unlit permutation 11's SSA values, the one with every feature; the lit
// pixel program is the same up to its last term.
//
// The vertex is the game's once its quad is expanded, which the game's vertex
// program does and the particle build does here: the world position, the
// quad's normal, the colour's bytes, one UV set a map, TEXCOORD10 and COLOR1.w.
//
// What the game feeds from the scene reads as nothing, as in d4_vfx.slang: no
// fog, no atmosphere (TEXCOORD5 0, its transmittance 1), no helltide water,
// the recolor off (cb1[74].x 0) and the scene's depth behind at the far plane.
// cb0[2] is the constant (1, 1, 1, 1): the emission's, light's and back-light's
// gains. The system's draw constants are material.v[18] (kD4ParticleDrawRow):
// cb4[23].w lights the lit program's quad, cb4[24].z turns its light's normal
// world up; the bend, cb4[23].x, is the quad build's. The dye rows are the
// draw's: zero, none.
// ============================================================================

import d4_standard;
import d4_vfx;

// The program's CBMaterial row r: its scalars from row 10, its vectors at 36.
float4 P1(int r)
{
    return material.v[r < 36 ? r - 10 : r - 21];
}

// Digit-free semantics past the first, in the host's element order
// (D4ParticleShading): Vulkan, WebGPU and Metal locate by position.
struct VSInputParticle
{
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float4 color    : COLOR;     // the colour's bytes and the alpha's, over 255
    float4 uv01     : TEXCOORD0; // distortion (105), noise 1 (97)
    float4 uv23     : TEXCOORDB; // noise 2 (98), colour (11)
    float4 uv45     : TEXCOORDC; // shape (12), dissolve (94)
    float4 extra    : TEXCOORDD; // intensity, distortion, the gradient's V source, the birth random
    float dissolve  : TEXCOORDE; // COLOR1.w
}

struct ParticlePSInput
{
    float4 position : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float4 color    : COLOR0; // rgb ^ 2.2
    float4 uv01     : TEXCOORD1;
    float4 uv23     : TEXCOORD2;
    float4 uv45     : TEXCOORD3;
    nointerpolation float4 extra : TEXCOORD4; // flat, as the game's
    float2 facing   : TEXCOORD5; // the fresnel term (TEXCOORD11.x), COLOR1.w (TEXCOORD2.w)
    float3 front    : TEXCOORD6; // the light in front (the game's TEXCOORD4), 1 unlit
    float3 back     : TEXCOORD7; // the light behind (TEXCOORD6), 0 unlit
}

// The lit vertex program's light (v2152, v2515): each light's Lambert over
// pi in front, and behind its wrap, saturate(-n.l + 0.3) * 0.984496 over pi;
// in front too the ambient's L1 irradiance over pi. The viewer's rig stands
// for the game's lights: its sun for the sun, its hemisphere for the probe
// (as in d4_standard.slang); the hero lights reach actors alone. The sun's
// cascades and the cloud map read as open sky [inferred: nothing casts on a
// lone particle], and its other lights as none.
void ParticleLight(float3 n, out float3 front, out float3 back)
{
    let l = pass.sunDir.xyz;
    front = D4Hemisphere(n) + (saturate(dot(n, l)) * 0.31831) * pass.sunColor.rgb;
    back = (0.31831 * (saturate(dot(-n, l) + 0.3) * 0.984496)) * pass.sunColor.rgb;
}

[shader("vertex")]
ParticlePSInput vsD4Particle(VSInputParticle input)
{
    ParticlePSInput o;
    o.position = mul(mul(float4(input.position, 1.0), pass.view), pass.projection);
    o.worldPos = input.position;
    o.color = float4(exp2(log2(input.color.rgb) * 2.2), input.color.a);
    o.uv01 = input.uv01;
    o.uv23 = input.uv23;
    o.uv45 = input.uv45;
    o.extra = input.extra;
    // The normal's depth in view space to "Fresnel Power", turned by
    // "Fresnel Inverse" (v354, v360).
    let n = normalize(input.normal);
    let nz = mul(float4(n, 0.0), pass.view).z;
    let f = exp2(log2(abs(nz)) * P1(10).w);
    o.facing = float2((P1(11).x * ((f * -2.0) + 1.0)) + f, input.dissolve);
    o.front = float3(1.0, 1.0, 1.0);
    o.back = float3(0.0, 0.0, 0.0);
    // The lit program lights under cb4[23].w alone, along the quad's normal or,
    // under cb4[24].z, world up (v349).
    if (material.v[17].w != 0.0 && material.v[18].x > 0.5)
        ParticleLight(material.v[18].y > 0.5 ? float3(0.0, 0.0, 1.0) : n, o.front, o.back);
    return o;
}

// The two noises' blend by "Noise Uber Blend Mode" (v166, v529): 0 add,
// 2 subtract, 4 overlay, else multiply; m1 and m2 are each noise's "Alpha
// Multiply", mAll "Alpha Noise Multiplier". The trail program's is the same.
float UberNoise(float n1, float n2, float m1, float m2, float mAll, float mode)
{
    let a = n1 * m1;             // v125
    let b = m2 * n2;             // v137
    let o = (n2 * 2.0) * a;      // v128
    let mul = (n1 * n2) * mAll;  // v142
    return mode == 0.0 ? a + b
         : mode == 2.0 ? a - b
         : mode == 4.0 ? ((((o - a) + (((1.0 - (((1.0 - n2) * 2.0) * (1.0 - n1))) - o) * a)) * m2) + a)
                       : mul;
}

float ParticleNoise(float n1, float n2)
{
    return UberNoise(n1, n2, P1(15).y, P1(15).z, P1(12).x, P1(24).y);
}

float4 ParticleColor(ParticlePSInput i)
{
    let bits = material.v[17];
    let distort = bits.x != 0.0;
    let noise = bits.y; // 0 none, 1 noise 1, 2 both
    let dissolveOn = bits.z != 0.0;

    // The distortion offset (v71, v73), scaled per map.
    let dm = VMap(kVDistort, sampTrilinearWrap, i.uv01.xy);
    let dUV = distort ? (P1(12).yz * i.extra.y) * ((dm.xy * 2.0) + -1.0) : float2(0.0, 0.0);
    let uvNoise2 = (dUV * P1(15).x) + i.uv23.xy;
    let uvNoise1 = (P1(14).w * dUV) + i.uv01.zw;
    let uvShape = (P1(13).x * dUV) + i.uv45.xy;
    let uvDissolve = (P1(14).z * dUV) + i.uv45.zw;
    let uvColor = (P1(13).x * dUV) + i.uv23.zw;

    // Every map but the colour's up front: their derivatives need uniform control flow.
    let n2s = VMap(kVNoise2, sampTrilinearWrap, uvNoise2).x;               // v98
    let n1s = VMap(kVNoise1, sampTrilinearWrap, uvNoise1).x;               // v108
    let shapeS = VMapBias(kVAlpha, sampTrilinearClamp, uvShape, -2.0).x;   // v171
    let dn = VMap(kVDissolve, sampTrilinearWrap, uvDissolve).x;            // v224
    let n2 = P1(19).x > 0.5 ? 1.0 - n2s : n2s;                             // v114
    let n1 = P1(18).w > 0.5 ? 1.0 - n1s : n1s;                             // v118
    let shape = P1(18).z > 0.5 ? 1.0 - shapeS : shapeS;                    // v231

    // Soft terms against the scene's depth (v709): open space behind.
    let viewZ = -(dot(i.worldPos, pass.depthAxis.xyz) + pass.depthAxis.w);
    let behind = viewZ + kSceneFar;

    // The dissolve (v244, v258), its edge softened by "Use Alpha 2 Soft Distance".
    let h = P1(17).z;
    let soft2 = (P1(16).w > 0.5 ? saturate(behind * (1.0 / P1(16).z)) * i.facing.y : i.facing.y) * ((1.0 / h) + 1.0);
    let dTerm = saturate(h * ((soft2 + -1.0) + saturate(Pow(dn, P1(10).z))));

    // The gradient's U: the shape, through the noise and the dissolve (v240..v264).
    let nA = noise >= 2.0 ? P1(12).w * saturate(ParticleNoise(n1, n2)) : n1 * P1(12).w;
    let g0 = noise >= 1.0 ? saturate((P1(17).w * ((shape * nA) - nA)) + nA) : shape; // v256
    let g = dissolveOn ? dTerm * g0 : g0;                                             // v258
    let gradU = dissolveOn ? (P1(13).y * (g - g0)) + g0 : g0;                         // v264
    let gradV = 1.0 - i.extra.z;                                                      // v261
    let size = VMapSize(kVColor);
    let grad = float2(gradU, gradV);
    let gx = DdxCoarse(grad) * size;
    let gy = DdyCoarse(grad) * size;
    let halfTexel = mad(max(0.0, log2(max(dot(gx, gx), dot(gy, gy))) * 0.5), 4.0, 1.0) * 0.5; // v289
    let hx = halfTexel * (1.0 / size.x);
    let hy = halfTexel * (1.0 / size.y);
    let uvC = P1(13).w == 2.0 ? float2(min(1.0 - hx, max(hx, gradU)), min(1.0 - hy, max(hy, gradV))) : uvColor;
    let col = VMap(kVColor, sampTrilinearWrap, uvC); // v325

    // Tint, saturation and intensity (v334..v449).
    let rgb = (P1(36).rgb * i.color.rgb) * col.rgb;
    let l1 = dot(rgb, float3(0.2126, 0.7152, 0.0722));
    let c447 = saturate(saturate(((rgb - l1) * P1(17).x) + l1) * P1(10).x);

    // The armour dye's three colours along the gradient (v366..v535).
    let region = uint(clamp(P1(19).y, 0.0, 1.0) + 8.5) * 3;
    let d0 = draw.dye[region].rgb;
    let d1 = draw.dye[region + 1].rgb;
    let d2 = draw.dye[region + 2].rgb;
    let dye = g > 0.5 ? ((d2 - d1) * ((g * 2.0) + -1.0)) + d1 : ((d1 - d0) * (g * 2.0)) + d0;
    let ld = dot(dye, float3(0.2126, 0.7152, 0.0722));
    let dyed = P1(18).x > 0.5 ? ((((P1(19).z * ((P1(19).w * dye) - ld)) + ld) - c447) * ceil(ld)) + c447 : c447;

    // The damage remap by saturation and value (v551..v597).
    let gb = dyed.g < dyed.b;
    let mgb = gb ? dyed.b : dyed.g;
    let rm = dyed.r < mgb;
    let vmax = rm ? mgb : dyed.r;
    let sat = (vmax - min(rm ? dyed.r : mgb, gb ? dyed.g : dyed.b)) / (vmax + 1.1920929e-07);
    let lut = VMap(kVRemap, sampAnisoClamp, float2(sat, vmax));
    let remapped = P1(24).w > 0.5 ? ((lut.rgb - dyed) * lut.a) + dyed : dyed;

    // Back through HSV: the recolor's identity (v608..v758).
    let fin = RgbToHsv(remapped);
    let c758 = HsvToRgb(fin.x * 6.0, fin.y, fin.z);

    // The alpha (v604, v630): the shape, the noises, the dissolve and the fresnel.
    let fresnelA = P1(24).z == 0.0 ? 1.0 : (P1(24).z == 2.0 ? i.facing.x : 0.0);
    let n1w = (P1(14).x * (1.0 - n1)) + n1; // v342
    let n2w = (P1(14).y * (1.0 - n2)) + n2; // v340
    let nW = noise >= 2.0 ? saturate(ParticleNoise(n1w, n2w)) : n1w;
    let a0 = noise >= 1.0 ? saturate((nW * shape) * P1(12).w) * col.a : col.a * shape;
    let a630 = (dissolveOn ? a0 * dTerm : a0) * fresnelA;
    let a733 = (saturate(P1(11).y * a630) * i.color.a) * saturate(behind * (1.0 / P1(13).z));

    // Exposure: the alpha's low-to-high lerp and the colour's compensation.
    let e = pass.exposure.x;
    let fadeOut = P1(24).x > 0.5 ? a733 * (1.0 - saturate(behind * (1.0 / P1(23).w))) : a733;
    let a825 = saturate(fadeOut * (((P1(16).y - P1(16).x) * saturate((min(max(e, 0.125), 2.0) + -0.125) * 0.53333336)) +
                                   P1(16).x));
    let alpha = ((a825 < P1(17).y ? 0.0 : 1.0) * a825) * P1(23).x; // v848
    // The exposure's compensation: the colour's, or in a lit draw (cb4[23].w)
    // the emission's instead, the lit program's terms (v846, v901).
    let em = P1(10).y * i.extra.x; // v831
    let comp = P1(15).w > 0.5;
    let litProgram = material.v[17].w != 0.0;
    let k = material.v[18].x > 0.5 ? 0.0 : 1.0; // v803
    let emE = em / e;
    let c = litProgram ? (comp ? (k * ((c758 / e) - c758)) + c758 : c758) : (comp ? c758 / e : c758);
    let emissive = (litProgram ? (comp ? (k * (em - emE)) + emE : em) : em) * P1(23).x;
    let litDraw = litProgram && k == 0.0;
    let transl = c * P1(37).rgb;

    // The program's early cut, then its alpha test, here together.
    if (shape + -0.001 < 0.0 || !(alpha > max(material.family.y, 0.0)))
        discard;
    // The light in front, and behind through "Particle Translucency Color";
    // a lit draw saturates both colours. The game's last step, its fog's
    // fog * (1 - T) + colour * T, is the colour at T = 1 but for a -0 colour's
    // sign (+0 there).
    return float4(((emissive + i.front) * (litDraw ? saturate(c) : c)) +
                      (max(i.back, 0.0) * (litDraw ? saturate(transl) : transl)),
                  alpha);
}

[shader("fragment")]
float4 psD4Particle(ParticlePSInput input) : SV_Target0
{
    return ParticleColor(input);
}

// ---- Trails and ropes --------------------------------------------------------
//
// `vfx_ropeOrTrail_blend_uber_unlit`'s pass-0 programs: their eight pixel
// permutations are one program here, switched by the colour method (a
// gradient), the distortion and the noise method (two noises), material.v[16].
// The `vNNN` names are permutation 7's, the one with all three; its rows are
// the material's scalars from row 10 and it has no vector.
//
// The vertex is the game's trail vertex in the particle stream: COLOR0's
// bytes, TEXCOORD0's UV in uv01.xy and the draw's cb4[25].xy, the per-metre
// V's scale and offset, in uv01.zw; TEXCOORD1 in `extra` and COLOR1.w in
// `dissolve`. Each map's UV is its transform of (u, v) or, by its "Per Meter
// UV" switch, of (u, per-metre v); the pixel program's pick of the two.

float4 T1(int r)
{
    return material.v[r - 10];
}

struct TrailPSInput
{
    float4 position : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float4 color    : COLOR0; // rgb ^ 2.2
    float4 uvDistortNoise1 : TEXCOORD2;
    float4 uvNoise2Color   : TEXCOORD3;
    float4 uvShapeDissolve : TEXCOORD4;
    float4 extra    : TEXCOORD5; // TEXCOORD1: intensity, distortion, the gradient's V
    float dissolve  : TEXCOORD6; // COLOR1.w
}

// Map k's UV: its transform of (u, v), or of (u, the per-metre v) when its
// "Per Meter UV" switch is on.
float2 TrailUv(int k, float2 uv, float vm, float perMeter)
{
    return VUvOf(k, float2(uv.x, perMeter > 0.5 ? vm : uv.y));
}

[shader("vertex")]
TrailPSInput vsD4Trail(VSInputParticle input)
{
    TrailPSInput o;
    o.position = mul(mul(float4(input.position, 1.0), pass.view), pass.projection);
    o.worldPos = input.position;
    o.normal = input.normal;
    o.color = float4(exp2(log2(input.color.rgb) * 2.2), input.color.a);
    let uv = input.uv01.xy;
    let vm = (1.0 - (input.uv01.z * (1.0 - uv.y))) - input.uv01.w; // v33
    o.uvDistortNoise1 = float4(TrailUv(kVDistort, uv, vm, T1(14).w), TrailUv(kVNoise1, uv, vm, T1(15).x));
    o.uvNoise2Color = float4(TrailUv(kVNoise2, uv, vm, T1(15).z), TrailUv(kVColor, uv, vm, T1(14).y));
    o.uvShapeDissolve = float4(TrailUv(kVAlpha, uv, vm, T1(15).w), TrailUv(kVDissolve, uv, vm, T1(14).z));
    o.extra = input.extra;
    o.dissolve = input.dissolve;
    return o;
}

float4 TrailColor(TrailPSInput i)
{
    let bits = material.v[16];
    let gradient = bits.x != 0.0;
    let distort = bits.y != 0.0;
    let twoNoises = bits.z != 0.0;

    // The distortion offset (v83, v85), scaled per map.
    let dm = VMap(kVDistort, sampTrilinearWrap, i.uvDistortNoise1.xy);
    let dx = distort ? (((dm.x * 2.0) + -1.0) * i.extra.y) * T1(12).y : 0.0;
    let dy = distort ? (T1(12).z * i.extra.y) * ((dm.y * 2.0) + -1.0) : 0.0;
    let d = float2(dx, dy);
    let uvNoise2 = i.uvNoise2Color.xy + (d * T1(17).w);     // v102
    let uvNoise1 = i.uvDistortNoise1.zw + (T1(17).z * d);   // v104
    let uvDissolve = i.uvShapeDissolve.zw + (T1(16).z * d); // v183
    let uvShape = mad(d, T1(13).x, i.uvShapeDissolve.xy);   // v216
    let uvColor = i.uvNoise2Color.zw + (T1(13).w * d);

    // Every map but the colour's up front: their derivatives need uniform
    // control flow. The shape clamps, or wraps under "Per Meter UV - Alpha1".
    let n2 = VMap(kVNoise2, sampTrilinearWrap, uvNoise2).x;    // v118
    let n1 = VMap(kVNoise1, sampTrilinearWrap, uvNoise1).x;    // v128
    let dn = VMap(kVDissolve, sampTrilinearWrap, uvDissolve).x; // v214
    let shapeC = VMap(kVAlpha, sampAnisoClamp, uvShape).x;      // v243
    let shapeW = VMap(kVAlpha, sampWrap, uvShape).x;            // v245
    let shape = T1(15).w > 0.5 ? shapeW : shapeC;               // v279

    // The fresnel per pixel, the eye's direction against the normal (v293):
    // one for the colour, one for the alpha, either under method 2.
    let e0 = pass.cameraPosWS.xyz - i.worldPos;
    let e1 = e0 * rsqrt(dot(e0, e0));
    let ndv = dot(e1 * rsqrt(dot(e1, e1)), i.normal * rsqrt(dot(i.normal, i.normal)));
    let facing = (1.0 - ndv) - ((abs(ndv) - ndv) * (T1(18).w < 0.5 ? 0.0 : 1.0));
    let fC = saturate(Pow(facing, T1(16).w) * T1(17).x); // v315
    let fA = saturate(Pow(facing, T1(10).z) * T1(10).w); // v618
    let method = T1(14).x;
    let wC = method == 2.0 ? (T1(17).y * ((fC * -2.0) + 1.0)) + fC : 1.0; // v337
    let wA = method == 2.0 ? (T1(11).x * ((fA * -2.0) + 1.0)) + fA : 1.0; // v672

    // Soft terms against the scene's depth: open space behind.
    let viewZ = -(dot(i.worldPos, pass.depthAxis.xyz) + pass.depthAxis.w);
    let behind = viewZ + kSceneFar;

    // The alpha before the colour (v317, v320): the shape through the noise,
    // then the dissolve, its edge softened by "Use Alpha 2 Soft Distance".
    let h = T1(20).z;
    let soft2 = (T1(19).w > 0.5 ? saturate(behind * (1.0 / T1(19).z)) * i.dissolve : i.dissolve) * ((1.0 / h) + 1.0);
    let dTerm = saturate(h * ((soft2 + -1.0) + saturate(Pow(dn, T1(10).y))));
    let nA = UberNoise(n1, n2, T1(18).y, T1(18).z, T1(12).x, T1(25).z);
    let base = twoNoises ? saturate((shape * saturate(nA)) * T1(12).w) : saturate((n1 * shape) * T1(12).w);
    let g = base * dTerm;

    // The colour: a gradient along the alpha and the vertex's V (v339, v338),
    // or the colour map under the colour fresnel.
    float3 rgb;
    if (gradient) {
        let gradU = wC * ((T1(13).y * (g - base)) + base);
        let gradV = 1.0 - i.extra.z;
        let size = VMapSize(kVColor);
        let grad = float2(gradU, gradV);
        let gx = DdxCoarse(grad) * size;
        let gy = DdyCoarse(grad) * size;
        let halfTexel = mad(max(0.0, log2(max(dot(gx, gx), dot(gy, gy))) * 0.5), 4.0, 1.0) * 0.5; // v362
        let hx = halfTexel * (1.0 / size.x);
        let hy = halfTexel * (1.0 / size.y);
        let uvC = float2(min(1.0 - hx, max(hx, gradU)), min(1.0 - hy, max(hy, gradV)));
        rgb = VMap(kVColor, sampTrilinearWrap, uvC).rgb * i.color.rgb; // v389
    } else {
        rgb = (wC * i.color.rgb) * VMap(kVColor, sampTrilinearWrap, uvColor).rgb; // v237
    }

    // Saturation and intensity (v539).
    let l1 = dot(rgb, float3(0.2126, 0.7152, 0.0722));
    let c539 = saturate(saturate(((rgb - l1) * T1(20).x) + l1) * T1(10).x);

    // The armour dye's three colours along the alpha (v460, v609).
    let region = uint(clamp(T1(21).x, 0.0, 1.0) + 8.5) * 3;
    let d0 = draw.dye[region].rgb;
    let d1 = draw.dye[region + 1].rgb;
    let d2 = draw.dye[region + 2].rgb;
    let dye = g > 0.5 ? ((d2 - d1) * ((g * 2.0) + -1.0)) + d1 : ((d1 - d0) * (g * 2.0)) + d0;
    let ld = dot(dye, float3(0.2126, 0.7152, 0.0722));
    let dyed = T1(20).w > 0.5 ? ((((T1(21).y * ((T1(21).z * dye) - ld)) + ld) - c539) * ceil(ld)) + c539 : c539;

    // The damage remap by saturation and value (v629, v723).
    let gb = dyed.g < dyed.b;
    let mgb = gb ? dyed.b : dyed.g;
    let rm = dyed.r < mgb;
    let vmax = rm ? mgb : dyed.r;
    let sat = (vmax - min(rm ? dyed.r : mgb, gb ? dyed.g : dyed.b)) / (vmax + 1.1920929e-07);
    let lut = VMap(kVRemap, sampAnisoClamp, float2(sat, vmax));
    let remapped = T1(25).w > 0.5 ? ((lut.rgb - dyed) * lut.a) + dyed : dyed;

    // Back through HSV: the recolor's identity (v733..v845).
    let fin = RgbToHsv(remapped);
    let e = pass.exposure.x;
    let c845 = HsvToRgb(fin.x * 6.0, fin.y, fin.z) / e;

    // The alpha (v729, v799, v847): the noises again, each lerped to white.
    let n1w = (T1(16).x * (1.0 - n1)) + n1; // v395
    let n2w = (T1(16).y * (1.0 - n2)) + n2; // v393
    let nW = twoNoises ? UberNoise(n1w, n2w, T1(18).y, T1(18).z, T1(12).x, T1(25).z) : n1w;
    let ev = ((T1(19).y - T1(19).x) * saturate((min(max(e, 0.125), 2.0) + -0.125) * 0.53333336)) + T1(19).x;
    let a729 = ((saturate((T1(12).w * shape) * saturate(nW)) * dTerm) * wA) * ev;
    let a799 = saturate(saturate(a729 * saturate(behind * (1.0 / T1(13).z))) * T1(11).y) * i.color.a;
    let alpha = ((a799 < T1(20).y ? 0.0 : 1.0) * a799) * T1(24).w; // v847
    let emissive = T1(24).w * i.extra.x;                          // v846

    // The program's early cut, then its alpha test, here together. No fog.
    if (shape + -0.001 < 0.0 || !(alpha > max(material.family.y, 0.0)))
        discard;
    return float4((c845 * emissive) + c845, alpha);
}

[shader("fragment")]
float4 psD4Trail(TrailPSInput input) : SV_Target0
{
    return TrailColor(input);
}
