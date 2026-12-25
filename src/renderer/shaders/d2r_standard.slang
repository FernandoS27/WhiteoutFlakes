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
    float4 backDir;
    float4 backColor;
    float4 skyColor;    // ambient from +Z
    float4 groundColor; // ambient from -Z
    // The lights D2R effects hold (their Light renderers): .x the count.
    float4 effectLightInfo;
    float4 effectLightPos[16];     // .xyz world, .w range
    float4 effectLightColor[16];   // .rgb colour times power / 4 pi, .w falloff exponent
    float4 effectLightFalloff[16]; // .x 0.092903 x feet per unit squared
    // The key light's shadow map: world to its clip space (row vectors, depth
    // 0..1), and .x on, .y the taps' spacing in UV, .z the normal offset.
    float4x4 shadowMatrix;
    float4 shadowParams;
}

struct D2rDrawData
{
    float4x4 world;
    // .x alpha threshold (0 = no test), .y alpha scale, .z two-sided,
    // .w emissive intensity
    float4 params0;
    // .x albedo bound, .y normal map bound, .z ORM bound, .w blended
    float4 params1;
    // Hair: .x RootInfluence, .y HeightInfluence, .z Thickness, .w Diffuse
    float4 params2;
    // Hair: .x Specular, .y HRT bound, .z flow bound, .w the blended twin
    float4 params3;
    // .x an item's colour, which tint is
    float4 params4;
    // Hue, saturation and value shifts and a power; the hues' shifts, three
    // and three; their saturations', the same; a colour and how far to it.
    float4 tint[6];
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
// An item's colour goes where this says; the tracked mesh's base map.
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D texMask : register(t3);
// The pixel stage's t11: the vertex stage's is the tracked mesh's displacement.
[[vk::binding(WF_PS_BIND_OFFSET + 11, 1)]] DepthTexture2DArray texShadow : register(t11);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 2)]] SamplerComparisonState sampShadow : register(s3);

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

