// ============================================================================
// WhiteoutFlakes Renderer — the ground under a StarCraft II model.
//
// A level floor that shows nothing of itself: over the background it lays what
// the key's shadow and the AO take from a terrain's light, as a factor, and
// into the G-buffer a grey the local lights add onto. Seen from above only.
// ============================================================================

import m3_sidecar;

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct Sc2GroundCB
{
    float4x4 viewProj;
    float4 plane;     // .xy the quad's centre, .z its height, .w half its side
    // The floor's linear depth, exact at each pixel (Sc2GroundLens): .xyz
    // over (ndc, 1) is it in a parallel view (.w 1), its reciprocal otherwise.
    float4 lens;
    float4 size; // .xy the target's
    float4 normal;    // the G-buffer's, packed
    // What the scene light lays on a level floor.
    float4 ambient; // darkened by the AO, up to .w from the camera
    float4 key;     // darkened by the shadow
    float4 rest;
}

[[vk::binding(0, 0)]] ConstantBuffer<Sc2GroundCB> gGround : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gMask : register(t0);

struct VsOut
{
    float4 position : SV_POSITION;
}

static const float2 kCorner[6] = {
    float2(-1.0, -1.0), float2(1.0, -1.0), float2(1.0, 1.0),
    float2(-1.0, -1.0), float2(1.0, 1.0), float2(-1.0, 1.0),
};

[shader("vertex")]
VsOut vsSc2Ground(uint vid : SV_VertexID)
{
    VsOut o;
    let world = float3(gGround.plane.xy + kCorner[vid] * gGround.plane.w, gGround.plane.z);
    o.position = mul(float4(world, 1.0), gGround.viewProj);
    return o;
}

struct PrepassOut
{
    float  linearDepth : SV_Target0;
    float4 normalSpec  : SV_Target1;
}

// Not interpolated: over so wide a quad that is off by more than the AO's
// closest blockers are.
float GroundDepth(float4 position)
{
    let uv = position.xy / gGround.size.xy;
    let d = dot(gGround.lens.xyz, float3(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 1.0));
    return gGround.lens.w > 0.5 ? d : 1.0 / max(d, 1e-12);
}

[shader("fragment")]
PrepassOut psSc2GroundPrepass(VsOut input)
{
    PrepassOut o;
    o.linearDepth = GroundDepth(input.position);
    o.normalSpec = gGround.normal;
    return o;
}

struct SceneOut
{
    float4 color       : SV_Target0; // the target is multiplied by it
    float  linearDepth : SV_Target1;
    float4 normalSpec  : SV_Target2;
    float2 diffuseSpec : SV_Target3;
}

[shader("fragment")]
SceneOut psSc2Ground(VsOut input)
{
    // The screen mask: .rba the key's shadow, .g the AO. One texel where there
    // is none.
    uint w, h;
    gMask.GetDimensions(w, h);
    let mask = gMask.Load(int3(min(int2(input.position.xy), int2(int(w), int(h)) - 1), 0));
    let full = gGround.ambient.rgb + gGround.key.rgb + gGround.rest.rgb;
    // Far off the AO finds only its own noise in a bare floor.
    let depth = GroundDepth(input.position);
    let ao = lerp(1.0, mask.g, saturate(2.0 - depth / gGround.ambient.w));
    let lit = gGround.ambient.rgb * ao + gGround.key.rgb * mask.rba + gGround.rest.rgb;
    SceneOut o;
    o.color = float4(saturate(lit / max(full, float3(1e-4, 1e-4, 1e-4))), 1.0);
    o.linearDepth = depth;
    o.normalSpec = gGround.normal;
    o.diffuseSpec = float2(M3PackColor(float3(0.5, 0.5, 0.5)), 0.0);
    return o;
}
