// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: one PBR over the game's maps.
//
// The shader half of OwStandardShading. Not the game's programs, which it
// compiles one per material: the viewer's own shading of what the maps say,
// measured over the install (specs/OVERWATCH_PLAN.md §3.5):
//
//   base colour  sRGB; a `basecolor` texture's alpha is occlusion, unless the
//                material has a map of its own for that.
//   normal       two channels, the point's stereographic projection. A third,
//                where a texture has one, flattens it.
//   packed       red is a reflectance: up to a half a dielectric's, a half
//                being 3.5%, and from there to one how metallic the surface is.
//                Green is glossiness.
//   occlusion    one channel, on the UV set the material names.
//   emission     a mask over the base colour, in gamma 2.2, or a colour, times
//                a constant; on the UV set the material names.
//
// The light is the game's sums over those: a sun that is not divided by pi, a
// GGX highlight, what the surroundings give and reflect, light spreading in
// skin by a lookup, and two highlights along a strand of hair. The surroundings
// are one of the game's own maps, read from the install (io/ow/ow_environment.h).
//
// An engine shader for the reason every product shading is one: a BLS program
// needs a `.bls` bundle, and producing one needs WDX_BUILD_WC3_SHADERS.
// ============================================================================

import debug_view;

static const float kPi = 3.14159265;

// OwSurfaceDesc::Kind.
static const int kKindHair = 1;
static const int kKindEye = 2;
static const int kKindGlass = 3;
static const int kKindShell = 4;
static const int kKindSkin = 5;

struct OwPassData
{
    float4x4 view;
    float4x4 projection;
    float4 cameraPosWS;
    // The left-handed view's forward axis and offset: linear depth for the
    // G-buffer, as GTAO rebuilds positions in.
    float4 depthAxis;
    float4 keyDir; // .xyz toward the light
    float4 keyColor;
    float4 backDir;
    float4 backColor;
    // .x the cube is bound, .y its mip for a fully rough surface, .z the mean
    // luminance around
    float4 surroundings;
    float4 irradiance[9]; // OwEnvironment::Irradiance
    // World to the key light's clip space (row vectors, depth 0..1); .x on,
    // .y a texel in UV, .z the normal offset.
    float4x4 shadowMatrix;
    float4 shadowParams;
}

struct OwDrawData
{
    float4x4 world;
    // Bound: .x base colour, .y normal, .z packed, .w occlusion (its UV set,
    // the first being 1)
    float4 maps0;
    // .x emission (0 none, 1 a mask, 2 a colour), .y its scale,
    // .z the opacity (0 none, the UV set of its map, or for the base colour's
    // alpha its UV set below 0),
    // .w base colour's alpha is occlusion (the UV set to read it on)
    float4 maps1;
    // .x what is left out: under this opacity, or from its negative on (0 =
    // nothing), .y the draw's own opacity, .z blended, .w kind
    float4 alpha;
    // .xy UV scale, .z glass reflectance, .w the emission's UV set
    float4 values;
    // The maps only the kind has, bound: .xyz. Skin: .w its bend is in the
    // second colour. Hair: .w dyed, 1 with the first dye, 2 by the mask.
    float4 extra;
    // Standard  [0], [1] a rim tint and its exponent, 0 for none
    // Hair      [0] the highlights' widths and shifts; [1] .x the surroundings
    //           reflected, .y their falloff, .z the noise's shift; [2], [3] the
    //           highlights' colours; [4] the scatter's colour and its wrap
    float4 kindValues[5];
    // Hair's three dyes, a row each (OwHairDesc::Dye): the ramps' offsets up to
    // the kink and over it, their slopes, the highlights' colours, the scatter,
    // the weights.
    float4 dyes[24];
    float4 dyeKinks;
}

struct OwBoneData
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

