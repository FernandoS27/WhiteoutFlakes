// ============================================================================
// WhiteoutFlakes Renderer — Diablo IV route A: the opaque standard families.
//
// The shader half of D4StandardShading (D4_SUPPORT_PLAN.md P5.4). The game's
// pass-0 programs, `hero_opaque` (the actor family) and `prop_def_gbuff_basic`
// (the environment family), ported term by term with their gameplay terms off
// (snow, hit flash, highlight, helltide, the actor's own blood amount): the
// G-buffer values they store, then lit forward with the deferred lights' BRDF
// (design §3.8). The `vNNN` names are the programs' own SSA values.
//
// psD4StandardGbuffer writes those values in the game's encoding for
// tools/d4_oracle/gbuffer, which runs the game's programs beside it.
//
// Maps: 18 logical maps share 16 bindings, which each material assigns
// (d4_material_block.cpp). A map the material's values leave without effect
// gets none, and reads its constant. t16 is the key light's shadow.
// ============================================================================

static const float kPi = 3.14159265;

struct D4PassData
{
    float4x4 view;
    float4x4 projection;
    float4 cameraPosWS;
    // The left-handed view's forward axis and offset: linear depth for the
    // G-buffer, as GTAO rebuilds positions in (m3_standard.slang's sidecar).
    float4 depthAxis;
    float4 sunDir;      // .xyz toward the light
    float4 sunColor;
    // The heroes' two direct lights, then the monsters', each the way toward
    // it and its colour.
    float4 actorLights[8];
    // The sky's light, a row a channel: (L0, L1y, L1z, L1x) in `ibl_env_sh`'s
    // signs (D4SkyCube).
    float4 ambient[3];
    float4 exposure;    // .x the tone map's exposure (the game's 1x1 exposure texture)
    // The key light's shadow map: world to its clip space (row vectors, depth
    // 0..1), and .x on, .y one texel in UV, .z the normal offset.
    float4x4 shadowMatrix;
    float4 shadowParams;
    // The game's split-sum table, 64 x 64 half pairs (A low, B high), x
    // roughness, y sqrt(n.v) (D4SplitSumTable).
    uint4 splitSum[1024];
    // The effects' lights: .x how many, five rows each (D4LocalLight).
    float4 localInfo;
    float4 locals[80];
}

// D3D12 has four CB slots a stage, so the actor's dyes ride with each draw:
// CBActor rows 26..57, dye region k's three colours at rows 3k..3k + 2 (row
// 0's .w <= 0 turns dyes off) and its roughness offset at [k / 4][k % 4].
struct D4DrawData
{
    float4x4 world;
    // .x the direct lights that reach it (1 the heroes', 2 the monsters'),
    // .y alpha scale, .w blended
    float4 params0;
    float4 dye[30];
    float4 roughness[2];
}

struct D4BoneData
{
    float4 rows[768]; // 256 bones x 3 transposed rows, bls::PackBone's layout.
}

// Mirror of D4MaterialData (d4_material_block.h).
struct D4MaterialData
{
    float4 uv[36];          // map k's transform: rows 2k, 2k + 1, uv' = (dot(r0.xyz, (uv, 1)), dot(r1.xyz, (uv, 1)))
    float4 emissiveUvPs[2]; // slot 11's transform again (cb8 rows 36, 37)
    float4 family;          // .x family, .y alpha reference (< 0 none), .z back faces flip their normal
    float4 v[24];           // named values, by family (the layered family's in its program's own order)
    float4 color;           // actor: "emissive color"; environment: "color tint"
    float4 blood;           // actor: "Blood Color"
    float4 detail[2];       // actor: the detail map (1..3) of dye regions 1..8 (CBAppearance [14..15])
    float4 boundsMin;       // the appearance's box (CBAppearance [8], [9])
    float4 boundsMax;
    int4 binding[5];        // map k's texture t0..t15, -1 for its constant
    float4 absent[18];      // map k's constant: the engine's solid default for its slot
}

// Per-backend binding shifts — see m2_combiners.slang for why these must be
// stated: left to itself Slang co-locates textures with the CBs in set 0.
#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(0, 0)]] ConstantBuffer<D4PassData> pass : register(b0);
[[vk::binding(1, 0)]] ConstantBuffer<D4DrawData> draw : register(b1);
// Vertex stage only; the rigid entry never references it.
[[vk::binding(2, 0)]] ConstantBuffer<D4BoneData> bones : register(b2);
[[vk::binding(3, 0)]] ConstantBuffer<D4MaterialData> material : register(b3);

