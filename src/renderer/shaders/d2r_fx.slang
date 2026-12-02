// ============================================================================
// WhiteoutFlakes Renderer — Diablo II Resurrected's effect material.
//
// What `vfx/materials/Diablo_Uber.pkma` (and its Ribbon and Smoke kin) draws a
// particle with, read from the game's own program,
// `data/hd/shaders/ps_popcorn_uber_billboard_p.bin` (4,608 permutations keyed
// UV_MODE, UV_DISTORTION, ALPHA_REMAP, GRADIENT_REMAP, SOFT_PARTICLES,
// POPCORN_LIGHTING, COLOR_VARIANT, POPCORN_ADDITIVE, POPCORN_MULTIPLICATIVE,
// POPCORN_BLEND and POPCORN_BLEND_MASK, the first the lowest digit,
// D3DDisassemble), and from D2R.exe's material setup for which property fills
// which constant:
//
//   base, blend   one channel each (.x), at their own scale and offset, times
//                 their contributions, combined by Blend.BlendOp: 0 a*b, 1 a+b,
//                 2 min(a, max(a - b, 0)), 3 a + a*b.
//   blend mask    the value against BlendMask.Mask by BlendMask.MaskOp (same
//                 four ops), the mask inverted on BlendMask.Invert.
//   alpha         the value against AlphaMask.Mask by AlphaMask.MaskOp, or the
//                 mask alone under AlphaMask.AlphaOnly.
//   distortion    two signed maps push the base and the mask coordinates,
//                 clamped to [0, 0.99].
//   alpha remap   a LUT at (alpha + cursor.x, cursor.y), or under Dissolve the
//                 map minus cursor.x, saturated, scaling value and alpha.
//   gradient      the colour is the gradient at (value + cursor.x, cursor.y),
//                 its sRGB decoded in the program; without one it is the value.
//   then          times the particle colour (sRGB decoded per vertex) and the
//                 exposure, alpha times the colour's alpha and the fade.
//   lighting      FastLit or FullLit (POPCORN_LIGHTING 1, 2 with Lit.NormalMap):
//                 that colour is the albedo of a fully rough surface (GGX alpha
//                 one) with F0 0.04, lit by every light as the models are, n.l
//                 wrapped by NormalWrap.WrapFactor. The scene is the viewer's:
//                 the models' rig and the effects' own lights (D2rFxLights).
//
// A Mesh renderer draws its `.model` at each particle (vsD2rFxMesh), with the
// mesh program's fresnel (`ps_popcorn_uber_mesh_p.bin`): the gradient at
// (1 - n.v, cursor) combined by Fresnel.BlendOp, and the vertex alpha where the
// mesh has colours (`vs_popcorn_uber_mesh_v.bin`, its coloured permutations).
// Under VertexDisplacement (that program's VERTEX_DISPLACEMENT) each vertex
// moves along its normal by the map's red, as 2r - 1, times the particle's
// DisplacementDistance. A Standard mesh is its model's albedo under the key.
//
// A Liquid renderer (psD2rFxLiquid) and a decal (psD2rFxDecal) have their own
// programs, described where they are.
//
// Not drawn as the game draws: its weighted blended order-independent pass (the
// non-additive permutations write accumulation and revealage); here a sorted
// blend stands in. Colour variants are off: the viewer gives a unit no colour
// transform, and an effect takes its owner's.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_BIND_OFFSET = 16;
#endif

static const float kPi = 3.14159265;

struct D2rFxDrawData
{
    float4x4 simToWorld;
    float4x4 viewProj;
    float4 depthAxis;  // linear view depth = dot(world, .xyz) + .w
    int4 modes;        // .x output mode, .y Blend.BlendOp, .z BlendMask.MaskOp, .w AlphaMask.MaskOp
    int4 maskFlags;    // .x AlphaOnly, .y AtlasAlphaOnly, .z BlendMask.Invert, .w AlphaMask.Invert
    int4 features;     // .x blend, .y blend mask, .z UV distortion, .w alpha remap
    int4 features2;    // .x dissolve, .y gradient remap, .z soft, .w diffuse (rgba base)
    float4 params;     // .x mip bias, .y 1 / softness in world units, .z opaque cutoff, .w atlas blending
    int4 fresnel;      // .x on, .y Fresnel.BlendOp, .z to colour, .w to alpha
    int4 shading;      // .x double-sided fresnel, .y key-lit (a Standard mesh), .z a mesh's
    float4 eye;        // world
    float4 keyDir;     // world, towards the light
    float4 keyColor;   // .rgb the light, .a the ambient share
    int4 lighting;     // .x lit (2 with a normal map), .y liquid, .z LiquidBaseOp, .w LiquidBaseInvert
    float4 lightParams; // .x NormalWrap.WrapFactor, .zw Liquid.HeadlightContribution
}

// A mesh particle's: its model's place in the simulation and its inputs.
struct D2rFxMeshDrawData
{
    float4x4 modelToSim;
    float4 pivot;      // the instance's draw-time scale about its emitter
    float4 color;      // linear rgb, alpha times the fade
    float4 baseST;
    float4 blendST;
    float4 bmaskST;
    float4 amaskST;
    float4 contrib;
    float4 distBST;
    float4 distMST;
    float4 cursors;
    float4 dissolST;
    float4 misc;       // .x exposure, .y atlas blend, .z fresnel cursor
    float4 flags;      // .x the vertex alpha counts
    float4 displaceST; // VertexDisplacement.DisplacementUVScaleAndOffset
    float4 displace;   // .x DisplacementDistance, .y on
}

