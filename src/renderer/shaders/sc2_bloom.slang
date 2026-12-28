// ============================================================================
// WhiteoutFlakes Renderer — StarCraft II's bloom, its bright pass.
//
// hdr.fx's downscale into the quarter-size bloom target: four bilinear taps a
// texel off the middle of a 4 x 4 block, which is the block's average, with
// the light's HDRBloomThreshold taken off each channel (b_iAddToOutput,
// b_iClampNegativeOutput). gaussian_blur.slang blurs it both ways and
// blit.slang adds it onto the scene (PostProcessService::RunSc2Bloom).
//
// One thing is the viewer's: the colour the user picked for the background is
// no light, so a block takes no more from it than its bare backdrop would
// leave. A bare pixel is one with no depth.
//
// Binding offsets follow sc2_tonemap.slang.
// ============================================================================

struct Sc2BloomCB
{
    // .xy one texel of the scene in UV, .zw its size in texels.
    float4 source;
    // .rgb what the backdrop leaves past the threshold, .w the threshold.
    float4 backdrop;
}

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET   = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET   = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<Sc2BloomCB> g_cb      : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4>        g_scene   : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float>         g_depth   : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState             g_sampler : register(s0);

// Of the linear depth's clear, 1e5 (m3_deferred_light.slang).
static const float kBareDepth = 9.0e4;

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
VsOut vsSc2Bloom(uint vid : SV_VertexID)
{
    VsOut o;
    o.uv       = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

[shader("fragment")]
float4 psSc2BloomDownscale(VsOut input) : SV_Target
{
    let step = g_cb.source.xy;
    float3 c = g_scene.SampleLevel(g_sampler, input.uv + step * float2(-1.0, -1.0), 0.0).rgb;
    c += g_scene.SampleLevel(g_sampler, input.uv + step * float2(1.0, -1.0), 0.0).rgb;
    c += g_scene.SampleLevel(g_sampler, input.uv + step * float2(-1.0, 1.0), 0.0).rgb;
    c += g_scene.SampleLevel(g_sampler, input.uv + step * float2(1.0, 1.0), 0.0).rgb;
    c = max(c * 0.25 - g_cb.backdrop.w, float3(0.0, 0.0, 0.0));

    let size = int2(g_cb.source.zw);
    let corner = int2(round(input.uv * g_cb.source.zw)) - 2;
    float bare = 0.0;
    [unroll]
    for (int i = 0; i < 16; ++i)
    {
        let at = clamp(corner + int2(i & 3, i >> 2), int2(0, 0), size - 1);
        bare += g_depth.Load(int3(at, 0)) >= kBareDepth ? 1.0 / 16.0 : 0.0;
    }
    return float4(max(c - bare * g_cb.backdrop.rgb, float3(0.0, 0.0, 0.0)), 1.0);
}
