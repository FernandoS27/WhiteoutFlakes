// ============================================================================
// WhiteoutFlakes Renderer — Overwatch's display transform.
//
// Hable's filmic curve at the constants of the map that lights the scene
// (io/ow/ow_environment.h), then the game's gamma of 2.2 with the map's contrast
// over it. The table a map grades its picture with is left out: the lit map's is
// within a hundredth of none. core::FilmicCurve is the same function for the
// host's colours.
// ============================================================================

struct OwTonemapCB
{
    // .x exposure, .y the scene value that becomes white, .z 1 when the target
    // encodes sRGB on write, .w the power of the display colour
    float4 output;
    float4 shoulder; // A, B, C, D
    float4 toe;      // E, F
}

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET   = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET   = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<OwTonemapCB> g_cb      : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4>         g_scene   : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState              g_sampler : register(s0);

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
VsOut vsOwTonemap(uint vid : SV_VertexID)
{
    VsOut o;
    o.uv       = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float3 OwFilmic(float3 x)
{
    let s = g_cb.shoulder;
    let t = g_cb.toe;
    return (x * (s.x * x + s.z * s.y) + s.w * t.x) / (x * (s.x * x + s.y) + s.w * t.y) - t.x / t.y;
}

float3 SrgbDecode(float3 c)
{
    let lo = c / 12.92;
    let hi = pow((c + 0.055) / 1.055, float3(2.4, 2.4, 2.4));
    return float3(c.x < 0.04045 ? lo.x : hi.x, c.y < 0.04045 ? lo.y : hi.y, c.z < 0.04045 ? lo.z : hi.z);
}

[shader("fragment")]
float4 psOwTonemap(VsOut input) : SV_Target
{
    let x = max(g_scene.Sample(g_sampler, input.uv).rgb, 0.0) * g_cb.output.x;
    let white = g_cb.output.y;
    let mapped = saturate(OwFilmic(x) / OwFilmic(float3(white, white, white)));
    let power = 0.454545 * g_cb.output.w;
    var shown = pow(max(mapped, 1e-6), float3(power, power, power));
    if (g_cb.output.z > 0.5)
        shown = SrgbDecode(shown);
    return float4(shown, 1.0);
}