// The scene's lights for the lit and liquid programs: the models' rig and the
// effects' lights, as d2r_standard.slang has them.
struct D2rFxLightData
{
    float4 keyDir;  // .xyz toward the light
    float4 keyColor;
    float4 fillDir;
    float4 fillColor;
    float4 skyColor;    // ambient from +Z
    float4 groundColor; // ambient from -Z
    float4 effectLightInfo; // .x the count
    float4 effectLightPos[16];     // .xyz world, .w range
    float4 effectLightColor[16];   // .rgb radiance, .w falloff exponent
    float4 effectLightFalloff[16]; // .x 0.092903 x feet per unit squared
}

[[vk::binding(0, 0)]] ConstantBuffer<D2rFxDrawData> draw : register(b0);
[[vk::binding(1, 0)]] ConstantBuffer<D2rFxMeshDrawData> meshDraw : register(b1);
[[vk::binding(3, 0)]] ConstantBuffer<D2rFxLightData> lights : register(b3);

[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D texBase : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D texBlend : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D texBlendMask : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D texAlphaMask : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D texDistortBlend : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D texDistortMask : register(t5);
[[vk::binding(WF_PS_BIND_OFFSET + 6, 1)]] Texture2D texAlphaRemap : register(t6);
[[vk::binding(WF_PS_BIND_OFFSET + 7, 1)]] Texture2D texGradient : register(t7);
[[vk::binding(WF_PS_BIND_OFFSET + 8, 1)]] Texture2D texSceneDepth : register(t8);
[[vk::binding(WF_PS_BIND_OFFSET + 9, 1)]] Texture2D texFresnel : register(t9);
// Past the billboard's maps, each program's own use of a slot.
[[vk::binding(WF_PS_BIND_OFFSET + 10, 1)]] Texture2D texMap10 : register(t10); // Lit.NormalMap; a decal's normal map
[[vk::binding(WF_PS_BIND_OFFSET + 12, 1)]] Texture2D texMap12 : register(t12); // Liquid.LiquidMask; a decal's ORM
[[vk::binding(WF_PS_BIND_OFFSET + 13, 1)]] Texture2D texMap13 : register(t13); // Liquid.NormalMap; a decal's emission
[[vk::binding(WF_PS_BIND_OFFSET + 14, 1)]] Texture2D texMap14 : register(t14); // Liquid.SpeckleMap
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState sampWrap : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState sampClamp : register(s1);
// The vertex stage's: a mesh's displacement map, read texel by texel (no
// sampler in that stage). t11 is no pixel map's.
[[vk::binding(11, 1)]] Texture2D texDisplace : register(t11);

// Stream 0 is cornflakes' quad vertex (CornEffectsVertex), stream 1 the
// material's per-particle inputs (D2rFxVertex). Every semantic is a bare name:
// Slang appends its own index digit (m2_combiners.slang).
struct D2rFxVSIn
{
    float3 position : POSITION;
    float4 color    : COLOR;      // linear rgb, alpha times the fade
    float4 uv       : TEXCOORD;   // .xy atlas frame A
    float4 pivot    : PIVOT;      // the instance's draw-time scale about its emitter
    float4 uvB      : FRAMEB;     // .xy atlas frame B
    float4 baseST   : BASEST;
    float4 blendST  : BLENDST;
    float4 bmaskST  : BMASKST;
    float4 amaskST  : AMASKST;
    float4 contrib  : CONTRIB;    // base, blend, blend distortion, mask distortion
    float4 distBST  : DISTBST;
    float4 distMST  : DISTMST;
    float4 cursors  : CURSORS;    // alpha remap .xy, gradient .zw
    float4 dissolST : DISSOLVEST;
    float4 misc     : FXMISC;     // .x exposure, .y atlas blend
    float3 normal   : NORMAL;     // a lit or liquid quad's
    float4 tangent  : TANGENT;
}

struct D2rFxPSIn
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;
    float4 uv       : TEXCOORD0;  // .xy frame A, .zw frame B
    float4 baseST   : TEXCOORD1;
    float4 blendST  : TEXCOORD2;
    float4 bmaskST  : TEXCOORD3;
    float4 amaskST  : TEXCOORD4;
    float4 contrib  : TEXCOORD5;
    float4 distBST  : TEXCOORD6;
    float4 distMST  : TEXCOORD7;
    float4 cursors  : TEXCOORD8;
    float4 dissolST : TEXCOORD9;
    float4 misc     : TEXCOORD10; // .x exposure, .y atlas blend, .z linear view depth, .w fresnel cursor
    float4 normal   : TEXCOORD11; // world
    float4 worldPos : TEXCOORD12;
    float4 tangent  : TEXCOORD13; // world, .w the bitangent's sign; none on a mesh
}

