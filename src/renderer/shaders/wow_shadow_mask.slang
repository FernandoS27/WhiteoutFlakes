// ============================================================================
// WhiteoutFlakes Renderer — World of Warcraft 12.1's shadow mask (t12)
//
// `pixel/shadowmask` (ShadowMask_Render 0x1419DB8C0, M2_FLAGS_RE.md §5.1h): one
// full-screen pass over the prepass. Each pixel finds its cascade, moves along
// its normal, filters the cascade with 5 or 32 taps, fades the last cascade's
// edge, cross-fades blended cascades, darkens under the clouds and takes the
// interior layer where it is not exterior. It writes (shadow, AO, exterior, 1).
//
// The block is 12.1's cb1 row for row (WowBuildShadowMaskBlock), so the maths
// is 12.1's in its own view space, +z forward and in yards. The prepass's is
// −z and in renderer units: its depth and normal are turned on read. 12.1's
// ray-traced branch (cb1[47].y) is left out; `shadowRt` is 0.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct ShadowMaskCB
{
    float4 cb1[50]; // 12.1's cb1: the layers, the taps, the switches, the light
    float4 cb2[5];  // the cloud layers: two view → world-XY rows, then (intensity, 1/scale, offset)
    float4 ray;     // .xy the tangents of the half-angles, .z renderer units per yard
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<ShadowMaskCB> mask : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D gNormals : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float> gDepth : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D<float> gAo : register(t2);
// A depth array, so WGSL types it texture_depth_2d_array as its compare needs.
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] DepthTexture2DArray gCascades : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D gCloud0 : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D gCloud1 : register(t5);
[[vk::binding(WF_PS_BIND_OFFSET + 6, 1)]] Texture2D gCloud2 : register(t6);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerComparisonState gCompare : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState gClouds : register(s1);

struct ShadowMaskVSOut
{
    float4 position : SV_POSITION;
    float4 ray      : TEXCOORD0; // .xyz the view ray in 12.1's view space
}

[shader("vertex")]
ShadowMaskVSOut vsShadowMask(uint vid : SV_VertexID)
{
    ShadowMaskVSOut o;
    let uv = float2((vid << 1) & 2, vid & 2);
    let ndc = uv * float2(2.0, -2.0) + float2(-1.0, 1.0);
    o.position = float4(ndc, 0.0, 1.0);
    o.ray = float4(ndc * mask.ray.xy, 1.0, 0.0);
    return o;
}

// The layer's map at @uv, 5 taps (the centre and the 4-tap disk) or 32 (the
// disk scaled by @scale).
float ShadowMaskPcf(float3 uv, float ref, float scale)
{
    let taps = asint(mask.cb1[48].x);
    if (taps == 5)
    {
        float s = gCascades.SampleCmpLevelZero(gCompare, uv, ref);
        s += gCascades.SampleCmpLevelZero(gCompare, float3(uv.xy + mask.cb1[30].xy, uv.z), ref);
        s += gCascades.SampleCmpLevelZero(gCompare, float3(uv.xy + mask.cb1[30].zw, uv.z), ref);
        s += gCascades.SampleCmpLevelZero(gCompare, float3(uv.xy + mask.cb1[31].xy, uv.z), ref);
        s += gCascades.SampleCmpLevelZero(gCompare, float3(uv.xy + mask.cb1[31].zw, uv.z), ref);
        return 0.2 * s;
    }
    float s = 0.0;
    [unroll]
    for (int r = 30; r < 46; ++r)
    {
        s += gCascades.SampleCmpLevelZero(gCompare, float3(uv.xy + mask.cb1[r].xy * scale, uv.z), ref);
        s += gCascades.SampleCmpLevelZero(gCompare, float3(uv.xy + mask.cb1[r].zw * scale, uv.z), ref);
    }
    return 0.03125 * s;
}