PSInput D2rSkinnedVertex(VSInput input, float3 position)
{
    float3 pos = float3(0.0, 0.0, 0.0);
    float3 nrm = float3(0.0, 0.0, 0.0);
    float3 tan = float3(0.0, 0.0, 0.0);
    let p = float4(position, 1.0);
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

[shader("vertex")]
PSInput vsD2rStandardSkinned(VSInput input)
{
    return D2rSkinnedVertex(input, input.position);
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

// The key light's shadow as `ps_models_p` and `ps_hair_p` read it at the
// default quality (filter mode 3): the point pushed 0.05 ft along @p n, then
// eight Poisson taps two texels out, averaged.
static const float2 kD2rShadowTaps[8] = {
    float2(-0.942016244, -0.399062157), float2(0.945586085, -0.768907249),
    float2(-0.0941841006, -0.929388702), float2(0.344959378, 0.293877602),
    float2(-0.915885806, 0.457714319), float2(-0.815442324, -0.879124641),
    float2(-0.382775426, 0.276768446), float2(0.974843979, 0.756483793),
};

float D2rKeyShadow(float3 worldPos, float3 n)
{
    if (pass.shadowParams.x == 0.0)
        return 1.0;
    let p = mul(float4(worldPos + n * pass.shadowParams.z, 1.0), pass.shadowMatrix);
    let uv = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    if (any(uv < 0.0) || any(uv > 1.0))
        return 1.0;
    let depth = clamp(p.z, 1e-5, 1.0);
    float sum = 0.0;
    [unroll]
    for (int i = 0; i < 8; ++i)
        sum += texShadow.SampleCmpLevelZero(sampShadow, float3(uv + kD2rShadowTaps[i] * pass.shadowParams.y, 0.0), depth);
    return sum * 0.125;
}

// An item's colour (`ps_models_p`, COLOR_VARIANT; the CPU's is
// d2r::applyItemColour). The game blends three settings by the mask's three
// channels, and gives an item one for all of them.
float3 D2rItemColour(float3 rgb, float2 uv)
{
    let high = max(rgb.r, max(rgb.g, rgb.b));
    let range = high - min(rgb.r, min(rgb.g, rgb.b));
    float hue = 0.0;
    float saturation = 0.0;
    if (range > 0.0)
    {
        saturation = range / high;
        let d = ((high - rgb) / 6.0 + range * 0.5) / range;
        hue = frac(rgb.r == high ? d.z - d.y : rgb.g == high ? 1.0 / 3.0 + d.x - d.z : 2.0 / 3.0 + d.y - d.x);
    }

    let red = frac(hue + 0.125) * 12.0;
    let at = hue * 12.0;
    float band[6];
    band[0] = min(red, 1.0) * saturate(3.0 - red);
    band[1] = saturate(at - 0.5) * saturate(3.5 - at);
    band[2] = saturate(at - 2.5) * saturate(5.5 - at);
    band[3] = saturate(at - 4.5) * saturate(7.5 - at);
    band[4] = saturate(at - 6.5) * saturate(9.5 - at);
    band[5] = saturate(at - 8.5) * saturate(11.5 - at);
    float h = frac(hue + draw.tint[0].x);
    float s = saturation * (1.0 + draw.tint[0].y);
    let v = high * (1.0 + draw.tint[0].z);
    [unroll]
    for (int i = 0; i < 6; ++i)
    {
        h = frac(h + draw.tint[1 + i / 3][i % 3] * band[i]);
        s += s * draw.tint[3 + i / 3][i % 3] * band[i];
    }

    float3 c = float3(v, v, v);
    if (s != 0.0)
    {
        let sector = floor(h * 6.0);
        let f = h * 6.0 - sector;
        let p = v * (1.0 - s);
        let q = v * (1.0 - s * f);
        let u = v * (1.0 - s * (1.0 - f));
        if (sector == 0.0)
            c = float3(v, u, p);
        else if (sector == 1.0)
            c = float3(q, v, p);
        else if (sector == 2.0)
            c = float3(p, v, u);
        else if (sector == 3.0)
            c = float3(p, q, v);
        else if (sector == 4.0)
            c = float3(u, p, v);
        else
            c = float3(v, p, q);
    }
    c = pow(saturate(c), draw.tint[0].w);
    c = lerp(c, c * draw.tint[5].rgb, draw.tint[5].w);
    let mask = texMask.Sample(sampWrap, uv).rgb;
    return lerp(rgb, c, min(mask.r + mask.g + mask.b, 1.0));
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
    if (draw.params4.x != 0.0)
        albedo.rgb = D2rItemColour(albedo.rgb, input.uv);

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

    let keyShadow = D2rKeyShadow(input.worldPos, n);
    float3 color = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < 3; ++i)
    {
        let l = (i == 0) ? pass.keyDir.xyz : (i == 1) ? pass.fillDir.xyz : pass.backDir.xyz;
        let radiance = (i == 0) ? pass.keyColor.rgb * keyShadow : (i == 1) ? pass.fillColor.rgb : pass.backColor.rgb;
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

    // The effects' lights, with ps_models_p's falloff: a window over the range,
    // (1 - (d / range)^e)^2, over one plus the distance squared in metres (the
    // game counts it in feet).
    let effectLights = min(int(pass.effectLightInfo.x), 16);
    for (int i = 0; i < effectLights; ++i)
    {
        let toLight = pass.effectLightPos[i].xyz - input.worldPos;
        let d2 = dot(toLight, toLight);
        let d = sqrt(d2);
        let range = pass.effectLightPos[i].w;
        if (d >= range || d <= 1e-5)
            continue;
        let l = toLight / d;
        let ndotl = saturate(dot(n, l));
        if (ndotl <= 0.0)
            continue;
        var window = max(1.0 - pow(d / range, pass.effectLightColor[i].w), 0.0);
        window *= window;
        let falloff = window / (1.0 + d2 * pass.effectLightFalloff[i].x);
        let h = normalize(l + v);
        let f = D2rFresnel(f0, saturate(dot(v, h)));
        let spec = D2rGgx(saturate(dot(n, h)), alpha) * D2rVisibility(ndotl, ndotv, alpha) * f;
        let diffuse = (1.0 - f) * diffuseColor * ao / kPi;
        color += (diffuse + spec) * pass.effectLightColor[i].rgb * (ndotl * falloff);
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

// ---- Hair ---------------------------------------------------------------------
//
// `ps_hair_p` (ALPHA_THRESHOLD, data/hd/shaders/ps_hair_p.bin): no ambient and
// no cubemap; each light looks up the material's table (d2r_hair_table.h) by
// the azimuth between light and eye about the strand and their longitudinal
// angles, at a mip deeper toward the root. Strands run along the flow map. The
// game weighs the strand axes by the surface axes' components in its world
// (Maya's, Y up) rather than the other way round, so the frame is built there.

[[vk::binding(WF_PS_BIND_OFFSET + 13, 1)]] Texture2D texHairHrt : register(t13);
[[vk::binding(WF_PS_BIND_OFFSET + 14, 1)]] Texture2D texHairFlow : register(t14);
// The 64^3 table as 64 layers; layer z holds slice z of each mip.
[[vk::binding(WF_PS_BIND_OFFSET + 15, 1)]] Texture2DArray texHairTable : register(t15);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 2)]] SamplerState sampHairTable : register(s2);

float3 D2rGameAxes(float3 v)
{
    return float3(v.y, v.z, v.x);
}

// The game's arccosine: the cubic fit times sqrt(1 - |x|), mirrored below 0.
float D2rAcos(float x)
{
    let a = abs(x);
    let r = (((-0.0187293 * a + 0.0742610) * a - 0.2121144) * a + 1.5707288) * sqrt(max(1.0 - a, 0.0));
    return x < 0.0 ? kPi - r : r;
}

// normalize(), but a strand seen end-on stays finite.
float2 D2rUnit2(float2 v)
{
    return v * rsqrt(max(dot(v, v), 1e-12));
}

// One mip of the volume: bilinear within a layer, linear across two, wrapping.
float4 D2rHairTableMip(float3 uvw, float mip)
{
    let n = 64.0 / exp2(mip);
    let t = uvw.z * n - 0.5;
    let lower = floor(t);
    let k0 = lower - n * floor(lower / n);
    let k1 = k0 + 1.0 >= n ? 0.0 : k0 + 1.0;
    let a = texHairTable.SampleLevel(sampHairTable, float3(uvw.xy, k0), mip);
    let b = texHairTable.SampleLevel(sampHairTable, float3(uvw.xy, k1), mip);
    return lerp(a, b, t - lower);
}

float4 D2rHairTableSample(float3 uvw, float lod)
{
    let l = clamp(lod, 0.0, 5.0);
    let m0 = floor(l);
    let m1 = min(m0 + 1.0, 5.0);
    return lerp(D2rHairTableMip(uvw, m0), D2rHairTableMip(uvw, m1), l - m0);
}

struct D2rHairPixel
{
    float3 fx; // the game's strand frame, in its axes
    float3 fy;
    float3 fz;
    float2 eyeXz;  // the eye ray about the strand, its azimuth part normalised
    float thetaV;
    float lod;
    float3 albedo;
    float3 toEye;  // the renderer's axes
}

// A light's table entry, Diffuse and Specular applied; @p l points to it.
float4 D2rHairLobes(D2rHairPixel h, float3 l)
{
    let lg = D2rGameAxes(l);
    let ls = normalize(float3(dot(lg, h.fx), dot(lg, h.fy), dot(lg, h.fz)));
    let phi = D2rAcos(dot(h.eyeXz, D2rUnit2(ls.xz)));
    let thetaL = kPi * 0.5 - D2rAcos(ls.y);
    let uvw = float3(phi / kPi, h.thetaV / kPi + 0.5, thetaL / kPi + 0.5);
    return D2rHairTableSample(uvw, h.lod) * float4(draw.params2.www, draw.params3.x);
}

// What a light adds: the table's colour lobes on the albedo, its white lobe
// facing the eye. @p wrap scales the colour lobes (the point lights' and the
// light grid's half-wrapped N.L; 1 for the directional ones).
float3 D2rHairLight(D2rHairPixel h, float3 l, float3 radiance, float wrap)
{
    let s = D2rHairLobes(h, l);
    return radiance * (s.rgb * wrap * h.albedo + s.a * saturate(dot(l, h.toEye)));
}

float D2rHairWrap(D2rHairPixel h, float3 l)
{
    return saturate(dot(h.fz, D2rGameAxes(l))) * 0.85 + 0.15;
}

D2rShade ShadeD2rHair(PSInput input)
{
    float4 albedo = float4(1.0, 1.0, 1.0, 1.0);
    if (draw.params1.x != 0.0)
        albedo = texAlbedo.Sample(sampWrap, input.uv);
    // The cut keeps what reaches the threshold; the blended twin (ALPHA_BLEND)
    // what does not, at twice its alpha.
    let fringe = draw.params3.w != 0.0;
    if (fringe ? (albedo.a >= draw.params0.x || albedo.a <= 0.0) : albedo.a < draw.params0.x)
        discard;
    if (draw.params4.x != 0.0)
        albedo.rgb = D2rItemColour(albedo.rgb, input.uv);
    // Unbound maps read as a strand along the card at its tip, fully lit.
    float4 hrt = float4(1.0, 0.0, 0.0, 1.0);
    if (draw.params3.y != 0.0)
        hrt = texHairHrt.Sample(sampWrap, input.uv);
    float3 flow = float3(0.0, 1.0, 0.0);
    if (draw.params3.z != 0.0)
        flow = normalize(texHairFlow.Sample(sampWrap, input.uv).xyz * 2.0 - 1.0);

    let e0 = normalize(float3(flow.y, -flow.x, 0.0));
    let e2 = normalize(cross(e0, flow));
    let n = normalize(D2rGameAxes(input.normalWS));
    let t = normalize(D2rGameAxes(input.tangentWS.xyz));
    let b = input.tangentWS.w * cross(t, n);

    D2rHairPixel h;
    h.fx = e0 * t.x + flow * t.y + e2 * t.z;
    h.fy = e0 * b.x + flow * b.y + e2 * b.z;
    h.fz = e0 * n.x + flow * n.y + e2 * n.z;
    h.toEye = normalize(pass.cameraPosWS.xyz - input.worldPos);
    let ray = -D2rGameAxes(h.toEye);
    let vs = normalize(float3(dot(ray, h.fx), dot(ray, h.fy), dot(ray, h.fz)));
    h.eyeXz = D2rUnit2(vs.xz);
    h.thetaV = kPi * 0.5 - D2rAcos(vs.y);
    // HRT: x height, y root.
    h.lod = (1.0 - hrt.y * draw.params2.x) * (1.0 + draw.params2.y * (hrt.x - 1.0)) * draw.params2.z;
    h.albedo = albedo.rgb;

    // Pushed along the strand frame's normal, back in the renderer's axes.
    let keyShadow = D2rKeyShadow(input.worldPos, float3(h.fz.z, h.fz.x, h.fz.y));
    float3 color = D2rHairLight(h, pass.keyDir.xyz, pass.keyColor.rgb * keyShadow, 1.0);
    color += D2rHairLight(h, pass.fillDir.xyz, pass.fillColor.rgb, 1.0);
    color += D2rHairLight(h, pass.backDir.xyz, pass.backColor.rgb, 1.0);

    let effectLights = min(int(pass.effectLightInfo.x), 16);
    for (int i = 0; i < effectLights; ++i)
    {
        let toLight = pass.effectLightPos[i].xyz - input.worldPos;
        let d2 = dot(toLight, toLight);
        let d = sqrt(d2);
        let range = pass.effectLightPos[i].w;
        if (d >= range || d <= 1e-5)
            continue;
        let l = toLight / d;
        var window = max(1.0 - pow(d / range, pass.effectLightColor[i].w), 0.0);
        window *= window;
        let falloff = window / (1.0 + d2 * pass.effectLightFalloff[i].x);
        color += D2rHairLight(h, l, pass.effectLightColor[i].rgb * falloff, D2rHairWrap(h, l));
    }

    // The light grid's stand-in: the sky, from above, lit as the grid's light.
    let up = float3(0.0, 0.0, 1.0);
    color += D2rHairLight(h, up, pass.skyColor.rgb, D2rHairWrap(h, up));
    // Where HRT's alpha falls short of 1 the game adds the albedo unlit.
    color += (1.0 - hrt.a) * albedo.rgb;

    D2rShade s;
    // .y carries a fade; the cut is otherwise opaque.
    let fade = draw.params1.w != 0.0 ? draw.params0.y : 1.0;
    s.color = float4(color, saturate((fringe ? 2.0 * albedo.a : 1.0) * fade));
    s.normalWS = normalize(input.normalWS);
    return s;
}

[shader("fragment")]
float4 psD2rHair(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    return ShadeD2rHair(input).color;
}

[shader("fragment")]
MrtOut psD2rHairMrt(PSInput input, bool isFront : SV_IsFrontFace)
{
    let s = ShadeD2rHair(input);
    MrtOut o;
    o.color = s.color;
    o.linearDepth = dot(input.worldPos, pass.depthAxis.xyz) + pass.depthAxis.w;
    let nv = mul(float4(s.normalWS, 0.0), pass.view).xyz;
    var nVS = normalize(float3(nv.xy, dot(s.normalWS, pass.depthAxis.xyz)));
    if (nVS.z > 0.0)
        nVS = -nVS;
    o.normal = float4(nVS * 0.5 + 0.5, 0.0);
    return o;
}

// A key-light shadow caster: depth only, cut where the surface's alpha test
// cuts (`ps_alpha_threshold_shadows_p`; `ps_hair_shadows_p` at the hair's half).
[shader("fragment")]
void psD2rShadowCaster(PSInput input, bool isFront : SV_IsFrontFace)
{
    let a = texAlbedo.Sample(sampWrap, input.uv).a;
    if (draw.params0.x > 0.0 && draw.params1.x != 0.0 && a < draw.params0.x)
        discard;
}

// ---- An object effect's tracked mesh ----------------------------------------
//
// D2R's ModelInstanceTracking: an effect's Mesh renderer draws the model the
// effect is the object effect of (Tyrael's wings) with the effect's material,
// `Diablo_Uber_Mesh.pkma`, from its first particle's inputs. The same program
// as d2r_fx.slang's billboards at the mesh's own UVs, plus the mesh's fresnel,
// read from `ps_popcorn_uber_mesh_p.bin` (permutation 1167): the gradient at
// (1 - n.v, cursor), its red decoded from sRGB, combined with the value and the
// alpha by Fresnel.BlendOp where ApplyToColor / ApplyToAlpha say.

struct D2rFxMeshData
{
    float4 baseST;
    float4 blendST;
    float4 bmaskST;
    float4 amaskST;
    float4 contrib;    // base, blend, blend distortion, mask distortion
    float4 distBST;
    float4 distMST;
    float4 cursors;    // alpha remap .xy, gradient .zw
    float4 dissolveST;
    float4 color;      // linear rgb, alpha times the fade
    float4 misc;       // .x exposure, .y fresnel cursor, .z mip bias, .w opaque cutoff
    int4 modes;        // .x output mode, .y BlendOp, .z BlendMask.MaskOp, .w AlphaMask.MaskOp
    int4 maskFlags;    // .x AlphaOnly, .z BlendMask.Invert, .w AlphaMask.Invert
    int4 features;     // .x blend, .y blend mask, .z UV distortion, .w alpha remap
    int4 features2;    // .x dissolve, .y gradient, .z fresnel, .w diffuse (rgba base)
    int4 fresnel;      // .x Fresnel.BlendOp, .y to colour, .z to alpha, .w double-sided
    float4 displaceST; // VertexDisplacement.DisplacementUVScaleAndOffset
    float4 displace;   // .x the push in the mesh's units, .y on
}

[[vk::binding(3, 0)]] ConstantBuffer<D2rFxMeshData> fx : register(b3);
// t3 is one map to this program and another to the model's.
#define fxBase texMask
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D fxBlend : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D fxBlendMask : register(t5);
[[vk::binding(WF_PS_BIND_OFFSET + 6, 1)]] Texture2D fxAlphaMask : register(t6);
[[vk::binding(WF_PS_BIND_OFFSET + 7, 1)]] Texture2D fxDistortBlend : register(t7);
[[vk::binding(WF_PS_BIND_OFFSET + 8, 1)]] Texture2D fxDistortMask : register(t8);
[[vk::binding(WF_PS_BIND_OFFSET + 9, 1)]] Texture2D fxAlphaRemap : register(t9);
[[vk::binding(WF_PS_BIND_OFFSET + 10, 1)]] Texture2D fxGradient : register(t10);
[[vk::binding(WF_PS_BIND_OFFSET + 12, 1)]] Texture2D fxFresnel : register(t12);
// The vertex stage's displacement map, read texel by texel (no sampler there).
[[vk::binding(11, 1)]] Texture2D fxDisplace : register(t11);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState sampClamp : register(s1);

float FxCombine(int op, float a, float b)
{
    if (op == 1)
        return a + b;
    if (op == 2)
        return min(a, max(a - b, 0.0));
    if (op == 3)
        return a + a * b;
    return a * b;
}

float3 FxSrgbToLinear(float3 c)
{
    return select(c < 0.04045, c * 0.0773993808, pow(abs(c + 0.055) * 0.947867299, 2.4));
}

[shader("fragment")]
float4 psD2rFxMesh(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    let uv = input.uv;
    let bias = fx.misc.z;
    float2 uvBase = uv;
    float2 uvMask = uv;
    if (fx.features.z != 0)
    {
        let d1 = fxDistortBlend.Sample(sampWrap, uv * fx.distBST.xy + fx.distBST.zw).xy * 2.0 - 1.0;
        let d2 = fxDistortMask.Sample(sampWrap, uv * fx.distMST.xy + fx.distMST.zw).xy * 2.0 - 1.0;
        uvBase = clamp(d1 * fx.contrib.z + uv, 0.0, 0.99);
        uvMask = clamp(d2 * fx.contrib.w + uv, 0.0, 0.99);
    }

    float value;
    float alpha;
    float3 rgb;
    if (fx.features2.w != 0)
    {
        let c = fxBase.SampleBias(sampWrap, uvBase * fx.baseST.xy + fx.baseST.zw, bias);
        rgb = c.rgb;
        value = 1.0;
        alpha = c.a;
    }
    else
    {
        value = fxBase.SampleBias(sampWrap, uvBase * fx.baseST.xy + fx.baseST.zw, bias).x * fx.contrib.x;
        if (fx.features.x != 0)
        {
            let b = fxBlend.SampleBias(sampWrap, uvBase * fx.blendST.xy + fx.blendST.zw, bias).x * fx.contrib.y;
            value = FxCombine(fx.modes.y, value, b);
        }
        float am = fxAlphaMask.SampleBias(sampWrap, uvMask * fx.amaskST.xy + fx.amaskST.zw, bias).x;
        if (fx.maskFlags.w != 0)
            am = 1.0 - am;
        if (fx.features.y != 0)
        {
            float bm = fxBlendMask.SampleBias(sampWrap, uvMask * fx.bmaskST.xy + fx.bmaskST.zw, bias).x;
            if (fx.maskFlags.z != 0)
                bm = 1.0 - bm;
            value = FxCombine(fx.modes.z, value, bm);
        }
        alpha = fx.maskFlags.x != 0 ? am : FxCombine(fx.modes.w, value, am);

        if (fx.features.w != 0)
        {
            if (fx.features2.x != 0)
            {
                let d = fxAlphaRemap.SampleBias(sampWrap, uvMask * fx.dissolveST.xy + fx.dissolveST.zw, bias).x;
                let f = saturate(d - fx.cursors.x);
                value = saturate(value * f);
                alpha = saturate(alpha * f);
            }
            else
            {
                alpha = fxAlphaRemap.Sample(sampClamp, float2(alpha + fx.cursors.x, fx.cursors.y)).x;
            }
        }

        if (fx.features2.z != 0)
        {
            let n = normalize(input.normalWS);
            let v = normalize(pass.cameraPosWS.xyz - input.worldPos);
            float ndv = dot(n, v);
            if (fx.fresnel.w != 0 || !isFront)
                ndv = abs(ndv);
            let g = fxFresnel.Sample(sampClamp, float2(1.0 - saturate(ndv), fx.misc.y));
            let f = float2(FxSrgbToLinear(g.xxx).x, g.w);
            let va = float2(value, alpha);
            float2 c = va * f;
            if (fx.fresnel.x == 1)
                c = va + f;
            else if (fx.fresnel.x == 2)
                c = va - f;
            else if (fx.fresnel.x == 3)
                c = va * f + va;
            value = max(fx.fresnel.y != 0 ? c.x : value, 0.0);
            alpha = max(fx.fresnel.z != 0 ? c.y : alpha, 0.0);
        }

        rgb = float3(value, value, value);
        if (fx.features2.y != 0)
            rgb = FxSrgbToLinear(fxGradient.Sample(sampClamp, float2(value + fx.cursors.z, fx.cursors.w)).rgb);
    }

    alpha *= fx.color.a;
    rgb *= fx.color.rgb * fx.misc.x;
    switch (fx.modes.x)
    {
    case 0:
        return float4(rgb, 0.0);
    case 1:
        return float4(rgb * alpha, 0.0);
    case 2:
        return float4(rgb, alpha);
    case 3:
        return float4(rgb * alpha, alpha);
    case 5:
        return float4(lerp(float3(1.0, 1.0, 1.0), rgb, alpha), 1.0);
    default:
        if (alpha < fx.misc.w)
            discard;
        return float4(rgb, 1.0);
    }
}

// A displaced tracked mesh (VertexDisplacement, `vs_popcorn_uber_mesh_v.bin`'s
// VERTEX_DISPLACEMENT): each vertex pushed along its normal by the map's red as
// 2r - 1, at the mesh's UV under the particle's scale and offset, times the
// particle's distance; before the skin, as the game's program pushes it.

int2 FxWrapTexel(int2 c, int2 size)
{
    return ((c % size) + size) % size;
}

float3 FxDisplaced(float3 position, float3 normal, float2 uv)
{
    uint w, h;
    fxDisplace.GetDimensions(w, h);
    let size = int2(int(max(w, 1u)), int(max(h, 1u)));
    let t = (uv * fx.displaceST.xy + fx.displaceST.zw) * float2(size) - 0.5;
    let base = floor(t);
    let f = t - base;
    let c = int2(base);
    let s00 = fxDisplace.Load(int3(FxWrapTexel(c, size), 0)).x;
    let s10 = fxDisplace.Load(int3(FxWrapTexel(c + int2(1, 0), size), 0)).x;
    let s01 = fxDisplace.Load(int3(FxWrapTexel(c + int2(0, 1), size), 0)).x;
    let s11 = fxDisplace.Load(int3(FxWrapTexel(c + int2(1, 1), size), 0)).x;
    let d = lerp(lerp(s00, s10, f.x), lerp(s01, s11, f.x), f.y) * 2.0 - 1.0;
    return position + d * normal * fx.displace.x;
}

[shader("vertex")]
PSInput vsD2rFxTracked(VSInputRigid input)
{
    let pos = FxDisplaced(input.position, input.normal, input.uv);
    return D2rVertex(pos, input.normal, input.tangent.xyz, input.tangent.w, input.uv);
}

[shader("vertex")]
PSInput vsD2rFxTrackedSkinned(VSInput input)
{
    return D2rSkinnedVertex(input, FxDisplaced(input.position, input.normal, input.uv));
}
