// ============================================================================
// WhiteoutFlakes Renderer — StarCraft II's tonemap (hdr.fx MODE_TONEMAP and
// pstonemap.fx), for the Sc2Heroes frame.
//
// The luminance (0.35, 0.5, 0.125) runs through the rig's operator, and the
// colour is scaled by the mapped luminance over the source one. Bloom is
// already in the scene (PostProcessService::RunBloom composites it), and the
// white shift and colour mapping are off: no rig the viewer reads sets them.
//
// The game shades in gamma space (CorrectGamma is off on every shipped rig,
// and the Filmic operator linearises its input with pow(L, 2.2)), and so does
// the Sc2 profile. A linear scene (.w) is taken there first, so the operators
// see the values they were written for. Their output is display-referred: written to an sRGB view it
// is decoded first, so the view's encode hands the display value back.
//
// Binding layout (matches gaussian_blur.slang):
//   set 0 binding 16/4  — Sc2TonemapCB (pixel-stage uniform).
//   set 1 binding 16/12 — the HDR scene.
//   set 2 binding 16/12 — sampler.
// ============================================================================

struct Sc2TonemapCB
{
    // .x exposure, .y white point, .z operator (pstonemap.fx's 0..4),
    // .w 1 when the scene is linear.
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

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<Sc2TonemapCB> g_cb      : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4>          g_scene   : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState               g_sampler : register(s0);

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
VsOut vsSc2Tonemap(uint vid : SV_VertexID)
{
    VsOut o;
    o.uv       = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

// pstonemap.fx Tonemap(), with p_fContrast 1 (no CLight field feeds it).
float Sc2Tonemap(float L)
{
    let exposure = g_cb.curve.x;
    let op = uint(g_cb.curve.z);
    if (op == 0u) {
        let t = L * exposure;
        let w2 = max(g_cb.curve.y * g_cb.curve.y, 1e-6);
        return t * (1.0 + t / w2) / (1.0 + t);
    }
    if (op == 1u)
        return 1.0 - exp(-exposure * L);
    if (op == 2u)
        return log(L + 1.0) / log(exposure + 1.0);
    if (op == 3u)
        return L;
    let x = pow(L, 2.2) * exposure;
    return (x * (12.3 * x + 0.5)) / (x * (12.3 * x + 4.0) + 0.02);
}

float3 SrgbDecode(float3 c)
{
    let lo = c / 12.92;
    let hi = pow((c + 0.055) / 1.055, float3(2.4, 2.4, 2.4));
    return float3(c.x <= 0.04045 ? lo.x : hi.x, c.y <= 0.04045 ? lo.y : hi.y,
                  c.z <= 0.04045 ? lo.z : hi.z);
}

[shader("fragment")]
float4 psSc2Tonemap(VsOut input) : SV_Target
{
    float3 c = max(g_scene.Sample(g_sampler, input.uv).rgb, float3(0.0, 0.0, 0.0));
    if (g_cb.curve.w > 0.5)
        c = pow(c, float3(1.0 / 2.2, 1.0 / 2.2, 1.0 / 2.2));
    let L = dot(float3(0.35, 0.5, 0.125), c);
    c = (L > 1e-6) ? c * (Sc2Tonemap(L) / L) : float3(0.0, 0.0, 0.0);
    c = saturate(c);
    if (g_cb.output.x > 0.5)
        c = SrgbDecode(c);
    return float4(c, 1.0);
}
