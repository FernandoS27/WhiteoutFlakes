// ============================================================================
// WhiteoutFlakes Renderer — M3 deferred local lights (M3_SIMPLE_MATERIAL_DESIGN
// §4). One full-screen triangle, a loop over the frame's collected M3 omni
// lights, additively blended onto SceneColor (the PSO carries One/One; this
// shader just returns the contribution, zero where nothing applies).
//
// Reads the sidecar the M3 MRT pass wrote, packed into the 4-attachment
// ceiling: LinearDepth (real view-space Z, 1e5 sky sentinel), Normal (.xyz
// view-space *0.5+0.5, .w = the Blinn exponent) and GBufferDiffuse (the albedo
// and the coloured specular map), both packed by m3_sidecar.slang, plus the
// scene's AO for the lights that ask for it. Unshaded pixels wrote
// zeroed albedo/specular, so they survive this pass untouched — the engine's
// own collapse, not a stencil.
//
// Not SC2's per-light volume quads: a viewer scene has a handful of lights
// and one loop keeps the host side to a CB upload. Everything else follows
// deferredlight.fx, which is the shader this one stands in for: retail's
// squared attenuation, and a highlight tinted by the light's OWN specular
// colour rather than by its diffuse (deferredlight.fx:218-220).
//
// A spot light that casts comes alone, with the shadow map drawn for it
// (deferredlight.fx:145-152): the same soft kernel, turned by the map's own
// texels, and coloured where the light also shines through transparents.
//
// `LITE.decay` is the range, not an exponent (0x10289E000); the host sends it
// as the attenuation end.
// ============================================================================

import m3_sidecar;
import sc2_shadow_kernel;

static const int kM3MaxDeferredLights = 16;

struct M3DeferredLightData
{
    // .xy half the view's width and height at depth 1, .w the depth an
    // orthographic view is measured at, 0 for a perspective one, which is
    // measured at each pixel's own (sc2_unproject.h). .z = light count.
    float4 unproject;
    float4 lightPos[kM3MaxDeferredLights];      // view space; .w = attenuationEnd
    float4 lightColor[kM3MaxDeferredLights];    // .rgb diffuse; .w = attenuationStart
    float4 lightSpecular[kM3MaxDeferredLights]; // .rgb specular colour x multiplier; .w cos hot
    float4 lightSpot[kM3MaxDeferredLights];     // .xyz spot direction (view); .w cos fall, < -1 omni
    float4 lightMore[kM3MaxDeferredLights];     // .x 1 where the AO darkens it (b_iAffectedByAO)
    // The view space to the casting spot's clip space, row vectors.
    float4x4 viewToShadow;
    // .x 1 with a shadow; .y the kernel radius in map UV; .z the map's size in
    // texels; .w 1 with the transparent casters' maps.
    float4 shadow;
    // .x a map texel's width at depth 1, view units; .y the bias toward the
    // light, view units.
    float4 shadowBias;
}

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

// The host binds this on the PIXEL stage, so it takes the shifted binding like
// every other pixel-stage CB (see gtao.slang for the mapping). At binding 0 it
// landed on the vertex slot, and Vulkan/WebGPU/Metal handed the shader an
// empty 256-byte hole instead — only D3D12, where `register(b0)` is the whole
// answer, was ever right.
[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<M3DeferredLightData> cb : register(b0);

[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float>  g_linearDepth : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> g_normalSpec  : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D<float2> g_diffuseSpec : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D<float>  g_ao          : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] DepthTexture2DArray g_shadow : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] DepthTexture2DArray g_throughDepth : register(t5);
[[vk::binding(WF_PS_BIND_OFFSET + 6, 1)]] Texture2D<float4> g_throughColor : register(t6);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState g_sampler : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerComparisonState g_compare : register(s1);

// Past this, LinearDepth still holds its 1e5 clear — no opaque draw landed.
static const float kDepthSentinel = 9.0e4;

struct VsOut
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

[shader("vertex")]
VsOut vsM3DeferredLight(uint vid : SV_VertexID)
{
    // The standard vertex-id full-screen triangle, matching gtao.slang.
    VsOut o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.uv = uv;
    return o;
}

// The shadow of the light alone in this draw, at (map uv, depth), whose
// derivatives came with it.
float3 M3SpotShadow(float3 at, float3 dx, float3 dy)
{
    if (any(at.xy <= 0.0) || any(at.xy >= 1.0) || at.z <= 0.0 || at.z >= 1.0)
        return float3(1.0, 1.0, 1.0);
    let slope = Sc2ShadowSlope(dx, dy);
    let turn = Sc2ShadowTurn(at.xy * cb.shadow.z);
    float sum = 0.0;
    [unroll]
    for (int i = 0; i < kSc2ShadowTapCount; ++i)
    {
        let o = Sc2ShadowTap(i, turn) * cb.shadow.y;
        sum += g_shadow.SampleCmpLevelZero(g_compare, float3(at.xy + o, 0.0), at.z + dot(slope, o));
    }
    float3 shadow = sum / float(kSc2ShadowTapCount);
    if (cb.shadow.w > 0.5 && g_throughDepth.SampleCmpLevelZero(g_compare, float3(at.xy, 0.0), at.z) < 1.0)
    {
        uint w, h;
        g_throughColor.GetDimensions(w, h);
        shadow *= g_throughColor.Load(int3(int2(at.xy * float2(w, h)), 0)).rgb;
    }
    return shadow;
}

