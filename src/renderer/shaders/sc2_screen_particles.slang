// ============================================================================
// WhiteoutFlakes Renderer — StarCraft II's screen-space particles' composite
// (PostProcessQuad.fx, b_iMode 9: PostProcessScreenSpaceParticle)
//
// One run of PAR_ bit 29/30 emitters, drawn into an off-screen target cleared
// to zero, laid over the scene with alpha blending (sub_102976500). The alpha
// is cut at the run's threshold; bit 29's colour takes the ambient when it is
// lit, and bit 30's is its material's first texture laid over the screen
// (b_iParticleScreenTexture). The .fx reads no fog density (its frame-buffer
// read is commented out), so the fog colour it lerps toward never shows.
// Wc3Shaders' sc2_shaders/postprocessquad.slang has the same body.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct Sc2ScreenParticlesCB
{
    // p_mParticleTextureTransform's two rows.
    float4 transform[2];
    // .rgb p_vParticleAmbientLight, zero for an unlit run; .w p_fParticleThreshold.
    float4 ambientThreshold;
    // .x 1 to sample the run's texture (b_iParticleScreenTexture).
    float4 mode;
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<Sc2ScreenParticlesCB> cb : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gSource : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> gTexture : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState gSourceSampler : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState gTextureSampler : register(s1);

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
VsOut vsSc2ScreenParticles(uint vid : SV_VertexID)
{
    VsOut o;
    o.uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

[shader("fragment")]
float4 psSc2ScreenParticles(VsOut input) : SV_Target
{
    float4 result = gSource.Sample(gSourceSampler, input.uv);
    result.rgb = result.rgb * cb.ambientThreshold.rgb + result.rgb;
    if (cb.mode.x != 0.0)
    {
        let p = float4(input.uv, 0.0, 1.0);
        let uv = float2(dot(cb.transform[0], p), dot(cb.transform[1], p));
        result.rgb = gTexture.Sample(gTextureSampler, uv).rgb;
    }
    result.a = step(cb.ambientThreshold.w, result.a);
    return result;
}