[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D map0 : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D map1 : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D map2 : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D map3 : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D map4 : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D map5 : register(t5);
[[vk::binding(WF_PS_BIND_OFFSET + 6, 1)]] Texture2D map6 : register(t6);
[[vk::binding(WF_PS_BIND_OFFSET + 7, 1)]] Texture2D map7 : register(t7);
[[vk::binding(WF_PS_BIND_OFFSET + 8, 1)]] Texture2D map8 : register(t8);
[[vk::binding(WF_PS_BIND_OFFSET + 9, 1)]] Texture2D map9 : register(t9);
[[vk::binding(WF_PS_BIND_OFFSET + 10, 1)]] Texture2D map10 : register(t10);
[[vk::binding(WF_PS_BIND_OFFSET + 11, 1)]] Texture2D map11 : register(t11);
[[vk::binding(WF_PS_BIND_OFFSET + 12, 1)]] Texture2D map12 : register(t12);
[[vk::binding(WF_PS_BIND_OFFSET + 13, 1)]] Texture2D map13 : register(t13);
[[vk::binding(WF_PS_BIND_OFFSET + 14, 1)]] Texture2D map14 : register(t14);
[[vk::binding(WF_PS_BIND_OFFSET + 15, 1)]] Texture2D map15 : register(t15);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState sampWrap : register(s0);
// Past the material's sixteen: Vulkan's pixel t16 sits at set 1 binding 36,
// after its storage buffers.
#if defined(WGSL_TARGET) || defined(METAL_TARGET)
[[vk::binding(WF_PS_BIND_OFFSET + 16, 1)]] DepthTexture2DArray texShadow : register(t16);
#else
[[vk::binding(36, 1)]] DepthTexture2DArray texShadow : register(t16);
#endif
[[vk::binding(WF_PS_BIND_OFFSET + 4, 2)]] SamplerComparisonState sampShadow : register(s4);

// The logical maps (d4_material_block.h's D4Map).
static const int kAlbedo = 0;
static const int kNormal = 1;
static const int kRoughness = 2;
static const int kMetal = 3;
static const int kAo = 4;
static const int kEmissiveMask = 5;
static const int kFresnelMask = 6;   // environment: the world dye's blend mask
static const int kEmissiveColor = 7; // environment: the world dye
static const int kDyeMask = 8;
static const int kDyeRamp = 9;
static const int kDetailNormal1 = 10;
static const int kDetailRough1 = 13;
static const int kCharFresnel = 16;
static const int kBlood = 17;

static const float kFamilyActor = 1.0;
static const float kFamilyEnvironment = 2.0;

// ---- Vertex side -----------------------------------------------------------
//
// The adapter's record (DescribeD4Vertex), in the game's own space. Weights and
// indices ride the BoneVertex stream at input slot 1, as Diablo III's do.

struct VSInputRigid
{
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float2 uv       : TEXCOORD0;
    float4 tangent  : TANGENT; // .w the bitangent sign
    float2 uv1      : TEXCOORDB; // digit-free: Slang writes TEXCOORD1 as index 10
}

struct VSInput
{
    float3 position    : POSITION;
    float3 normal      : NORMAL;
    float2 uv          : TEXCOORD0;
    float4 tangent     : TANGENT;
    float2 uv1         : TEXCOORDB;
    float4 boneWeights : BLENDWEIGHT;  // R8G8B8A8_UNORM
    uint4  boneIndices : BLENDINDICES; // R8G8B8A8_UINT
}

struct PSInput
{
    float4 position  : SV_POSITION;
    float2 uv0       : TEXCOORD0;
    float3 worldPos  : TEXCOORD1;
    float3 normalWS  : TEXCOORD2;
    float4 tangentWS : TEXCOORD3; // .w the bitangent sign
    float2 uv1       : TEXCOORD4;
    // The position before skinning: the game's bind-pose interpolant
    // (TEXCOORD7), which its cylindrical UVs read against the bounds.
    float3 objectPos : TEXCOORD5;
}

PSInput D4Vertex(float3 pos, float3 nrm, float3 tan, float tanSign, float2 uv, float2 uv1, float3 objectPos)
{
    PSInput o;
    let worldPos = mul(float4(pos, 1.0), draw.world);
    o.position = mul(mul(worldPos, pass.view), pass.projection);
    o.worldPos = worldPos.xyz;
    // Unit length as the game's vertex program leaves them; the pixel side
    // reads the interpolants unnormalised, as it does.
    o.normalWS = normalize(mul(float4(nrm, 0.0), draw.world).xyz);
    let t = mul(float4(tan, 0.0), draw.world).xyz;
    let tl = length(t);
    o.tangentWS = float4(tl > 1.1920929e-07 ? t / tl : float3(0.0, 0.0, 0.0), tanSign);
    o.uv0 = uv;
    o.uv1 = uv1;
    o.objectPos = objectPos;
    return o;
}

[shader("vertex")]
PSInput vsD4Standard(VSInputRigid input)
{
    return D4Vertex(input.position, input.normal, input.tangent.xyz, input.tangent.w, input.uv, input.uv1,
                    input.position);
}

[shader("vertex")]
PSInput vsD4StandardSkinned(VSInput input)
{
    return D4SkinnedVertex(input);
}

// Apart from its entry: an entry point slangc is asked to call crashes it.
PSInput D4SkinnedVertex(VSInput input)
{
    float3 pos = float3(0.0, 0.0, 0.0);
    float3 nrm = float3(0.0, 0.0, 0.0);
    float3 tan = float3(0.0, 0.0, 0.0);
    let p = float4(input.position, 1.0);
    let n = float4(input.normal, 0.0);
    let t = float4(input.tangent.xyz, 0.0);
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        let w = input.boneWeights[i];
        let b = input.boneIndices[i] * 3;
        let r0 = bones.rows[b + 0];
        let r1 = bones.rows[b + 1];
        let r2 = bones.rows[b + 2];
        pos += w * float3(dot(p, r0), dot(p, r1), dot(p, r2));
        nrm += w * float3(dot(n, r0), dot(n, r1), dot(n, r2));
        tan += w * float3(dot(t, r0), dot(t, r1), dot(t, r2));
    }
    return D4Vertex(pos, nrm, tan, input.tangent.w, input.uv, input.uv1, input.position);
}

// ---- Maps ------------------------------------------------------------------

float4 MapWith(int k, SamplerState s, float2 uv, float2 dx, float2 dy)
{
    // One exit: fxc mis-predicates a switch of returns once it is inlined
    // under a discard.
    float4 r = material.absent[k];
    switch (material.binding[k >> 2][k & 3])
    {
    case 0: r = map0.SampleGrad(s, uv, dx, dy); break;
    case 1: r = map1.SampleGrad(s, uv, dx, dy); break;
    case 2: r = map2.SampleGrad(s, uv, dx, dy); break;
    case 3: r = map3.SampleGrad(s, uv, dx, dy); break;
    case 4: r = map4.SampleGrad(s, uv, dx, dy); break;
    case 5: r = map5.SampleGrad(s, uv, dx, dy); break;
    case 6: r = map6.SampleGrad(s, uv, dx, dy); break;
    case 7: r = map7.SampleGrad(s, uv, dx, dy); break;
    case 8: r = map8.SampleGrad(s, uv, dx, dy); break;
    case 9: r = map9.SampleGrad(s, uv, dx, dy); break;
    case 10: r = map10.SampleGrad(s, uv, dx, dy); break;
    case 11: r = map11.SampleGrad(s, uv, dx, dy); break;
    case 12: r = map12.SampleGrad(s, uv, dx, dy); break;
    case 13: r = map13.SampleGrad(s, uv, dx, dy); break;
    case 14: r = map14.SampleGrad(s, uv, dx, dy); break;
    case 15: r = map15.SampleGrad(s, uv, dx, dy); break;
    default: break;
    }
    return r;
}