// Layer @layer's shadow at the offset position @p, faded at the layer's UV
// bounds and its far depth when @edge. The bias is 0.05, 0.3, 0.4 and 1 yards,
// or 0.05 for the interior layer.
float ShadowMaskLayer(float3 p, uint layer, bool interior, bool edge)
{
    static const float kBias[5] = { -0.05, -0.3, -0.4, -1.0, -0.05 };
    let row = layer * 6;
    let q = float4(p, 1.0);
    let w = dot(mask.cb1[row + 3], q);
    let z = kBias[interior ? 4 : layer] * (1.0 / (mask.cb1[row + 5].y + mask.cb1[row + 5].y)) +
            dot(mask.cb1[row + 2], q);
    let uvz = float3(dot(mask.cb1[row + 0], q), dot(mask.cb1[row + 1], q), z) / w;
    let uv = uvz.xy * 0.5 + 0.5;
    let ref = min(max(0.0, uvz.z), 0.999999881);
    let scale = interior ? 4.0 : 4.0 / (1.0 + float(layer));
    let s = ShadowMaskPcf(float3(uv, float(layer)), ref, scale);
    float fade = 1.0;
    if (edge)
    {
        let lo = saturate(uv - mask.cb1[row + 4].xy);
        let hi = saturate(mask.cb1[row + 4].zw - uv);
        fade = min(min(min(min(lo.x, lo.y), hi.x), hi.y) * 10.0, 1.0);
        fade = min(fade, saturate(10.0 * (1.0 - uvz.z)));
    }
    return fade * (s - 1.0) + 1.0;
}

[shader("fragment")]
float4 psShadowMask(ShadowMaskVSOut input) : SV_Target
{
    let pixel = int3(int2(input.position.xy), 0);
    let packed = gNormals.Load(pixel);
    let exterior = packed.w;
    let n = float3(packed.x, packed.y, 1.0 - packed.z) * 2.0 - 1.0;
    let ao = mask.cb1[47].x != 0.0 ? gAo.Load(pixel) : 1.0;
    let dir = normalize(input.ray.xyz);
    let p = dir * ((gDepth.Load(pixel) / mask.ray.z) / dir.z);

    let layers = asuint(mask.cb1[46].x);
    let interiorLayer = asuint(mask.cb1[46].y) != 0;
    let last = min(3u, interiorLayer ? layers - 2 : layers - 1);
    uint cascade = 0;
    [loop]
    while (cascade <= last && mask.cb1[cascade * 6 + 5].x < p.z)
        ++cascade;
    cascade = min(cascade, last);
    let offset = (max(0.0, 1.0 - abs(dot(mask.cb1[49].xyz, n))) + p.z * 0.1) * n * 0.1 + p;

    bool interior = layers - 1 == cascade && interiorLayer;
    float shadow = ShadowMaskLayer(offset, cascade, interior, cascade == last || interior);
    // Blended cascades cross-fade over the last 5% of a split.
    if (mask.cb1[47].z != 0.0)
    {
        let t = saturate(p.z / mask.cb1[cascade * 6 + 5].x);
        if (t > 0.95 && cascade < last)
        {
            let next = cascade + 1;
            let nextInterior = layers - 1 == next && interiorLayer;
            let other = ShadowMaskLayer(offset, next, nextInterior, next == last || nextInterior);
            shadow = (20.0 * (1.0 - t)) * shadow + (1.0 - (1.0 - t) * 20.0) * other;
        }
    }

    // The cloud layers are sampled before the exterior test, which reads a
    // texture: WGSL takes implicit derivatives only in uniform control flow.
    let q = float4(p, 1.0);
    let xy = float2(dot(q, mask.cb2[0]), dot(q, mask.cb2[1]));
    let t0 = gCloud0.Sample(gClouds, (mask.cb2[2].zw + xy) * mask.cb2[2].y).x;
    let t1 = gCloud1.Sample(gClouds, (mask.cb2[3].zw + xy) * mask.cb2[3].y).x;
    let t2 = gCloud2.Sample(gClouds, (mask.cb2[4].zw + xy) * mask.cb2[4].y).x;
    if (exterior > 0.0)
    {
        let c0 = saturate(mask.cb2[2].x * t0);
        let c1 = saturate(mask.cb2[3].x * t1);
        let c2 = saturate(mask.cb2[4].x * t2);
        shadow *= 1.0 - min(1.0, c0 + c1 + c2);
    }

    float inside = 1.0;
    if (exterior < 1.0 && interiorLayer)
    {
        let inner = layers - 1;
        let innerOffset = (max(0.0, 1.0 - abs(dot(mask.cb1[49].xyz, n))) + p.z * 0.1) * n * 0.1 + p;
        inside = ShadowMaskLayer(innerOffset, inner, true, true);
    }
    return float4(exterior * (shadow - inside) + inside, ao, exterior, 1.0);
}
