// ============================================================================
// WhiteoutFlakes Renderer — Warcraft III's way out of the HDR scene.
//
// The game copies it into an sRGB back buffer and bends nothing: what passes 1
// is cut there. The viewer's exposure is the one thing on top, and at 1 it is
// not there. tonemap.bls runs in place of this where the game's switch, or
// ours, asks for its curve. A supersampled scene is averaged first, as the
// game's `ssaa` does.
// ============================================================================

struct Wc3PresentCB
{
    // .x exposure, .y 1 when the target encodes sRGB on write, .zw how far the
    // four samples of a supersampled scene are off the middle, 0 for one sample
    float4 output;
}

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET   = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET   = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<Wc3PresentCB> g_cb      : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4>          g_scene   : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState               g_sampler : register(s0);

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
VsOut vsWc3Present(uint vid : SV_VertexID)
{
    VsOut o;
    o.uv       = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float3 SrgbEncode(float3 c)
{
    let lo = c * 12.92;
    let hi = 1.055 * pow(max(c, 1e-6), float3(1.0 / 2.4)) - 0.055;
    return float3(c.x <= 0.0031308 ? lo.x : hi.x, c.y <= 0.0031308 ? lo.y : hi.y, c.z <= 0.0031308 ? lo.z : hi.z);
}

[shader("fragment")]
float4 psWc3Present(VsOut input) : SV_Target
{
    let off = g_cb.output.zw;
    var scene = g_scene.SampleLevel(g_sampler, input.uv - off, 0.0).rgb;
    if (off.x > 0.0)
    {
        scene += g_scene.SampleLevel(g_sampler, input.uv + off, 0.0).rgb;
        scene += g_scene.SampleLevel(g_sampler, input.uv + float2(off.x, -off.y), 0.0).rgb;
        scene += g_scene.SampleLevel(g_sampler, input.uv + float2(-off.x, off.y), 0.0).rgb;
        scene *= 0.25;
    }
    var shown = saturate(scene * g_cb.output.x);
    if (g_cb.output.y < 0.5)
        shown = SrgbEncode(shown);
    return float4(shown, 1.0);
}