float4 MapAt(int k, float2 uv, float2 dx, float2 dy)
{
    return MapWith(k, sampWrap, uv, dx, dy);
}

// The game's derivatives are coarse; WGSL and Metal have only the plain
// ones here, which differ by which pixel of the quad they come from.
#if defined(WGSL_TARGET) || defined(METAL_TARGET)
float2 DdxCoarse(float2 v) { return ddx(v); }
float2 DdyCoarse(float2 v) { return ddy(v); }
#else
float2 DdxCoarse(float2 v) { return ddx_coarse(v); }
float2 DdyCoarse(float2 v) { return ddy_coarse(v); }
#endif

// The game's SampleGrad: coarse derivatives scaled by cb0[107].xy, which is
// (1, 1) outside its resolution scaling.
float4 Map(int k, float2 uv)
{
    return MapAt(k, uv, DdxCoarse(uv), DdyCoarse(uv));
}

float2 UvOf(int k, float2 uv)
{
    let r0 = material.uv[k * 2].xyz;
    let r1 = material.uv[k * 2 + 1].xyz;
    return float2(dot(r0, float3(uv, 1.0)), dot(r1, float3(uv, 1.0)));
}

// x^p as the programs compute it, exp2(log2(x) * p).
float Pow(float x, float p)
{
    return exp2(log2(x) * p);
}

// The programs' rgb -> hsv (FLT_EPSILON guards) and back.
float3 RgbToHsv(float3 c)
{
    let gb = c.g < c.b;
    let p = gb ? float4(c.b, c.g, -1.0, 2.0 / 3.0) : float4(c.g, c.b, 0.0, -1.0 / 3.0);
    let rp = c.r < p.x;
    let qx = rp ? p.x : c.r;
    let qw = rp ? c.r : p.x;
    let d = qx - min(qw, p.y);
    let h = abs((qw - p.y) / (d * 6.0 + 1.1920929e-07) + (rp ? p.w : p.z));
    return float3(h, d / (qx + 1.1920929e-07), qx);
}

float3 HsvToRgb(float h6, float s, float v)
{
    return float3(((saturate(abs(h6 - 3.0) - 1.0) - 1.0) * s + 1.0) * v,
                  ((saturate(2.0 - abs(h6 - 2.0)) - 1.0) * s + 1.0) * v,
                  ((saturate(2.0 - abs(h6 - 4.0)) - 1.0) * s + 1.0) * v);
}

// The angle of (x, y) about the bounds' axis in [0, 1), as the programs
// unroll atan2 (v788, v902).
float CylinderAngle(float x, float y)
{
    let a = atan(y / x);
    if (x == 0.0)
        return y >= 0.0 ? 0.75 : 0.25;
    let wrapped = (x < 0.0 && y < 0.0) ? a - 3.14159265 : ((x < 0.0 && y >= 0.0) ? a + 3.14159265 : a);
    return wrapped * 0.159154937 + 0.5;
}

// ---- The G-buffer ----------------------------------------------------------

struct D4GBuffer
{
    float3 n;        // world space, unit; back faces already flipped
    float3 albedo;   // RT3.rgb
    float roughness; // RT2.x
    float metal;     // RT2.y's three bits, 0..7
    float ao;        // RT2.z
    float emissive;  // RT1.z before its log encode
}

