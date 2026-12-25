// ============================================================================
// WhiteoutFlakes Renderer — StarCraft II's reflection blur (pspostprocess.fx
// GaussianBlur with b_iDepthScaledBlur, b_iTapCount 16)
//
// One axis of a REF_ mirror's separable blur: the centre and eight bilinear
// taps (17 Gaussian taps paired, sc2/sc2_mirror.cpp), each tap pushed out by
// how far the mirrored point stands off the mirror plane over its view depth,
// times tan(blur angle) and the projection's scale on that axis: a cone of the
// blur angle, as a fraction of the widest kernel. Where the mirror drew nothing
// the kernel is at its widest. The centre tap is never moved.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct Sc2ReflectionBlurCB
{
    // .xy one tap step in UV along the pass's axis; .z tan(blur angle) times
    // the projection's scale on that axis; .w the clip epsilon.
    float4 axis;
    // The mirror plane in the mirror view's (left-handed) space: dot(xyz, p) + w.
    float4 plane;
    // .xy half the mirror view's width and height at depth 1; .z the depth
    // an orthographic one is measured at, 0 for a perspective one
    // (sc2_unproject.h).
    float4 unproject;
    // The eight paired taps' offsets (in steps) and weights; .x of centre the
    // centre's weight.
    float4 offsets[2];
    float4 weights[2];
    float4 centre;
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<Sc2ReflectionBlurCB> cb : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gSource : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float> gDepth : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState gClamp : register(s0);

// Past this no opaque drew, as sc2_screen_mask.slang has it.
float skyDepth()
{
    return cb.unproject.z > 0.0 ? 9.0e4 : 1.0e4;
}

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
VsOut vsSc2ReflectionBlur(uint vid : SV_VertexID)
{
    VsOut o;
    o.uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

[shader("fragment")]
float4 psSc2ReflectionBlur(VsOut input) : SV_Target
{
    let viewZ = gDepth.Load(int3(int2(input.position.xy), 0));
    float scale = 1.0;
    if (viewZ < skyDepth() && viewZ > 0.0)
    {
        let ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
        let reach = cb.unproject.z > 0.0 ? cb.unproject.z : viewZ;
        let viewPos = float3(ndc * cb.unproject.xy * reach, viewZ);
        let depth = (dot(cb.plane.xyz, viewPos) + cb.plane.w + cb.axis.w) / reach;
        scale = saturate(abs(cb.axis.z * depth));
    }
    float3 sum = gSource.SampleLevel(gClamp, input.uv, 0.0).rgb * cb.centre.x;
    [unroll]
    for (int k = 0; k < 8; ++k)
    {
        let offset = cb.offsets[k / 4][k % 4] * scale;
        sum += gSource.SampleLevel(gClamp, input.uv + cb.axis.xy * offset, 0.0).rgb * cb.weights[k / 4][k % 4];
    }
    return float4(sum, 1.0);
}
