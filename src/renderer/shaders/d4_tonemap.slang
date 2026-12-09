// ============================================================================
// WhiteoutFlakes Renderer — Diablo IV's display transform.
//
// `PostFX ToneMap DisplayMap` with the bloom, vignette and dither left out:
// the scene times the exposure, the brightest channel capped at the white
// level, BT.709 -> BT.2020, then the game's 64^3 display table read at
// sat((log2(x + 2^-10) + 10) / 20). core/d4_display.h builds the table as
// `PostFX Build CLUT BT709` does and holds the same function for the host's
// colours.
// ============================================================================

struct D4TonemapCB
{
    // .x exposure (2^EV / 8), .y white level, .z bloom-preserve colour
    float4 curve;
    // .x 1 when the target encodes sRGB on write.
    float4 output;
}

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET   = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET   = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<D4TonemapCB> g_cb      : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4>         g_scene   : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2DArray<float4>    g_clut    : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState              g_sampler : register(s0);

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
VsOut vsD4Tonemap(uint vid : SV_VertexID)
{
    VsOut o;
    o.uv       = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

// The game's linear, clamped read of its volume table: bilinear in a layer,
// linear across two.
float3 D4Clut(float3 u)
{
    let t = u.z * 64.0 - 0.5;
    let lower = floor(t);
    let a = g_clut.SampleLevel(g_sampler, float3(u.xy, clamp(lower, 0.0, 63.0)), 0.0).rgb;
    let b = g_clut.SampleLevel(g_sampler, float3(u.xy, clamp(lower + 1.0, 0.0, 63.0)), 0.0).rgb;
    return lerp(a, b, t - lower);
}

float3 SrgbEncode(float3 c)
{
    let lo = c * 12.92;
    let hi = 1.055 * pow(c, float3(0.416667, 0.416667, 0.416667)) - 0.055;
    return float3(c.x < 0.003131 ? lo.x : hi.x, c.y < 0.003131 ? lo.y : hi.y,
                  c.z < 0.003131 ? lo.z : hi.z);
}

[shader("fragment")]
float4 psD4Tonemap(VsOut input) : SV_Target
{
    let c = g_scene.Sample(g_sampler, input.uv).rgb;
    let e = g_cb.curve.x;
    // The white level, with no bloom to keep.
    let k = saturate(1.0 - g_cb.curve.y / (max(max(c.r, c.g), c.b) * e + 0.001));
    let x = ((c - k * c) + (k * g_cb.curve.z) * c) * e;
    let wide = float3(mad(0.0433, x.b, mad(0.3293, x.g, x.r * 0.6274)),
                      mad(0.0114, x.b, mad(0.9195, x.g, x.r * 0.0691)),
                      mad(0.8956, x.b, mad(0.088, x.g, x.r * 0.0164)));
    float3 d = D4Clut(saturate((log2(wide + 0.0009765625) + 10.0) * 0.05));
    if (g_cb.output.x < 0.5)
        d = SrgbEncode(d);
    return float4(d, 1.0);
}