// `hero_opaque`, pass 0.
D4GBuffer ActorGbuffer(PSInput i, bool isFront)
{
    let v0 = material.v[0]; // emissive multiplier, emissive color lerp, Emissive Texture Multiplier, AO Multiplier
    let v1 = material.v[1]; // Fresnel Power, Slope, Strength, Character Fresnel Toggle
    let v2 = material.v[2]; // Fresnel Power, Slope, Inverse Emissive; Fresnel Double Sided
    let v3 = material.v[3]; // Normal Intensity - Detail Map 1..3, Wetness Bias
    let v4 = material.v[4]; // Roughness Intensity - Detail Map 1..3, Emissive Color Source
    let v5 = material.v[5]; // Dye Ramp Levels Min, Mid, Max, Uses Dye Opacity Packed Texture
    let v6 = material.v[6]; // zSwitch UVsets Emissive, Use Sharpen, Emissive Sharpen Middle Value, Width
    let v7 = material.v[7]; // Emissive Color Texture UV, Bloodiness Bias

    let N = i.normalWS;
    let T = i.tangentWS.xyz;
    let B = cross(N, T) * i.tangentWS.w; // v354..v356
    let uv0 = i.uv0;

    // Every map up front: their derivatives need uniform control flow.
    let regionMask = Map(kDyeMask, UvOf(kDyeMask, uv0)).x;             // v89, v686
    let d1s = Map(kDetailNormal1, UvOf(kDetailNormal1, uv0));          // v174
    let d2s = Map(kDetailNormal1 + 1, UvOf(kDetailNormal1 + 1, uv0));  // v200
    let d3s = Map(kDetailNormal1 + 2, UvOf(kDetailNormal1 + 2, uv0));  // v225
    let nbs = Map(kNormal, UvOf(kNormal, uv0));                        // v252
    let aoS = Map(kAo, UvOf(kAo, uv0)).x;                              // v293
    let ramp = Map(kDyeRamp, UvOf(kDyeRamp, uv0));                     // v379
    let r1s = Map(kDetailRough1, UvOf(kDetailRough1, uv0)).x;          // v482
    let r2s = Map(kDetailRough1 + 1, UvOf(kDetailRough1 + 1, uv0)).x;  // v469
    let r3s = Map(kDetailRough1 + 2, UvOf(kDetailRough1 + 2, uv0)).x;  // v518
    let rgh = Map(kRoughness, UvOf(kRoughness, uv0)).x;                // v700
    let albS = Map(kAlbedo, UvOf(kAlbedo, uv0));
    let alb = albS.rgb;                                                // v713..v715
    let uvEm = v6.x == 1.0 ? i.uv1 : uv0;                              // v654
    let emMask = Map(kEmissiveMask, UvOf(kEmissiveMask, uvEm)).x;      // v729
    let charMask = Map(kCharFresnel, UvOf(kCharFresnel, uv0)).x;       // v930
    let fresMask = Map(kFresnelMask, UvOf(kFresnelMask, uv0)).x;       // v944
    let metalS = Map(kMetal, UvOf(kMetal, uv0)).x;                     // v1101

    // The bounds' cylinder (v498.., v741..): blood and the cylindrical emissive UVs.
    let bmin = material.boundsMin.xyz;
    let bmax = material.boundsMax.xyz;
    let bx = (i.objectPos.x - bmin.x) / (bmax.x - bmin.x); // v498
    let by = (i.objectPos.y - bmin.y) / (bmax.y - bmin.y); // v499
    let around = CylinderAngle(bx * 2.0 - 1.0, by * 2.0 - 1.0); // v788, v902
    let up = 1.0 - (i.objectPos.z - bmin.z) / (bmax.z - bmin.z); // v789, v903
    let u790 = frac(around);
    let u796 = (u790 < 0.75 ? 0.0 : 1.0) * (u790 * -2.0 + 1.5) + u790;
    let u802 = (u796 > 0.25 ? 0.0 : 1.0) * (u796 * -2.0 + 0.5) + u796;
    // Unscaled gradients of the seamless angle (v975).
    let bloodS = MapAt(kBlood, float2(around * 2.0, up * 2.0), DdxCoarse(float2(u802, up)),
                       DdyCoarse(float2(u802, up))).x;
    let uv11 = v7.x == 1.0 ? float2(around, up) : UvOf(kEmissiveColor, uv0); // v902, v903
    let uv11ps = float2(dot(material.emissiveUvPs[0].xyz, float3(uv11, 1.0)),
                        dot(material.emissiveUvPs[1].xyz, float3(uv11, 1.0))); // v966, v969
    let emTex = Map(kEmissiveColor, uv11ps).rgb;                       // v1006

    // `_alphatest` passes cut GREATER their reference [inferred: the plain
    // program has no cut, and the environment's is the same compare].
    if (material.family.y >= 0.0 && !(albS.a > material.family.y))
        discard;

    // The dye region's detail map (v102, v160..v162).
    uint region = regionMask > 0.0 ? (uint(regionMask * 255.0) >> 5) + 1 : 0;
    float which = 0.0;
    if (region >= 1 && region <= 8)
        which = material.detail[(region - 1) >> 2][(region - 1) & 3];
    let m1 = uint(which) == 1 ? 1.0 : 0.0;
    let m2 = uint(which) == 2 ? 1.0 : 0.0;
    let m3 = uint(which) == 3 ? 1.0 : 0.0;

    // The detail normals over the base normal (v240..v333).
    let d1 = d1s.xy * 2.0 - 1.0;
    let d2 = d2s.xy * 2.0 - 1.0;
    let d3 = d3s.xy * 2.0 - 1.0;
    let nb = nbs.xy * 2.0 - 1.0;
    let z1 = (sqrt(max(1.0 - d1.x * d1.x - d1.y * d1.y, 0.0)) - 1.0) * m1 + 1.0;
    let zb = sqrt(max(1.0 - nb.x * nb.x - nb.y * nb.y, 0.0));
    let z2 = (sqrt(max(1.0 - d2.x * d2.x - d2.y * d2.y, 0.0)) - 1.0) * m2 + 1.0;
    let k1 = m1 * v3.x;
    let n1 = float3(nb.x * z1 + k1 * d1.x * zb, nb.y * z1 + k1 * d1.y * zb, zb * z1);
    let r1 = rsqrt(dot(n1, n1));
    let n1z = r1 * n1.z;
    let z3 = (sqrt(max(1.0 - d3.x * d3.x - d3.y * d3.y, 0.0)) - 1.0) * m3 + 1.0;
    let a2 = r1 * z2;
    let k2 = m2 * v3.y;
    let n2 = float3(a2 * n1.x + k2 * d2.x * n1z, a2 * n1.y + k2 * d2.y * n1z, n1z * z2);
    let r2 = rsqrt(dot(n2, n2));
    let n2z = r2 * n2.z;
    let k3 = v3.z * m3;
    let n3 = float3(n2.x * z3 * r2 + k3 * d3.x * n2z, n2.y * z3 * r2 + k3 * d3.y * n2z, n2z * z3);
    let nt = n3 * rsqrt(dot(n3, n3));
    let nW = nt.z * N + nt.y * B + nt.x * T; // v359..v365

    // The dye (v506, v641, v819..v886): a region's ramp of three colours replaces the albedo.
    let rv = ramp.x;
    let lo = ((rv - v5.x) * 0.5) / (v5.y - v5.x);
    let g = (((rv - v5.y) * 0.5) / (v5.z - v5.y) + 0.5 - lo) * rv + lo;
    float3 col = alb;
    float rough = rgh;
    let dyeRegion = (regionMask <= 0.0 || draw.dye[0].w <= 0.0) ? 0 : (uint(regionMask * 255.0) >> 5) + 1;
    if (dyeRegion != 0)
    {
        let k = dyeRegion - 1;
        let c0 = draw.dye[k * 3].rgb;
        let c1 = draw.dye[k * 3 + 1].rgb;
        let c2 = draw.dye[k * 3 + 2].rgb;
        let t2 = g * 2.0;
        col = g > 0.5 ? (c2 - c1) * (t2 - 1.0) + c1 : (c1 - c0) * t2 + c0;
        rough = saturate(draw.roughness[k >> 2][k & 3] + rgh);
    }
    let opacity = v5.w > 0.5 ? ramp.y : 1.0;     // v1010
    let base = (col - alb) * opacity + alb;      // v1047..v1049

    // The detail roughness (v988).
    let roughD = saturate((r1s * 2.0 - 1.0) * m1 * v4.x + (r2s * 2.0 - 1.0) * m2 * v4.y +
                          (r3s * 2.0 - 1.0) * m3 * v4.z + rough);

    // Emission (v579..v1079): the mask, sharpened, plus the fresnel mask's
    // term; the albedo lerps to the emissive colour by them.
    let V = normalize(-(i.worldPos - pass.cameraPosWS.xyz));
    let vn = dot(V, normalize(N));               // v579
    let v585 = 1.0 - vn;
    let twoSidedFresnel = v2.w < 0.5 ? 0.0 : 1.0;
    let fe = saturate(Pow(v585 - (abs(vn) - vn) * twoSidedFresnel, v2.x) * v2.y); // v719
    let w656 = min(v6.z, v6.w);
    let em = v6.y > 0.5 ? saturate(((w656 - v6.z) + emMask) / (w656 * 2.0)) : emMask; // v953
    let efr = fresMask * (v2.z * (fe * -2.0 + 1.0) + fe);                            // v989
    let lerpT = em * v0.y + efr;                                                       // v1027
    let emColor = v4.w == 1.0 ? emTex : material.color.rgb;                            // v1038..v1040
    let lit = (emColor - base) * lerpT + base;                                         // v1077..v1079

    // The character fresnel (v556, v1070, v1171).
    let vp = dot(V, normalize(nW));
    let cf = charMask * saturate(Pow((1.0 - vp) - (abs(vp) - vp) * twoSidedFresnel, v1.x) * v1.y) * v1.z * roughD;
    let c1 = saturate(lit * cf * v1.w + lit);

    // Blood (v911, v1089, v1202), by the material's bias alone.
    let ring = saturate((sin(bx * 3.14) * sin(by * 3.14) - 0.9) * 10.0);
    let bl = material.blood.w * saturate((1.0 - ring * ring * (3.0 - ring * 2.0)) * v7.y * bloodS);
    let c2 = (material.blood.rgb - c1) * bl + c1;

    // Metal, wetness and the stored values (v1121..v1339).
    let metal = v5.w > 0.5 ? ramp.z : metalS;
    let mb = metal - metal * bl;                 // v1133
    let wet = saturate(v3.w);                    // v1239
    let dark = (saturate(0.8 - mb * 0.24) * -0.65) * wet + 1.0;

    D4GBuffer o;
    o.albedo = c2 * dark;
    o.roughness = (wet * (mb * 0.084 - 0.28) + 1.0) * (bl * (0.1 - roughD) + roughD);
    o.metal = round(saturate(mb * 1.2) * 7.0);
    o.ao = v0.w * aoS;
    o.emissive = v0.z * (em + efr) * v0.x * (1.0 - saturate(bl) * 0.92) / pass.exposure.x; // v1325 / exposure
    let flip = !isFront && material.family.z != 0.0;
    let nu = nW * rsqrt(dot(nW, nW));
    o.n = flip ? -nu : nu;
    return o;
}

