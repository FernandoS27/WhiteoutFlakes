// ============================================================================
// WhiteoutFlakes Renderer — World of Warcraft 12.1's M2 box decal
//
// A `flags2 & 2` batch drawn as 12.1's `Decal` effect does it (M2_FLAGS_RE.md
// §5.1a): the box's back faces, no depth test, and the stencil deciding which
// surfaces receive it. Each pixel takes its position from the depth copy,
// keeps it only inside the box, and maps the batch's textures down world Z.
// ============================================================================

import wow_light;

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct M2DecalData
{
    float4x4 boxToWorld;   // the unit cube (±0.5) to world, through the model
    float4x4 viewProj;
    float4x4 invViewProj;
    float4x4 worldToModel; // to model space, in yards, for the box clip
    float4x4 texMtx0;
    float4x4 texMtx1;
    float4x4 viewToWorld;  // the normal target's view space back to the world
    float4 cameraPos;    // .xyz renderer units
    float4 viewAxis;     // the depth copy's forward axis
    float4 viewport;     // .xy size, .zw its reciprocal
    float4 clipSize;     // .xyz the clip box, centred on the model origin
    float4 planeU;       // u = dot(xyz, P) + w, P in renderer units
    float4 planeV;
    float4 color;        // .rgb sat(diffuse · track + emissive), .a the decal's alpha A
    float4 params;       // .x the texture product's gain (1, 2, 4), .y additive, .z lit
    WowLightBlock light; // the world's, not the model's
    float4 fogMode;      // .x the fog mode, .y 1 for blend 7, .z the fog's strength
    WowFogSet fog;
}

// Both stages read it, so it stays on the vertex slot (m2_combiners.slang).
[[vk::binding(0, 0)]] ConstantBuffer<M2DecalData> decal : register(b0);

[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D tex0 : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D tex1 : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D tex2 : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D<float> depthCopy : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D normals : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D lightBuffer : register(t5);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState samp0 : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState samp1 : register(s1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 2)]] SamplerState samp2 : register(s2);

struct M2DecalVSOut
{
    float4 position : SV_POSITION;
    float3 facePos  : TEXCOORD0; // the box face, world space
}

// Twelve triangles, each wound counter-clockwise seen from outside.
static const float3 kCorner[8] = {
    float3(-0.5, -0.5, -0.5), float3(0.5, -0.5, -0.5), float3(0.5, 0.5, -0.5), float3(-0.5, 0.5, -0.5),
    float3(-0.5, -0.5, 0.5),  float3(0.5, -0.5, 0.5),  float3(0.5, 0.5, 0.5),  float3(-0.5, 0.5, 0.5),
};
static const uint kCubeIndex[36] = {
    0, 3, 2, 0, 2, 1, // -z
    4, 5, 6, 4, 6, 7, // +z
    0, 1, 5, 0, 5, 4, // -y
    3, 7, 6, 3, 6, 2, // +y
    0, 4, 7, 0, 7, 3, // -x
    1, 2, 6, 1, 6, 5, // +x
};

[shader("vertex")]
M2DecalVSOut vsM2Decal(uint vid : SV_VertexID)
{
    M2DecalVSOut o;
    let world = mul(float4(kCorner[kCubeIndex[vid]], 1.0), decal.boxToWorld);
    o.position = mul(world, decal.viewProj);
    o.facePos = world.xyz;
    return o;
}

[shader("fragment")]
float4 psM2Decal(M2DecalVSOut input) : SV_Target
{
    // The receiver: the pixel's ray, out to the depth the copy holds.
    let scene = depthCopy.Load(int3(int2(input.position.xy), 0));
    let ndc = float2(input.position.x * decal.viewport.z * 2.0 - 1.0,
                     1.0 - input.position.y * decal.viewport.w * 2.0);
    let n = mul(float4(ndc, 0.0, 1.0), decal.invViewProj);
    let f = mul(float4(ndc, 1.0, 1.0), decal.invViewProj);
    let dir = normalize(f.xyz / f.w - n.xyz / n.w);
    let P = decal.cameraPos.xyz + dir * (scene / dot(dir, decal.viewAxis.xyz));

    let uv = float2(dot(decal.planeU.xyz, P) + decal.planeU.w, dot(decal.planeV.xyz, P) + decal.planeV.w);
    let uvw = float4(uv, 0.0, 1.0);
    // Every derivative ahead of the clip's discard. One gradient for all three
    // textures, and none past a hundred pixels' worth: the map jumps wherever
    // the depth does.
#if defined(WGSL_TARGET) || defined(METAL_TARGET)
    // Slang has no coarse derivative for WGSL or Metal; the fine one differs within a quad.
    float2 gx = ddx(uv);
    float2 gy = ddy(uv);
#else
    float2 gx = ddx_coarse(uv);
    float2 gy = ddy_coarse(uv);
#endif
    let limit = 100.0 * decal.viewport.zw;
    gx = select(abs(gx) > limit.xx, float2(0.0, 0.0), gx);
    gy = select(abs(gy) > limit.yy, float2(0.0, 0.0), gy);
    // The receiver's normal: the prepass target's, decoded and left unnormalised
    // as 12.1's diffuse term takes it.
    let Nv = normals.Load(int3(int2(input.position.xy), 0)).xyz * 2.0 - 1.0;
    let N = mul(float4(Nv, 0.0), decal.viewToWorld).xyz;

    let pm = mul(float4(P, 1.0), decal.worldToModel).xyz;
    if (any(abs(pm / decal.clipSize.xyz) > 0.5))
        discard;
    let t0 = tex0.SampleGrad(samp0, mul(uvw, decal.texMtx0).xy, gx, gy);
    let t1 = tex1.SampleGrad(samp1, mul(uvw, decal.texMtx1).xy, gx, gy);
    let t2 = tex2.SampleGrad(samp2, uv, gx, gy);
    let T = t0 * t1 * t2 * decal.params.x;

    let A = decal.color.a;
    let a43 = saturate(4.0 * A / 3.0);
    float aPre = 0.0;
    if (T.a > 0.0)
    {
        let e = saturate(saturate(T.a) + a43 - 1.0);
        aPre = e < 1e-5 ? 0.0 : e;
    }
    // Faded toward the box's top and bottom.
    let q = min(pow(2.0 * abs(pm.z / decal.clipSize.z), 3.0), 1.0);
    let zf = 1.0 - (3.0 - 2.0 * q) * q * q;

    float3 albedo = T.rgb * A * decal.color.rgb;
    if (decal.params.y > 0.5)
        albedo *= a43 * zf;
    if (decal.params.z > 0.5)
    {
        // A positional sun falls off from the box face the pixel was drawn for,
        // not from the receiver (the retail program's `cb8[4] − v3`).
        let lsum = lightBuffer.Load(int3(int2(input.position.xy), 0)).rgb;
        albedo *= WowLightFactor(WowAmbientDirect(decal.light, N, input.facePos), lsum);
    }
    return WowApplyFog(decal.fog, float4(albedo, aPre * zf * A), P, decal.fogMode.x,
                       decal.fogMode.y > 0.5, true, decal.fogMode.z);
}