[shader("vertex")]
D2rFxPSIn vsD2rFx(D2rFxVSIn i)
{
    D2rFxPSIn o;
    let simPos = lerp(i.pivot.xyz, i.position, i.pivot.w);
    let world = mul(float4(simPos, 1.0), draw.simToWorld);
    o.position = mul(world, draw.viewProj);
    o.color = i.color;
    o.uv = float4(i.uv.xy, i.uvB.xy);
    o.baseST = i.baseST;
    o.blendST = i.blendST;
    o.bmaskST = i.bmaskST;
    o.amaskST = i.amaskST;
    o.contrib = i.contrib;
    o.distBST = i.distBST;
    o.distMST = i.distMST;
    o.cursors = i.cursors;
    o.dissolST = i.dissolST;
    o.misc = float4(i.misc.x, i.misc.y, dot(world.xyz, draw.depthAxis.xyz) + draw.depthAxis.w, 0.0);
    o.normal = float4(mul(float4(i.normal, 0.0), draw.simToWorld).xyz, 0.0);
    o.tangent = float4(mul(float4(i.tangent.xyz, 0.0), draw.simToWorld).xyz, i.tangent.w);
    o.worldPos = world;
    return o;
}

struct D2rFxMeshVSIn
{
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float2 uv       : TEXCOORD;
    float4 color    : COLOR;
}

int2 D2rFxWrapTexel(int2 c, int2 size)
{
    return ((c % size) + size) % size;
}

// The displacement map's red at @p uv, bilinear and wrapped.
float D2rFxDisplacementAt(float2 uv)
{
    uint w, h;
    texDisplace.GetDimensions(w, h);
    let size = int2(int(max(w, 1u)), int(max(h, 1u)));
    let t = uv * float2(size) - 0.5;
    let base = floor(t);
    let f = t - base;
    let c = int2(base);
    let s00 = texDisplace.Load(int3(D2rFxWrapTexel(c, size), 0)).x;
    let s10 = texDisplace.Load(int3(D2rFxWrapTexel(c + int2(1, 0), size), 0)).x;
    let s01 = texDisplace.Load(int3(D2rFxWrapTexel(c + int2(0, 1), size), 0)).x;
    let s11 = texDisplace.Load(int3(D2rFxWrapTexel(c + int2(1, 1), size), 0)).x;
    return lerp(lerp(s00, s10, f.x), lerp(s01, s11, f.x), f.y);
}

float3 D2rFxDisplaced(float3 position, float3 normal, float2 uv)
{
    if (meshDraw.displace.y == 0.0)
        return position;
    let d = D2rFxDisplacementAt(uv * meshDraw.displaceST.xy + meshDraw.displaceST.zw) * 2.0 - 1.0;
    return position + d * normal * meshDraw.displace.x;
}

// A mesh particle's vertex at @p position and @p normal in its model.
D2rFxPSIn D2rFxMeshVertex(float3 position, float3 normal, float2 uv, float4 color)
{
    D2rFxPSIn o;
    let simPos = mul(float4(position, 1.0), meshDraw.modelToSim).xyz;
    let world = mul(float4(lerp(meshDraw.pivot.xyz, simPos, meshDraw.pivot.w), 1.0), draw.simToWorld);
    o.position = mul(world, draw.viewProj);
    let simN = mul(float4(normal, 0.0), meshDraw.modelToSim);
    o.normal = float4(mul(simN, draw.simToWorld).xyz, 0.0);
    o.tangent = float4(0.0, 0.0, 0.0, 0.0);
    o.worldPos = world;
    o.color = meshDraw.color;
    if (meshDraw.flags.x != 0.0)
        o.color.a *= color.a;
    o.uv = float4(uv, uv);
    o.baseST = meshDraw.baseST;
    o.blendST = meshDraw.blendST;
    o.bmaskST = meshDraw.bmaskST;
    o.amaskST = meshDraw.amaskST;
    o.contrib = meshDraw.contrib;
    o.distBST = meshDraw.distBST;
    o.distMST = meshDraw.distMST;
    o.cursors = meshDraw.cursors;
    o.dissolST = meshDraw.dissolST;
    o.misc = float4(meshDraw.misc.x, 0.0, dot(world.xyz, draw.depthAxis.xyz) + draw.depthAxis.w, meshDraw.misc.z);
    return o;
}

[shader("vertex")]
D2rFxPSIn vsD2rFxMesh(D2rFxMeshVSIn i)
{
    return D2rFxMeshVertex(D2rFxDisplaced(i.position, i.normal, i.uv), i.normal, i.uv, i.color);
}

// An animated mesh (Animation): an instance of its own model skinned to the
// effect's skeleton, playing its clip (D2rFxDraw::FillBones); the
// displacement before the skin, as the game's program pushes it.
struct D2rFxBoneData
{
    float4 rows[384]; // 128 bones x 3 transposed rows; 0 the identity
}

[[vk::binding(4, 0)]] ConstantBuffer<D2rFxBoneData> fxBones : register(b4);

struct D2rFxMeshSkinnedVSIn
{
    float3 position    : POSITION;
    float3 normal      : NORMAL;
    float2 uv          : TEXCOORD;
    float4 color       : COLOR;
    uint4  boneIndices : BLENDINDICES; // R8G8B8A8_UINT
    float4 boneWeights : BLENDWEIGHT;
}

[shader("vertex")]
D2rFxPSIn vsD2rFxMeshSkinned(D2rFxMeshSkinnedVSIn i)
{
    let p = float4(D2rFxDisplaced(i.position, i.normal, i.uv), 1.0);
    let n = float4(i.normal, 0.0);
    float3 pos = float3(0.0, 0.0, 0.0);
    float3 nrm = float3(0.0, 0.0, 0.0);
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        let w = i.boneWeights[k];
        let b = min(i.boneIndices[k], 127u) * 3;
        let r0 = fxBones.rows[b + 0];
        let r1 = fxBones.rows[b + 1];
        let r2 = fxBones.rows[b + 2];
        pos += w * float3(dot(p, r0), dot(p, r1), dot(p, r2));
        nrm += w * float3(dot(n, r0), dot(n, r1), dot(n, r2));
    }
    return D2rFxMeshVertex(pos, nrm, i.uv, i.color);
}