// `prop_def_gbuff_basic`, pass 0.
D4GBuffer EnvironmentGbuffer(PSInput i, bool isFront)
{
    let v0 = material.v[0]; // emissive multiplier, Env Roughness Lerp, Env Albedo Brightness, Opaque
    let v1 = material.v[1]; // HSV_HueShift, HSV_Saturation, HSV_Value, Use Alpha color as HSV Mask
    let v2 = material.v[2]; // Standard Texture UV Type, Override AO UV Set, ENV Emissive Exposure Compensation, Env World Dye Active
    let v3 = material.v[3]; // PreDyed_Albedo_HueShift, _Saturation, _Value, Env World Dye Clamp
    let v4 = material.v[4]; // Env Dir X, Y, Z, Env World Dye Size
    let v5 = material.v[5]; // Env World Dye Blend Bias, Power, Opacity

    let N = i.normalWS;
    let T = i.tangentWS.xyz;
    let B = cross(N, T) * i.tangentWS.w;
    let uv0 = i.uv0;

    let uvA = UvOf(kAlbedo, uv0);                          // TEXCOORD7.xy
    let uvT = v2.x == 0.0 ? uvA : float2(0.0, 0.0);        // v109, v533
    let size = v4.w;
    let worldDyeX = -i.worldPos.x / size;                  // v160
    let worldDyeY = i.worldPos.y / size;                   // v105
    let clampDye = v3.w > 0.5;
    let uvDye = clampDye ? float2(saturate(worldDyeX), saturate(worldDyeY)) : float2(worldDyeX, worldDyeY);
    let aoSet = v2.y;
    let uvAo = aoSet == 1.0 ? UvOf(kAlbedo, i.uv1) : (aoSet == 2.0 ? UvOf(kAo, i.uv1) : uvT); // v591

    let albS = Map(kAlbedo, uvA);                          // v99
    let nms = Map(kNormal, uvT);                           // v144
    let maskS = Map(kFresnelMask, UvOf(kFresnelMask, uv0)).x; // v240
    let dyeS = Map(kEmissiveColor, uvDye).rgb;             // v259
    let emS = Map(kEmissiveMask, UvOf(kEmissiveMask, uv0)).x; // v439
    let rghS = Map(kRoughness, uvT).x;                     // v551
    let metalS = Map(kMetal, uvT).x;                       // v572
    let aoS = Map(kAo, uvAo).x;                            // v608

    let alb = albS.rgb;
    if (material.family.y >= 0.0 && !(max(v0.w, albS.a) > material.family.y))
        discard;

    // The world dye (v134..v313): the albedo's own hsv shifted, times the dye, blended up-facing.
    let hsv = RgbToHsv(alb);
    let pre = HsvToRgb(frac(v3.x + hsv.x) * 6.0, hsv.y, saturate(hsv.z + v3.z));
    let luma = dot(float3(0.3, 0.59, 0.11), pre);
    let preDyed = (pre - luma) * v3.y + luma;
    let up = dot(v4.xyz, N);                               // v82
    let blendW = saturate(Pow(saturate((saturate(up) + v5.x) * 2.0), v5.y)) * v5.z * maskS; // v277
    let a1 = v2.w > 0.5 ? (dyeS * preDyed - alb) * blendW + alb : alb;

    // Tint and the HSV adjust (v321..v453).
    let tinted = a1 * material.color.rgb;
    let hsv2 = RgbToHsv(tinted);
    let mask = (albS.a - 1.0) * v1.w + 1.0;                // v377
    let adj = HsvToRgb(frac(v1.x + hsv2.x) * 6.0, saturate(v1.y + hsv2.y), saturate(hsv2.z + v1.z));
    let albedo = saturate(v0.z * ((adj - a1) * mask + a1));

    // Emission below 0.005 dithers to 0.005 or 0 (v510); the blue noise's mean
    // stands for the noise.
    let e = emS * v0.x;
    let em = e > 0.005 ? e : (e * 200.0 >= 0.5 ? 0.005 : 0.0);

    // The tangent-space normal (v149..v227).
    let x = nms.x * 2.0 - 1.0;
    let y = nms.y * 2.0 - 1.0;
    let z = sqrt(max(1.0 - x * x - y * y, 0.0));
    let nW = z * N + y * B + x * T;

    D4GBuffer o;
    o.albedo = albedo;
    let l2 = v0.y * 2.0;                                   // v511
    let rt = rghS * saturate(l2);                          // v571
    o.roughness = saturate(l2 - 1.0) * (1.0 - rt) + rt;
    o.metal = round(saturate(metalS * 1.2) * 7.0);
    o.ao = aoS;
    o.emissive = v2.z > 0.5 ? em / pass.exposure.x : em;  // v541
    let flip = !isFront && material.family.z != 0.0;
    let nu = nW * rsqrt(dot(nW, nW));
    o.n = flip ? -nu : nu;
    return o;
}

