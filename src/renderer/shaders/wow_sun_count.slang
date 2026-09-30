// ============================================================================
// WhiteoutFlakes Renderer — World of Warcraft 12.1's sun query, as a count
//
// `SkyCelestial_RunOcclusionQuery` 0x1434856D0 draws a square at the sun body
// at the far end of its reversed depth, so its passing samples are the ones
// nothing was drawn over. The gfx layer has no occlusion query: one group
// counts the square's pixels whose depth copy lies at the far plane, and
// writes the total for the CPU (WowSunQueryService).
// ============================================================================

struct SunCountParams
{
    float4 edge[4]; // the square's edges in pixels: inside where dot(float3(p, 1), edge) >= 0
    int4 rect;      // its pixel bounds, clamped to the target: x0, y0, x1, y1 (exclusive)
    float4 far;     // .x the copy's depth at the far plane, less a margin
}

// The Vulkan backend's fixed compute layout: the constants, one texture, one buffer.
[[vk::binding(0, 0)]] ConstantBuffer<SunCountParams> gParams;
[[vk::binding(1, 0)]] Texture2D<float> gDepth;
[[vk::binding(2, 0)]] RWStructuredBuffer<uint> gCount;

static const uint kThreads = 256;
groupshared uint gPartial[kThreads];

[shader("compute")]
[numthreads(256, 1, 1)]
void csWowSunCount(uint3 tid : SV_GroupThreadID)
{
    let w = uint(max(gParams.rect.z - gParams.rect.x, 0));
    let h = uint(max(gParams.rect.w - gParams.rect.y, 0));
    let n = w * h;
    uint count = 0;
    [loop]
    for (uint i = tid.x; i < n; i += kThreads)
    {
        let p = int2(gParams.rect.x + int(i % w), gParams.rect.y + int(i / w));
        let c = float3(float2(p) + 0.5, 1.0);
        let e = min(min(dot(c, gParams.edge[0].xyz), dot(c, gParams.edge[1].xyz)),
                    min(dot(c, gParams.edge[2].xyz), dot(c, gParams.edge[3].xyz)));
        if (e >= 0.0 && gDepth.Load(int3(p, 0)) >= gParams.far.x)
            ++count;
    }
    gPartial[tid.x] = count;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint s = kThreads / 2; s > 0; s >>= 1)
    {
        if (tid.x < s)
            gPartial[tid.x] += gPartial[tid.x + s];
        GroupMemoryBarrierWithGroupSync();
    }
    if (tid.x == 0)
        gCount[0] = gPartial[0];
}
