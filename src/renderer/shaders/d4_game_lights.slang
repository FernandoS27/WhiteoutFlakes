// ============================================================================
// WhiteoutFlakes Renderer — Diablo IV route B's lights, the passes between
// the game's programs (D4_ROUTE_B_PLAN.md P13, §10.2)
//
// The copy of device depth the light programs read at t4; the stencil mark
// they test, over every pixel route B drew; the ambient's add, which is
// `PostFX Ambient Upscale` at full resolution: the ambient target and the
// G-buffer's emission (2 AO albedo 2^(15 RT1.z - 8)); and the composite of
// the light buffer into the scene, with route B's depth in the scene's
// projection and, under the G-buffer profile, the linear depth and the view
// normal route A's opaque draws write; and that of the decals on the viewer's
// ground, by how much of it they cover. And the sky's cube turned to the camera.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct D4GameCompositeCB
{
    float4 routeB; // (P22, P32, P23, P33) of route B's projection
    float4 scene;  // the scene's
    uint4 ground;  // .x the viewer's ground is laid, its cover at t3
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<D4GameCompositeCB> gComposite : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gIn0 : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> gIn1 : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D<float4> gIn2 : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D<float4> gIn3 : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState gLinear : register(s0);

struct D4GameScreenOut
{
    float4 position : SV_POSITION;
}

// At the far plane: the mark's depth test GREATER passes where route B drew.
[shader("vertex")]
D4GameScreenOut vsD4GameScreen(uint vid : SV_VertexID)
{
    D4GameScreenOut o;
    let uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 1.0, 1.0);
    return o;
}

int3 Pixel(D4GameScreenOut input)
{
    return int3(int2(input.position.xy), 0);
}

[shader("fragment")]
void psD4GameMark(D4GameScreenOut input)
{
}

// t0: the depth-stencil's depth.
[shader("fragment")]
float psD4GameDepthCopy(D4GameScreenOut input) : SV_Target
{
    return gIn0.Load(Pixel(input)).x;
}

struct D4GameRefractionOut
{
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
}

// "PostFX Refraction Copy" (ps 3fb5e5658bdaf995) into targets of half size:
// t0 RT3's albedo, t1 RT1's normal decoded, linearly filtered [inferred: s0].
[shader("fragment")]
D4GameRefractionOut psD4GameRefractionCopy(D4GameScreenOut input)
{
    uint w, h;
    gIn0.GetDimensions(w, h);
    let uv = input.position.xy / float2(max(w / 2, 1u), max(h / 2, 1u));
    D4GameRefractionOut o;
    o.albedo = gIn0.Sample(gLinear, uv);
    let e = gIn1.Sample(gLinear, uv).xy * 4.0 - 2.0;
    let d = dot(e, e);
    o.normal = float4(e * sqrt(max(1.0 - d * 0.25, 0.0)), 1.0 - d * 0.5, 0.0);
    return o;
}

// t0 the ambient target, t1..t3 RT1..RT3.
[shader("fragment")]
float4 psD4GameAmbient(D4GameScreenOut input) : SV_Target
{
    let px = Pixel(input);
    let e = exp2(gIn1.Load(px).z * 15.0 - 8.0);
    let emission = 2.0 * gIn2.Load(px).z * gIn3.Load(px).rgb * (e < 0.00391155 ? 0.0 : e);
    return float4(max(gIn0.Load(px).rgb, 0.0) + emission, 1.0);
}

// @p viewZ, along the scene's view, as its device depth.
float DeviceDepth(float viewZ)
{
    let s = gComposite.scene;
    return (viewZ * s.x + s.y) / (viewZ * s.z + s.w);
}

// Route B's device depth as the scene's, or none where it drew nothing.
bool SceneDepth(int3 px, out float depth, out float viewZ)
{
    let d = gIn1.Load(px).x;
    let b = gComposite.routeB;
    // Route B's view looks down -z; the scene's down +z.
    viewZ = -(b.y - b.w * d) / (b.z * d - b.x);
    depth = DeviceDepth(viewZ);
    return d < 1.0;
}

