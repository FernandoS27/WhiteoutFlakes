// ============================================================================
// WhiteoutFlakes Renderer — Diablo IV route B's display write (D4_ROUTE_B_PLAN.md
// P14)
//
// `PostFX ToneMap DisplayMap` writes linear display colour into an RGBA16F
// target, as the game's does; this pass lays it into the output, sharpened as
// `PostFX Sharpen` does after the temporal anti-aliasing, encoding sRGB when
// the target does not on write (d4_tonemap.slang's encode).
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct D4GameDisplayCB
{
    float4 output; // .x 1 when the target encodes sRGB on write, .y the sharpening
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<D4GameDisplayCB> gDisplay : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gMapped : register(t0);

struct D4GameDisplayOut
{
    float4 position : SV_POSITION;
}

[shader("vertex")]
D4GameDisplayOut vsD4GameDisplay(uint vid : SV_VertexID)
{
    D4GameDisplayOut o;
    let uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float3 SrgbEncode(float3 c)
{
    let lo = c * 12.92;
    let hi = 1.055 * pow(c, float3(0.416667, 0.416667, 0.416667)) - 0.055;
    return float3(c.x < 0.003131 ? lo.x : hi.x, c.y < 0.003131 ? lo.y : hi.y, c.z < 0.003131 ? lo.z : hi.z);
}

[shader("fragment")]
float4 psD4GameDisplay(D4GameDisplayOut input) : SV_Target
{
    let px = int2(input.position.xy);
    var c = gMapped.Load(int3(px, 0)).rgb;
    let sharpen = gDisplay.output.y;
    if (sharpen > 0.0)
    {
        // Away from the mean of the four diagonal neighbours. [inferred] Their
        // distance, a pixel: the writer of the game's is unfound.
        uint w, h;
        gMapped.GetDimensions(w, h);
        let last = int2(int(w), int(h)) - 1;
        float3 around = 0.0;
        for (int i = 0; i < 4; ++i)
        {
            let at = px + int2((i & 1) * 2 - 1, (i >> 1) * 2 - 1);
            around += gMapped.Load(int3(clamp(at, int2(0, 0), last), 0)).rgb;
        }
        c = max(c * (1.0 + sharpen) - around * (0.25 * sharpen), 0.0);
    }
    if (gDisplay.output.x < 0.5)
        c = SrgbEncode(saturate(c));
    return float4(c, 1.0);
}
