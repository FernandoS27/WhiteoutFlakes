// ============================================================================
// WhiteoutFlakes Renderer — Diablo IV route A: the layered family.
//
// `scene_def_gbuff_layered_2_directional_blend`'s pass-0 program, ported term
// by term as d4_standard.slang ports the standard families, with its gameplay
// terms off (helltide, the dither fade). Two tiling layers blend by a
// directional mask over the base normal; a mask map adds edge and cavity
// colours and roughness, and the world dye and the HSV adjust follow. The
// `vNNN` names are the program's own SSA values.
//
// The vertex stage, the maps and the lighting are d4_standard's. The material's
// values sit in the program's own CBMaterial order (Cb1).
// ============================================================================

import d4_standard;

// The layered maps (d4_material_block.cpp's kLayeredSlots).
static const int kLBase = 0;    // slot 1: its alpha masks the HSV adjust
static const int kLNormal = 1;  // 3
static const int kL1Rough = 2;  // 112
static const int kL1Metal = 3;  // 63
static const int kL1Albedo = 4; // 11: its transform is layer 1's
static const int kL1Normal = 5; // 47
static const int kL2Albedo = 6; // 13, the height in .a: its transform is layer 2's
static const int kL2Normal = 7; // 48
static const int kL2Rough = 8;  // 113
static const int kLMask = 9;    // 108: .x edge and cavity, .y AO and cavity roughness, .z mask 1B
static const int kLPaint = 10;  // 159
static const int kLDyeMask = 11; // 109
static const int kLDye = 12;    // 17

// The program's CBMaterial row r: scalars from row 10, vectors from row 36.
float4 Cb1(int r)
{
    return material.v[r < 36 ? r - 10 : r - 17];
}

// The layer's UV source by its switch: 0 uv0, 1 uv1, else none (v173, v220).
float2 LayerUv(float which, int k, PSInput i)
{
    return which == 0.0 ? UvOf(k, i.uv0) : (which == 1.0 ? UvOf(k, i.uv1) : float2(0.0, 0.0));
}

