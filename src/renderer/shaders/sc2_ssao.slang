// ============================================================================
// WhiteoutFlakes Renderer — StarCraft II's ambient occlusion, as its Extreme
// preset runs it: psssao.fx PostProcessSSAO over the prepass, then the smart
// Gaussian blur of pspostprocess.fx (b_iInteriorBlur) twice. The screen mask
// (sc2_screen_mask.slang) takes the result to the ambient and fill lights.
//
// Everything is measured in game units: cb.unproject.w brings the depth there.
//
// The game makes its sample directions and its 256x256 noise anew at every
// start, so ours are only as good, never the same: the directions come from the
// host, and the noise is a hash that repeats every 256 pixels as the texture
// does. The blocking function is the game's own table lookup
// (b_iSSAOBlockerLookup), steps and all: its 256 entries span one game unit,
// so a light's 0.02 covers five of them.
//
// Binding offsets follow sc2_tonemap.slang.
// ============================================================================

static const int kSc2SsaoSamples = 24;

struct Sc2SsaoCB
{
    // .xy half the view's width and height at depth 1, .z the depth an
    // orthographic view is measured at, 0 for a perspective one
    // (sc2_unproject.h), in game units; .w scene units to game units.
    float4 unproject;
    // .xy the target's size, .z the samples of the coarse set, .w the largest
    // radius a sample takes over its depth (p_fSSAOLimiter).
    float4 size;
    // The coarse set and the detail one: .x radius, .y full-occlusion
    // distance, .z the range from there to none, .w power.
    float4 coarse;
    float4 detail;
    float4 points[kSc2SsaoSamples];
}

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<Sc2SsaoCB> cb : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float> gDepth : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> gNormal : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D<float> gAo : register(t2);

// Of the linear depth's clear, 1e5 (m3_deferred_light.slang).
static const float kBareDepth = 9.0e4;

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
VsOut vsSc2Ssao(uint vid : SV_VertexID)
{
    VsOut o;
    o.uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

// One entry of "SSAO blocking func": 0x1028315A0 at i / 255, cut to eight bits.
float blockerEntry(float i, float full, float range)
{
    let d = i / 255.0;
    if (d <= 0.01)
        return 0.0;
    let block = d < full ? 1.0 : max((full - d) / range + 1.0, 0.0);
    return floor(min(block, 1.0) * 255.0) / 255.0;
}

// The table through a linear, clamped sampler, at the distance itself.
float blocker(float distance, float full, float range)
{
    let x = clamp(distance * 256.0 - 0.5, 0.0, 255.0);
    let i = floor(x);
    return lerp(blockerEntry(i, full, range), blockerEntry(min(i + 1.0, 255.0), full, range), x - i);
}

float3 noiseVector(int2 pixel)
{
    // Jarzynski and Olano's pcg3d.
    uint3 v = uint3(uint(pixel.x) & 255u, uint(pixel.y) & 255u, 24u) * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v = v ^ (v >> uint3(16u, 16u, 16u));
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    let n = float3(v >> uint3(8u, 8u, 8u)) * (2.0 / 16777216.0) - 1.0;
    return n / max(length(n), 1e-4);
}

float3 storedNormal(int2 pixel)
{
    return normalize(gNormal.Load(int3(pixel, 0)).xyz * 2.0 - 1.0);
}

[shader("fragment")]
float4 psSc2Ssao(VsOut input) : SV_Target
{
    let pixel = int2(input.position.xy);
    let stored = gDepth.Load(int3(pixel, 0));
    if (stored >= kBareDepth)
        return float4(1.0, 1.0, 1.0, 1.0);
    let depth = stored * cb.unproject.w;
    let parallel = cb.unproject.z > 0.0;
    let reach = parallel ? cb.unproject.z : depth;
    let ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    let position = float3(ndc * cb.unproject.xy * reach, depth);
    let normal = storedNormal(pixel);
    let mirror = noiseVector(pixel);

    // The game holds the coarse radius down up close, and leaves the detail one.
    float coarseRadius = cb.coarse.x;
    if (coarseRadius > cb.size.w * reach)
        coarseRadius = cb.size.w * reach;

    let coarseCount = int(cb.size.z);
    float2 blocked = float2(0.0, 0.0);
    [loop]
    for (int i = 0; i < kSc2SsaoSamples; ++i)
    {
        let isDetail = i >= coarseCount;
        let set = isDetail ? cb.detail : cb.coarse;
        let p = cb.points[i].xyz;
        float3 toSample = normalize(p - 2.0 * dot(p, mirror) * mirror);
        if (dot(toSample, normal) < 0.0)
            toSample = -toSample;
        let at = position + toSample * (isDetail ? set.x : coarseRadius);
        // Outside the picture nothing blocks, and it counts as a sample.
        let atReach = parallel ? reach : at.z;
        let uv = at.xy / (cb.unproject.xy * atReach) * float2(0.5, -0.5) + 0.5;
        float block = 0.0;
        if (atReach > 0.0 && all(uv >= 0.0) && all(uv <= 1.0))
        {
            let there = min(int2(uv * cb.size.xy), int2(cb.size.xy) - 1);
            block = blocker(at.z - gDepth.Load(int3(there, 0)) * cb.unproject.w, set.y, set.z);
        }
        blocked += isDetail ? float2(0.0, block) : float2(block, 0.0);
    }
    float open = pow(max(1.0 - blocked.x / float(coarseCount), 0.0), cb.coarse.w);
    if (coarseCount < kSc2SsaoSamples)
        open = min(open, pow(max(1.0 - blocked.y / float(kSc2SsaoSamples - coarseCount), 0.0), cb.detail.w));
    return float4(open, open, open, open);
}

// Nine taps two texels apart, weighted by a Gaussian of sigma 3 over their
// places in the grid (0x102B656D0). A tap on another surface is left out.
[shader("fragment")]
float4 psSc2SsaoBlur(VsOut input) : SV_Target
{
    let pixel = int2(input.position.xy);
    let stored = gDepth.Load(int3(pixel, 0));
    if (stored >= kBareDepth)
        return float4(1.0, 1.0, 1.0, 1.0);
    let normal = storedNormal(pixel);
    let limit = int2(cb.size.xy) - 1;
    float sum = 0.0;
    float weight = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            let at = clamp(pixel + int2(x, y) * 2, int2(0, 0), limit);
            let own = x == 0 && y == 0;
            if (own || (dot(storedNormal(at), normal) >= 0.9 &&
                        abs(gDepth.Load(int3(at, 0)) - stored) * cb.unproject.w <= 0.01))
            {
                let w = exp(-float(x * x + y * y) / 18.0);
                sum += gAo.Load(int3(at, 0)) * w;
                weight += w;
            }
        }
    }
    let ao = sum / weight;
    return float4(ao, ao, ao, ao);
}