[[vk::binding(0, 0)]] ConstantBuffer<OwPassData> pass : register(b0);
[[vk::binding(1, 0)]] ConstantBuffer<OwDrawData> draw : register(b1);
// Vertex stage only; the rigid entry never references it.
[[vk::binding(2, 0)]] ConstantBuffer<OwBoneData> bones : register(b2);
// The debug entry only (DEBUG_VIEW_DESIGN.md).
[[vk::binding(3, 0)]] ConstantBuffer<DebugViewData> debugView : register(b3);

[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D texBase : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D texNormal : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D texPacked : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D texOcclusion : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D texEmission : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D texOpacity : register(t5);
// OwSurfaceDesc::extra.
[[vk::binding(WF_PS_BIND_OFFSET + 6, 1)]] Texture2D texExtra0 : register(t6);
[[vk::binding(WF_PS_BIND_OFFSET + 7, 1)]] Texture2D texExtra1 : register(t7);
[[vk::binding(WF_PS_BIND_OFFSET + 8, 1)]] Texture2D texExtra2 : register(t8);
[[vk::binding(WF_PS_BIND_OFFSET + 9, 1)]] TextureCube texSurroundings : register(t9);
[[vk::binding(WF_PS_BIND_OFFSET + 11, 1)]] DepthTexture2DArray texShadow : register(t11);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState sampWrap : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState sampClamp : register(s1);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 2)]] SamplerComparisonState sampShadow : register(s3);

// ---- Vertex side -----------------------------------------------------------
//
// The adapter's record (DescribeOwVertex), already in the renderer's space.
// Weights and indices ride the separate BoneVertex stream at input slot 1.

struct VSInputRigid
{
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float2 uv       : TEXCOORD0;
    float4 tangent  : TANGENT; // .w the bitangent sign
    // The second and third sets. Slang writes a numbered input as TEXCOORD10 in
    // DXBC, which no input layout matches, so the name carries no number.
    float4 moreUvs  : UVMORE;
}

struct VSInput
{
    float3 position    : POSITION;
    float3 normal      : NORMAL;
    float2 uv          : TEXCOORD0;
    float4 tangent     : TANGENT;
    float4 moreUvs     : UVMORE;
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
    float4 moreUvs   : TEXCOORD4;
}

// Plain values rather than a VSInput, and OwClipPosition beside it: the mesh
// overlay (ow_overlay.slang) positions through the same two.
void OwSkinBasis(float3 position, float3 normal, float3 tangent, float4 boneWeights, uint4 boneIndices,
                 out float3 pos, out float3 nrm, out float3 tan)
{
    pos = float3(0.0, 0.0, 0.0);
    nrm = float3(0.0, 0.0, 0.0);
    tan = float3(0.0, 0.0, 0.0);
    let p = float4(position, 1.0);
    let n = float4(normal, 0.0);
    let t = float4(tangent, 0.0);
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
        tan += w * float3(dot(t, r0), dot(t, r1), dot(t, r2));
    }
}

float4 OwClipPosition(float3 pos, out float4 worldPos)
{
    worldPos = mul(float4(pos, 1.0), draw.world);
    return mul(mul(worldPos, pass.view), pass.projection);
}

PSInput OwVertex(float3 pos, float3 nrm, float3 tan, float tanSign, float2 uv, float4 moreUvs)
{
    PSInput o;
    float4 worldPos;
    o.position = OwClipPosition(pos, worldPos);
    o.worldPos = worldPos.xyz;
    // A rotation, a translation and a uniform scale: no inverse transpose.
    o.normalWS = mul(float4(nrm, 0.0), draw.world).xyz;
    o.tangentWS = float4(mul(float4(tan, 0.0), draw.world).xyz, tanSign);
    o.uv = uv * draw.values.xy;
    o.moreUvs = moreUvs;
    return o;
}

[shader("vertex")]
PSInput vsOwStandard(VSInputRigid input)
{
    return OwVertex(input.position, input.normal, input.tangent.xyz, input.tangent.w, input.uv, input.moreUvs);
}