float Combine(int op, float a, float b)
{
    if (op == 1)
        return a + b;
    if (op == 2)
        return min(a, max(a - b, 0.0));
    if (op == 3)
        return a + a * b;
    return a * b;
}

float3 SrgbToLinear(float3 c)
{
    let lo = c * 0.0773993808;
    let hi = pow(abs(c + 0.055) * 0.947867299, 2.4);
    return select(c < 0.04045, lo, hi);
}

// One channel of a map at a frame's coordinate, cross-faded to the next frame
// when the atlas blends.
float SampleX(Texture2D tex, float2 uvA, float2 uvB, float4 st, float blendT)
{
    let a = tex.SampleBias(sampWrap, uvA * st.xy + st.zw, draw.params.x).x;
    if (draw.params.w == 0.0)
        return a;
    let b = tex.SampleBias(sampWrap, uvB * st.xy + st.zw, draw.params.x).x;
    return lerp(a, b, blendT);
}

// ---- The scene's light, as the game's lit programs take it ------------------
//
// Per light, the game's: GGX with its alpha (D = (a / ((a n.h)^2 + 1 - n.h^2))^2
// / pi), Schlick's Fresnel from F0, the visibility 0.5 / lerp(2 n.l n.v, n.l +
// n.v, a), all times n.l wrapped as n.l (1 - w) + w. The ambient is the
// models' hemisphere in place of the game's SH and cubemap.

float3 D2rFxHemisphere(float3 dir)
{
    return lerp(lights.groundColor.rgb, lights.skyColor.rgb, saturate(dir.z * 0.5 + 0.5));
}

