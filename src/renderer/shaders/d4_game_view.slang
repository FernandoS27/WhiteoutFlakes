// ============================================================================
// WhiteoutFlakes Renderer — Diablo IV route B's G-buffer in the debug views
//
// Full-screen, over the scene's colour: where route B drew (its depth below
// 1 and not behind route A's), the channel the view names, decoded from the
// game's targets (D4_ROUTE_B_PLAN.md §10.1). RT1 holds the view normal as a
// spheremap, RT2 roughness, the metal class and AO, RT3 the albedo.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct D4GameViewCB
{
    uint4 ctl;              // .x the DebugView, .y the viewer's ground is laid
    float4 viewToWorld[3];  // the view's axes in the world
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<D4GameViewCB> gView : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gNormal : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> gMaterial : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D<float4> gAlbedo : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D<float> gDepth : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D<float> gSceneDepth : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D<float4> gGroundCover : register(t5);

struct D4GameViewVSOut
{
    float4 position : SV_POSITION;
}

[shader("vertex")]
D4GameViewVSOut vsD4GameView(uint vid : SV_VertexID)
{
    D4GameViewVSOut o;
    let uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float3 LinearToSrgb(float3 c)
{
    c = saturate(c);
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

[shader("fragment")]
float4 psD4GameView(D4GameViewVSOut input) : SV_Target
{
    let px = int3(int2(input.position.xy), 0);
    let d = gDepth.Load(px);
    // Off D3D12 route A draws the same surfaces too, at a depth a hair apart.
    if (d >= 1.0 || d > gSceneDepth.Load(px) + 1e-5)
        discard;
    // The ground shows only through the decals on it.
    let cover = gGroundCover.Load(px);
    if (gView.ctl.y != 0 && cover.r > 0.5 && cover.a < 0.5)
        discard;
    float3 c;
    switch (gView.ctl.x)
    {
    case 2: // Normal: the spheremap back to the view's normal, then the world's
    {
        let fenc = gNormal.Load(px).xy * 4.0 - 2.0;
        let f = dot(fenc, fenc);
        let n = float3(fenc * sqrt(max(1.0 - f / 4.0, 0.0)), 1.0 - f / 2.0);
        let w = n.x * gView.viewToWorld[0].xyz + n.y * gView.viewToWorld[1].xyz + n.z * gView.viewToWorld[2].xyz;
        c = normalize(w) * 0.5 + 0.5;
        break;
    }
    case 10: // Roughness
        c = gMaterial.Load(px).xxx;
        break;
    case 11: // Metalness: y = round(7m)·32/255 + 16/255
        c = saturate(round((gMaterial.Load(px).y * 255.0 - 16.0) / 32.0) / 7.0).xxx;
        break;
    case 12: // MaterialAo
        c = gMaterial.Load(px).zzz;
        break;
    default: // Albedo: the sRGB target reads linear; the view shows it as stored
        c = LinearToSrgb(gAlbedo.Load(px).rgb);
        break;
    }
    return float4(c, 1.0);
}