[shader("vertex")]
PSInput vsOwStandardSkinned(VSInput input)
{
    float3 pos, nrm, tan;
    OwSkinBasis(input.position, input.normal, input.tangent.xyz, input.boneWeights, input.boneIndices, pos,
                nrm, tan);
    return OwVertex(pos, nrm, tan, input.tangent.w, input.uv, input.moreUvs);
}

// ---- The material -------------------------------------------------------------

struct OwMaterial
{
    float3 base;
    float3 normal;
    float3 vertexNormal;
    float3 f0;
    float strength; // Of the highlight; under a half of the usual reflectance it fades.
    float metal;
    float gloss;
    float occlusion;
    float3 emission;
    float opacity;
    float bend; // Skin's.
    // Hair's.
    float3 strand;
    float shift;
    float3 highlight0;
    float3 highlight1;
    float4 scatter;
}

float2 OwUvSet(PSInput input, float set)
{
    return set >= 3.0 ? input.moreUvs.zw : set >= 2.0 ? input.moreUvs.xy : input.uv;
}

float OwOpacity(PSInput input, float baseAlpha)
{
    float a = 1.0;
    if (draw.maps1.z > 0.0)
        a = texOpacity.Sample(sampWrap, OwUvSet(input, draw.maps1.z)).r;
    else if (draw.maps1.z < -1.0)
        a = texBase.Sample(sampWrap, OwUvSet(input, -draw.maps1.z)).a;
    else if (draw.maps1.z < 0.0)
        a = baseAlpha;
    return a;
}

void OwCut(float opacity)
{
    let at = draw.alpha.x;
    if (at > 0.0 ? opacity < at : at < 0.0 && opacity >= -at)
        discard;
}

float3 OwToEye(float3 worldPos)
{
    return normalize(pass.cameraPosWS.xyz - worldPos);
}

float3 OwDyeRamp(int dye, float grey)
{
    let over = grey > draw.dyeKinks[dye] ? 3 : 0;
    let offset = draw.dyes[over + dye];
    let slope = draw.dyes[6 + over + dye];
    return saturate(grey * slope.w + offset.w) * slope.xyz + offset.xyz;
}

void OwDye(float2 uv, inout OwMaterial m)
{
    let grey = m.base.g;
    if (draw.extra.w == 1.0)
    {
        m.base = OwDyeRamp(0, grey);
        return;
    }
    let mask = texExtra2.Sample(sampWrap, uv).rgb;
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        let w = draw.dyes[21 + i] * mask[i];
        m.base = lerp(m.base, OwDyeRamp(i, grey), mask[i]);
        m.highlight0 = lerp(m.highlight0, draw.dyes[12 + i].rgb, w.x);
        m.highlight1 = lerp(m.highlight1, draw.dyes[15 + i].rgb, w.y);
        m.scatter = lerp(m.scatter, draw.dyes[18 + i], w.zzzw);
    }
}

