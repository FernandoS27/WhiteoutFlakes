// ============================================================================
// WhiteoutFlakes Renderer — M2 combiners (World of Warcraft `.m2`).
//
// The shader half of M2CombinerShading. 16 vertex entry points and 36 pixel
// ones, named and numbered exactly as the client's `s_modelVertexShaders` /
// `s_modelPixelShaders`, because `M2GetVertexShaderID` / `M2GetPixelShaderID`
// index straight into them (m2_shader_select.h).
//
// An *engine* shader on the embedded slangc path, for the same reason
// unlit.slang is one: `bls::PsoRequest` needs a `const BlsProgram*`, and
// producing a new `.bls` bundle needs WDX_BUILD_WC3_SHADERS, which is mutually
// exclusive with the WDX_USE_PREBUILT_SHADERS that CI and every fresh clone
// build with.
//
// The client compiles fog mode, alpha test and lighting as separate
// permutations. Here they are uniform branches: 51 programs is already the
// interesting axis, and multiplying it by twenty for three booleans and a
// five-value enum would put ~1000 blobs in compiled_shaders.h to save a few
// scalar selects on two-instruction combiners.
//
// Any VS may pair with any PS, so every entry point shares one interstage
// signature. That is what makes the 16 x 35 matrix legal rather than 560
// hand-checked pairs.
// ============================================================================

// ---- Constant buffers ------------------------------------------------------
//
// Split by update frequency: b0 once per pass, b1 per draw. Both are bound to
// vertex *and* pixel stages — Vulkan and WebGPU build one descriptor set from
// the shared layout, so a declared binding left unbound in either stage is a
// validation error even when only one stage reads it.

import debug_view;
import wow_light;

struct M2PassData
{
    float4x4 view;
    float4x4 projection;
    float4 cameraPosWS;  // .xyz eye in world space
    WowFogSet fog;       // the zone's fog records
    WowFogSet interiorFog; // 12.1's record 0 alone: the interior fog
    float4 viewAxis;     // the depth copy's axis: depth = dot(worldPos, xyz) + w
    // 12.1's forward clusters: the `.m2` point lights a blended batch with
    // material 0x8000 sums in its own pixel (.x how many).
    float4 clusterCount;
    float4 clusterPos[kWowClusterLights];   // .xyz world, .w attenuation start
    float4 clusterColor[kWowClusterLights]; // .rgb colour, .w 1/(end − start)
    float4 clusterOuter[kWowClusterLights]; // WowPointLightTerm's other four rows
    float4 clusterShape[kWowClusterLights];
    float4 clusterAxis[kWowClusterLights];
    float4 clusterCone[kWowClusterLights];
    // 12.1's cb9, the cascades a sorted list filters in its own pixel shader
    // (WowBuildShadowMaskBlock's rows 0-46).
    float4 shadowRows[47];
    float4 aoParams; // .x 12.1's k, the AO's weight on the light buffer
}

// Lighting lives here rather than in the pass block because the client resolves
// it per *model*: one CM2Lighting per CM2Model per frame, written per draw. See
// m2_lighting.h and wow_light.slang.
struct M2DrawData
{
    float4x4 world;
    // 12.1's two texture-transform slots, which the vertex shader decides the
    // units of (M2TextureSlotsFor): M0 and M1 below are slots, not units.
    float4x4 texMtx0;
    float4x4 texMtx1;
    float4 elementColor; // .rgb the combiner's `in` (12.1's COLOR0·2), .a the item alpha
    float4 unitWeights;  // 12.1's cb0[22]: the weight tracks under batch flag 0x40, else 1
    // .x 12.1's shader blend (M2ShaderBlend), .y fog mode, .z lit, .w env mode
    float4 params;
    WowLightBlock light;
    // .x bone-wind mode, .y light source: 1 buffer, 2 clusters, .z the pixel
    // shader, which the prepass runs for its alpha test, .w the shadow source:
    // 1 the mask, 2 the cascades (M2ShadowSourceFor)
    float4 vertexMode;
    // Material 0x1000 (M2_FLAGS_RE.md §3.9b): .x 1 to fade against the depth
    // copy, .y the DBOC scale per renderer unit, .z its exponent. .w the fog's
    // strength, which 12.1 keeps beside them in cb0[23].
    float4 soft;
    float4 edgeFade;     // the EdgeFade vertex shaders' (end, start, exponent)
    float4 tabard[3];    // the guild colours: background, emblem, border (12.1's cb0[10..12])
    // .x 1: fog id 0, the interior record alone (an interior WMO doodad)
    float4 fogSource;
}

// Per-backend binding shifts, mirroring gtao.slang / gaussian_blur.slang.
// Slang's WGSL and Metal targets keep `[[vk::binding(N)]]` literal, so these
// have to match each runtime's host-slot -> binding mapping exactly.
//
// The runtime uses three descriptor sets — 0 constant buffers, 1 sampled
// images, 2 samplers — and offsets the pixel stage above the vertex stage
// within each. Leaving Slang to assign these itself put the textures and
// samplers in set 0 alongside the constant buffers, where nothing ever writes
// them: D3D12 drew nothing and Vulkan lost the device.
#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_BIND_OFFSET = 16;
#endif

// Both constant buffers are read by both stages, so they stay on the *vertex*
// slots: one global cannot carry two bindings, and the vertex-stage bind
// writes the set-0 entry the pixel stage then reads. Same arrangement
// unlit.slang relies on for its light CB.
// One bone matrix per slot, three float4 rows each — the transposed 4x3 that
// bls::PackBone writes, so the CB is byte-identical to the one WC3's skinned
// geosets bind. Declared as a flat float4 array rather than an array of a
// 48-byte struct: HLSL pads a struct array element to a 16-byte boundary, which
// 48 already is, but the flat form leaves nothing to get wrong across four
// backends. 256 slots x 3 rows = bls::kMaxBones.
struct M2BoneData
{
    float4 rows[768];
}

[[vk::binding(0, 0)]] ConstantBuffer<M2PassData> pass : register(b0);
[[vk::binding(1, 0)]] ConstantBuffer<M2DrawData> draw : register(b1);
// Vertex stage only — the combiners never see a bone. Mirrors how the WC3
// geoset passes bind their palette (vertex slot 3 there, b2 here).
[[vk::binding(2, 0)]] ConstantBuffer<M2BoneData> bones : register(b2);
// The debug entry only (DEBUG_VIEW_DESIGN.md); stripped from the others.
[[vk::binding(3, 0)]] ConstantBuffer<DebugViewData> debugView : register(b3);

// ---- Interstage signature --------------------------------------------------

// Both UV sets arrive as one float4, not two float2s. They are 16 contiguous
// bytes in the `.m2` record, so this costs nothing — and it avoids declaring a
// non-zero semantic index, which this toolchain cannot round-trip: Slang
// appends its own '0' to every semantic it emits, so `TEXCOORD0` becomes
// `TEXCOORD00` (index 0, harmless) but `TEXCOORD1` becomes `TEXCOORD10` —
// index *ten*. D3D11's CreateInputLayout and D3D12's PSO creation then both
// reject a layout declaring TEXCOORD index 1 with E_INVALIDARG. Vulkan derives
// locations from array position and never noticed.
struct VSInput
{
    float3 position    : POSITION;
    float3 normal      : NORMAL;
    float4 uvs         : TEXCOORD0; // .xy = UV set 0, .zw = UV set 1
    float4 boneWeights : BLENDWEIGHT;
    uint4  boneIndices : BLENDINDICES;
}

