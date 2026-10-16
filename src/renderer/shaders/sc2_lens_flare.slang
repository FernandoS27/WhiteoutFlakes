// ============================================================================
// WhiteoutFlakes Renderer — StarCraft II's lens flares (lensflare.fx)
//
// Screen-space sprites the CPU lays out (sc2_lens_flare.cpp): the colour, its
// HDR scale folded in, times the atlas; times the dirty-lens mask at the
// pixel's screen UV when the record has one (b_shaderMode 1). The game hides a
// flare by an occlusion query over its region; here the scene's depth copy at
// the light's own pixel stands in for it (cb.light).
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct Sc2LensFlareCB
{
    // .xy the light in NDC, .z its depth on the copy's axis, .w 1 to test it.
    float4 light;
    // .x 1 to multiply by the dirty-lens mask.
    float4 mode;
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<Sc2LensFlareCB> cb : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D gAtlas : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D gMask : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D<float4> gSceneDepth : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState gSampler : register(s0);

struct VsIn
{
    float2 position : POSITION;
    float2 uv       : TEXCOORD0;
    float4 color    : COLOR0;
}

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
    float2 screen   : TEXCOORD1;
    float4 color    : COLOR0;
}

[shader("vertex")]
VsOut vsSc2LensFlare(VsIn input)
{
    VsOut o;
    o.position = float4(input.position, 0.5, 1.0);
    o.uv = input.uv;
    o.screen = input.position * 0.5 + 0.5;
    o.color = input.color;
    return o;
}

[shader("pixel")]
float4 psSc2LensFlare(VsOut input) : SV_Target0
{
    if (cb.light.w > 0.5)
    {
        uint w, h;
        gSceneDepth.GetDimensions(w, h);
        let at = int2(float2(cb.light.x * 0.5 + 0.5, 0.5 - cb.light.y * 0.5) * float2(w, h));
        let scene = gSceneDepth.Load(int3(clamp(at, int2(0, 0), int2(w, h) - 1), 0)).r;
        if (scene < cb.light.z)
            discard;
    }
    float4 c = input.color * gAtlas.Sample(gSampler, input.uv);
    if (cb.mode.x > 0.5)
        c *= gMask.Sample(gSampler, input.screen);
    return c;
}
