// ============================================================================
// WhiteoutFlakes Renderer — StarCraft II's screen mask (SC2_RENDER_PLAN.md D7)
//
// One full-screen pass over the prepass, ahead of the scene pass: .rba the key
// light's shadow colour, filtered as psshadow.fx ShadowIntensity filters it (a
// rotated kernel of 6 taps, the depth reference slid along the receiver's
// plane) and tinted where a transparent caster stands between (its depth and
// colour maps, b_useTransparentShadows), and .g the AO. The M3 material reads
// it at t12. Either half is 1 when its source is off.
//
// The engine's tap offsets and rotation texture are engine-set and unread;
// here the 6 taps are a fixed ring rotated by a tiled pattern, at a radius the
// rig's ShadowPenumbraSize sets. A second pass averages the shadow over that
// pattern's 4x4 tile: the kernel spans many texels of a cascade fitted to one
// model, and six taps alone leave its penumbrae a grid of dots.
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
    // .xy half the prepass view's width and height at depth 1
    // (sc2_unproject.h); .z shadows on; .w AO on.
    float4 unproject;
    // .x the kernel radius in shadow-map UV; .y the depth bias; .z one
    // shadow-map texel in UV; .w 1 when the transparent casters' maps are on.
    float4 kernel;
    // .x the depth an orthographic view is measured at; 0 for a perspective
    // one, which is measured at each pixel's own.
    float4 lens;
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<Sc2ScreenMaskCB> cb : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float> gDepth : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float> gAo : register(t1);
// A depth array, so WGSL types it texture_depth_2d_array as its compare needs.
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] DepthTexture2DArray gShadow : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerComparisonState gCompare : register(s0);
// The first pass's mask, which the blur reads.
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D<float4> gRaw : register(t3);
// The transparent casters' depth (the same cascade, compared as the main one)
// and their colour over a white clear.
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] DepthTexture2DArray gTransparentDepth : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D<float4> gTransparentColor : register(t5);

// Past this no opaque drew. Orthographic, the eye stands back by the subject's
// size, so there it is what lies just under the prepass's clear (1e5).
float skyDepth()
{
    return cb.lens.x > 0.0 ? 9.0e4 : 1.0e4;
}

// The kernel's ring; alternate taps sit at half radius so the six cover the disk.
static const float2 kTaps[6] = {
    float2(1.0, 0.0),  float2(0.5, 0.866),  float2(-0.5, 0.866),
    float2(-1.0, 0.0), float2(-0.5, -0.866), float2(0.5, -0.866),
};

float maskReach(float viewZ)
{
    return cb.lens.x > 0.0 ? cb.lens.x : viewZ;
}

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
    let ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    let viewPos = float3(ndc * cb.unproject.xy * maskReach(viewZ), viewZ);
    let clip = mul(float4(viewPos, 1.0), cb.viewToShadow);
    let sc = clip.xyz / clip.w;
    let uv = float2(sc.x * 0.5 + 0.5, 0.5 - sc.y * 0.5);
    // b_iBiasAdjustment: the depth's slope across the receiver's plane in
    // shadow-map UV, so each tap compares against the plane at its own offset.
    // Taken before any branch on the depth: WGSL allows ddx/ddy only in
    // uniform control flow.
    let d = float3(uv, sc.z);
    let dx = ddx(d);
    let dy = ddy(d);
    float3 shadow = float3(1.0, 1.0, 1.0);
    if (cb.unproject.z > 0.5 && viewZ < skyDepth())
    {
        if (all(uv > 0.0) && all(uv < 1.0) && sc.z < 1.0)
        {
            // Held to a sane range where neighbours are different surfaces.
            float2 slope = float2(0.0, 0.0);
            let det = dx.x * dy.y - dx.y * dy.x;
            if (abs(det) > 1e-12)
            {
                slope = float2(dy.y * dx.z - dx.y * dy.z, dx.x * dy.z - dy.x * dx.z) / det;
                slope = clamp(slope, -4.0, 4.0);
            }
            // The compare filters the four texels around each tap, whose
            // centres stand up to a texel off it: the plane drops by the slope
            // over that, or a surface turning from the light shadows itself.
            let bias = cb.kernel.y + (abs(slope.x) + abs(slope.y)) * cb.kernel.z;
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
                let ref = sc.z - bias + dot(slope, o);
                sum += gShadow.SampleCmpLevelZero(gCompare, float3(uv + o, 0.0), ref);
            }
            shadow = sum / 6.0;
            // psshadow.fx:115-118: behind a transparent caster, the shadow
            // takes its colour.
            if (cb.kernel.w > 0.5 &&
                gTransparentDepth.SampleCmpLevelZero(gCompare, float3(uv, 0.0), sc.z - bias) < 1.0)
            {
                uint w, h;
                gTransparentColor.GetDimensions(w, h);
                shadow *= gTransparentColor.Load(int3(int2(uv * float2(w, h)), 0)).rgb;
            }
        }
    }
    return float4(shadow.r, ao, shadow.g, shadow.b);
}

// The shadow over the 4x4 tile around the pixel, so it takes all sixteen
// rotations of the kernel. A neighbour on another surface, its depth off by
// more than a few percent of this one's, is left out.
[shader("fragment")]
float4 psSc2ScreenMaskBlur(VsOut input) : SV_Target
{
    let pixel = int2(input.position.xy);
    let centre = gRaw.Load(int3(pixel, 0));
    let viewZ = gDepth.Load(int3(pixel, 0));
    if (viewZ >= skyDepth())
        return centre;
    uint w, h;
    gDepth.GetDimensions(w, h);
    let limit = int2(int(w), int(h)) - 1;
    float3 sum = float3(0.0, 0.0, 0.0);
    float weight = 0.0;
    [unroll]
    for (int y = -2; y < 2; ++y)
    {
        [unroll]
        for (int x = -2; x < 2; ++x)
        {
            let at = int3(clamp(pixel + int2(x, y), int2(0, 0), limit), 0);
            if (abs(gDepth.Load(at) - viewZ) <= 0.03 * maskReach(viewZ))
            {
                sum += gRaw.Load(at).rba;
                weight += 1.0;
            }
        }
    }
    // The shadow's colour rides .rba around the AO.
    let shadow = weight > 0.0 ? sum / weight : centre.rba;
    return float4(shadow.x, centre.g, shadow.y, shadow.z);
}