struct PSInput
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;     // the combiner table's `in`
    float4 uv01     : TEXCOORD0;  // .xy unit0, .zw unit1
    float4 uv23     : TEXCOORD1;  // .xy unit2, .zw unit3
    float3 worldPos : TEXCOORD2;
    float3 normalWS : TEXCOORD3;
}

// ---- Vertex side -----------------------------------------------------------

// Where one texture unit's UVs come from. The vertex shader's name spells this
// out per unit: T1/T2 select a UV set, Env replaces it with a sphere map.
static const int kSrcT1_M0 = 0; // uv0 through slot 0
static const int kSrcT1_M1 = 1; // uv0 through slot 1
static const int kSrcT2_M0 = 2; // uv1 through slot 0
static const int kSrcT2_M1 = 3; // uv1 through slot 1
static const int kSrcEnv   = 4; // none: the pixel stage sphere-maps it (M2EnvCoord)
static const int kSrcT1    = 5; // uv0, untransformed
static const int kSrcT2    = 6; // uv1, untransformed

// Texture transforms rotate about (0.5, 0.5), which the C++ side has already
// folded into the matrix — here it is a plain affine multiply.
float2 ApplyTexMtx(float2 uv, float4x4 m)
{
    return mul(float4(uv, 0.0, 1.0), m).xy;
}

float2 M2Coord(int src, VSInput input)
{
    switch (src)
    {
    case kSrcT1_M0: return ApplyTexMtx(input.uvs.xy, draw.texMtx0);
    case kSrcT1_M1: return ApplyTexMtx(input.uvs.xy, draw.texMtx1);
    case kSrcT2_M0: return ApplyTexMtx(input.uvs.zw, draw.texMtx0);
    case kSrcT2_M1: return ApplyTexMtx(input.uvs.zw, draw.texMtx1);
    // 12.1's env vertex shaders write nothing for the unit, which Mod_Depth
    // then samples as (0, 0) (Diffuse_EdgeFade_Env).
    case kSrcEnv:   return float2(0.0, 0.0);
    case kSrcT2:    return input.uvs.zw;
    default:        return input.uvs.xy;
    }
}

// Model space to *animated* model space. An `.m2` bone matrix folds its own
// pivot in, so there is no inverse bind matrix to undo first — the same matrix
// applies to a vertex straight out of the file.
//
// Weights are normalised at pack time (they quantise to 255 summing to 255), so
// there is nothing to divide by here. A geoset whose vertices are all unweighted
// still binds a palette; its lanes just sum to zero and the point stays put.
//
// Plain values rather than VSInput, and M2ClipPosition beside it, because the
// mesh overlay (m2_overlay.slang) positions through the same two — see
// m3_standard.slang's M3SkinBasis for why.
void M2SkinBasis(float3 position, float3 normal, float4 boneWeights, uint4 boneIndices,
                 out float3 pos, out float3 nrm)
{
    pos = float3(0.0, 0.0, 0.0);
    nrm = float3(0.0, 0.0, 0.0);
    let p = float4(position, 1.0);
    let n = float4(normal, 0.0);
    // No early-out on a zero weight: `continue` inside an unrolled loop is what
    // fxc refuses to unroll ("loop does not appear to terminate in a timely
    // manner"), and a zero-weight lane costs one madd it then multiplies away.
    // Its bone index is 0 by construction — every unused lane keeps the
    // VertexInfluence default, which the palette rewrite maps to the geoset's
    // first slot — so the read is always in range.
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        let w = boneWeights[i];
        let b = boneIndices[i] * 3;
        let r0 = bones.rows[b + 0];
        let r1 = bones.rows[b + 1];
        let r2 = bones.rows[b + 2];
        pos += w * float3(dot(p, r0), dot(p, r1), dot(p, r2));
        nrm += w * float3(dot(n, r0), dot(n, r1), dot(n, r2));
    }
}

// World of Warcraft bone wind (global 0x40000; 12.1's VS permutation +96), as
// the game's own shader does it: the SECOND influence's palette slot holds
// (1, S, M1, P0), (0, 0.325F, M0, P1), (0, 0.15F, M2, P2) in its three rows,
// and the sway is added to the model-space position. wow_wind.cpp's
// WowWindOffset is the CPU twin, line for line.
float3 M2WindOffset(float3 position, float weight, uint bone)
{
    let b = bone * 3;
    let g0 = bones.rows[b + 0];
    let g1 = bones.rows[b + 1];
    let g2 = bones.rows[b + 2];
    let dz = cos(position.z + g2.w) * (g0.y * g2.y) * weight * g2.z;
    let dx = sin(position.x + g0.w) * (g0.y * g1.y) * weight * g0.z;
    let dy = cos(position.y + g1.w) * (g0.y * g1.y) * weight * g1.z;
    return float3(dx, dy, dz);
}

// The model-space position and normal every M2 vertex stage starts from:
// skinned, or for a bone-wind model (`draw.vertexMode.x`: 1 still, 2 swayed)
// the file's own, which no bone matrix touches.
void M2ModelPosition(float3 position, float3 normal, float4 boneWeights, uint4 boneIndices,
                     out float3 pos, out float3 nrm)
{
    if (draw.vertexMode.x > 0.5)
    {
        pos = position;
        nrm = normal;
        if (draw.vertexMode.x > 1.5)
            pos += M2WindOffset(position, boneWeights.y, boneIndices.y);
        return;
    }
    M2SkinBasis(position, normal, boneWeights, boneIndices, pos, nrm);
}

void M2Skin(VSInput input, out float3 pos, out float3 nrm)
{
    M2ModelPosition(input.position, input.normal, input.boneWeights, input.boneIndices, pos, nrm);
}

float4 M2ClipPosition(float3 skinPos, out float4 worldPos, out float4 viewPos)
{
    worldPos = mul(float4(skinPos, 1.0), draw.world);
    viewPos = mul(worldPos, pass.view);
    return mul(viewPos, pass.projection);
}

// 12.1's edge fade (vertex/diffuse_edgefade_env/uber.hlsl:186-190): |cos| between
// the view ray and the normal, over draw.edgeFade's (end, start), to its exponent.
float M2EdgeFade(float3 worldPos, float3 nrmWS)
{
    let v = normalize(worldPos - pass.cameraPosWS.xyz);
    let facing = min(abs(dot(-v, nrmWS)), 1.0) - draw.edgeFade.y;
    float range = draw.edgeFade.x - draw.edgeFade.y;
    range = abs(range) < 9.99999997e-07 ? 9.99999997e-07 : range;
    return exp2(draw.edgeFade.z * log2(saturate(facing / range)));
}

