// ============================================================================
// WhiteoutFlakes Renderer — the scene depth copy (World of Warcraft 12.1's t10)
//
// Full-screen. Turns the depth buffer the opaque pass left into linear view
// depth, the distance along the camera's forward axis in renderer units, which
// is what 12.1's soft particles, soft-edged geometry and M2 decals read
// (M2_FLAGS_RE.md §3.9a, §5.2). With a ground plane the grid stands in for the
// terrain, which in the game is opaque and in the copy.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct DepthCopyCB
{
    // Row-vector projection terms: clip.z = z·P22 + P32, clip.w = z·P23 + P33.
    float4 proj; // (P22, P32, P23, P33)
    float4x4 invViewProj;
    float4 cameraPos;     // .xyz; .w = 1 when a ground plane is in the copy
    float4 cameraForward; // .xyz; .w = the ground's height
    float4 viewport;      // .xy size in pixels; .z = 1 writes device depth
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<DepthCopyCB> gCopy : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float> gDepth : register(t0);

struct DepthCopyVSOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
DepthCopyVSOut vsDepthCopy(uint vid : SV_VertexID)
{
    DepthCopyVSOut o;
    o.uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

[shader("fragment")]
float psDepthCopy(DepthCopyVSOut input) : SV_Target
{
    let d = gDepth.Load(int3(int2(input.position.xy), 0));
    let p = gCopy.proj;
    float depth = abs((p.y - d * p.w) / (d * p.z - p.x));
    bool grounded = false;

    if (gCopy.cameraPos.w > 0.5)
    {
        let pixel = input.position.xy / gCopy.viewport.xy;
        let ndc = float2(pixel.x * 2.0 - 1.0, 1.0 - pixel.y * 2.0);
        let n = mul(float4(ndc, 0.0, 1.0), gCopy.invViewProj);
        let f = mul(float4(ndc, 1.0, 1.0), gCopy.invViewProj);
        let o = n.xyz / n.w;
        let dir = f.xyz / f.w - o;
        let ground = gCopy.cameraForward.w;
        // Seen from above only: the terrain has no underside.
        if (gCopy.cameraPos.z > ground && dir.z < 0.0)
        {
            let hit = o + dir * ((ground - o.z) / dir.z);
            let g = dot(hit - gCopy.cameraPos.xyz, gCopy.cameraForward.xyz);
            if (g < depth)
            {
                depth = g;
                grounded = true;
            }
        }
    }
    // Device depth, for programs that invert it themselves (Diablo III's soft
    // particles): the buffer's own value, or the ground's projected back.
    if (gCopy.viewport.z > 0.5)
        return grounded ? (p.y - depth * p.x) / (p.w - depth * p.z) : d;
    return depth;
}

// The terrain's stencil mark, from a plane at the ground's height. Its
// pipeline replaces the stencil wherever it passes the depth and writes no
// colour; the same plane writes the terrain's normal into the prepass target.
struct GroundMarkCB
{
    float4x4 viewProj;
    float4 plane; // .x height, .y half extent
    float4 color;
}

[[vk::binding(1, 0)]] ConstantBuffer<GroundMarkCB> gGround : register(b1);

static const float2 kGroundCorner[6] = {
    float2(-1.0, -1.0), float2(1.0, -1.0), float2(1.0, 1.0),
    float2(-1.0, -1.0), float2(1.0, 1.0), float2(-1.0, 1.0),
};

[shader("vertex")]
float4 vsGroundMark(uint vid : SV_VertexID) : SV_POSITION
{
    let c = kGroundCorner[vid] * gGround.plane.y;
    return mul(float4(c, gGround.plane.x, 1.0), gGround.viewProj);
}

[shader("fragment")]
float4 psGroundMark() : SV_Target
{
    return gGround.color;
}