D4GBuffer Gbuffer(PSInput input, bool isFront)
{
    D4GBuffer g;
    [branch]
    if (material.family.x == kFamilyEnvironment)
        g = EnvironmentGbuffer(input, isFront);
    else
        g = ActorGbuffer(input, isFront);
    return g;
}

// RT1.z's log encode: (clamp(log2(e), -8, 7) + 8) / 15.
float EmissiveCode(float e)
{
    return (clamp(log2(e), -8.0, 7.0) + 8.0) * 0.0666667;
}

// ---- Lighting --------------------------------------------------------------

struct D4Material
{
    float3 albedo;
    float3 n;
    float roughness;
    float metal;
    float ao;
}

// The light's term, as `gbuffer_light_dir_shadow_cascade` computes it.
float3 D4DirectLight(D4Material m, float3 v, float3 l, float3 radiance)
{
    let ndotl = saturate(dot(m.n, l));
    if (ndotl <= 0.0)
        return float3(0.0, 0.0, 0.0);
    let h = normalize(l + v);
    let ndoth = saturate(dot(m.n, h));
    let vdoth = saturate(dot(v, h));
    let ndotv = max(dot(m.n, v), 1e-4);
    let a = max(m.roughness * m.roughness, 0.007921);
    let a2 = a * a;
    let dd = ndoth * ndoth * (a2 - 1.0) + 1.0;
    let d = a2 / max(kPi * dd * dd, 1e-6);
    let f0 = lerp(float3(0.0426, 0.0426, 0.0426), m.albedo, m.metal);
    let f = f0 + (1.0 - f0) * pow(1.0 - vdoth, 5.0);
    let k = a * 0.5;
    let vis = 1.0 / max((ndotl * (1.0 - k) + k) * (ndotv * (1.0 - k) + k), 1e-6);
    let spec = d * f * vis * 0.25;
    let diffuse = m.albedo * (1.0 - m.metal) / kPi * (1.0 - f);
    return (spec + diffuse) * radiance * ndotl;
}

