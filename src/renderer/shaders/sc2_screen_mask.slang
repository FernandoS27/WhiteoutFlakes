// ============================================================================
// WhiteoutFlakes Renderer — StarCraft II's screen mask (SC2_RENDER_PLAN.md D7)
//
// One full-screen pass over the prepass, ahead of the scene pass: .r the key
// light's shadow, filtered as psshadow.fx ShadowIntensity filters it (a
// rotated kernel of 6 taps, the depth reference slid along the receiver's
// plane), and .g the AO. The M3 material reads it at t12. Either half is 1
// when its source is off.
//
// The engine's tap offsets and rotation texture are engine-set and unread;
// here the 6 taps are a fixed ring rotated by a tiled pattern, at a radius the
// rig's ShadowPenumbraSize sets.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct Sc2ScreenMaskCB
{
    // The prepass's view space (left-handed, as GTAO reads it) to the
    // cascade's clip space, row vectors.
    float4x4 viewToShadow;
    // .xy 1/proj[0][0], 1/proj[1][1] of the prepass projection; .z shadows
    // on; .w AO on.
    float4 unproject;
    // .x the kernel radius in shadow-map UV; .y the depth bias.
    float4 kernel;
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<Sc2ScreenMaskCB> cb : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float> gDepth : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float> gAo : register(t1);
// A depth array, so WGSL types it texture_depth_2d_array as its compare needs.
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] DepthTexture2DArray gShadow : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerComparisonState gCompare : register(s0);

static const float kDepthSentinel = 1.0e4;
// The kernel's ring; alternate taps sit at half radius so the six cover the disk.
static const float2 kTaps[6] = {
    float2(1.0, 0.0),  float2(0.5, 0.866),  float2(-0.5, 0.866),
    float2(-1.0, 0.0), float2(-0.5, -0.866), float2(0.5, -0.866),
};

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
VsOut vsSc2ScreenMask(uint vid : SV_VertexID)
{
    VsOut o;
    o.uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

// The kernel's rotation per pixel, from a tiled 4x4 pattern, as the engine's
// p_sRotationTexture tiles across the screen.
static const float kRotation[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

[shader("fragment")]
float4 psSc2ScreenMask(VsOut input) : SV_Target
{
    let pixel = int3(int2(input.position.xy), 0);
    let viewZ = gDepth.Load(pixel);
    let ao = cb.unproject.w > 0.5 ? gAo.Load(pixel) : 1.0;
    float shadow = 1.0;
    if (cb.unproject.z > 0.5 && viewZ < kDepthSentinel)
    {
        let ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
        let viewPos = float3(ndc * cb.unproject.xy * viewZ, viewZ);
        let clip = mul(float4(viewPos, 1.0), cb.viewToShadow);
        let sc = clip.xyz / clip.w;
        let uv = float2(sc.x * 0.5 + 0.5, 0.5 - sc.y * 0.5);
        if (all(uv > 0.0) && all(uv < 1.0) && sc.z < 1.0)
        {
            // b_iBiasAdjustment: the depth's slope across the receiver's plane
            // in shadow-map UV, so each tap compares against the plane at its
            // own offset. Held to a sane range where neighbours are different
            // surfaces.
            let d = float3(uv, sc.z);
            let dx = ddx(d);
            let dy = ddy(d);
            float2 slope = float2(0.0, 0.0);
            let det = dx.x * dy.y - dx.y * dy.x;
            if (abs(det) > 1e-12)
            {
                slope = float2(dy.y * dx.z - dx.y * dy.z, dx.x * dy.z - dy.x * dx.z) / det;
                slope = clamp(slope, -4.0, 4.0);
            }
            let q = uint2(input.position.xy) & 3u;
            let a = (kRotation[q.y * 4u + q.x] + 0.5) * (6.2831853 / 16.0);
            let rot = float2(cos(a), sin(a));
            float sum = 0.0;
            [unroll]
            for (int i = 0; i < 6; ++i)
            {
                let r = ((i & 1) == 0) ? 1.0 : 0.5;
                let k = kTaps[i] * r;
                let o = float2(k.x * rot.x - k.y * rot.y, k.x * rot.y + k.y * rot.x) * cb.kernel.x;
                let ref = sc.z - cb.kernel.y + dot(slope, o);
                sum += gShadow.SampleCmpLevelZero(gCompare, float3(uv + o, 0.0), ref);
            }
            shadow = sum / 6.0;
        }
    }
    return float4(shadow, ao, 1.0, 1.0);
}
