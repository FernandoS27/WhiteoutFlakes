// ============================================================================
// WhiteoutFlakes Renderer — Diablo III's bloom (post-effect id 1, `sub_7412C0`)
//
// Transcribed from the shipped D3D11 programs (D3_RENDER_AUDIT/pipeline/postfx):
//
//   PostFX Bloom Shrink       scene -> half-res: c' = c(1-L) + c^3 L, x scene.a
//   PostFX Bloom Blur H / V   13 taps, the weights below, x3 ping-pong
//   v11 PostFX SoftFocus      scene + 4.5 * bloom, alpha 1
//
// The scene's ALPHA is the bloom mask: the programs that glow write it, the
// clear leaves it 0, and the shrink multiplies by it. That is the whole of
// what selects what blooms — there is no threshold.
//
// The retail vertex stage adds `Constant0` to the quad's coordinates (a D3D9
// half-texel nudge the D3D11 client leaves at 0); a full-screen triangle with
// pixel-centre UVs is the same sampling.
//
// Binding offsets follow d3_distortion_apply.slang.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct D3PostFxCB
{
    // CBMain's `targetDimensions`: .zw = one texel of the SOURCE, in UV.
    float4 targetDimensions;
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<D3PostFxCB> gCb : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gTex0 : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> gTex1 : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState gSampler0 : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState gSampler1 : register(s1);

struct D3PostFxVSOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
D3PostFxVSOut vsD3PostFx(uint vid : SV_VertexID)
{
    D3PostFxVSOut o;
    o.uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

[shader("fragment")]
float4 psD3BloomShrink(D3PostFxVSOut input) : SV_Target
{
    let c = gTex0.Sample(gSampler0, input.uv);
    let cube = c.rgb * (c.rgb * c.rgb) - c.rgb;
    let l = dot(c.rgb, float3(0.222, 0.707, 0.071));
    return float4((l * cube + c.rgb) * c.a, c.a);
}

// The immediate constant buffer, outermost tap first.
static const float kD3BlurWeights[7] = { 0.0481169038, 0.0599573553, 0.0717819855,
                                         0.0825689360, 0.0912527889, 0.0968955457,
                                         0.0988529697 };

// Both directions are one loop with the step on one axis, accumulated in the
// programs' own order: the tap at -i then the tap at +i, from the outside in,
// and the centre last.
float4 D3Blur(float2 uv, float2 step)
{
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    [unroll]
    for (int i = -6; i < 0; ++i)
    {
        let o = step * float(i);
        let w = kD3BlurWeights[i + 6];
        sum = gTex0.Sample(gSampler0, uv + o) * w + sum;
        sum = gTex0.Sample(gSampler0, uv - o) * w + sum;
    }
    return gTex0.Sample(gSampler0, uv) * kD3BlurWeights[6] + sum;
}

[shader("fragment")]
float4 psD3BloomBlurH(D3PostFxVSOut input) : SV_Target
{
    return D3Blur(input.uv, float2(gCb.targetDimensions.z, 0.0));
}

[shader("fragment")]
float4 psD3BloomBlurV(D3PostFxVSOut input) : SV_Target
{
    return D3Blur(input.uv, float2(0.0, gCb.targetDimensions.w));
}

// t0 the scene, t1 the blurred bloom (half resolution, bilinear up).
[shader("fragment")]
float4 psD3SoftFocus(D3PostFxVSOut input) : SV_Target
{
    let scene = gTex0.Sample(gSampler0, input.uv);
    let bloom = gTex1.Sample(gSampler1, input.uv);
    return float4(bloom.rgb * 4.5 + scene.rgb, 1.0);
}