// The split-sum's environment term in closed form, as d2r_standard.slang has it.
float2 D2rFxEnvBrdf(float roughness, float ndotv)
{
    let c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    let c1 = float4(1.0, 0.0425, 1.04, -0.04);
    let r = roughness * c0 + c1;
    let a004 = min(r.x * r.x, exp2(-9.28 * ndotv)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + r.zw;
}

struct D2rFxSurface
{
    float3 albedo;
    float3 normal;
    float3 position;
    float roughness; // GGX alpha is its square
    float metal;
    float ao;
    float wrap;
}

// One light's share: its radiance's multiplier.
float3 D2rFxShare(D2rFxSurface s, float3 v, float ndotv, float3 l)
{
    let a = max(s.roughness * s.roughness, 1e-3);
    let ndotl = saturate(dot(s.normal, l)) * (1.0 - s.wrap) + s.wrap;
    let h = normalize(l + v);
    let ndoth = saturate(dot(s.normal, h));
    let d0 = a / ((a * ndoth) * (a * ndoth) + 1.0 - ndoth * ndoth);
    let ggx = d0 * d0 / kPi;
    let f0 = lerp(float3(0.04, 0.04, 0.04), s.albedo, s.metal);
    let fc = pow(1.0 - saturate(dot(h, v)), 5.0);
    let f = f0 + (1.0 - f0) * fc;
    let vis = 0.5 / max(lerp(2.0 * ndotl * ndotv, ndotl + ndotv, a), 1e-5);
    let diffuse = (1.0 - f) * s.albedo * (1.0 - s.metal) * s.ao / kPi;
    return (diffuse + ggx * f * vis) * ndotl;
}

float3 D2rFxShade(D2rFxSurface s)
{
    let v = normalize(draw.eye.xyz - s.position);
    let ndotv = abs(dot(s.normal, v)) + 0.001;
    float3 c = D2rFxShare(s, v, ndotv, lights.keyDir.xyz) * lights.keyColor.rgb;
    c += D2rFxShare(s, v, ndotv, lights.fillDir.xyz) * lights.fillColor.rgb;
    // The effects' lights, with ps_models_p's falloff: a window over the range,
    // (1 - (d / range)^e)^2, over one plus the distance squared in metres.
    let count = min(int(lights.effectLightInfo.x), 16);
    for (int i = 0; i < count; ++i)
    {
        let toLight = lights.effectLightPos[i].xyz - s.position;
        let d2 = dot(toLight, toLight);
        let d = sqrt(d2);
        let range = lights.effectLightPos[i].w;
        if (d >= range || d <= 1e-5)
            continue;
        var window = max(1.0 - pow(d / range, lights.effectLightColor[i].w), 0.0);
        window *= window;
        let falloff = window / (1.0 + d2 * lights.effectLightFalloff[i].x);
        c += D2rFxShare(s, v, ndotv, toLight / d) * lights.effectLightColor[i].rgb * falloff;
    }
    let f0 = lerp(float3(0.04, 0.04, 0.04), s.albedo, s.metal);
    let env = D2rFxEnvBrdf(s.roughness, min(ndotv, 1.0));
    let fenv = f0 * env.x + env.y;
    c += s.albedo * (1.0 - s.metal) * (1.0 - fenv) * D2rFxHemisphere(s.normal) * s.ao;
    c += fenv * D2rFxHemisphere(reflect(-v, s.normal)) * s.ao;
    return c;
}

// A tangent frame where the vertex gives none: from the position's and the
// coordinate's derivatives.
float4 D2rFxTangentOf(float3 n, float3 p, float2 uv)
{
    let dp1 = ddx(p);
    let dp2 = ddy(p);
    let duv1 = ddx(uv);
    let duv2 = ddy(uv);
    let t = dp1 * duv2.y - dp2 * duv1.y;
    let b = dp2 * duv1.x - dp1 * duv2.x;
    let tl = dot(t, t);
    if (tl < 1e-20)
        return float4(0.0, 0.0, 0.0, 1.0);
    let tn = normalize(t - n * dot(n, t));
    return float4(tn, dot(cross(n, tn), b) < 0.0 ? -1.0 : 1.0);
}

// A normal map decoded as the models' (x = A, y = G, z from both), bent from n.
float3 D2rFxNormalMapped(float4 texel, float3 n, float4 tangent)
{
    let x = texel.a * 2.0 - 1.0;
    let y = texel.g * 2.0 - 1.0;
    let z = sqrt(saturate(1.0 - x * x - y * y));
    if (dot(tangent.xyz, tangent.xyz) < 1e-12)
        return n;
    let t = normalize(tangent.xyz - n * dot(n, tangent.xyz));
    let b = tangent.w * cross(t, n);
    return normalize(x * t + y * b + z * n);
}

float4 D2rFxOutput(float3 rgb, float alpha)
{
    switch (draw.modes.x)
    {
    case 0: // AdditiveNoAlpha
        return float4(rgb, 0.0);
    case 1: // Additive
        return float4(rgb * alpha, 0.0);
    case 2: // PremultipliedAlpha
        return float4(rgb, alpha);
    case 3: // AlphaBlend
        return float4(rgb * alpha, alpha);
    case 5: // Multiplicative: the destination times lerp(1, colour, alpha)
        return float4(lerp(float3(1.0, 1.0, 1.0), rgb, alpha), 1.0);
    default: // Opaque, cut at its threshold
        if (alpha < draw.params.z)
            discard;
        return float4(rgb, 1.0);
    }
}

[shader("fragment")]
float4 psD2rFx(D2rFxPSIn i, bool isFront : SV_IsFrontFace) : SV_Target
{
    // The lit program's frame: its derivatives before any pixel leaves.
    float4 tangent = i.tangent;
    if (draw.lighting.x == 2 && dot(tangent.xyz, tangent.xyz) < 1e-12)
        tangent = D2rFxTangentOf(normalize(i.normal.xyz), i.worldPos.xyz, i.uv.xy);

    if (i.color.a < 0.000978)
        discard;

    float2 uvBase = i.uv.xy;
    float2 uvBaseB = i.uv.zw;
    float2 uvMask = i.uv.xy;
    if (draw.features.z != 0)
    {
        let d1 = texDistortBlend.Sample(sampWrap, i.uv.xy * i.distBST.xy + i.distBST.zw).xy * 2.0 - 1.0;
        let d2 = texDistortMask.Sample(sampWrap, i.uv.xy * i.distMST.xy + i.distMST.zw).xy * 2.0 - 1.0;
        uvBase = clamp(d1 * i.contrib.z + i.uv.xy, 0.0, 0.99);
        uvBaseB = clamp(d1 * i.contrib.z + i.uv.zw, 0.0, 0.99);
        uvMask = clamp(d2 * i.contrib.w + i.uv.xy, 0.0, 0.99);
    }

    let blendT = i.misc.y;
    float3 rgb;
    float value;
    float alpha;
    if (draw.features2.w != 0)
    {
        // A PopcornFX core billboard: its diffuse map in colour.
        let st = i.baseST;
        float4 c = texBase.SampleBias(sampWrap, uvBase * st.xy + st.zw, draw.params.x);
        if (draw.params.w != 0.0)
            c = lerp(c, texBase.SampleBias(sampWrap, uvBaseB * st.xy + st.zw, draw.params.x), blendT);
        rgb = c.rgb;
        alpha = c.a;
        value = 1.0;
    }
    else
    {
        value = SampleX(texBase, uvBase, uvBaseB, i.baseST, blendT) * i.contrib.x;
        if (draw.features.x != 0)
        {
            let b = texBlend.SampleBias(sampWrap, uvBase * i.blendST.xy + i.blendST.zw, draw.params.x).x * i.contrib.y;
            value = Combine(draw.modes.y, value, b);
        }
        float am = texAlphaMask.SampleBias(sampWrap, uvMask * i.amaskST.xy + i.amaskST.zw, draw.params.x).x;
        if (draw.maskFlags.w != 0)
            am = 1.0 - am;
        if (draw.features.y != 0)
        {
            float bm = texBlendMask.SampleBias(sampWrap, uvMask * i.bmaskST.xy + i.bmaskST.zw, draw.params.x).x;
            if (draw.maskFlags.z != 0)
                bm = 1.0 - bm;
            value = Combine(draw.modes.z, value, bm);
        }
        alpha = draw.maskFlags.x != 0 ? am : Combine(draw.modes.w, value, am);

        if (draw.features.w != 0)
        {
            if (draw.features2.x != 0)
            {
                let d = texAlphaRemap.SampleBias(sampWrap, uvMask * i.dissolST.xy + i.dissolST.zw, draw.params.x).x;
                let f = saturate(d - i.cursors.x);
                value = saturate(value * f);
                alpha = saturate(alpha * f);
            }
            else
            {
                alpha = texAlphaRemap.Sample(sampClamp, float2(alpha + i.cursors.x, i.cursors.y)).x;
            }
        }
        if (draw.fresnel.x != 0)
        {
            let n = normalize(i.normal.xyz);
            let v = normalize(draw.eye.xyz - i.worldPos.xyz);
            float ndv = dot(n, v);
            if (draw.shading.x != 0 || !isFront)
                ndv = abs(ndv);
            let g = texFresnel.Sample(sampClamp, float2(1.0 - saturate(ndv), i.misc.w));
            let f = float2(SrgbToLinear(g.xxx).x, g.w);
            let va = float2(value, alpha);
            float2 c = va * f;
            if (draw.fresnel.y == 1)
                c = va + f;
            else if (draw.fresnel.y == 2)
                c = va - f;
            else if (draw.fresnel.y == 3)
                c = va * f + va;
            value = max(draw.fresnel.z != 0 ? c.x : value, 0.0);
            alpha = max(draw.fresnel.w != 0 ? c.y : alpha, 0.0);
        }
        rgb = float3(value, value, value);
        if (draw.features2.y != 0)
            rgb = SrgbToLinear(texGradient.Sample(sampClamp, float2(value + i.cursors.z, i.cursors.w)).rgb);
    }

    alpha *= i.color.a;
    if (alpha < 0.000978)
        discard;
    rgb *= i.color.rgb * i.misc.x;
    if (draw.shading.y != 0)
    {
        // A Standard mesh: its albedo under the key light and an ambient share.
        let n = normalize(i.normal.xyz);
        let lambert = saturate(dot(isFront ? n : -n, draw.keyDir.xyz));
        rgb *= draw.keyColor.rgb * (draw.keyColor.a + (1.0 - draw.keyColor.a) * lambert);
    }
    else if (draw.lighting.x != 0)
    {
        // FastLit, FullLit: that colour lit. A quad's normal already faces the
        // eye; a mesh's back face is lit as its front.
        float3 n = normalize(i.normal.xyz);
        if (draw.shading.z != 0 && !isFront)
            n = -n;
        if (draw.lighting.x == 2)
            n = D2rFxNormalMapped(texMap10.SampleBias(sampWrap, i.uv.xy, draw.params.x), n, tangent);
        D2rFxSurface s;
        s.albedo = rgb;
        s.normal = n;
        s.position = i.worldPos.xyz;
        s.roughness = 1.0;
        s.metal = 0.0;
        s.ao = 1.0;
        s.wrap = draw.lightParams.x;
        rgb = D2rFxShade(s);
    }

    if (draw.features2.z != 0)
    {
        // Against the scene's linear depth, where the frame kept one.
        let scene = texSceneDepth.Load(int3(int2(i.position.xy), 0)).x;
        alpha *= saturate((scene - i.misc.z) * draw.params.y);
    }
    return D2rFxOutput(rgb, alpha);
}

// ---- A liquid (Diablo_Liquid, _Mesh, _Ribbon) -------------------------------
//
// `ps_popcorn_liquid_billboard_p.bin`, permutation 0 and its UV_DISTORTION and
// ALPHA_REMAP ones. The base (at Liquid.LiquidBaseUVScaleAndOffset) times the
// mask is the liquid, b:
//   colour  the centre colour times lerp(e, edge colour, EdgeControl), e =
//           (1 - b)^EdgeHardness; under LiquidBaseInvert the two colours' product.
//   alpha   b (1 - b inverted) against b by LiquidBaseOp (Blend.BlendOp's four),
//           cut at AlphaThreshold with LiquidHardness^2 x 64; then the remap.
//   surface the normal map at the base's coordinate, x and z times
//           NormalIntensity; roughness Roughness x (1 - b), floored at 0.04;
//           lit as the lit billboards, plus a light from the eye weighted by
//           HeadlightContribution (diffuse, specular) after the exposure, and
//           the speckle map, at a reflection's xy, times SpeckleIntensity x
//           CubemapIntensity x b.
// The particle colour plays no part. A liquid's quads face the eye, as its
// vertex program turns them.

[shader("fragment")]
float4 psD2rFxLiquid(D2rFxPSIn i, bool isFront : SV_IsFrontFace) : SV_Target
{
    float3 n0 = normalize(i.normal.xyz);
    let v = normalize(draw.eye.xyz - i.worldPos.xyz);
    float4 tangent = i.tangent;
    if (dot(tangent.xyz, tangent.xyz) < 1e-12)
        tangent = D2rFxTangentOf(n0, i.worldPos.xyz, i.uv.xy);
    if (dot(n0, v) < 0.0)
    {
        n0 = -n0;
        tangent.xyz = -tangent.xyz;
    }

    float2 uv = i.uv.xy;
    if (draw.features.z != 0)
    {
        let d = texDistortBlend.Sample(sampWrap, uv * i.distBST.xy + i.distBST.zw).xy * 2.0 - 1.0;
        uv = clamp(d * i.contrib.z + uv, 0.0, 0.99);
    }
    let uvBase = uv * i.baseST.xy + i.baseST.zw;
    let base = texBase.SampleBias(sampWrap, uvBase, draw.params.x).x;
    let mask = texMap12.SampleBias(sampWrap, uv, draw.params.x).x;
    let b = base * mask;
    let inv = 1.0 - b;

    let roughnessIn = i.blendST.x;
    let normalIntensity = i.blendST.y;
    let speckle = i.blendST.z * i.blendST.w;
    let threshold = i.bmaskST.x;
    let hardness = i.bmaskST.y;
    let edgeHardness = i.bmaskST.z;
    let edgeControl = i.bmaskST.w;
    let center = i.amaskST.rgb;
    let edgeColor = i.distMST.rgb;

    let invert = draw.lighting.w != 0;
    let e = min(pow(saturate(inv), edgeHardness), 1.0);
    float3 albedo = invert ? edgeColor * center : center * lerp(float3(e, e, e), edgeColor, edgeControl);
    let a0 = invert ? 1.0 - b : b;
    float alpha = saturate((Combine(draw.lighting.z, b, a0) - threshold) * hardness * hardness * 64.0 + 0.5);
    if (draw.features.w != 0)
    {
        if (draw.features2.x != 0)
        {
            let d = texAlphaRemap.SampleBias(sampWrap, i.uv.xy * i.dissolST.xy + i.dissolST.zw, draw.params.x).x;
            let f = saturate(d - i.cursors.x);
            albedo = saturate(albedo * f);
            alpha = saturate(alpha * f);
        }
        else
        {
            alpha = texAlphaRemap.Sample(sampClamp, float2(alpha + i.cursors.x, i.cursors.y)).x;
        }
    }
    if (alpha < 0.000978)
        discard;

    let nm = texMap13.SampleBias(sampWrap, uvBase, draw.params.x - 0.5);
    float3 nt = float3(nm.a * 2.0 - 1.0, nm.g * 2.0 - 1.0, 0.0);
    nt.z = sqrt(1.0 - min(dot(nt.xy, nt.xy), 1.0));
    nt.xz *= normalIntensity;
    float3 n = n0;
    float3 t = float3(0.0, 0.0, 0.0);
    if (dot(tangent.xyz, tangent.xyz) > 1e-12)
    {
        t = normalize(tangent.xyz - n0 * dot(n0, tangent.xyz));
        n = normalize(nt.x * t + nt.y * cross(t, n0) + nt.z * n0);
    }

    D2rFxSurface s;
    s.albedo = albedo;
    s.normal = n;
    s.position = i.worldPos.xyz;
    s.roughness = max(roughnessIn * inv, 0.04);
    s.metal = 0.0;
    s.ao = 1.0;
    s.wrap = draw.lightParams.x;
    float3 rgb = D2rFxShade(s);

    // The headlight: a light from the eye on the normal bent toward it.
    float3 nh = n;
    if (dot(t, t) > 0.0)
    {
        let n2 = n0 + v;
        nh = normalize(nt.x * t + nt.y * cross(t, n2) + nt.z * n2);
    }
    let ndotv = abs(dot(nh, v)) + 0.001;
    D2rFxSurface hs = s;
    hs.normal = nh;
    let headDiffuse = D2rFxShare(hs, v, ndotv, v);
    hs.albedo = float3(0.0, 0.0, 0.0);
    let headSpecular = D2rFxShare(hs, v, ndotv, v);
    rgb += (headDiffuse - headSpecular) * draw.lightParams.z + headSpecular * draw.lightParams.w;

    // The speckle, at the key's reflection about the map's normal.
    let r = normalize(reflect(-lights.keyDir.xyz, nt));
    rgb += texMap14.Sample(sampWrap, r.xy).x * speckle * b;
    return D2rFxOutput(rgb, alpha);
}

// ---- A decal (Diablo_Decal) -------------------------------------------------
//
// D2R's clustered decals (ps_models_p's first loop): a unit box, scaled by
// Decal.DecalSize, its Y against Decal.Direction, at the particle. A point in
// it takes the DiffuseMap at the box's XZ, its alpha faded toward the box's
// sides (Decal.EdgeFade) and cut by Decal.ThresholdValue at
// Decal.ThresholdHardness squared times 64, and kept only where its normal n
// has cos(FadeOutAngle) < Y . n < cos(FadeInAngle) when those differ. Its
// normal map (x along X, y along Z, z along Y) bends n by the alpha, its ORM
// map's channels give the surface's occlusion, roughness and metalness, and
// Emissive adds the albedo times the emissive map, the intensity, (n.v)^focus
// and (n.v + 1) / pi. The viewer's ground is the grid's plane, which no depth
// holds: a pixel whose scene point is outside the box takes that plane where
// it crosses the box. Lit as the lit particles are; the surface below keeps
// its own look, the decal blended over it.

struct D2rFxDecalDrawData
{
    float4x4 boxToWorld;
    float4x4 worldToBox;
    float4 fade;     // .x edge fade, .y threshold value, .z hardness, .w threshold on
    float4 axis;     // .xyz the box's Y in the world, .w scene depth bound
    float4 ground;   // the ground plane in the world: dot(p, .xyz) + .w = 0
    float4 axisX;    // .xyz the box's X in the world
    float4 angle;    // .x low, .y high cosine, .z on
    float4 emissive; // .x intensity in the viewer's units, .y focus exponent
    int4 apply;      // .x normal map, .y roughness, .z metalness, .w occlusion
}

[[vk::binding(2, 0)]] ConstantBuffer<D2rFxDecalDrawData> decalDraw : register(b2);

struct D2rFxDecalPSIn
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
}