OwMaterial OwReadMaterial(PSInput input, bool isFront)
{
    let kind = int(draw.alpha.w);
    OwMaterial m = {};
    // Sampled ahead of any branch on a sampled value: Dawn wants derivatives
    // under uniform control flow.
    float4 base = float4(0.5, 0.5, 0.5, 1.0);
    if (draw.maps0.x != 0.0)
        base = texBase.Sample(sampWrap, input.uv);
    else if (draw.maps1.x == 2.0)
        base = float4(0.0, 0.0, 0.0, 1.0); // Nothing but light.
    float4 packed = float4(0.5, 0.3, 0.3, 0.0);
    if (draw.maps0.z != 0.0)
        packed = texPacked.Sample(sampWrap, input.uv);
    m.occlusion = 1.0;
    if (draw.maps0.w != 0.0)
        m.occlusion = texOcclusion.Sample(sampWrap, OwUvSet(input, draw.maps0.w)).r;
    else if (draw.maps1.w != 0.0)
        m.occlusion = texBase.Sample(sampWrap, OwUvSet(input, draw.maps1.w)).a;
    m.emission = float3(0.0, 0.0, 0.0);
    if (draw.maps1.x != 0.0)
    {
        let e = texEmission.Sample(sampWrap, OwUvSet(input, draw.values.w)).rgb;
        m.emission = (draw.maps1.x == 1.0 ? base.rgb * pow(max(e.r, 1e-5), 2.2) : e) * draw.maps1.y;
    }
    m.opacity = OwOpacity(input, base.a);

    // A back face is lit as its front would be.
    float3 n = normalize(input.normalWS);
    if (!isFront)
        n = -n;
    m.vertexNormal = n;
    let t = normalize(input.tangentWS.xyz);
    let b = input.tangentWS.w * cross(n, t);
    if (draw.maps0.y != 0.0)
    {
        let s = texNormal.Sample(sampWrap, input.uv).rgb;
        let xy = (s.rg - 128.0 / 255.0) * 2.0 / (1.0 + 31.875 * s.b);
        let z = 2.0 / (1.0 + dot(xy, xy));
        n = normalize(xy.x * z * t + xy.y * z * b + (z - 1.0) * n);
    }
    m.normal = n;

    m.base = base.rgb;
    m.metal = saturate(packed.r * 2.0 - 1.0);
    m.metal *= m.metal;
    m.gloss = packed.g;
    if (kind == kKindEye || kind == kKindShell)
        m.gloss = 0.92;
    let v = OwToEye(input.worldPos);
    m.strand = b;
    if (kind == kKindHair)
    {
        m.highlight0 = draw.kindValues[2].rgb;
        m.highlight1 = draw.kindValues[3].rgb;
        m.scatter = draw.kindValues[4];
        if (draw.extra.w != 0.0)
            OwDye(input.uv, m);
        m.base *= m.occlusion;
        m.occlusion = 1.0;
        if (draw.extra.x != 0.0)
        {
            let flow = texExtra0.Sample(sampWrap, input.uv).rg * 2.0 - 1.0;
            m.strand = normalize(flow.x * t + flow.y * b + 1e-5 * b);
        }
        if (draw.extra.y != 0.0)
            m.shift = draw.kindValues[1].z * (texExtra1.Sample(sampWrap, input.uv).r - 0.5);
        // Off the strand itself, not the card it is drawn on.
        m.normal = normalize(m.normal - dot(m.normal, m.strand) * m.strand);
    }
    else if (kind == kKindSkin)
    {
        float3 more = float3(0.0, 0.0, 0.0);
        if (draw.extra.x != 0.0)
            more = texExtra0.Sample(sampWrap, input.uv).rgb;
        m.base += more;
        if (draw.extra.w != 0.0)
            m.bend = saturate(more.r * 3.0);
        else if (draw.extra.y != 0.0)
            m.bend = texExtra1.Sample(sampWrap, input.uv).r;
    }
    else if (draw.extra.x != 0.0)
    {
        let mask = texExtra0.Sample(sampWrap, input.uv).rg;
        let facing = saturate(dot(m.normal, v));
        [unroll]
        for (int i = 0; i < 2; ++i)
        {
            let rim = draw.kindValues[i];
            if (rim.w > 0.0)
                m.base = lerp(m.base, rim.rgb, saturate(1.0 - pow(facing, rim.w * m.gloss)) * mask[i]);
        }
    }
    let dielectric = kind == kKindGlass ? draw.values.z : 0.02 + 0.06 * saturate(packed.r - 0.25);
    m.strength = kind == kKindGlass ? 1.0 : saturate(packed.r * 4.0);
    m.f0 = lerp(float3(dielectric, dielectric, dielectric), m.base, m.metal);
    return m;
}

// ---- Light ----------------------------------------------------------------------

