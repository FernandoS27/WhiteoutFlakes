// ============================================================================
// WhiteoutFlakes Renderer — World of Warcraft 12.1's light buffer (t11)
//
// Full-screen and additive, 32 lights a draw. Every `.m2` point light and
// `.wmo` light adds (att·colour)²·max(N·L, 0) at each pixel of the prepass, the
// position from the depth copy and the normal from the prepass target, left as
// decoded (`LightBufferOmni`, M2_FLAGS_RE.md §5.1e). The lit opaque models
// take its square root back: sqrt(c² + t11·A²).
// ============================================================================

import wow_light;

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

static const int kLightBufferBatch = 32;

struct LightBufferCB
{
    float4x4 invViewProj;
    float4x4 viewToWorld;  // the prepass normals' view space to the world
    float4 cameraPos;      // .xyz renderer units
    float4 cameraForward;  // .xyz the depth copy's axis
    float4 viewport;       // .xy size in pixels
    float4 count;          // .x lights in this draw
    float4 lightPos[kLightBufferBatch];   // .xyz world, .w attenuation start
    float4 lightColor[kLightBufferBatch]; // .rgb colour, .w 1/(end − start)
    // WowPointLightTerm's other four rows.
    float4 lightOuter[kLightBufferBatch];
    float4 lightShape[kLightBufferBatch];
    float4 lightAxis[kLightBufferBatch];
    float4 lightCone[kLightBufferBatch];
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<LightBufferCB> gLights : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float> gDepth : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D gNormals : register(t1);

struct LightBufferVSOut
{
    float4 position : SV_POSITION;
}

[shader("vertex")]
LightBufferVSOut vsLightBuffer(uint vid : SV_VertexID)
{
    LightBufferVSOut o;
    let uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

[shader("fragment")]
float4 psLightBuffer(LightBufferVSOut input) : SV_Target
{
    let pixel = int2(input.position.xy);
    let depth = gDepth.Load(int3(pixel, 0));
    let uv = input.position.xy / gLights.viewport.xy;
    let ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    let n = mul(float4(ndc, 0.0, 1.0), gLights.invViewProj);
    let f = mul(float4(ndc, 1.0, 1.0), gLights.invViewProj);
    let dir = normalize(f.xyz / f.w - n.xyz / n.w);
    let P = gLights.cameraPos.xyz + dir * (depth / dot(dir, gLights.cameraForward.xyz));
    let Nv = gNormals.Load(int3(pixel, 0)).xyz * 2.0 - 1.0;
    let N = mul(float4(Nv, 0.0), gLights.viewToWorld).xyz;

    float3 sum = float3(0.0, 0.0, 0.0);
    let count = int(gLights.count.x + 0.5);
    [loop]
    for (int i = 0; i < count; ++i)
        sum += WowPointLightTerm(gLights.lightPos[i], gLights.lightColor[i], gLights.lightOuter[i],
                                 gLights.lightShape[i], gLights.lightAxis[i], gLights.lightCone[i], P, N);
    return float4(sum, 1.0);
}