// Effect light @p i as `gbuffer_light_point`, `_spot` and `_capsule` shade the
// standard model: the window saturate(1 - (d/r)^4)^2 over d^2 + 1e-4 + s^2, or
// raised to the falloff exponent; a spot's linear ramp between its cones; a
// capsule's closest point on its segment. A source or soft radius makes the
// point and the spot a sphere light: the representative point, the horizon
// wrap, the widened lobe and its energy, which the spot's program measures off
// the unit vector to the light. Lengths in the game's metres; rows as
// PackLocalLights (d4_standard_shading.cpp) writes them.
float3 D4LocalLight(D4Material m, float3 v, float3 worldPos, int i)
{
    let r0 = pass.locals[i * 5 + 0]; // place, 1 / radius
    let r1 = pass.locals[i * 5 + 1]; // colour, type
    let r2 = pass.locals[i * 5 + 2]; // axis, falloff bias
    let r3 = pass.locals[i * 5 + 3]; // source radius, soft radius, cos outer, cos inner
    let r4 = pass.locals[i * 5 + 4]; // half width, exponent, metres per unit
    let type = int(r1.w);
    let srcR = r3.x;
    let softR = r3.y;

    var L = (r0.xyz - worldPos) * r4.z;
    if (type == 3)
        L += clamp(-dot(L, r2.xyz), -r4.x, r4.x) * r2.xyz;
    let d = sqrt(dot(L, L));
    let x = r0.w * d;
    let w = saturate(1.0 - x * x * x * x);
    var att = type != 3 && r4.y > 0.0001 ? pow(w * w, r4.y) : w * w / (d * d + 0.0001 + r2.w * r2.w);
    let invL = rsqrt(dot(L, L));
    let Ln = L * invL;
    let spot = type == 2;
    if (spot)
    {
        let c = dot(Ln, -r2.xyz);
        att *= c < r3.w ? max((c - r3.z) / (r3.w - r3.z), 0.0) : 1.0;
    }

    let area = type != 3 && (srcR > 0.001 || softR > 0.001);
    let invD = spot ? 1.0 : invL;
    float3 l = Ln;
    if (area)
    {
        let Lr = spot ? Ln : L;
        let R = reflect(-v, m.n);
        let c2r = R * dot(Lr, R) - Lr;
        let reach = spot ? srcR * 0.31831 : srcR;
        l = normalize(Lr + c2r * saturate(reach * rsqrt(max(dot(c2r, c2r), 1e-12))));
    }
    let nv = dot(m.n, v);
    var nl = dot(m.n, l);
    let vl = dot(v, l);
    let invH = rsqrt(vl * 2.0 + 2.0);
    let nh = saturate(invH * (nl + nv));
    let vh = saturate(invH * vl + invH);
    let a0 = max(m.roughness * m.roughness, 0.007921);
    var a = a0;
    var a2 = a0 * a0;
    var energy = 1.0;
    if (area)
    {
        let sinA = saturate(srcR * invD);
        if (srcR > 0.0 && nl < sinA)
        {
            let wrap = sinA + nl;
            nl = min(wrap * wrap / (sinA * 4.0), wrap * 0.5);
        }
        let soft = saturate(softR * invD);
        if (soft > 0.001)
        {
            a2 = saturate(soft * soft / (vh * 3.6 + 0.4) + a2);
            a = sqrt(a2);
        }
        let src = saturate((1.0 - a0) * invD * srcR);
        if (src > 0.001)
            energy = a2 / (src * 0.25 * (a * 3.0 + src) / (vh + 0.001) + a2);
    }

    let dd = (a2 * nh - nh) * nh + 1.0;
    let D = a2 / (dd * dd * 3.14159) * energy;
    let f0 = lerp(float3(0.0426, 0.0426, 0.0426), m.albedo, m.metal);
    let fc = pow(1.0 - vh, 5.0);
    let F = (1.0 - f0) * fc + f0;
    let k = a * 0.5;
    let vis = 1.0 / ((saturate(nl) * (1.0 - k) + k) * (saturate(nv) * (1.0 - k) + k));
    let radiance = r1.rgb * att * m.ao * saturate(nl);
    let spec = max(F * 0.25 * D * vis, 0.0) * radiance;
    let diffuse = (1.0 - F) * m.albedo * (1.0 - m.metal) * 0.31831 * radiance;
    return spec + diffuse;
}

float2 D4SplitSumAt(uint x, uint y)
{
    let k = y * 64 + x;
    let w = pass.splitSum[k >> 2][k & 3];
    return float2(f16tof32(w & 0xFFFF), f16tof32(w >> 16));
}

// `ibl_splitsum_generate`'s (A, B) at the roughness and n.v, as the game's
// linear, clamped read of its table returns them.
float2 D4SplitSum(float roughness, float ndotv)
{
    let p = clamp(float2(roughness, sqrt(ndotv)) * 64.0 - 0.5, 0.0, 63.0);
    let i = uint2(p);
    let j = min(i + 1, uint2(63, 63));
    let f = p - float2(i);
    return lerp(lerp(D4SplitSumAt(i.x, i.y), D4SplitSumAt(j.x, i.y), f.x),
                lerp(D4SplitSumAt(i.x, j.y), D4SplitSumAt(j.x, j.y), f.x), f.y);
}

// The sky's irradiance on @p n over pi, as `ibl_env_sh` reads it.
float3 D4SkyDiffuse(float3 n)
{
    let b = float4(0.886228, -1.02333 * n.y, 1.02333 * n.z, -1.02333 * n.x);
    return max(float3(dot(b, pass.ambient[0]), dot(b, pass.ambient[1]), dot(b, pass.ambient[2])), 0.0) * 0.31831;
}

// The sky's radiance from @p dir by the same two bands: route A has no slot
// for the cube.
float3 D4SkyRadiance(float3 dir)
{
    let b = float4(0.282095, -0.488603 * dir.y, 0.488603 * dir.z, -0.488603 * dir.x);
    return max(float3(dot(b, pass.ambient[0]), dot(b, pass.ambient[1]), dot(b, pass.ambient[2])), 0.0);
}

// The key light's shadow as `gbuffer_light_dir_shadow_cascade` reads its
// cascade: the 5 x 5 optimized PCF, nine compare taps weighted 4 - 3s, 7 and
// 1 + 3s a side, over 144. The game biases its casters; route A pushes the
// point along @p n instead [inferred].
float D4KeyShadow(float3 worldPos, float3 n)
{
    if (pass.shadowParams.x == 0.0)
        return 1.0;
    let p = mul(float4(worldPos + n * pass.shadowParams.z, 1.0), pass.shadowMatrix);
    let uv = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    if (any(uv < 0.0) || any(uv > 1.0))
        return 1.0;
    let depth = clamp(p.z, 1e-5, 1.0);
    let texel = pass.shadowParams.y;
    let st = uv / texel + 0.5;
    let base = floor(st);
    let s = saturate(st.x - base.x);
    let t = saturate(st.y - base.y);
    let corner = (base - 0.5) * texel;
    let uw = float3(4.0 - 3.0 * s, 7.0, 1.0 + 3.0 * s);
    let vw = float3(4.0 - 3.0 * t, 7.0, 1.0 + 3.0 * t);
    let u = float3((3.0 - 2.0 * s) / uw.x - 2.0, (3.0 + s) / 7.0, s / uw.z + 2.0);
    let v = float3((3.0 - 2.0 * t) / vw.x - 2.0, (3.0 + t) / 7.0, t / vw.z + 2.0);
    float sum = 0.0;
    [unroll]
    for (int j = 0; j < 3; ++j)
    {
        [unroll]
        for (int i = 0; i < 3; ++i)
            sum += uw[i] * vw[j] *
                   texShadow.SampleCmpLevelZero(sampShadow, float3(corner + float2(u[i], v[j]) * texel, 0.0), depth);
    }
    return sum / 144.0;
}