// GGX with Schlick's shadowing, times N.L: the game's highlight, with the pi of
// its light left out as in the diffuse.
float OwHighlight(float ndotl, float ndotv, float ndoth, float roughness)
{
    let a = max(roughness * roughness, 0.001);
    let a2 = a * a;
    let d = ndoth * ndoth * (a2 - 1.0) + 1.0;
    let k = (roughness + 1.0) * (roughness + 1.0) * 0.125;
    return 0.25 * a2 * ndotl / max(d * d * (ndotv * (1.0 - k) + k) * (ndotl * (1.0 - k) + k), 1e-7);
}

float3 OwFresnel(float3 f0, float ldoth)
{
    return f0 + (1.0 - f0) * pow(1.0 - ldoth, 5.0);
}

// What a surface reflects of even surroundings, `f0 * x + y`: the split sum as
// a fitted polynomial.
float2 OwEnvironmentTerm(float roughness, float ndotv)
{
    let c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    let c1 = float4(1.0, 0.0425, 1.04, -0.04);
    let r = roughness * c0 + c1;
    let a004 = min(r.x * r.x, exp2(-9.28 * ndotv)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + r.zw;
}

float3 OwIrradiance(float3 n)
{
    let c = pass.irradiance;
    return max(c[0].rgb + c[1].rgb * n.y + c[2].rgb * n.z + c[3].rgb * n.x + c[4].rgb * (n.x * n.y) +
                   c[5].rgb * (n.y * n.z) + c[6].rgb * (3.0 * n.z * n.z - 1.0) + c[7].rgb * (n.x * n.z) +
                   c[8].rgb * (n.x * n.x - n.y * n.y),
               0.0);
}

float OwLuminance(float3 c)
{
    return dot(c, float3(0.299, 0.587, 0.114));
}

// What comes from a direction, blurred for the roughness and scaled by how much
// light reaches the place, @p gathered. The renderer's space into the game's,
// whose cubes are looked up with Z negated.
float3 OwReflected(float3 dir, float roughness, float gathered)
{
    let share = clamp(gathered / max(pass.surroundings.z, 1e-4), 0.1, 1.0);
    if (pass.surroundings.x == 0.0)
        return OwIrradiance(dir) * share;
    let mip = saturate((roughness - 0.015) * 1.01523) * pass.surroundings.y;
    return texSurroundings.SampleLevel(sampClamp, float3(dir.y, dir.z, -dir.x), mip).rgb * share;
}

float OwKeyShadow(float3 worldPos, float3 n)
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
    for (int y = -1; y <= 1; ++y)
        [unroll]
        for (int x = -1; x <= 1; ++x)
            sum += texShadow.SampleCmpLevelZero(
                sampShadow, float3(uv + float2(x, y) * (1.5 * pass.shadowParams.y), 0.0), depth);
    return sum / 9.0;
}

struct OwLit
{
    float3 diffuse;
    float3 specular;
}

// One of a strand's two highlights: a ring around it, @p width wide, leaning
// along it by @p shift.
float OwStrandHighlight(OwMaterial m, float3 h, float width, float shift)
{
    let leaned = normalize(m.strand + shift * m.normal);
    let across = dot(cross(m.strand, m.normal), h);
    let away = saturate(dot(m.normal, h));
    let along = dot(leaned, h) / max(width, 0.01);
    let q = across * across + away * away + along * along;
    return 0.25 / (max(width, 0.01) * max(q * q, 1e-4));
}

void OwLightHair(OwMaterial m, float3 l, float3 v, float3 light, inout OwLit o)
{
    let nl = dot(m.normal, l);
    let h = normalize(l + v);
    let wrap = m.scatter.w;
    o.diffuse += m.base * light * saturate(nl + m.scatter.rgb) * (saturate(nl + wrap) / ((1.0 + wrap) * (1.0 + wrap)));
    let widths = draw.kindValues[0];
    o.specular += (OwStrandHighlight(m, h, widths.x, widths.z + m.shift) * m.highlight0 +
                   OwStrandHighlight(m, h, widths.y, widths.w + m.shift) * m.highlight1) *
                  light * (saturate(nl * 0.5) * saturate(dot(m.normal, v) * 100.0));
}

