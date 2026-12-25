// ============================================================================
// WhiteoutFlakes Renderer — Diablo IV's temporal anti-aliasing
// (specs/D4_ANTIALIASING.md)
//
// `PostFX Temporal AA` and its Low variant, on the linear scene after the
// transparent pass and before the distortion, bloom and the display map. Each
// frame is drawn at another of eight places inside its pixels; the resolve
// follows a pixel's surface back to the last result, clips that to what the
// pixel's neighbours show now, and mixes this frame in by how far the two are
// apart and by the pixel's weight.
//
//   psD4TaaWeight*   `PostFX TemporalAA Type Weight`: each pixel's weight, by
//                    the stencil its draw left. The game keeps it in its
//                    scene's alpha, which this frame's scene has not.
//   psD4TaaResolve   the game's program, written out.
//   psD4TaaCopy      the result back into the scene, as the game copies it on.
//
// Two parts are the viewer's. A pixel the module's G-buffer did not draw (the
// grid, route A's surfaces, the background) has no velocity, which the game's
// always has, so the camera's motion at its depth stands in. And a surface at
// rest takes less of each frame: the game's weight for an actor, set for one
// that moves, leaves the jitter to be seen on its edges when nothing does.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct D4TaaCB
{
    float4 metrics;        // 1/w, 1/h, w, h
    float4 projection;     // the scene's (P22, P32, P23, P33), for a depth's distance
    float4 gameProjection; // the G-buffer's
    float4 params;         // .x a centimetre in scene units, .y 1 with the G-buffer's velocity,
                           // .z 1 for the Low variant, .w 1 with a last result to read
    float4 jitter;         // .xy this frame's, in NDC
    float4 weights;        // .x transparent, .y no anti-aliasing, .z the most at rest
    float4x4 invViewProj;  // this frame's scene's, jittered as drawn
    float4x4 prevViewProj; // the last frame's, without its jitter
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<D4TaaCB> gTaa : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gScene : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> gHistory : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D<float> gWeight : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D<float4> gVelocity : register(t3); // RT0
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D<float> gSceneDepth : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D<float> gGameDepth : register(t5); // the G-buffer's
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState gLinear : register(s0);

struct D4TaaVsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
D4TaaVsOut vsD4Taa(uint vid : SV_VertexID)
{
    D4TaaVsOut o;
    o.uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

[shader("fragment")]
float4 psD4TaaWeightTransparent(D4TaaVsOut input) : SV_Target
{
    return gTaa.weights.xxxx;
}

[shader("fragment")]
float4 psD4TaaWeightNone(D4TaaVsOut input) : SV_Target
{
    return gTaa.weights.yyyy;
}

int2 Clamped(int2 px)
{
    return clamp(px, int2(0, 0), int2(gTaa.metrics.zw) - 1);
}

// The way from the eye to device depth `d` of projection `p`, and back.
float Distance(float d, float4 p)
{
    return abs((p.y - d * p.w) / (d * p.z - p.x));
}

float SceneDistance(int2 px)
{
    return Distance(gSceneDepth.Load(int3(px, 0)), gTaa.projection);
}

float SceneDepth(float distance)
{
    let p = gTaa.projection;
    return (distance * p.x + p.y) / (distance * p.z + p.w);
}

// RT0's velocity (gbuffer::encodeVelocity): the UV moved by since the last
// frame, y down, an exponent of two for each axis in z's nibbles.
float2 DecodeVelocity(float3 rt0)
{
    let e = rt0.z * 15.9375;
    return (rt0.xy * 2.0 - 1.0) * exp2(float2(trunc(e), frac(e) * 16.0) - 15.0);
}

// What the camera's own motion gives a point at pixel `uv` and depth `d`.
float2 CameraMotion(float2 uv, float d)
{
    let ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    let world = mul(float4(ndc, d, 1.0), gTaa.invViewProj);
    let last = mul(float4(world.xyz / world.w, 1.0), gTaa.prevViewProj);
    let moved = (ndc - gTaa.jitter.xy - last.xy / max(last.w, 1e-6)) * float2(0.5, -0.5);
    return last.w > 1e-6 ? moved : float2(0.0, 0.0);
}

float2 MotionAt(int2 px)
{
    var d = gSceneDepth.Load(int3(px, 0));
    var drawn = false;
    if (gTaa.params.y > 0.5)
    {
        let game = gGameDepth.Load(int3(px, 0));
        let at = SceneDistance(px);
        let there = Distance(game, gTaa.gameProjection);
        drawn = game < 1.0 && abs(there - at) <= at * 0.001;
        // Nearer than the scene, it is the ground the decals lie on.
        d = game < 1.0 && there < at ? SceneDepth(there) : d;
    }
    let camera = CameraMotion((float2(px) + 0.5) * gTaa.metrics.xy, d);
    return drawn ? DecodeVelocity(gVelocity.Load(int3(px, 0)).xyz) : camera;
}

// YCoCg over 1 + Y, so one bright sample cannot outweigh the rest.
float3 ToWeighted(float3 c)
{
    let y = dot(c, float3(0.25, 0.5, 0.25));
    return float3(y, 0.5 * (c.r - c.b), dot(c, float3(-0.25, 0.5, -0.25))) / (y + 1.0);
}

float3 FromWeighted(float3 c)
{
    let u = c / max(1.0 - c.x, 0.0001);
    let t = u.x - u.z;
    return clamp(float3(t + u.y, u.x + u.z, t - u.y), 0.0, 65504.0);
}

static const int2 kDiagonal[4] = { int2(-2, -2), int2(2, -2), int2(-2, 2), int2(2, 2) };
// The Low variant's four come first.
static const int2 kAround[8] = { int2(0, -1), int2(-1, 0), int2(1, 0), int2(0, 1),
                                 int2(-1, -1), int2(1, -1), int2(-1, 1), int2(1, 1) };

float3 SceneAt(int2 px)
{
    return ToWeighted(gScene.Load(int3(Clamped(px), 0)).rgb);
}

[shader("fragment")]
float4 psD4TaaResolve(D4TaaVsOut input) : SV_Target
{
    let px = int2(input.position.xy);
    if (gTaa.params.w < 0.5)
        return float4(gScene.Load(int3(px, 0)).rgb, 1.0);

    // The nearest of the pixel and four diagonal ones two away leads, so an
    // edge moves with what is in front.
    var lead = px;
    var nearest = SceneDistance(px) - gTaa.params.x;
    for (int i = 0; i < 4; ++i)
    {
        let at = Clamped(px + kDiagonal[i]);
        let there = SceneDistance(at);
        if (there < nearest)
        {
            nearest = there;
            lead = at;
        }
    }
    let uv = input.position.xy * gTaa.metrics.xy;
    let from = uv - MotionAt(lead);

    let current = SceneAt(px);
    var low = current;
    var high = current;
    let taps = gTaa.params.z > 0.5 ? 4 : 8;
    for (int i = 0; i < taps; ++i)
    {
        let c = SceneAt(px + kAround[i]);
        low = min(low, c);
        high = max(high, c);
    }

    // The last result, moved toward the box's centre until it is inside.
    let last = ToWeighted(gHistory.SampleLevel(gLinear, from, 0.0).rgb);
    let centre = (low + high) * 0.5;
    let off = last - centre;
    let reach = (high - centre) / max(abs(off), 1e-7);
    let kept = centre + off * saturate(min(min(reach.x, reach.y), reach.z));

    // How far its luma is from the box's nearer side, times the weight.
    let d = min(abs(low.x - last.x), abs(high.x - last.x));
    let outside = any(abs(from - 0.5) > 0.5);
    let given = gWeight.Load(int3(px, 0));
    let moved = saturate(length((uv - from) * gTaa.metrics.zw));
    let weight = given >= gTaa.weights.y ? given : lerp(min(given, gTaa.weights.z), given, moved);
    let mix = outside ? 1.0 : saturate(d * weight / max(high.x - low.x + d, 1e-7));
    return float4(FromWeighted(lerp(kept, current, mix)), 1.0);
}

[shader("fragment")]
float4 psD4TaaCopy(D4TaaVsOut input) : SV_Target
{
    return gHistory.Load(int3(int2(input.position.xy), 0));
}
