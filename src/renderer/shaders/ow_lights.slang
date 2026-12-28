// ============================================================================
// WhiteoutFlakes Renderer — Overwatch's light pass.
//
// Full-screen, inside the scene pass: lights what ow_gbuffer.slang wrote and
// lays it into the scene with its depth, before the surfaces that are lit where
// they are drawn. A pixel no surface was drawn to is left as it is.
// ============================================================================

import ow_light;
import ow_nodes;

[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gColor : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> gSurface : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D<float4> gNormal : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D<float4> gLighting : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D<float> gDepth : register(t4);
// The skins' one lookup (OwSurfaceDesc::kSkinTable).
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D texSkinTable : register(t5);

struct OwScreen
{
    float4 position : SV_POSITION;
}

[shader("vertex")]
OwScreen vsOwLights(uint vid : SV_VertexID)
{
    OwScreen o;
    let uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

struct OwScene
{
    float4 color       : SV_Target0;
    float  linearDepth : SV_Target1; // OwLinearDepth
    float4 normal      : SV_Target2; // OwSidecarNormal
    float  depth       : SV_Depth;
}

float DepthAt(int2 pixel, int2 size)
{
    return gDepth.Load(int3(clamp(pixel, int2(0, 0), size - 1), 0));
}

float3 WorldAt(int2 pixel, int2 size, float depth)
{
    let uv = (float2(pixel) + 0.5) / float2(size);
    let p = mul(float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0), pass.invViewProj);
    return p.xyz / p.w;
}

// Along one screen axis, on the side whose depth is nearer this pixel's: the
// other may be another surface's.
float3 Along(int2 pixel, int2 step, int2 size, float depth, float3 here)
{
    let before = DepthAt(pixel - step, size);
    let after = DepthAt(pixel + step, size);
    if (abs(after - depth) <= abs(before - depth))
        return WorldAt(pixel + step, size, after) - here;
    return here - WorldAt(pixel - step, size, before);
}

// The face's own normal, toward the camera: the targets hold the map's.
float3 FaceNormal(int2 pixel, int2 size, float depth, float3 here, float3 v)
{
    let n = cross(Along(pixel, int2(1, 0), size, depth, here), Along(pixel, int2(0, 1), size, depth, here));
    let len = length(n);
    if (len < 1e-12)
        return v;
    return n * (dot(n, v) < 0.0 ? -1.0 : 1.0) / len;
}

[shader("fragment")]
OwScene psOwLights(OwScreen input)
{
    let pixel = int2(input.position.xy);
    uint w, h;
    gDepth.GetDimensions(w, h);
    let size = int2(w, h);
    let depth = DepthAt(pixel, size);
    if (depth >= 1.0)
        discard;
    let at = int3(pixel, 0);
    let g1 = gSurface.Load(at);
    let g3 = gLighting.Load(at);

    OwSurface s;
    s.model = OwUnpackLightModel(g3.g);
    s.base = gColor.Load(at).rgb;
    let g2 = gNormal.Load(at);
    s.normal = OwWorldNormal(OwUnpackNormal(g2.rg));
    s.reflectance = g1.r;
    s.roughness = g1.b;
    s.occlusion = g3.r;
    s.emission = s.base * g1.g;
    // Which of them it is the light model says.
    s.bend = g1.a;
    s.sheen = float3(g1.a, g2.ba);
    s.held = g3.b;
    s.glint = float2(g1.a, g2.b);
    s.coat = g1.a;
    s.coatNormal = s.model == kOwLightCoat ? OwWorldNormal(OwUnpackNormal(g2.ba)) : s.normal;

    let worldPos = WorldAt(pixel, size, depth);
    let v = OwToEye(worldPos);
    let l = pass.keyDir.xyz;
    let shadow = OwKeyShadow(worldPos, FaceNormal(pixel, size, depth, worldPos, v));
    let r = OwReflectanceOf(s);
    OwLit lit = OwUnlit();
    if (s.model == kOwLightSkin)
        OwLightSkin(s, r, texSkinTable, l, v, pass.keyColor.rgb, shadow, lit);
    else if (s.model != kOwLightNone)
        OwLightPlain(s, r, l, v, pass.keyColor.rgb, shadow, lit);
    if (s.model != kOwLightNone)
        OwLightAround(s, r, v, OwMirrorShare(s.occlusion, dot(s.normal, v), s.roughness), lit);

    OwScene o;
    o.color = float4(lit.diffuse + lit.specular + s.emission, 1.0);
    o.linearDepth = OwLinearDepth(worldPos);
    o.normal = OwSidecarNormal(s.normal);
    o.depth = depth;
    return o;
}