struct D4Shade
{
    float4 color;
    float3 normalWS;
}

D4Shade ShadeD4(PSInput input, D4GBuffer gb)
{
    D4Material m;
    m.albedo = gb.albedo;
    m.n = gb.n;
    m.roughness = gb.roughness;
    m.metal = gb.metal / 7.0;
    m.ao = gb.ao;

    let v = normalize(pass.cameraPosWS.xyz - input.worldPos);
    float3 color = D4DirectLight(m, v, pass.sunDir.xyz, pass.sunColor.rgb) *
                   D4KeyShadow(input.worldPos, normalize(input.normalWS));
    // The game draws each kind's lights only where `stencil_actor` marked it.
    if (draw.params0.x != 0.0)
    {
        let first = (int(draw.params0.x) - 1) * 4;
        color += D4DirectLight(m, v, pass.actorLights[first].xyz, pass.actorLights[first + 1].rgb);
        color += D4DirectLight(m, v, pass.actorLights[first + 2].xyz, pass.actorLights[first + 3].rgb);
    }
    // The effects' lights reach everything, as the game's deferred ones do.
    let locals = int(pass.localInfo.x);
    [loop]
    for (int i = 0; i < locals; ++i)
        color += D4LocalLight(m, v, input.worldPos, i);

    // The ambient as `gbuffer_light_ibl_env_sh` reads it, AO/pi *
    // albedo(1-metal) * (1 - lerp(f0, albedo, metal)) * E; the specular as
    // `gbuffer_light_ibl_env` does, AO * (F0 A + B) * the environment toward
    // the reflection, its two bands standing for the prefiltered cube.
    let f0 = lerp(float3(0.0426, 0.0426, 0.0426), m.albedo, m.metal);
    let env = D4SplitSum(m.roughness, saturate(dot(m.n, v)));
    color += m.albedo * (1.0 - m.metal) * (1.0 - f0) * D4SkyDiffuse(m.n) * m.ao;
    color += (f0 * env.x + env.y) * D4SkyRadiance(reflect(-v, m.n)) * m.ao;

    // Emission: the albedo times the stored intensity [inferred], read back
    // through RT1.z's eight bits, where the code 0 is none. It was stored
    // divided by the exposure, which the tone map puts back.
    let code = round(saturate(EmissiveCode(gb.emissive)) * 255.0);
    if (code > 0.0)
        color += m.albedo * exp2(code / 255.0 * 15.0 - 8.0);

    D4Shade s;
    s.color = float4(color, draw.params0.w != 0.0 ? saturate(draw.params0.y) : 1.0);
    s.normalWS = m.n;
    return s;
}

// SV_IsFrontFace on every entry: Vulkan rejects two entry points that disagree
// about the system-value signature.
[shader("fragment")]
float4 psD4Standard(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    return ShadeD4(input, Gbuffer(input, isFront)).color;
}

// The key light's casters: depth alone, cut where the colour pass cuts.
[shader("fragment")]
void psD4ShadowCaster(PSInput input, bool isFront : SV_IsFrontFace)
{
    if (material.family.y >= 0.0)
        Gbuffer(input, isFront);
}

struct MrtOut
{
    float4 color       : SV_Target0;
    float  linearDepth : SV_Target1; // view-space Z, scene units
    float4 normal      : SV_Target2; // .xyz view normal *0.5+0.5
}

MrtOut D4Mrt(PSInput input, D4Shade s)
{
    MrtOut o;
    o.color = s.color;
    o.linearDepth = dot(input.worldPos, pass.depthAxis.xyz) + pass.depthAxis.w;
    // Camera-facing (z <= 0) is the G-buffer's encoding contract, which GTAO
    // trusts (m3_standard.slang, M3SidecarNormal).
    let nv = mul(float4(s.normalWS, 0.0), pass.view).xyz;
    var nVS = normalize(float3(nv.xy, dot(s.normalWS, pass.depthAxis.xyz)));
    if (nVS.z > 0.0)
        nVS = -nVS;
    o.normal = float4(nVS * 0.5 + 0.5, 0.0);
    return o;
}

[shader("fragment")]
MrtOut psD4StandardMrt(PSInput input, bool isFront : SV_IsFrontFace)
{
    return D4Mrt(input, ShadeD4(input, Gbuffer(input, isFront)));
}

// The game's G-buffer targets 1..3, for tools/d4_oracle/gbuffer. Target 0
// (velocity) is the engine's, so 0. Not in the shader list: the viewer never
// draws it.
struct GbufferOut
{
    float4 rt0 : SV_Target0;
    float4 rt1 : SV_Target1;
    float4 rt2 : SV_Target2;
    float4 rt3 : SV_Target3;
}

GbufferOut D4GbufferTargets(D4GBuffer gb)
{
    let d = sqrt(gb.n.z * 8.0 + 8.0);
    GbufferOut o;
    o.rt0 = float4(0.0, 0.0, 0.0, 0.0);
    o.rt1 = float4(gb.n.x / d + 0.5, gb.n.y / d + 0.5, EmissiveCode(gb.emissive), 0.0);
    o.rt2 = float4(gb.roughness, gb.metal * 0.12549 + 0.0627451, gb.ao, 0.0);
    o.rt3 = float4(gb.albedo, 0.0);
    return o;
}

[shader("fragment")]
GbufferOut psD4StandardGbuffer(PSInput input, bool isFront : SV_IsFrontFace)
{
    return D4GbufferTargets(Gbuffer(input, isFront));
}