D4GBuffer LayeredGbuffer(PSInput i, bool isFront)
{
    let N = i.normalWS;
    let T = i.tangentWS.xyz;
    let B = cross(N, T) * i.tangentWS.w; // v125..v127
    let uv0 = i.uv0;
    let uvL1 = (LayerUv(Cb1(16).z, kL1Albedo, i) * Cb1(19).xy) * Cb1(11).w; // v235, v236
    let uvL2 = (LayerUv(Cb1(20).z, kL2Albedo, i) * Cb1(19).zw) * Cb1(12).x; // v183, v184

    // Every map up front: their derivatives need uniform control flow.
    let paint = Map(kLPaint, uv0 * Cb1(10).z).x;   // v67
    let mask = Map(kLMask, uv0).xyz;               // v82..v84
    let m87 = saturate((mask.x - 0.5) * 2.0);
    let vD = Cb1(22).y > 0.5 ? ((m87 * m87) * ((paint * 2.0 - 1.0) * Cb1(10).y)) * (3.0 - m87 * 2.0) + uv0.y
                             : uv0.y;              // v98: the paint strokes' distortion
    let nbS = Map(kLNormal, float2(uv0.x, vD));    // v103
    let alb2 = Map(kL2Albedo, uvL2);               // v199
    let met1 = Map(kL1Metal, uvL1).x;              // v254
    let n2s = Map(kL2Normal, uvL2);                // v266
    let r2 = Map(kL2Rough, uvL2).x;                // v279
    let n1s = Map(kL1Normal, uvL1);                // v281
    let r1 = Map(kL1Rough, uvL1).x;                // v295
    let alb1 = Map(kL1Albedo, uvL1).rgb;           // v300
    let baseA = Map(kLBase, UvOf(kLBase, uv0)).w;  // v672

    // The base normal, and layer 2's share of it by direction and height (v309).
    let nb = nbS.xy * 2.0 - 1.0;
    let zb = sqrt(max(1.0 - nb.x * nb.x - nb.y * nb.y, 0.0));
    let nbW = zb * N + (nb.y * B + nb.x * T);      // v130..v136
    let h2 = alb2.a * Cb1(12).w;                   // v206
    // pow(x, 1), as the program writes it.
    let toward = saturate(exp2(log2(saturate((saturate(dot(Cb1(40).xyz, nbW)) + Cb1(12).y) * 2.0))));
    let height = saturate(Cb1(13).x * (h2 * -2.0 + 1.0) + h2);
    let mask1B = Cb1(18).w * ((mask.z - 1.0) + floor(Cb1(24).x) * (mask.z * -2.0 + 1.0)) + 1.0;
    let w = saturate(saturate(toward - height) * Cb1(12).z) * mask1B;

    // The layers' normals over the base (v324..v342).
    let n1 = n1s.xy * 2.0 - 1.0;
    let z1 = sqrt(max(1.0 - n1.x * n1.x - n1.y * n1.y, 0.0));
    let n2 = n2s.xy * 2.0 - 1.0;
    let z2 = sqrt(max(1.0 - n2.x * n2.x - n2.y * n2.y, 0.0));
    let over = Cb1(17).z; // Env Normal Blend Overwrite Strength
    let nl = float3(((n1.x + nb.x) + w * (n2.x - n1.x)) - over * nb.x,
                    ((n1.y + nb.y) + w * (n2.y - n1.y)) - over * nb.y,
                    (((z1 - zb) + w * (z2 - z1)) * over) + zb);
    let nt = nl * rsqrt(dot(nl, nl));
    let nW = nt.z * N + (nt.y * B + nt.x * T);

    // Edge and cavity colours over the layers' albedo, then the directional colour (v425..v532).
    let edgeT = saturate((mask.x - Cb1(14).x) / (Cb1(13).y - Cb1(14).x));
    let cavT = saturate(((1.0 - mask.x) - Cb1(13).w) / (Cb1(13).z - Cb1(13).w));
    let edgeW = ((edgeT * edgeT) * Cb1(16).w) * (3.0 - edgeT * 2.0);
    let cavW = ((cavT * cavT) * Cb1(17).x) * (3.0 - cavT * 2.0);
    let layered = w * (alb2.rgb - alb1) + alb1;
    let withEdge = (Cb1(37).rgb - layered) * edgeW + layered;
    let withCavity = (Cb1(38).rgb - withEdge) * cavW + withEdge;
    let dirT = saturate(exp2(log2(saturate((saturate(dot(float3(Cb1(20).w, Cb1(21).x, Cb1(21).y), nW)) +
                                            Cb1(10).w) * 2.0)) * Cb1(11).x)) * Cb1(11).y;
    let colored = saturate(Cb1(23).z > 0.5 ? (Cb1(36).rgb - withCavity) * dirT + withCavity : withCavity);

    // The world dye (v387..v603): world UVs by the facing, blended up the env direction.
    let size = Cb1(28).x;
    let wx = size * i.worldPos.x;
    let wy = size * i.worldPos.y;
    let flat = abs(N.z) > 0.4;
    let dyeV = flat ? wx : (i.worldPos.z * 0.1) * size;
    let dyeU = -(flat ? wy : (abs(N.y) >= 0.7 ? wx : wy) * 0.8);
    let uvE3 = UvOf(kLDyeMask, uv0);
    let uvDyeMask = (float2(dyeU, dyeV) - uvE3) * Cb1(27).w + uvE3;
    let dyeMask = Map(kLDyeMask, uvDyeMask).x;     // v545
    let dye = Map(kLDye, float2(dyeU, dyeV)).rgb;  // v555
    let up = saturate(exp2(log2(saturate((saturate(dot(float3(Cb1(21).z, Cb1(21).w, Cb1(22).x), N)) + Cb1(26).w) *
                                         2.0)) * Cb1(27).x));
    let dyeW = (up * Cb1(27).y) * dyeMask;
    let a601 = Cb1(25).x > 0.5 ? ((dye * colored) - colored) * dyeW + colored : colored;

    // Tint and the HSV adjust, lerped from the untinted colour (v617..v748).
    let hsv = RgbToHsv(a601 * Cb1(39).rgb);
    let adj = HsvToRgb(frac(Cb1(18).x + hsv.x) * 6.0, saturate(Cb1(18).y + hsv.y), saturate(hsv.z + Cb1(18).z));
    let hsvMask = (baseA - 1.0) * Cb1(28).y + 1.0;

    // Roughness: edge and cavity terms over the layers' (v564..v774).
    let m564 = saturate(mask.x * 2.0);
    let eR1 = saturate((mask.x - Cb1(15).x) / (Cb1(14).w - Cb1(15).x));
    let eR = saturate((mask.x - Cb1(14).y) / (Cb1(14).z - Cb1(14).y));
    let cavR = saturate((((2.0 - mask.y) - (m564 * m564) * (3.0 - m564 * 2.0)) - Cb1(16).x) / (Cb1(15).w - Cb1(16).x));
    let edgeRough = saturate(saturate(((eR * eR) * Cb1(15).y) * (3.0 - eR * 2.0) +
                                      ((eR1 * eR1) * Cb1(15).z) * (3.0 - eR1 * 2.0)) +
                             ((cavR * cavR) * Cb1(16).y) * (3.0 - cavR * 2.0));
    let layerRough = Cb1(11).z * (w * (r2 - r1) + r1);
    let l2 = Cb1(20).x * 2.0;
    let rt = saturate(l2) * ((saturate(edgeRough + layerRough) - layerRough) * edgeRough + layerRough);
    let metalSrc = Cb1(17).y > 0.5 ? met1 : Cb1(10).x;

    D4GBuffer o;
    o.albedo = saturate(((adj - a601) * hsvMask + a601) * Cb1(20).y);
    o.roughness = saturate(l2 - 1.0) * (1.0 - rt) + rt;
    o.metal = round(saturate(saturate((mask.x < Cb1(22).w ? 0.0 : 1.0) + (1.0 - Cb1(22).z * w) * metalSrc) * 1.2) * 7.0);
    o.ao = saturate(Cb1(17).w * (mask.y - 1.0) + 1.0);
    o.emissive = 0.0; // the program stores none
    let flip = !isFront && material.family.z != 0.0;
    let nu = nW * rsqrt(dot(nW, nW));
    o.n = flip ? -nu : nu;
    return o;
}

[shader("fragment")]
float4 psD4Layered(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    return ShadeD4(input, LayeredGbuffer(input, isFront)).color;
}

[shader("fragment")]
MrtOut psD4LayeredMrt(PSInput input, bool isFront : SV_IsFrontFace)
{
    return D4Mrt(input, ShadeD4(input, LayeredGbuffer(input, isFront)));
}

// For tools/d4_oracle/gbuffer; not in the shader list.
[shader("fragment")]
GbufferOut psD4LayeredGbuffer(PSInput input, bool isFront : SV_IsFrontFace)
{
    return D4GbufferTargets(LayeredGbuffer(input, isFront));
}