[shader("vertex")]
D2rFxDecalPSIn vsD2rFxDecal(uint vid : SV_VertexID)
{
    // A unit cube's twelve triangles, its corners by bits (x 1, y 2, z 4).
    static const uint kCorners[36] = {0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4,
                                      2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5};
    let c = kCorners[vid % 36];
    let local = float3((c & 1) != 0 ? 0.5 : -0.5, (c & 2) != 0 ? 0.5 : -0.5, (c & 4) != 0 ? 0.5 : -0.5);
    let world = mul(float4(local, 1.0), decalDraw.boxToWorld);
    D2rFxDecalPSIn o;
    o.position = mul(world, draw.viewProj);
    o.world = world.xyz;
    return o;
}

[shader("fragment")]
float4 psD2rFxDecal(D2rFxDecalPSIn i) : SV_Target0
{
    let eye = draw.eye.xyz;
    let ray = normalize(i.world - eye);
    float sceneT = 1e30;
    float scene = 0.0;
    let along = dot(ray, draw.depthAxis.xyz);
    if (decalDraw.axis.w != 0.0 && along > 1e-6)
        scene = texSceneDepth.Load(int3(int2(i.position.xy), 0)).x;
    if (scene > 0.0)
        sceneT = (scene - dot(eye, draw.depthAxis.xyz) - draw.depthAxis.w) / along;
    // The scene point's normal from its neighbours', before a pixel leaves.
    let sceneP = eye + ray * min(sceneT, 1e6);
    float3 sceneN = cross(ddx(sceneP), ddy(sceneP));
    sceneN = dot(sceneN, sceneN) > 1e-20 ? normalize(sceneN) : decalDraw.ground.xyz;
    if (dot(sceneN, ray) > 0.0)
        sceneN = -sceneN;

    float3 p = float3(0.0, 0.0, 0.0);
    float3 world = sceneP;
    float3 n = sceneN;
    bool found = false;
    if (scene > 0.0)
    {
        let local = mul(float4(sceneP, 1.0), decalDraw.worldToBox).xyz;
        if (all(abs(local) <= 0.5))
        {
            p = local;
            found = true;
        }
    }
    if (!found)
    {
        let g = decalDraw.ground;
        let facing = dot(ray, g.xyz);
        if (abs(facing) < 1e-8)
            discard;
        let t = -(dot(eye, g.xyz) + g.w) / facing;
        if (t <= 0.0 || t > sceneT)
            discard;
        world = eye + ray * t;
        p = mul(float4(world, 1.0), decalDraw.worldToBox).xyz;
        if (any(abs(p) > 0.5))
            discard;
        n = g.xyz;
    }

    let uv = float2(p.x + 0.5, p.z + 0.5);
    let tex = texBase.Sample(sampClamp, uv);
    float alpha = tex.a;
    let edge = decalDraw.fade.x;
    if (edge > 0.0)
    {
        let f = saturate((abs(p.xz) - 0.5 * (1.0 - edge)) / (0.5 * edge));
        alpha *= (1.0 - f.x) * (1.0 - f.y);
    }
    if (decalDraw.fade.w != 0.0)
    {
        let h = decalDraw.fade.z;
        alpha *= saturate((tex.a - decalDraw.fade.y) * h * h * 64.0 + 0.5);
    }
    let up = decalDraw.axis.xyz;
    if (decalDraw.angle.z != 0.0)
    {
        let c = dot(up, n);
        if (!(decalDraw.angle.x < c && c < decalDraw.angle.y))
            discard;
    }
    if (alpha < 0.000978)
        discard;

    // The decal's own normal, in the box's frame, bent in by its alpha.
    float3 nd = n;
    if (decalDraw.apply.x != 0)
    {
        let nm = texMap10.Sample(sampClamp, uv);
        let x = nm.a * 2.0 - 1.0;
        let y = nm.g * 2.0 - 1.0;
        let z = sqrt(1.0 - min(x * x + y * y, 1.0));
        let ax = decalDraw.axisX.xyz;
        let dn = normalize(x * ax + y * cross(ax, up) + z * up);
        nd = normalize(lerp(n, dn, alpha));
    }
    float4 orm = float4(1.0, 1.0, 0.0, 1.0);
    if (decalDraw.apply.y != 0 || decalDraw.apply.z != 0 || decalDraw.apply.w != 0)
        orm = texMap12.Sample(sampClamp, uv);
    D2rFxSurface s;
    s.albedo = tex.rgb;
    s.normal = nd;
    s.position = world;
    s.roughness = decalDraw.apply.y != 0 ? max(orm.g, 0.04) : 1.0;
    s.metal = decalDraw.apply.z != 0 ? orm.b : 0.0;
    s.ao = decalDraw.apply.w != 0 ? orm.r : 1.0;
    s.wrap = 0.0;
    float3 rgb = D2rFxShade(s) * alpha;
    if (decalDraw.emissive.x > 0.0)
    {
        let ndv = dot(nd, normalize(eye - world));
        let e = texMap13.Sample(sampClamp, uv).x;
        rgb += tex.rgb * alpha * decalDraw.emissive.x * e * pow(max(ndv, 0.001), decalDraw.emissive.y) *
               (ndv + 1.0) / kPi;
    }
    return float4(rgb, alpha);
}