void OwLightSurface(OwMaterial m, float3 l, float3 v, float roughness, float3 light, float shadow, inout OwLit o)
{
    let nl = dot(m.normal, l);
    let ndotl = saturate(nl);
    let h = normalize(l + v);
    let f = OwFresnel(m.f0, saturate(dot(l, h)));
    let highlight = m.strength * OwHighlight(ndotl, abs(dot(m.normal, v)), saturate(dot(m.normal, h)), roughness);
    float3 through = float3(shadow, shadow, shadow);
    float3 spread = float3(ndotl, ndotl, ndotl);
    if (int(draw.alpha.w) == kKindSkin && draw.extra.z != 0.0)
    {
        // The lookup's upper half is light by its angle, the lower a shadow's
        // edge by its depth; the rows go by the bend and by the angle.
        spread = texExtra2.SampleLevel(sampClamp, float2(nl * 0.5 + 0.5, m.bend * 0.484375), 0.0).rgb;
        let edge = texExtra2.SampleLevel(sampClamp, float2(shadow, (1.0 - ndotl) * 0.40625 + 0.515625), 0.0).rgb;
        through = lerp(through, edge, saturate(m.bend * 10.0));
    }
    o.diffuse += (1.0 - f) * m.base * (1.0 - m.metal) * light * through * spread;
    o.specular += f * light * through * highlight;
}

OwLit OwLight(OwMaterial m, float3 v, float3 worldPos)
{
    let hair = int(draw.alpha.w) == kKindHair;
    let roughness = (1.0 - m.gloss) * 0.985 + 0.015;
    let ndotv = saturate(dot(m.normal, v));
    let keyShadow = OwKeyShadow(worldPos, m.vertexNormal);

    OwLit o;
    o.diffuse = float3(0.0, 0.0, 0.0);
    o.specular = float3(0.0, 0.0, 0.0);
    if (hair)
    {
        OwLightHair(m, pass.keyDir.xyz, v, pass.keyColor.rgb * keyShadow, o);
        OwLightHair(m, pass.backDir.xyz, v, pass.backColor.rgb, o);
    }
    else
    {
        OwLightSurface(m, pass.keyDir.xyz, v, roughness, pass.keyColor.rgb, keyShadow, o);
        OwLightSurface(m, pass.backDir.xyz, v, roughness, pass.backColor.rgb, 1.0, o);
    }

    let gathered = OwIrradiance(m.normal) * m.occlusion;
    let dir = reflect(-v, m.normal);
    if (hair)
    {
        o.diffuse += m.base * gathered;
        let narrowed = pow(max(abs(dot(m.strand, v)), 1e-4), draw.kindValues[1].y) * 0.876 + 0.124;
        o.specular += OwReflected(dir, 0.6, OwLuminance(gathered)) * m.highlight0 * (narrowed * draw.kindValues[1].x);
        return o;
    }
    let env = OwEnvironmentTerm(roughness, ndotv);
    let reflectance = m.f0 * env.x + env.y;
    o.diffuse += m.base * (1.0 - m.metal) * gathered * (1.0 - saturate(reflectance));
    o.specular += OwReflected(dir, roughness, OwLuminance(gathered)) * reflectance;
    return o;
}

// ---- Entries ------------------------------------------------------------------

struct OwShaded
{
    float4 color; // Premultiplied where the draw blends.
    float3 normal;
}