// The whole vertex stage. Every named entry point below is this with four
// source codes; the client's sixteen vertex shaders differ in nothing else but
// the edge fade.
PSInput M2Vertex(VSInput input, int s0, int s1, int s2, int s3, bool edgeFade = false)
{
    PSInput o;

    float3 skinPos, skinNrm;
    M2Skin(input, skinPos, skinNrm);

    float4 worldPos, viewPos;
    o.position = M2ClipPosition(skinPos, worldPos, viewPos);
    o.worldPos = worldPos.xyz;

    // Uniform scale only (the actor world transform is rotation + translation +
    // WorldScale), so the world matrix carries normals correctly after the
    // renormalise — no inverse transpose needed.
    let nrmWS = normalize(mul(float4(skinNrm, 0.0), draw.world).xyz);

    o.uv01 = float4(M2Coord(s0, input), M2Coord(s1, input));
    o.uv23 = float4(M2Coord(s2, input), M2Coord(s3, input));

    // The combiner table's `in`, *unlit*. Lighting is applied per pixel — see
    // M2Light. Doing it here instead produced hard bands across every low-poly
    // surface: Lambert evaluated at three vertices and interpolated is flat
    // shading with extra steps, and a per-vertex face-forward flip makes it
    // worse, because two vertices either side of `dot(n, toEye) == 0` pick
    // opposite normals and the triangle between them interpolates across the
    // discontinuity.
    o.color = draw.elementColor;
    // 12.1 multiplies the edge fade (COLOR2) into the item alpha, as `transp`.
    if (edgeFade)
        o.color.a *= M2EdgeFade(worldPos.xyz, nrmWS);
    o.normalWS = nrmWS;

    return o;
}

[shader("vertex")] PSInput vsM2Diffuse_T1(VSInput i)
    { return M2Vertex(i, kSrcT1_M0, kSrcT1_M0, kSrcT1, kSrcT1); }
[shader("vertex")] PSInput vsM2Diffuse_Env(VSInput i)
    { return M2Vertex(i, kSrcEnv, kSrcEnv, kSrcT1, kSrcT1); }
[shader("vertex")] PSInput vsM2Diffuse_T1_T2(VSInput i)
    { return M2Vertex(i, kSrcT1_M0, kSrcT2_M1, kSrcT1, kSrcT2); }
[shader("vertex")] PSInput vsM2Diffuse_T1_Env(VSInput i)
    { return M2Vertex(i, kSrcT1_M0, kSrcEnv, kSrcT1, kSrcT1); }
// The T1 layer is unit 0's transform: slot 0 is the only one filled.
[shader("vertex")] PSInput vsM2Diffuse_Env_T1(VSInput i)
    { return M2Vertex(i, kSrcEnv, kSrcT1_M0, kSrcT1, kSrcT1); }
[shader("vertex")] PSInput vsM2Diffuse_Env_Env(VSInput i)
    { return M2Vertex(i, kSrcEnv, kSrcEnv, kSrcT1, kSrcT1); }
// The third coordinate is a copy of the transformed first.
[shader("vertex")] PSInput vsM2Diffuse_T1_Env_T1(VSInput i)
    { return M2Vertex(i, kSrcT1_M0, kSrcEnv, kSrcT1_M0, kSrcT1); }
// Both layers through unit 0's transform.
[shader("vertex")] PSInput vsM2Diffuse_T1_T1(VSInput i)
    { return M2Vertex(i, kSrcT1_M0, kSrcT1_M0, kSrcT1, kSrcT1); }
// 12.1 deleted this one and gave row 18 plain Diffuse_T1, so all three of the
// crossfade's samplers read the single T1 coord — one UV set through texture
// matrix 0, not a matrix each. Kept as a name because our coords are positional.
[shader("vertex")] PSInput vsM2Diffuse_T1_T1_T1(VSInput i)
    { return M2Vertex(i, kSrcT1_M0, kSrcT1_M0, kSrcT1_M0, kSrcT1_M0); }
[shader("vertex")] PSInput vsM2Diffuse_EdgeFade_T1(VSInput i)
    { return M2Vertex(i, kSrcT1_M0, kSrcT1_M0, kSrcT1, kSrcT1, true); }
// uv1 through slot 1, which holds unit 0's transform.
[shader("vertex")] PSInput vsM2Diffuse_T2(VSInput i)
    { return M2Vertex(i, kSrcT2_M1, kSrcT2_M1, kSrcT2, kSrcT2); }
// The third coordinate is uv1 through slot 1, unit 2's transform.
[shader("vertex")] PSInput vsM2Diffuse_T1_Env_T2(VSInput i)
    { return M2Vertex(i, kSrcT1_M0, kSrcEnv, kSrcT2_M1, kSrcT2); }
[shader("vertex")] PSInput vsM2Diffuse_EdgeFade_T1_T2(VSInput i)
    { return M2Vertex(i, kSrcT1_M0, kSrcT2_M1, kSrcT1, kSrcT2, true); }
// Likewise row 22, which 12.1 names Diffuse_T1_T2: the three crossfade layers
// share T1, and only the mask reads T2.
[shader("vertex")] PSInput vsM2Diffuse_T1_T1_T1_T2(VSInput i)
    { return M2Vertex(i, kSrcT1_M0, kSrcT1_M0, kSrcT1_M0, kSrcT2_M1); }
[shader("vertex")] PSInput vsM2Diffuse_EdgeFade_Env(VSInput i)
    { return M2Vertex(i, kSrcEnv, kSrcEnv, kSrcT1, kSrcT1, true); }
// The third coordinate is a copy of the transformed first.
[shader("vertex")] PSInput vsM2Diffuse_T1_T2_T1(VSInput i)
    { return M2Vertex(i, kSrcT1_M0, kSrcT2_M1, kSrcT1_M0, kSrcT1); }
// 12.1's vertex shader 14 (rows 30 and 31's pixel shader 35). Its third
// coordinate is a third vertex UV set, which no `.m2` vertex carries and whose
// source the client's input layout does not show: unpinned, and (0, 0) here, as
// an env unit's is. No corpus model selects rows 30 or 31.
[shader("vertex")] PSInput vsM2Diffuse_T1_T2_T3(VSInput i)
    { return M2Vertex(i, kSrcT1_M0, kSrcT2_M1, kSrcEnv, kSrcT1); }

// ---- Pixel side ------------------------------------------------------------

[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D tex0 : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D tex1 : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D tex2 : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D tex3 : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D<float> depthCopy : register(t4);
// 12.1's light buffer (t11): the model point lights' squared sum at this pixel.
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D lightBuffer : register(t5);
// 12.1's shadow mask (t12) and cascades (t6), and the cascades' comparison.
[[vk::binding(WF_PS_BIND_OFFSET + 6, 1)]] Texture2D shadowMask : register(t6);
// A depth array, so WGSL types it texture_depth_2d_array as its compare needs.
[[vk::binding(WF_PS_BIND_OFFSET + 7, 1)]] DepthTexture2DArray shadowCascades : register(t7);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState samp0 : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState samp1 : register(s1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 2)]] SamplerState samp2 : register(s2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 2)]] SamplerState samp3 : register(s3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 2)]] SamplerComparisonState shadowCompare : register(s4);

// 12.1's sphere map, per pixel in its +Z-forward view space
// (combiners_uber_2_2/uber.hlsl:471-485), from the interpolated normal as it
// arrives. Our view looks down −z, so z turns over first: left as it was, a
// facing texel samples the rim instead of the centre, and NaN head-on.
float2 M2SphereMap(PSInput i)
{
    let p = mul(float4(i.worldPos, 1.0), pass.view).xyz;
    let n = mul(float4(i.normalWS, 0.0), pass.view).xyz;
    let R = reflect(-normalize(float3(p.xy, -p.z)), float3(n.xy, -n.z));
    let Rs = float3(R.xy, R.z + 1.0);
    return R.xy * rsqrt(dot(Rs, Rs)) * 0.5 + 0.5;
}

