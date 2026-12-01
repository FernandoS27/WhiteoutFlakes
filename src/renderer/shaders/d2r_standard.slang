// ============================================================================
// WhiteoutFlakes Renderer — Diablo II Resurrected: a plain PBR over D2R's maps.
//
// The shader half of D2rStandardShading (D2R_MODELS_PLAN.md P3). Not the
// game's model program (`ps_models_p`, 192 permutations lit by a light grid
// and precomputed skin and hair tables): milestone 1 reads the game's maps the
// way that program decodes them and lights them with the viewer's own rig.
//
// The decode, measured from `data/hd/shaders/ps_models_p.bin` (permutation 0,
// D3DDisassemble):
//
//   albedo  t10.rgb, sRGB (texture format 62); .a against the material's
//           PrimaryAlphaThreshold where it cuts out (`discard` permutations).
//   normal  t11 sampled .ywxz: x = A*2-1, y = G*2-1, z = sqrt(1 - x^2 - y^2).
//           The bitangent is tangent.w * cross(T, N), N flipped on a back face
//           first: n = x*T + y*B + z*N.
//   ORM     t12 sampled .xzyw: R occlusion, G roughness (floored at 0.04),
//           B metalness (F0 = lerp(0.04, albedo, B), diffuse * (1 - B)),
//           A the inverted emissive mask: emission = albedo * (1 - A) *
//           EmissiveIntensity.
//
// An engine shader for the reason every product shading is one: a BLS program
// needs a `.bls` bundle, and producing one needs WDX_BUILD_WC3_SHADERS.
// ============================================================================

static const float kPi = 3.14159265;

struct D2rPassData
{
    float4x4 view;
    float4x4 projection;
    float4 cameraPosWS;
    // The left-handed view's forward axis and offset: linear depth for the
    // G-buffer, as GTAO rebuilds positions in (m3_standard.slang's sidecar).
    float4 depthAxis;
    float4 keyDir;      // .xyz toward the light
    float4 keyColor;
    float4 fillDir;
    float4 fillColor;
    float4 skyColor;    // ambient from +Z
    float4 groundColor; // ambient from -Z
}

struct D2rDrawData
{
    float4x4 world;
    // .x alpha threshold (0 = no test), .y alpha scale, .z two-sided,
    // .w emissive intensity
    float4 params0;
    // .x albedo bound, .y normal map bound, .z ORM bound, .w blended
    float4 params1;
}

struct D2rBoneData
{
    float4 rows[768]; // 256 bones x 3 transposed rows, bls::PackBone's layout.
}

// Per-backend binding shifts — see m2_combiners.slang for why these must be
// stated: left to itself Slang co-locates textures with the CBs in set 0.
#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(0, 0)]] ConstantBuffer<D2rPassData> pass : register(b0);
[[vk::binding(1, 0)]] ConstantBuffer<D2rDrawData> draw : register(b1);
// Vertex stage only; the rigid entry never references it.
[[vk::binding(2, 0)]] ConstantBuffer<D2rBoneData> bones : register(b2);

[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D texAlbedo : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D texNormal : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D texOrm : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState sampWrap : register(s0);

// ---- Vertex side -----------------------------------------------------------
//
// The adapter's record (DescribeD2rVertex): already in the renderer's space,
// the basis node folded in. Weights and indices ride the separate BoneVertex
// stream at input slot 1, as Diablo III's do: the adapter's indices are global
// node indices and the loader's palette turns them into slots.

struct VSInputRigid
{
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float2 uv       : TEXCOORD0;
    float4 tangent  : TANGENT; // .w the bitangent sign
}

struct VSInput
{
    float3 position    : POSITION;
    float3 normal      : NORMAL;
    float2 uv          : TEXCOORD0;
    float4 tangent     : TANGENT;
    float4 boneWeights : BLENDWEIGHT;  // R8G8B8A8_UNORM
    uint4  boneIndices : BLENDINDICES; // R8G8B8A8_UINT
}

struct PSInput
{
    float4 position  : SV_POSITION;
    float2 uv        : TEXCOORD0;
    float3 worldPos  : TEXCOORD1;
    float3 normalWS  : TEXCOORD2;
    float4 tangentWS : TEXCOORD3; // .w the bitangent sign
}

PSInput D2rVertex(float3 pos, float3 nrm, float3 tan, float tanSign, float2 uv)
{
    PSInput o;
    let worldPos = mul(float4(pos, 1.0), draw.world);
    o.position = mul(mul(worldPos, pass.view), pass.projection);
    o.worldPos = worldPos.xyz;
    // A rotation, a translation and a uniform scale: no inverse transpose.
    o.normalWS = mul(float4(nrm, 0.0), draw.world).xyz;
    o.tangentWS = float4(mul(float4(tan, 0.0), draw.world).xyz, tanSign);
    o.uv = uv;
    return o;
}

[shader("vertex")]
PSInput vsD2rStandard(VSInputRigid input)
{
    return D2rVertex(input.position, input.normal, input.tangent.xyz, input.tangent.w, input.uv);
}

[shader("vertex")]
PSInput vsD2rStandardSkinned(VSInput input)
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
    return D2rVertex(pos, nrm, tan, input.tangent.w, input.uv);
}

