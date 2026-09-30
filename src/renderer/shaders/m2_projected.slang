// ============================================================================
// WhiteoutFlakes Renderer — World of Warcraft 12.1's projected M2 batch
//
// A `flags & 4` batch drawn as 12.1's `Projected_*` programs draw it
// (M2_FLAGS_RE.md §5.1b): on its receivers' own geometry, which here is the
// ground the grid stands for, textured by the projector's planar map and
// faded toward the top and bottom of its height.
// ============================================================================

import wow_light;

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct M2ProjectedData
{
    float4x4 viewProj;
    float4x4 texMtx0;
    float4x4 texMtx1;
    float4 rect;         // the receiver chunks (x0, y0, x1, y1), renderer units
    float4 ground;       // .x the ground's height
    float4 planeU;       // u = dot(xyz, P) + w, P in renderer units
    float4 planeV;
    float4 planeW;       // the height through the projector, 0..1
    float4 color;        // .rgb M2ProjectedColorFor, .a the batch's alpha × distance fade
    // .x program (1 single, 2 two, 3 three, 4 add single), .y lit, .z M2ShaderBlend
    float4 params;
    WowLightBlock light;
    float4 fogMode;      // .x the blend's fog mode, .z the fog's strength
    WowFogSet fog;
}

// Both stages read it, so it stays on the vertex slot (m2_combiners.slang).
[[vk::binding(0, 0)]] ConstantBuffer<M2ProjectedData> proj : register(b0);

[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D tex0 : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D tex1 : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D tex2 : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState samp0 : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState samp1 : register(s1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 2)]] SamplerState samp2 : register(s2);

struct M2ProjectedVSOut
{
    float4 position : SV_POSITION;
    float3 world    : TEXCOORD0;
}

static const float2 kRectCorner[6] = {
    float2(0.0, 0.0), float2(1.0, 0.0), float2(1.0, 1.0),
    float2(0.0, 0.0), float2(1.0, 1.0), float2(0.0, 1.0),
};

[shader("vertex")]
M2ProjectedVSOut vsM2Projected(uint vid : SV_VertexID)
{
    M2ProjectedVSOut o;
    let c = kRectCorner[vid];
    o.world = float3(lerp(proj.rect.x, proj.rect.z, c.x), lerp(proj.rect.y, proj.rect.w, c.y), proj.ground.x);
    o.position = mul(float4(o.world, 1.0), proj.viewProj);
    return o;
}

[shader("fragment")]
float4 psM2Projected(M2ProjectedVSOut input) : SV_Target
{
    let P = input.world;
    let uv = float2(dot(proj.planeU.xyz, P) + proj.planeU.w, dot(proj.planeV.xyz, P) + proj.planeV.w);
    let w = dot(proj.planeW.xyz, P) + proj.planeW.w;
    let f = saturate(min(6.0 * w, 6.0 - 6.0 * w));
    let uvw = float4(uv, 0.0, 1.0);

    let program = int(proj.params.x + 0.5);
    float4 t;
    if (program == 2)
        t = 2.0 * tex0.Sample(samp0, mul(uvw, proj.texMtx0).xy) * tex1.Sample(samp1, mul(uvw, proj.texMtx1).xy);
    else if (program == 3)
        t = 4.0 * tex0.Sample(samp0, mul(uvw, proj.texMtx0).xy) * tex1.Sample(samp1, mul(uvw, proj.texMtx1).xy) *
            tex2.Sample(samp2, uv);
    else
        t = tex0.Sample(samp0, uv);

    // The texture's alpha, which the opaque blend drops; the additive single adds
    // one wherever the height fade leaves any of it. The alpha key's permutation
    // (perm 3 of every `proj_*` program) discards it under 128/255 and writes 1.
    let bm = proj.params.z;
    float aTex = program == 4 ? t.a + (f > 0.0 ? 1.0 : 0.0) : t.a;
    if (abs(bm - 2.0) < 0.5 && aTex < 0.501960814)
        discard;
    if (bm > 0.5 && bm < 2.5)
        aTex = 1.0;
    // 12.1's k: the batch's alpha and, but for the additive single, the height fade.
    let k = proj.color.a * (program == 4 ? 1.0 : f);
    float3 rgb = proj.color.rgb * t.rgb;
    if (proj.params.y > 0.5)
    {
        // The ground's normal is up. Receivers light through the forward
        // clusters, which hold no lights here.
        rgb *= WowLightFactor(WowAmbientDirect(proj.light, float3(0.0, 0.0, 1.0), P),
                              float3(0.0, 0.0, 0.0));
    }
    // The additive single, drawn under Mod, turns white past the height fade:
    // + (1 − f) after the light, where Mod leaves the receiver as it was.
    if (program == 4)
        rgb += 1.0 - f;
    // Blend 7 multiplies colour by k alone, never the texture's alpha.
    let premultiplied = bm > 3.5;
    if (premultiplied)
        rgb *= k;
    return WowApplyFog(proj.fog, float4(rgb, aTex * k), P, proj.fogMode.x, premultiplied, true,
                       proj.fogMode.z);
}