// The four units' coordinates a combiner samples at.
struct M2Coords
{
    float4 uv01;
    float4 uv23;
}

// As the vertex stage hands them. 12.1's prepass samples these, env mode or not.
M2Coords M2RawCoords(PSInput i)
{
    M2Coords c;
    c.uv01 = i.uv01;
    c.uv23 = i.uv23;
    return c;
}

// Under the env mode (params.w, from the vertex shader): 1 sphere-maps the first
// coordinate, 2 the second, any other positive value both. The masked crossfade's
// mask, unit 3, is its second.
M2Coords M2EnvCoords(PSInput i)
{
    M2Coords c = M2RawCoords(i);
    let env = draw.params.w;
    if (env <= 0.0)
        return c;
    let s = M2SphereMap(i);
    if (env != 2.0)
        c.uv01.xy = s;
    if (env != 1.0)
    {
        c.uv01.zw = s;
        c.uv23.zw = s;
    }
    return c;
}

// The families with one coordinate (combiners_opaque, combiners_mod, the dual
// crossfade) sphere-map it in env mode 1 alone.
M2Coords M2EnvCoordsSingle(PSInput i)
{
    M2Coords c = M2RawCoords(i);
    if (draw.params.w == 1.0)
        c.uv01.xy = M2SphereMap(i);
    return c;
}

float4 T0(M2Coords c) { return tex0.Sample(samp0, c.uv01.xy); }
float4 T1(M2Coords c) { return tex1.Sample(samp1, c.uv01.zw); }
float4 T2(M2Coords c) { return tex2.Sample(samp2, c.uv23.xy); }
float4 T3(M2Coords c) { return tex3.Sample(samp3, c.uv23.zw); }

// What a combiner hands 12.1's body (combiners_uber_2_2/uber.hlsl:164-196): a
// colour the light multiplies, a colour added after the light with no vertex
// colour, light or transparency, and an alpha.
struct M2Mix
{
    float3 diff;
    float3 add;
    float alpha;
}

M2Mix M2MakeMix(float3 diff, float3 add, float alpha)
{
    M2Mix m;
    m.diff = diff;
    m.add = add;
    m.alpha = alpha;
    return m;
}

M2Mix M2MakeMix(float3 diff, float alpha)
{
    return M2MakeMix(diff, float3(0.0, 0.0, 0.0), alpha);
}

// The alpha key's literal (uber_2_2:513): 128/255 as a float.
static const float kM2AlphaKey = 0.501960814;

// 12.1's `transp` (uber_2_2:593-601): the item alpha, which COLOR0.a carries,
// times the soft edge. exp2(e·log2 f) rather than pow: 12.1's (0, 0) DBOC entry
// is a NaN there too.
float M2Transparency(PSInput i)
{
    float transp = i.color.a;
    if (draw.soft.x > 0.5)
    {
        let scene = depthCopy.Load(int3(int2(i.position.xy), 0));
        let depth = dot(i.worldPos, pass.viewAxis.xyz) + pass.viewAxis.w;
        let f = saturate((scene - depth) * draw.soft.y);
        transp *= exp2(draw.soft.z * log2(f));
    }
    return transp;
}

static const float kM2CascadeBias[5] = { -0.05, -0.3, -0.4, -1.0, -0.05 };

// A sorted list's own sun shadow (combiners_opaque/uber.hlsl CascadeShadow): the
// 5-tap filter of its cascade at the pixel's position in 12.1's view space (+z
// forward, yards), faded at the last cascade's edge. No normal offset, no AO.
// @w is the position's w: the combiners build 1, Mod_Depth hands in its
// interpolant's, the interior weight, 0 outside a WMO, which leaves the
// cascade's translation out (combiners_mod_depth/uber.hlsl:335).
float M2CascadeShadow(float3 worldPos, float w)
{
    let v = mul(float4(worldPos, 1.0), pass.view).xyz * pass.fog.frame.w;
    let p = float3(v.x, v.y, -v.z);
    let nc = asint(pass.shadowRows[46].x);
    uint last = asuint(pass.shadowRows[46].y) != 0 ? uint(nc - 2) : uint(nc - 1);
    last = min(last, 3u);
    uint found = 0;
    [loop]
    for (uint c = 0; c <= last; ++c)
    {
        if (pass.shadowRows[c * 6 + 5].x >= p.z)
            break;
        ++found;
    }
    let cascade = min(last, found);
    let row = cascade * 6;
    let farBlend = asuint(pass.shadowRows[46].y) != 0 && uint(nc - 1) == cascade;
    let bias = 1.0 / (pass.shadowRows[row + 5].y + pass.shadowRows[row + 5].y);
    let hp = float4(p, w);
    let sz = kM2CascadeBias[farBlend ? 4 : cascade] * bias + dot(pass.shadowRows[row + 2], hp);
    let proj = float3(dot(pass.shadowRows[row + 0], hp), dot(pass.shadowRows[row + 1], hp), sz) /
               dot(pass.shadowRows[row + 3], hp);
    let uv = proj.xy * 0.5 + 0.5;
    let layer = float(cascade);
    let ref = min(max(proj.z, 0.0), 0.999999881);
    float pcf = shadowCascades.SampleCmpLevelZero(shadowCompare, float3(uv, layer), ref);
    pcf += shadowCascades.SampleCmpLevelZero(shadowCompare, float3(uv + pass.shadowRows[30].xy, layer), ref);
    pcf += shadowCascades.SampleCmpLevelZero(shadowCompare, float3(uv + pass.shadowRows[30].zw, layer), ref);
    pcf += shadowCascades.SampleCmpLevelZero(shadowCompare, float3(uv + pass.shadowRows[31].xy, layer), ref);
    pcf = shadowCascades.SampleCmpLevelZero(shadowCompare, float3(uv + pass.shadowRows[31].zw, layer), ref) + pcf;
    float fade = 1.0;
    if (!(last != cascade && !farBlend))
    {
        let a = saturate(uv - pass.shadowRows[row + 4].xy);
        let b = saturate(pass.shadowRows[row + 4].zw - uv);
        fade = min(min(min(min(a.y, a.x), b.x), b.y) * 10.0, 1.0);
        fade = min(saturate((1.0 - proj.z) * 10.0), fade);
    }
    return fade * (pcf * 0.2 - 1.0) + 1.0;
}

// 12.1's (shadow, AO) at this pixel (M2_FLAGS_RE.md §5.1h): the mask for an
// opaque list while the prepass runs, a sorted list's own cascades with no AO,
// else neither.
float2 M2ShadowAo(PSInput i, float w = 1.0)
{
    if (draw.vertexMode.w > 1.5)
        return float2(M2CascadeShadow(i.worldPos, w), 1.0);
    if (draw.vertexMode.w > 0.5)
        return shadowMask.Load(int3(int2(i.position.xy), 0)).xy;
    return float2(1.0, 1.0);
}

// The light buffer's scale under AO, 1 + k·(AO − 1) (cb8[8].z).
float M2LightBufferScale(float ao)
{
    let k = pass.aoParams.x;
    return ao * k - min(k, 1.0) + 1.0;
}