OwShaded OwShade(PSInput input, bool isFront)
{
    let kind = int(draw.alpha.w);
    let m = OwReadMaterial(input, isFront);
    OwCut(m.opacity);
    let v = OwToEye(input.worldPos);
    let lit = OwLight(m, v, input.worldPos);

    OwShaded o;
    o.normal = m.normal;
    let fade = draw.alpha.y;
    if (draw.alpha.z == 0.0)
    {
        o.color = float4(lit.diffuse + lit.specular + m.emission, 1.0);
    }
    else if (kind == kKindShell)
    {
        o.color = float4(lit.specular * fade, 0.0);
    }
    else if (kind == kKindGlass)
    {
        // Seen through less at a grazing angle, where glass reflects more.
        let body = lerp(0.45, 0.85, pow(1.0 - saturate(dot(m.normal, v)), 3.0));
        o.color = float4((lit.diffuse * body + lit.specular + m.emission) * fade, body * fade);
    }
    else
    {
        let a = m.opacity * fade;
        o.color = float4((lit.diffuse + lit.specular + m.emission) * a, a);
    }
    return o;
}

// SV_IsFrontFace on both entries: Vulkan rejects two entry points that disagree
// about the system-value signature.
[shader("fragment")]
float4 psOwStandard(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    return OwShade(input, isFront).color;
}

struct MrtOut
{
    float4 color       : SV_Target0;
    float  linearDepth : SV_Target1; // view-space Z, scene units
    float4 normal      : SV_Target2; // .xyz view normal *0.5+0.5
}

[shader("fragment")]
MrtOut psOwStandardMrt(PSInput input, bool isFront : SV_IsFrontFace)
{
    let s = OwShade(input, isFront);
    MrtOut o;
    o.color = s.color;
    o.linearDepth = dot(input.worldPos, pass.depthAxis.xyz) + pass.depthAxis.w;
    // Camera-facing (z <= 0) is the G-buffer's encoding contract, which GTAO
    // trusts (m3_standard.slang, M3SidecarNormal).
    let nv = mul(float4(s.normal, 0.0), pass.view).xyz;
    var nVS = normalize(float3(nv.xy, dot(s.normal, pass.depthAxis.xyz)));
    if (nVS.z > 0.0)
        nVS = -nVS;
    o.normal = float4(nVS * 0.5 + 0.5, 0.0);
    return o;
}

// A key-light shadow caster: depth only, cut where the colour draw cuts.
[shader("fragment")]
void psOwShadowCaster(PSInput input, bool isFront : SV_IsFrontFace)
{
    let base = texBase.Sample(sampWrap, input.uv);
    OwCut(OwOpacity(input, base.a));
}

[shader("fragment")]
float4 psOwStandardDebug(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    let d = debugView;
    DebugSurface s = DebugSurfaceInit();
    uint w, h;
    texBase.GetDimensions(w, h);
    s.mipLevel = DebugMipLevel(input.uv, float2(w, h));
    var m = OwReadMaterial(input, isFront);
    OwCut(m.opacity);
    s.present = kDbgHasMip | kDbgHasAlbedo | kDbgHasNormal | kDbgHasVertexNormal | kDbgHasRoughness |
                kDbgHasMetalness | kDbgHasMaterialAo | kDbgHasEmissive | kDbgHasLit | kDbgHasUv;
    s.albedo = m.base;
    s.normalWS = m.normal;
    s.vertexNormalWS = m.vertexNormal;
    s.roughness = 1.0 - m.gloss;
    s.metalness = m.metal;
    s.materialAo = m.occlusion;
    s.emissive = m.emission;
    s.opacity = draw.alpha.z != 0.0 ? m.opacity : 1.0;
    s.uv = input.uv;
    switch (DebugLightingOverride(d))
    {
    case 1:
    case 2:
        m.base = DebugOverrideAlbedo(d, m.base);
        m.metal = 0.0;
        m.f0 = float3(0.04, 0.04, 0.04);
        m.strength = 1.0;
        break;
    case 4:
        m.metal = 0.0;
        m.gloss = 0.5;
        m.occlusion = 1.0;
        m.f0 = float3(0.04, 0.04, 0.04);
        m.strength = 1.0;
        break;
    default:
        break;
    }
    let lit = OwLight(m, OwToEye(input.worldPos), input.worldPos);
    s.lit = DebugLightingOverride(d) == 3u ? lit.specular : lit.diffuse + lit.specular;
    return DebugPbr(s, d, input.position.xy);
}