// The viewer's ground, which psD4GameCompositeGround lays.
bool IsGround(int3 px)
{
    return gComposite.ground.x != 0 && gIn3.Load(px).r > 0.5;
}

struct D4GameCompositeOut
{
    float4 color : SV_Target0;
    float depth : SV_Depth;
}

// t0 the light buffer, t1 route B's depth.
[shader("fragment")]
D4GameCompositeOut psD4GameComposite(D4GameScreenOut input)
{
    let px = Pixel(input);
    D4GameCompositeOut o;
    float viewZ;
    if (!SceneDepth(px, o.depth, viewZ) || IsGround(px))
        discard;
    o.color = float4(gIn0.Load(px).rgb, 1.0);
    return o;
}

// t3 the ground's cover: its lit decals over what the scene shows there, a
// thousandth nearer than the ground lies, clear of the grid's lines on it.
[shader("fragment")]
D4GameCompositeOut psD4GameCompositeGround(D4GameScreenOut input)
{
    let px = Pixel(input);
    D4GameCompositeOut o;
    float viewZ;
    let cover = gIn3.Load(px).a;
    if (!SceneDepth(px, o.depth, viewZ) || !IsGround(px) || cover <= 0.0)
        discard;
    o.depth = DeviceDepth(viewZ * 0.999);
    o.color = float4(gIn0.Load(px).rgb, cover);
    return o;
}

struct D4GameCompositeMrtOut
{
    float4 color : SV_Target0;
    float linearDepth : SV_Target1;
    float4 normal : SV_Target2;
    float depth : SV_Depth;
}

// t2: RT1's spheremap view normal, which the scene's left-handed view holds
// with z mirrored, camera-facing as GTAO expects (d4_standard.slang D4Mrt).
[shader("fragment")]
D4GameCompositeMrtOut psD4GameCompositeMrt(D4GameScreenOut input)
{
    let px = Pixel(input);
    D4GameCompositeMrtOut o;
    if (!SceneDepth(px, o.depth, o.linearDepth) || IsGround(px))
        discard;
    o.color = float4(gIn0.Load(px).rgb, 1.0);
    let fenc = gIn2.Load(px).xy * 4.0 - 2.0;
    let f = dot(fenc, fenc);
    var n = normalize(float3(fenc * sqrt(max(1.0 - f / 4.0, 0.0)), -(1.0 - f / 2.0)));
    if (n.z > 0.0)
        n = -n;
    o.normal = float4(n * 0.5 + 0.5, 0.0);
    return o;
}

struct D4SkyTurnCB
{
    float4 turn;  // cos and sin of the way back, the face, the mip
    float4 scale; // .rgb
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<D4SkyTurnCB> gSkyTurn : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] TextureCubeArray<float4> gSky : register(t0);

// One face's mip of the weather's cube turned about +Z, at its strength. The
// programs read a cube along world directions, where the rig turns with the
// camera (D4LightRig).
[shader("fragment")]
float4 psD4GameSkyTurn(D4GameScreenOut input) : SV_Target
{
    let c = gSkyTurn.turn;
    let size = float(max(128 >> int(c.w), 1)); // D4SkyCube::kSize
    let uv = input.position.xy / size * 2.0 - 1.0;
    let face = int(c.z);
    float3 d;
    if (face == 0)
        d = float3(1.0, -uv.y, -uv.x);
    else if (face == 1)
        d = float3(-1.0, -uv.y, uv.x);
    else if (face == 2)
        d = float3(uv.x, 1.0, uv.y);
    else if (face == 3)
        d = float3(uv.x, -1.0, -uv.y);
    else if (face == 4)
        d = float3(uv.x, -uv.y, 1.0);
    else
        d = float3(-uv.x, -uv.y, -1.0);
    let from = float3(d.x * c.x - d.y * c.y, d.x * c.y + d.y * c.x, d.z);
    return float4(gSky.SampleLevel(gLinear, float4(from, 0.0), c.w).rgb * gSkyTurn.scale.rgb, 1.0);
}