[shader("pixel")]
float4 psM3DeferredLight(VsOut input) : SV_Target0
{
    let viewZ = g_linearDepth.SampleLevel(g_sampler, input.uv, 0);

    // Reconstruct the view-space position: clip.xy = view.xy * proj diag,
    // w = viewZ, so view.xy = ndc.xy * viewZ / diag. Orthographic, w is 1.
    float2 ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    let parallel = cb.unproject.w > 0.0;
    float3 viewPos = float3(ndc * cb.unproject.xy * (parallel ? cb.unproject.w : viewZ), viewZ);

    let normalSpec = g_normalSpec.SampleLevel(g_sampler, input.uv, 0);
    float3 n = normalize(normalSpec.xyz * 2.0 - 1.0);
    let specPower = max(M3UnpackExponent(normalSpec.w), 1.0e-4);
    let colors = g_diffuseSpec.SampleLevel(g_sampler, input.uv, 0);
    // The receiver in the casting spot's map, off its own surface by a few of
    // the map's texels. Ahead of every branch: WGSL allows ddx/ddy only in
    // uniform control flow.
    let fromSpot = viewPos - cb.lightPos[0].xyz;
    let spotDepth = dot(fromSpot, cb.lightSpot[0].xyz);
    let lifted = viewPos + n * (1.5 * cb.shadowBias.x * max(spotDepth, 0.0)) - normalize(fromSpot) * cb.shadowBias.y;
    let spotClip = mul(float4(lifted, 1.0), cb.viewToShadow);
    let spotNdc = spotClip.xyz / max(spotClip.w, 1e-6);
    let spotAt = float3(spotNdc.x * 0.5 + 0.5, 0.5 - spotNdc.y * 0.5, spotNdc.z);
    let spotDx = ddx(spotAt);
    let spotDy = ddy(spotAt);
    if (viewZ >= kDepthSentinel)
        return float4(0.0, 0.0, 0.0, 0.0);
    let albedo = M3UnpackColor(colors.x);
    let specular = M3UnpackColor(colors.y);
    let ao = g_ao.SampleLevel(g_sampler, input.uv, 0);
    let toEye = parallel ? float3(0.0, 0.0, -1.0) : -normalize(viewPos);

    float3 c = float3(0.0, 0.0, 0.0);
    let count = int(cb.unproject.z);
    for (int i = 0; i < kM3MaxDeferredLights; ++i)
    {
        if (i >= count)
            break;
        let toLight = cb.lightPos[i].xyz - viewPos;
        let d = length(toLight);
        let attenEnd = cb.lightPos[i].w;
        let attenStart = cb.lightColor[i].w;
        // lighttypes.fx ComputeLightAttenuation:
        //     a = 1 - saturate(recipRange / recipDist) = 1 - saturate(d / range)
        //     a = saturate(a * attenMultiplier)
        //     a = a * a
        // Retail carries range and multiplier per light; `.m3` carries the
        // start/end pair, and range = end with multiplier = end/(end - start)
        // is exactly the window below — so the linear window IS retail's, and
        // the square is the part that was missing. It is what keeps a local
        // light from ending in a visible ring at its radius.
        let window = saturate((attenEnd - d) / max(attenEnd - attenStart, 1e-4));
        float atten = window * window * lerp(1.0, ao, cb.lightMore[i].x);
        // lighttypes.fx ComputeSpotLight, with the bias, scale and hotspot
        // multiplier the engine derives (0x10289EF20) folded together.
        let cosFall = cb.lightSpot[i].w;
        if (cosFall >= -1.0)
        {
            let cosHot = cb.lightSpecular[i].w;
            let cosTheta = saturate(dot(-toLight / max(d, 1e-4), cb.lightSpot[i].xyz));
            let cone = saturate((cosTheta - cosFall) / max(cosHot - cosFall, 1e-4));
            atten *= cone * cone;
        }
        if (atten <= 0.0)
            continue;
        let l = toLight / max(d, 1e-4);
        let ndl = saturate(dot(n, l));
        if (ndl <= 0.0)
            continue;
        c += albedo * ndl * cb.lightColor[i].rgb * atten;
        let h = normalize(l + toEye);
        c += specular * pow(saturate(dot(n, h)), specPower) *
             cb.lightSpecular[i].rgb * atten;
    }
    if (cb.shadow.x > 0.5 && any(c > 0.0))
        c *= M3SpotShadow(spotAt, spotDx, spotDy);
    return float4(c, 0.0);
}