// The draw's fog: the zone's list, or for fog id 0 (an interior doodad) the
// interior record alone, which gives its own colours.
float4 M2ApplyFog(float4 res, float3 worldPos, bool premultiplied)
{
    if (draw.fogSource.x > 0.5)
        return WowApplyFog(pass.interiorFog, res, worldPos, draw.params.y, premultiplied, true, draw.soft.w);
    return WowApplyFog(pass.fog, res, worldPos, draw.params.y, premultiplied, true, draw.soft.w);
}

// The model point lights at this pixel: the opaque lists read the light buffer;
// a blended batch sums the clusters, which hold lights for material 0x8000 alone.
float3 M2PointLights(PSInput i)
{
    float3 lsum = float3(0.0, 0.0, 0.0);
    if (draw.vertexMode.y > 1.5)
    {
        let n = normalize(i.normalWS);
        let count = int(pass.clusterCount.x + 0.5);
        [loop]
        for (int L = 0; L < count; ++L)
            lsum += WowPointLightTerm(pass.clusterPos[L], pass.clusterColor[L], pass.clusterOuter[L],
                                      pass.clusterShape[L], pass.clusterAxis[L], pass.clusterCone[L],
                                      i.worldPos, n);
    }
    else if (draw.vertexMode.y > 0.5)
    {
        lsum = lightBuffer.Load(int3(int2(i.position.xy), 0)).rgb;
    }
    return lsum;
}

// The light a lit combiner's colour takes — 12.1's light model (wow_light.slang),
// with the model's light block and the light buffer at this pixel. The normal is
// the interpolated one, never turned toward the viewer: a two-sided batch's far
// side takes the ground and horizon colours and no sun, as in 12.1.
float3 M2Light(PSInput i, float2 so)
{
    return WowLightFactor(WowAmbientDirect(draw.light, i.normalWS, i.worldPos, so.x, so.y),
                          M2LightBufferScale(so.y) * M2PointLights(i));
}

// Whether a fragment survives the key: only 12.1's alpha key tests at all, on
// the raw combiner alpha (uber_2_2:513).
bool M2Keyed(M2Mix m)
{
    return abs(draw.params.x - 2.0) < 0.5 && m.alpha < kM2AlphaKey;
}

// The body every combiner ends in (uber_2_2:509-517, 657-730, 778-812).
// params.x is 12.1's shader blend (M2ShaderBlend): 1 opaque, 2 the alpha key,
// 4 premultiplied, 0 the rest. The opaque blends write the transparency alone as
// alpha. Blend 7 scales colour by that transparency, never by the texture's
// alpha, which the texture already carries in its colour.
float4 M2Shade(M2Mix m, PSInput i)
{
    if (M2Keyed(m))
        discard;
    let bm = draw.params.x;
    let alpha = (bm > 0.5 && bm < 2.5) ? 1.0 : m.alpha;
    let transp = M2Transparency(i);
    let so = M2ShadowAo(i);
    float3 color = m.diff * i.color.rgb;
    // Unlit under the shadows, 0.7 + 0.3·shadow.
    if (draw.params.z > 0.5)
        color *= M2Light(i, so);
    else if (draw.vertexMode.w > 0.5)
        color *= so.x * 0.3 + 0.7;
    color += m.add;
    float4 res = float4(color, transp * alpha);
    let premultiplied = bm > 3.5;
    if (premultiplied)
        res.rgb *= transp;
    // Fog, last. The mode is not on/off: an additive surface fogged toward the
    // zone's colour would brighten, so the client fogs it toward the colour that
    // is a no-op for its blend (m2_material.h's s_fogModeList).
    return M2ApplyFog(res, i.worldPos, premultiplied);
}

// combiners_mod_depth's body, for 12.1's light shafts and cones (pixel shaders 33
// and 36; combiners_mod_depth/uber.hlsl:288-408). Its hemisphere and wrap take the
// raw normal, its sun is two-sided, 0.7 − 0.4·|N·L|, brightest edge-on, and the
// light buffer adds nothing but its sum. Alpha takes the item alpha twice, and
// blend 7 fogs premultiplied without premultiplying first.
float4 M2ShadeDepth(float4 tex, PSInput i)
{
    let bm = draw.params.x;
    if (abs(bm - 2.0) < 0.5 && tex.a < kM2AlphaKey)
        discard;
    let alpha = (bm > 0.5 && bm < 2.5) ? 1.0 : tex.a;
    float3 rgb = tex.rgb * i.color.rgb;
    let shadow = M2ShadowAo(i, 0.0).x;
    if (draw.params.z > 0.5)
    {
        let L = draw.light;
        let n = i.normalWS;
        let hemi = n.z;
        let ndl = dot(-L.direction.xyz, n);
        float3 amb = hemi >= 0.0 ? lerp(L.horizon.rgb, L.sky.rgb, hemi)
                                 : lerp(L.horizon.rgb, L.ground.rgb, -hemi);
        amb = amb * 0.7 + amb * (ndl * 0.5 + 0.5) * 0.4;
        float att = 1.0;
        if (L.attenuation.z > 0.0)
            att = 1.0 - saturate((length(L.position.xyz - i.worldPos) - L.attenuation.x) *
                                 L.attenuation.y);
        let sun = L.diffuse.rgb * ((1.0 - 2.0 * abs(ndl)) * 0.7 + abs(ndl)) * (att * shadow);
        rgb *= WowLightFactor(amb + sun, M2PointLights(i));
    }
    else if (draw.vertexMode.w > 0.5)
    {
        rgb *= shadow * 0.3 + 0.7;
    }
    let res = float4(rgb, alpha * M2Transparency(i) * i.color.a);
    return M2ApplyFog(res, i.worldPos, bm > 3.5);
}

// ---------------------------------------------------------------------------
// The combiner table, 12.1's: each ID is the family and mode the client's remap
// (0x143D905F0) sends it to. a, b, c are t0, t1, t2; w the unit weights
// (cb0[22]). combiners_uber_2_2/uber.hlsl:164-196 and
// combiners_uber_3_3/uber.hlsl:177-219 hold most of them.
// ---------------------------------------------------------------------------

// combiners_opaque: the texture's alpha is not read.
M2Mix M2Mix_Combiners_Opaque(M2Coords c)
{
    return M2MakeMix(T0(c).rgb, 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque(M2EnvCoordsSingle(i)), i);
}

M2Mix M2Mix_Combiners_Mod(M2Coords c)
{
    let a = T0(c);
    return M2MakeMix(a.rgb, a.a);
}
[shader("fragment")] float4 psM2Combiners_Mod(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod(M2EnvCoordsSingle(i)), i);
}

