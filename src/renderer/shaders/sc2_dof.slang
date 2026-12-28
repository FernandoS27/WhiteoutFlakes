// ============================================================================
// WhiteoutFlakes Renderer — StarCraft II's depth of field for a model camera's
// lens (0x1028315F0, psdof.fx, the Gaussian blur and the downscale of
// pspostprocess.fx): the scene blended with a small blur of itself, a medium
// and a large one at a quarter of the size, by the pixel's circle of confusion.
//
// The blur of 0x102B656D0 is a 3x3 grid of taps. The medium and the large
// weigh each tap by its own circle of confusion, so what is sharp never bleeds
// into the blur beside it.
//
// Distances are in game units: cb.lens.z brings the depth there. Binding
// offsets follow sc2_tonemap.slang.
// ============================================================================

struct Sc2DofCB
{
    float4 window; // p_vCoCWindow: far slope and offset, near slope and offset.
    float4 lens;   // .x the distance in focus, .y the depth bias, .z scene units to game units.
    float4 ramp;   // p_vBlurRamp, the widths of the blends into small, medium and large.
    float4 size;   // .xy the scene's, .zw the quarter's.
}

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<Sc2DofCB> cb : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gImage : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float> gDepth : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D<float4> gMedium : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D<float4> gLarge : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D<float4> gCoc : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D<float> gQuarterDepth : register(t5);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState gLinear : register(s0);

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
VsOut vsSc2Dof(uint vid : SV_VertexID)
{
    VsOut o;
    o.uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float depthAt(int2 pixel)
{
    return gDepth.Load(int3(clamp(pixel, int2(0, 0), int2(cb.size.xy) - 1), 0)) * cb.lens.z;
}

// ComputeCOC.
float cocOf(float depth)
{
    let past = depth - cb.lens.x;
    return max(0.0, max(past * cb.window.x + cb.window.y, cb.window.w - past * cb.window.z));
}

// The full-size circle of confusion through a linear, clamped sampler.
float cocAt(float2 uv)
{
    let at = uv * cb.size.xy - 0.5;
    let corner = int2(floor(at));
    let t = at - floor(at);
    let top = lerp(cocOf(depthAt(corner)), cocOf(depthAt(corner + int2(1, 0))), t.x);
    let bottom = lerp(cocOf(depthAt(corner + int2(0, 1))), cocOf(depthAt(corner + int2(1, 1))), t.x);
    return lerp(top, bottom, t.y);
}

// A quarter pixel's 4x4 of the scene, as the downscale's four linear taps
// take it.
int2 firstOf(float2 position)
{
    return int2(floor(floor(position) * cb.size.xy / cb.size.zw));
}

[shader("fragment")]
float4 psSc2DofScene(VsOut input) : SV_Target
{
    let step = 1.0 / cb.size.xy;
    float3 c = gImage.SampleLevel(gLinear, input.uv + step * float2(-1.0, -1.0), 0.0).rgb;
    c += gImage.SampleLevel(gLinear, input.uv + step * float2(1.0, -1.0), 0.0).rgb;
    c += gImage.SampleLevel(gLinear, input.uv + step * float2(-1.0, 1.0), 0.0).rgb;
    c += gImage.SampleLevel(gLinear, input.uv + step * float2(1.0, 1.0), 0.0).rgb;
    return float4(c * 0.25, 1.0);
}

[shader("fragment")]
float4 psSc2DofCoc(VsOut input) : SV_Target
{
    let first = firstOf(input.position.xy);
    float sum = 0.0;
    for (int i = 0; i < 16; ++i)
        sum += cocOf(depthAt(first + int2(i & 3, i >> 2)));
    return float4(sum / 16.0, 0.0, 0.0, 1.0);
}

[shader("fragment")]
float4 psSc2DofDepth(VsOut input) : SV_Target
{
    let first = firstOf(input.position.xy);
    float sum = 0.0;
    for (int i = 0; i < 16; ++i)
        sum += depthAt(first + int2(i & 3, i >> 2));
    return float4(sum / 16.0, 0.0, 0.0, 1.0);
}

// The finished picture back over the scene.
[shader("fragment")]
float4 psSc2DofCopy(VsOut input) : SV_Target
{
    return float4(gImage.Load(int3(int2(input.position.xy), 0)).rgb, 1.0);
}

// 0x102B656D0's weight of a tap, less the normalising that every pass divides
// out again.
float tapWeight(int2 tap, float sigma)
{
    return exp(-float(tap.x * tap.x + tap.y * tap.y) / (2.0 * sigma * sigma));
}

int2 tapOf(int i)
{
    return int2(i % 3 - 1, i / 3 - 1);
}

[shader("fragment")]
float4 psSc2DofCocBlur(VsOut input) : SV_Target
{
    float sum = 0.0;
    float total = 0.0;
    for (int i = 0; i < 9; ++i)
    {
        let tap = tapOf(i);
        let w = tapWeight(tap, 6.0);
        sum += w * gCoc.SampleLevel(gLinear, input.uv + float2(tap) * 1.5 / cb.size.zw, 0.0).r;
        total += w;
    }
    return float4(sum / total, 0.0, 0.0, 1.0);
}

[shader("fragment")]
float4 psSc2DofDepthBlur(VsOut input) : SV_Target
{
    float sum = 0.0;
    float total = 0.0;
    for (int i = 0; i < 9; ++i)
    {
        let tap = tapOf(i);
        let w = tapWeight(tap, 6.0);
        let at = clamp(int2(input.position.xy) + tap * 4, int2(0, 0), int2(cb.size.zw) - 1);
        sum += w * gQuarterDepth.Load(int3(at, 0));
        total += w;
    }
    return float4(sum / total, 0.0, 0.0, 1.0);
}

[shader("fragment")]
float4 psSc2DofMedium(VsOut input) : SV_Target
{
    float3 sum = gImage.SampleLevel(gLinear, input.uv, 0.0).rgb;
    float total = 1.0;
    for (int i = 0; i < 9; ++i)
    {
        let tap = tapOf(i);
        if (i == 4)
            continue;
        let uv = input.uv + float2(tap) * 0.5 / cb.size.zw;
        let w = tapWeight(tap, 4.0) * cocAt(uv);
        sum += w * gImage.SampleLevel(gLinear, uv, 0.0).rgb;
        total += w;
    }
    return float4(sum / total, 1.0);
}

[shader("fragment")]
float4 psSc2DofLarge(VsOut input) : SV_Target
{
    float3 sum = gImage.SampleLevel(gLinear, input.uv, 0.0).rgb;
    float total = 1.0;
    for (int i = 0; i < 9; ++i)
    {
        let tap = tapOf(i);
        if (i == 4)
            continue;
        let uv = input.uv + float2(tap) * 1.5 / cb.size.zw;
        let w = tapWeight(tap, 6.0) * gCoc.SampleLevel(gLinear, uv, 0.0).r;
        sum += w * gImage.SampleLevel(gLinear, uv, 0.0).rgb;
        total += w;
    }
    return float4(sum / total, 1.0);
}

// PostProcessDOF: b_iCorrectDOFForDepth and b_iDOFDotBlend on.
[shader("fragment")]
float4 psSc2Dof(VsOut input) : SV_Target
{
    let pixel = int2(input.position.xy);
    let sharp = gImage.Load(int3(pixel, 0)).rgb;
    let depth = depthAt(pixel);
    let own = cocOf(depth);
    // What a blur behind this pixel spreads stops at it; one before it does not.
    let quarter = int2(cb.size.zw) - 1;
    let q = input.uv * cb.size.zw - 0.5;
    let corner = int2(floor(q));
    let t = q - floor(q);
    let behind =
        lerp(lerp(gQuarterDepth.Load(int3(clamp(corner, int2(0, 0), quarter), 0)),
                  gQuarterDepth.Load(int3(clamp(corner + int2(1, 0), int2(0, 0), quarter), 0)), t.x),
             lerp(gQuarterDepth.Load(int3(clamp(corner + int2(0, 1), int2(0, 0), quarter), 0)),
                  gQuarterDepth.Load(int3(clamp(corner + int2(1, 1), int2(0, 0), quarter), 0)), t.x),
             t.y);
    let spread = gCoc.SampleLevel(gLinear, input.uv, 0.0).r;
    let coc = saturate(behind + cb.lens.y > depth ? own : 2.0 * max(spread, own) - own);

    let step = 1.0 / cb.size.xy;
    float3 small = gImage.SampleLevel(gLinear, input.uv + step * float2(0.5, -1.5), 0.0).rgb;
    small += gImage.SampleLevel(gLinear, input.uv + step * float2(-1.5, -0.5), 0.0).rgb;
    small += gImage.SampleLevel(gLinear, input.uv + step * float2(-0.5, 1.5), 0.0).rgb;
    small += gImage.SampleLevel(gLinear, input.uv + step * float2(1.5, 0.5), 0.0).rgb;
    let medium = gMedium.SampleLevel(gLinear, input.uv, 0.0).rgb;
    let large = gLarge.SampleLevel(gLinear, input.uv, 0.0).rgb;

    let d = cb.ramp.xyz;
    float4 w = saturate(coc * float4(-1.0 / d.x, -1.0 / d.y, -1.0 / d.z, 1.0 / d.z) +
                        float4(1.0, (1.0 - d.z) / d.y, 1.0 / d.z, (d.z - 1.0) / d.z));
    w.yz = min(w.yz, 1.0 - w.xy);
    return float4(w.x * sharp + w.y * small * 0.25 + w.z * medium + w.w * large, 1.0);
}
