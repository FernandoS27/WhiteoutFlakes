// ============================================================================
// WhiteoutFlakes Renderer — Diablo IV's decals, the passes around the module's
// programs (D4_VFX_PLAN.md V7)
//
// The box that marks where a decal holds the surface; and the viewer's ground
// [my call], which stands in for the terrain a decal mostly draws on: a plane
// with no colour of its own laid into the G-buffer behind everything, and its
// albedo afterwards, taken back to the decals' own by how much of a pixel
// they cover.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct D4DecalBoxCB
{
    float4 boxToClip[4]; // row vectors: a corner is x r0 + y r1 + z r2 + r3
}

[[vk::binding(0, 0)]] ConstantBuffer<D4DecalBoxCB> gBox : register(b0);

struct D4ScreenOut
{
    float4 position : SV_POSITION;
}

[shader("vertex")]
D4ScreenOut vsD4DecalBox(float3 corner : POSITION)
{
    D4ScreenOut o;
    o.position = corner.x * gBox.boxToClip[0] + corner.y * gBox.boxToClip[1] + corner.z * gBox.boxToClip[2] +
                 gBox.boxToClip[3];
    return o;
}

struct D4DecalGroundCB
{
    float4 plane;       // in view space, its normal the world's up
    float4 projectionX; // (P00, P20, P30), ndc x's terms of a view position
    float4 projectionY; // (P11, P21, P31)
    float4 projectionZ; // (P22, P32, P23, P33)
    float4 size;        // the target's, in pixels
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<D4DecalGroundCB> gGround : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gIn0 : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> gIn1 : register(t1);

struct D4GroundOut
{
    float4 cover : SV_Target0;    // r: the ground's pixel; a: how much of it is a decal's
    float4 normal : SV_Target1;
    float4 material : SV_Target2;
    float4 albedo : SV_Target3;
    float depth : SV_Depth;
}

[shader("fragment")]
D4GroundOut psD4DecalGround(D4ScreenOut input)
{
    let ndc = input.position.xy / gGround.size.xy * float2(2.0, -2.0) + float2(-1.0, 1.0);
    let px = gGround.projectionX;
    let py = gGround.projectionY;
    let pz = gGround.projectionZ;
    // A pixel's view positions are origin + z along, under either projection.
    let origin = float3((ndc.x * pz.w - px.z) / px.x, (ndc.y * pz.w - py.z) / py.x, 0.0);
    let along = float3((ndc.x * pz.z - px.y) / px.x, (ndc.y * pz.z - py.y) / py.x, 1.0);
    let slope = dot(gGround.plane.xyz, along);
    let z = -(gGround.plane.w + dot(gGround.plane.xyz, origin)) / slope;
    let depth = (z * pz.x + pz.y) / (z * pz.z + pz.w);
    if (!(z < 0.0) || !(depth > 0.0 && depth < 1.0))
        discard;
    D4GroundOut o;
    o.cover = float4(1.0, 0.0, 0.0, 0.0);
    // The G-buffer's standard surface (§10.1): the plane's normal, no
    // emission; rough, no metal, open; no colour.
    let n = gGround.plane.xyz;
    o.normal = float4(n.xy / sqrt(n.z * 8.0 + 8.0) + 0.5, 0.0, 0.0);
    o.material = float4(1.0, 16.0 / 255.0, 1.0, 0.0);
    o.albedo = float4(0.0, 0.0, 0.0, 0.0);
    o.depth = depth;
    return o;
}

// t0 RT3's albedo, t1 the cover: whole off the ground.
[shader("fragment")]
float4 psD4DecalAlbedo(D4ScreenOut input) : SV_Target
{
    let px = int3(int2(input.position.xy), 0);
    let albedo = gIn0.Load(px);
    let cover = gIn1.Load(px).a;
    return float4(cover > 0.0 ? saturate(albedo.rgb / cover) : float3(0.0, 0.0, 0.0), albedo.a);
}