M2Mix M2Mix_Combiners_Opaque_Mod(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb * b.rgb, b.a);
}
[shader("fragment")] float4 psM2Combiners_Opaque_Mod(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_Mod(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Opaque_Mod2x(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb * b.rgb * 2.0, b.a * 2.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_Mod2x(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_Mod2x(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Opaque_Mod2xNA(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb * b.rgb * 2.0, 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_Mod2xNA(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_Mod2xNA(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Opaque_Opaque(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb * b.rgb, 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_Opaque(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_Opaque(M2EnvCoords(i)), i);
}

// combiners_uber_2_2_no_mod_fog_alpha, 6.
M2Mix M2Mix_Combiners_Mod_Mod(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb * b.rgb, a.a * b.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_Mod(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_Mod(M2EnvCoords(i)), i);
}

// no_mod_fog_alpha, 7.
M2Mix M2Mix_Combiners_Mod_Mod2x(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb * b.rgb * 2.0, a.a * b.a * 2.0);
}
[shader("fragment")] float4 psM2Combiners_Mod_Mod2x(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_Mod2x(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Mod_Add(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb, b.rgb, a.a + b.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_Add(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_Add(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Mod_Mod2xNA(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb * b.rgb * 2.0, a.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_Mod2xNA(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_Mod2xNA(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Mod_AddNA(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb, b.rgb, a.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_AddNA(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_AddNA(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Mod_Opaque(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb * b.rgb, a.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_Opaque(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_Opaque(M2EnvCoords(i)), i);
}

// no_mod_fog_alpha, 12.
M2Mix M2Mix_Combiners_Opaque_Mod2xNA_Alpha(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(lerp(a.rgb * b.rgb * 2.0, a.rgb, a.a), 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_Mod2xNA_Alpha(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_Mod2xNA_Alpha(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Opaque_AddAlpha(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb, b.a * b.rgb, 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_AddAlpha(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_AddAlpha(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Opaque_AddAlpha_Alpha(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb, (1.0 - a.a) * (b.a * b.rgb), 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_AddAlpha_Alpha(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_AddAlpha_Alpha(M2EnvCoords(i)), i);
}

// uber_3_3, 15.
M2Mix M2Mix_Combiners_Opaque_Mod2xNA_Alpha_Add(M2Coords c)
{
    let a = T0(c); let b = T1(c); let c = T2(c);
    return M2MakeMix(lerp(a.rgb * b.rgb * 2.0, a.rgb, a.a), c.a * c.rgb * draw.unitWeights.z,
                     1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_Mod2xNA_Alpha_Add(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_Mod2xNA_Alpha_Add(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Mod_AddAlpha(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb, b.a * b.rgb, a.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_AddAlpha(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_AddAlpha(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Mod_AddAlpha_Alpha(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb, (1.0 - a.a) * (b.a * b.rgb),
                     b.a * dot(b.rgb, float3(0.3, 0.59, 0.11)) + a.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_AddAlpha_Alpha(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_AddAlpha_Alpha(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Opaque_Alpha_Alpha(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(lerp(lerp(a.rgb, b.rgb, b.a), a.rgb, a.a), 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_Alpha_Alpha(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_Alpha_Alpha(M2EnvCoords(i)), i);
}

// uber_3_3, 19.
M2Mix M2Mix_Combiners_Opaque_Mod2xNA_Alpha_3s(M2Coords c)
{
    let a = T0(c); let b = T1(c); let c = T2(c);
    return M2MakeMix(lerp(a.rgb * b.rgb * 2.0, c.rgb, c.a), 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_Mod2xNA_Alpha_3s(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_Mod2xNA_Alpha_3s(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Opaque_AddAlpha_Wgt(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb, b.a * b.rgb * draw.unitWeights.y, 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_AddAlpha_Wgt(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_AddAlpha_Wgt(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Mod_Add_Alpha(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb, (1.0 - a.a) * b.rgb, a.a + b.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_Add_Alpha(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_Add_Alpha(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Opaque_ModNA_Alpha(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(lerp(a.rgb * b.rgb, a.rgb, a.a), 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_ModNA_Alpha(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_ModNA_Alpha(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Mod_AddAlpha_Wgt(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(a.rgb, b.a * b.rgb * draw.unitWeights.y, a.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_AddAlpha_Wgt(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_AddAlpha_Wgt(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Opaque_Mod_Add_Wgt(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(lerp(a.rgb, b.rgb, b.a), a.a * a.rgb * draw.unitWeights.x, 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_Mod_Add_Wgt(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_Mod_Add_Wgt(M2EnvCoords(i)), i);
}

// uber_3_3, 25: the unshaded third layer replaces the lit ones by c.a·w.z.
M2Mix M2Mix_Combiners_Opaque_Mod2xNA_Alpha_UnshAlpha(M2Coords c)
{
    let a = T0(c); let b = T1(c); let c = T2(c);
    let g = saturate(c.a * draw.unitWeights.z);
    return M2MakeMix((1.0 - g) * lerp(a.rgb * b.rgb * 2.0, a.rgb, a.a), g * c.rgb, 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_Mod2xNA_Alpha_UnshAlpha(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_Mod2xNA_Alpha_UnshAlpha(M2EnvCoords(i)), i);
}

// combiners_mod_dual_crossfade: three maps at one coordinate, crossfaded by the
// weights.
M2Mix M2Mix_Combiners_Mod_Dual_Crossfade(M2Coords c)
{
    let uv = c.uv01.xy;
    let w = saturate(draw.unitWeights.yz);
    let x = lerp(lerp(tex0.Sample(samp0, uv), tex1.Sample(samp1, uv), w.x),
                 tex2.Sample(samp2, uv), w.y);
    return M2MakeMix(x.rgb, x.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_Dual_Crossfade(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_Dual_Crossfade(M2EnvCoordsSingle(i)), i);
}

// uber_3_3, 27: t0's alpha has the last word, and every layer is lit.
M2Mix M2Mix_Combiners_Opaque_Mod2xNA_Alpha_Alpha(M2Coords c)
{
    let a = T0(c); let b = T1(c); let c = T2(c);
    return M2MakeMix(lerp(lerp(a.rgb * b.rgb * 2.0, c.rgb, c.a), a.rgb, a.a), 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_Mod2xNA_Alpha_Alpha(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_Mod2xNA_Alpha_Alpha(M2EnvCoords(i)), i);
}

// combiners_mod_masked_dual_crossfade: the crossfade at the first coordinate,
// masked by t3's alpha at the second.
M2Mix M2Mix_Combiners_Mod_Masked_Dual_Crossfade(M2Coords c)
{
    let uv = c.uv01.xy;
    let w = saturate(draw.unitWeights.yz);
    let x = lerp(lerp(tex0.Sample(samp0, uv), tex1.Sample(samp1, uv), w.x),
                 tex2.Sample(samp2, uv), w.y);
    return M2MakeMix(x.rgb, x.a * T3(c).a);
}
[shader("fragment")] float4 psM2Combiners_Mod_Masked_Dual_Crossfade(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_Masked_Dual_Crossfade(M2EnvCoords(i)), i);
}

M2Mix M2Mix_Combiners_Opaque_Alpha(M2Coords c)
{
    let a = T0(c); let b = T1(c);
    return M2MakeMix(lerp(a.rgb, b.rgb, b.a), 1.0);
}
[shader("fragment")] float4 psM2Combiners_Opaque_Alpha(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Opaque_Alpha(M2EnvCoords(i)), i);
}

// guild (guild/uber.hlsl:437-444): the base tinted by the background colour,
// the emblem (t1) tinted by its own over it, and the border (t2) by its own
// over all. Alpha is the base's.
M2Mix M2Mix_Guild(M2Coords c)
{
    let a = T0(c); let e = T1(c); let b = T2(c);
    let bg = lerp(draw.tabard[0].rgb, e.rgb * draw.tabard[1].rgb, e.a);
    return M2MakeMix(lerp(a.rgb * bg, b.rgb * draw.tabard[2].rgb, b.a), a.a);
}
[shader("fragment")] float4 psM2Guild(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Guild(M2EnvCoords(i)), i);
}

// guild_noborder: guild without the border.
M2Mix M2Mix_Guild_NoBorder(M2Coords c)
{
    let a = T0(c); let e = T1(c);
    return M2MakeMix(a.rgb * lerp(draw.tabard[0].rgb, e.rgb * draw.tabard[1].rgb, e.a), a.a);
}
[shader("fragment")] float4 psM2Guild_NoBorder(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Guild_NoBorder(M2EnvCoords(i)), i);
}

// guild_opaque: guild with alpha 1.
M2Mix M2Mix_Guild_Opaque(M2Coords c)
{
    let a = T0(c); let e = T1(c); let b = T2(c);
    let bg = lerp(draw.tabard[0].rgb, e.rgb * draw.tabard[1].rgb, e.a);
    return M2MakeMix(lerp(a.rgb * bg, b.rgb * draw.tabard[2].rgb, b.a), 1.0);
}
[shader("fragment")] float4 psM2Guild_Opaque(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Guild_Opaque(M2EnvCoords(i)), i);
}

// combiners_mod_depth: t0 at its raw coordinate; no env mode reaches it, so
// Diffuse_EdgeFade_Env's unit samples (0, 0).
M2Mix M2Mix_Combiners_Mod_Depth(M2Coords c)
{
    let t0 = T0(c);
    return M2MakeMix(t0.rgb, t0.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_Depth(PSInput i) : SV_Target
{
    return M2ShadeDepth(T0(M2RawCoords(i)), i);
}

// combiners_mod_mod_depth, 12.1's pixel shader 36 (row 35): t0·t1, then as 33.
M2Mix M2Mix_Combiners_Mod_Mod_Depth(M2Coords c)
{
    let t = T0(c) * T1(c);
    return M2MakeMix(t.rgb, t.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_Mod_Depth(PSInput i) : SV_Target
{
    let c = M2RawCoords(i);
    return M2ShadeDepth(T0(c) * T1(c), i);
}

// illum: t0 the colour, and its alpha; t1 the specular map, at the same
// coordinate (F0 in .r, gloss in .a).
M2Mix M2Mix_Illum(M2Coords c)
{
    let t0 = T0(c);
    return M2MakeMix(t0.rgb, t0.a);
}

// Illum's body (illum/uber.hlsl:505-640), the only specular in 12.1's M2
// programs: a normalised Blinn-Phong sun with Schlick's fresnel, added unlit in
// every light mode. Lit, the diffuse is the hemisphere and a wrapped sun, both
// × 0.8; unlit there is no diffuse at all, only the highlight.
[shader("fragment")] float4 psM2Illum(PSInput i) : SV_Target
{
    let uv = M2EnvCoords(i).uv01.xy;
    let tA = tex0.Sample(samp0, uv);
    let tS = tex1.Sample(samp1, uv);
    let bm = draw.params.x;
    if (abs(bm - 2.0) < 0.5 && tA.a < kM2AlphaKey)
        discard;
    let alpha = (bm > 0.5 && bm < 2.5) ? 1.0 : tA.a;
    let transp = M2Transparency(i);

    let L = draw.light;
    let n = normalize(i.normalWS);
    let toSun = -L.direction.xyz;
    let H = normalize(normalize(pass.cameraPosWS.xyz - i.worldPos) + toSun);
    let ndl = dot(n, toSun);
    let ndh = saturate(dot(n, H));
    let ldh = saturate(dot(toSun, H));
    float att = 1.0;
    if (L.attenuation.z > 0.0)
        att = 1.0 - saturate((length(L.position.xyz - i.worldPos) - L.attenuation.x) *
                             L.attenuation.y);
    let gloss = tS.a * 64.0;
    let D = pow(ndh, gloss) * ((gloss + 2.0) * 0.125);
    let fc = 1.0 - ldh;
    let f4 = (fc * fc) * (fc * fc);
    let F = tS.r * (1.0 - fc * f4) + fc * f4;
    // The light block's sun colour is 12.1's min(sun, 1), its cb8[7].
    let spec = saturate(ndl) * (L.diffuse.rgb * (F * D));
    let so = M2ShadowAo(i);
    float shadow = so.x;

    float3 color = float3(0.0, 0.0, 0.0);
    if (draw.params.z > 0.5)
    {
        let base = tA.rgb * i.color.rgb;
        let nu = n.z;
        let hemi = nu >= 0.0 ? lerp(L.horizon.rgb, L.sky.rgb, nu)
                             : lerp(L.horizon.rgb, L.ground.rgb, -nu);
        let hl = ndl * 0.5 + 0.5;
        let amb = so.y * (hemi * 0.7 + hemi * hl * 0.4);
        let dir = saturate(hl) * L.diffuse.rgb * shadow * att * 0.8;
        color = base * WowLightFactor(amb + dir, M2LightBufferScale(so.y) * M2PointLights(i));
    }
    else
    {
        shadow = shadow * 0.3 + 0.7;
    }
    color += spec * ((att * shadow) * 0.8);
    float4 res = float4(color, transp * alpha);
    let premultiplied = bm > 3.5;
    if (premultiplied)
        res.rgb *= transp;
    return M2ApplyFog(res, i.worldPos, premultiplied);
}

// uber_3_3, 35 (the client's Combiners_Mod_Mod_Mod_Const): all three layers and
// the weights, in colour and alpha — the only 3_3 mode whose alpha is not 1.
M2Mix M2Mix_Combiners_Mod_Mod_Mod_Const(M2Coords c)
{
    let p = T0(c) * T1(c) * T2(c) * draw.unitWeights;
    return M2MakeMix(p.rgb, p.a);
}
[shader("fragment")] float4 psM2Combiners_Mod_Mod_Mod_Const(PSInput i) : SV_Target
{
    return M2Shade(M2Mix_Combiners_Mod_Mod_Mod_Const(M2EnvCoords(i)), i);
}

// ---- Debug views (DEBUG_VIEW_DESIGN.md) ------------------------------------
//
// A combiner names no channels, so the debug entry runs the batch's own one: its
// lit colour is the albedo and what it adds unlit the emissive. The case order is
// M2PixelShader's — the index the host keys its pixel shader array on.
M2Mix M2MixById(uint id, M2Coords c)
{
    switch (id)
    {
    case 0u: return M2Mix_Combiners_Opaque(c);
    case 1u: return M2Mix_Combiners_Mod(c);
    case 2u: return M2Mix_Combiners_Opaque_Mod(c);
    case 3u: return M2Mix_Combiners_Opaque_Mod2x(c);
    case 4u: return M2Mix_Combiners_Opaque_Mod2xNA(c);
    case 5u: return M2Mix_Combiners_Opaque_Opaque(c);
    case 6u: return M2Mix_Combiners_Mod_Mod(c);
    case 7u: return M2Mix_Combiners_Mod_Mod2x(c);
    case 8u: return M2Mix_Combiners_Mod_Add(c);
    case 9u: return M2Mix_Combiners_Mod_Mod2xNA(c);
    case 10u: return M2Mix_Combiners_Mod_AddNA(c);
    case 11u: return M2Mix_Combiners_Mod_Opaque(c);
    case 12u: return M2Mix_Combiners_Opaque_Mod2xNA_Alpha(c);
    case 13u: return M2Mix_Combiners_Opaque_AddAlpha(c);
    case 14u: return M2Mix_Combiners_Opaque_AddAlpha_Alpha(c);
    case 15u: return M2Mix_Combiners_Opaque_Mod2xNA_Alpha_Add(c);
    case 16u: return M2Mix_Combiners_Mod_AddAlpha(c);
    case 17u: return M2Mix_Combiners_Mod_AddAlpha_Alpha(c);
    case 18u: return M2Mix_Combiners_Opaque_Alpha_Alpha(c);
    case 19u: return M2Mix_Combiners_Opaque_Mod2xNA_Alpha_3s(c);
    case 20u: return M2Mix_Combiners_Opaque_AddAlpha_Wgt(c);
    case 21u: return M2Mix_Combiners_Mod_Add_Alpha(c);
    case 22u: return M2Mix_Combiners_Opaque_ModNA_Alpha(c);
    case 23u: return M2Mix_Combiners_Mod_AddAlpha_Wgt(c);
    case 24u: return M2Mix_Combiners_Opaque_Mod_Add_Wgt(c);
    case 25u: return M2Mix_Combiners_Opaque_Mod2xNA_Alpha_UnshAlpha(c);
    case 26u: return M2Mix_Combiners_Mod_Dual_Crossfade(c);
    case 27u: return M2Mix_Combiners_Opaque_Mod2xNA_Alpha_Alpha(c);
    case 28u: return M2Mix_Combiners_Mod_Masked_Dual_Crossfade(c);
    case 29u: return M2Mix_Combiners_Opaque_Alpha(c);
    case 30u: return M2Mix_Guild(c);
    case 31u: return M2Mix_Guild_NoBorder(c);
    case 32u: return M2Mix_Guild_Opaque(c);
    case 33u: return M2Mix_Combiners_Mod_Depth(c);
    case 34u: return M2Mix_Illum(c);
    case 35u: return M2Mix_Combiners_Mod_Mod_Mod_Const(c);
    case 36u: return M2Mix_Combiners_Mod_Mod_Depth(c);
    default: return M2Mix_Combiners_Opaque(c);
    }
}

// 12.1's prepass normal target (M2_FLAGS_RE.md §5.1d): the interpolated normal
// in view space, packed ·0.5 + 0.5. The light buffer and the decals read it.
float4 M2PrepassNormal(PSInput i)
{
    let n = normalize(mul(float4(normalize(i.normalWS), 0.0), pass.view).xyz);
    return float4(n * 0.5 + 0.5, 1.0);
}

// An alpha-keyed batch's prepass, its combiner's PREPASS permutation: a combiner
// alpha under 128/255 at the raw coordinates is discarded first (uber_2_2:446),
// but Mod_Depth's tests only under the key; vertexMode.z names the combiner.
[shader("fragment")] float4 psM2Normal(PSInput i) : SV_Target
{
    let id = uint(draw.vertexMode.z + 0.5);
    let m = M2MixById(id, M2RawCoords(i));
    let keyedOnly = id == 33u || id == 36u;
    if (keyedOnly ? M2Keyed(m) : m.alpha < kM2AlphaKey)
        discard;
    return M2PrepassNormal(i);
}

// Model2PrepassOpaque (`prepassmodel2`), an opaque batch's prepass: the normal
// with no alpha test.
[shader("fragment")] float4 psM2PrepassOpaque(PSInput i) : SV_Target
{
    return M2PrepassNormal(i);
}

[shader("fragment")] float4 psM2Debug(PSInput i) : SV_Target
{
    let d = debugView;
    uint w, h;
    tex0.GetDimensions(w, h);
    DebugSurface s = DebugSurfaceInit();
    s.mipLevel = DebugMipLevel(i.uv01.xy, float2(w, h));

    let m = M2MixById(d.ctl.w, M2EnvCoords(i));
    if (M2Keyed(m))
        discard;

    float3 n = normalize(i.normalWS);
    n = (dot(n, pass.cameraPosWS.xyz - i.worldPos) < 0.0) ? -n : n;

    s.albedo = m.diff * i.color.rgb;
    s.emissive = m.add;
    s.normalWS = n;
    s.vertexNormalWS = n;
    s.opacity = i.color.a * m.alpha;
    s.lightCount = any(draw.light.diffuse.rgb > 0.0) ? 1.0 : 0.0;
    // Only Illum has a specular term, which this view leaves out: Specular Only
    // is black.
    let lighting = DebugLightingOverride(d);
    let lit = draw.params.z > 0.5 ? M2Light(i, M2ShadowAo(i)) : float3(1.0, 1.0, 1.0);
    s.lit = (lighting == 3u) ? float3(0.0, 0.0, 0.0)
                             : DebugOverrideAlbedo(d, float3(1.0, 1.0, 1.0)) * lit;
    s.present = kDbgHasMip | kDbgHasAlbedo | kDbgHasEmissive | kDbgHasNormal |
                kDbgHasVertexNormal | kDbgHasLightCount | kDbgHasLit;
    return DebugLegacy(s, d, i.position.xy);
}

// ---- 12.1's shadow map (M2_FLAGS_RE.md §5.1h) --------------------------------

struct M2ShadowOut
{
    float4 position : SV_POSITION;
    float4 lightPos : TEXCOORD0; // 12.1's o1: the light-view position · (1, 1, 0.00025)
    float2 uv       : TEXCOORD1; // UV set 0, untransformed
}

// `vertex/shadowmap`: the caster through the cascade's look (pass.view, in
// yards) and its snapped ortho (pass.projection).
[shader("vertex")] M2ShadowOut vsM2Shadow(VSInput i)
{
    M2ShadowOut o;
    float3 skinPos, skinNrm;
    M2Skin(i, skinPos, skinNrm);
    float4 worldPos, viewPos;
    o.position = M2ClipPosition(skinPos, worldPos, viewPos);
    o.lightPos = float4(viewPos.xyz * float3(1.0, 1.0, 0.00025), 1.0);
    o.uv = i.uvs.xy;
    return o;
}

// `shadowmapsl`, all four permutations: draw.params .x the model's fade, .y the
// alpha test, .z the dither of a fading model, which hashes the pixel and the
// face's normal against 1 − fade.
[shader("fragment")] void psM2Shadow(M2ShadowOut i)
{
    if (draw.params.y > 0.5 && tex0.Sample(samp0, i.uv).a - 0.501960814 < 0.0)
        discard;
    if (draw.params.z > 0.5)
    {
        // WGSL and Metal have no coarse derivative; across a triangle the position
        // is affine, so the fine one is the same gradient.
#if defined(WGSL_TARGET) || defined(METAL_TARGET)
        let n = cross(ddx(i.lightPos.xyz), ddy(i.lightPos.xyz));
#else
        let n = cross(ddx_coarse(i.lightPos.xyz), ddy_coarse(i.lightPos.xyz));
#endif
        let f = n.xy * rsqrt(dot(n, n));
        let h = frac(f.y * (f.x * 1.5707159 + 1.65926206) + 1.95707655);
        let noise = frac(sin(dot(i.position.xy, float2(12.9898005, 78.2330017))) * 43758.5469);
        if ((noise - h) * 0.5 + h - (1.0 - draw.params.x) < 0.0)
            discard;
    }
}