// ---- Pixel side ------------------------------------------------------------

float D2rGgx(float ndoth, float alpha)
{
    let a2 = alpha * alpha;
    let d = ndoth * ndoth * (a2 - 1.0) + 1.0;
    return a2 / max(kPi * d * d, 1e-6);
}

// Smith's visibility, height-correlated form folded with the 4 NdotL NdotV.
float D2rVisibility(float ndotl, float ndotv, float alpha)
{
    let a2 = alpha * alpha;
    let gv = ndotl * sqrt(ndotv * ndotv * (1.0 - a2) + a2);
    let gl = ndotv * sqrt(ndotl * ndotl * (1.0 - a2) + a2);
    return 0.5 / max(gv + gl, 1e-6);
}

float3 D2rFresnel(float3 f0, float vdoth)
{
    return f0 + (1.0 - f0) * pow(1.0 - vdoth, 5.0);
}

// The split-sum's environment term in closed form (a fitted polynomial), so
// a metal is not black where no light's lobe reaches.
float2 D2rEnvBrdf(float roughness, float ndotv)
{
    let c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    let c1 = float4(1.0, 0.0425, 1.04, -0.04);
    let r = roughness * c0 + c1;
    let a004 = min(r.x * r.x, exp2(-9.28 * ndotv)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + r.zw;
}

float3 D2rHemisphere(float3 dir)
{
    return lerp(pass.groundColor.rgb, pass.skyColor.rgb, saturate(dir.z * 0.5 + 0.5));
}

struct D2rShade
{
    float4 color;
    float3 normalWS;
}

D2rShade ShadeD2r(PSInput input, bool isFront)
{
    float4 albedo = float4(1.0, 1.0, 1.0, 1.0);
    if (draw.params1.x != 0.0)
        albedo = texAlbedo.Sample(sampWrap, input.uv);
    if (draw.params0.x > 0.0 && albedo.a < draw.params0.x)
        discard;

    // A back face is lit as its front would be: D2R flips the normal by
    // SV_IsFrontFace before it builds the bitangent from it.
    float3 n = normalize(input.normalWS);
    if (!isFront)
        n = -n;
    if (draw.params1.y != 0.0)
    {
        let t = normalize(input.tangentWS.xyz);
        let b = input.tangentWS.w * cross(t, n);
        let nm = texNormal.Sample(sampWrap, input.uv);
        let x = nm.a * 2.0 - 1.0;
        let y = nm.g * 2.0 - 1.0;
        let z = sqrt(saturate(1.0 - x * x - y * y));
        n = normalize(x * t + y * b + z * n);
    }

    float4 orm = float4(1.0, 0.8, 0.0, 1.0);
    if (draw.params1.z != 0.0)
        orm = texOrm.Sample(sampWrap, input.uv);
    let ao = orm.r;
    let roughness = max(orm.g, 0.04);
    let metal = orm.b;
    let alpha = roughness * roughness;

    let baseColor = albedo.rgb;
    let f0 = lerp(float3(0.04, 0.04, 0.04), baseColor, metal);
    let diffuseColor = baseColor * (1.0 - metal);

    let v = normalize(pass.cameraPosWS.xyz - input.worldPos);
    let ndotv = max(dot(n, v), 1e-4);

    float3 color = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < 2; ++i)
    {
        let l = (i == 0) ? pass.keyDir.xyz : pass.fillDir.xyz;
        let radiance = (i == 0) ? pass.keyColor.rgb : pass.fillColor.rgb;
        let ndotl = saturate(dot(n, l));
        if (ndotl <= 0.0)
            continue;
        let h = normalize(l + v);
        let f = D2rFresnel(f0, saturate(dot(v, h)));
        let spec = D2rGgx(saturate(dot(n, h)), alpha) * D2rVisibility(ndotl, ndotv, alpha) * f;
        // Occlusion darkens the diffuse of every light, as the game's does.
        let diffuse = (1.0 - f) * diffuseColor * ao / kPi;
        color += (diffuse + spec) * radiance * ndotl;
    }

    let env = D2rEnvBrdf(roughness, ndotv);
    let r = reflect(-v, n);
    color += diffuseColor * D2rHemisphere(n) * ao;
    color += (f0 * env.x + env.y) * D2rHemisphere(r) * ao;
    color += baseColor * (1.0 - orm.a) * draw.params0.w;

    D2rShade s;
    s.color = float4(color, draw.params1.w != 0.0 ? saturate(albedo.a * draw.params0.y) : 1.0);
    s.normalWS = n;
    return s;
}

// SV_IsFrontFace on both entries: Vulkan rejects two entry points that disagree
// about the system-value signature.
[shader("fragment")]
float4 psD2rStandard(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    return ShadeD2r(input, isFront).color;
}

struct MrtOut
{
    float4 color       : SV_Target0;
    float  linearDepth : SV_Target1; // view-space Z, scene units
    float4 normal      : SV_Target2; // .xyz view normal *0.5+0.5
}

[shader("fragment")]
MrtOut psD2rStandardMrt(PSInput input, bool isFront : SV_IsFrontFace)
{
    let s = ShadeD2r(input, isFront);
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
