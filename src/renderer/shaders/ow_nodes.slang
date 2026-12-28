// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: how the game packs its numbers.
//
// Plain functions, which every Overwatch shader reads its maps and targets
// through (specs/OVERWATCH_MATERIAL_PLAN.md §3.2, §3.3).
// ============================================================================

// A normal map's texel in the tangent frame: the point's stereographic
// projection in two channels. A third, where a texture has one, flattens it.
float2 OwMapSlope(float3 texel)
{
    return (texel.rg - 128.0 / 255.0) * 2.0 / (1.0 + 31.875 * texel.b);
}

float3 OwSlopeNormal(float2 slope)
{
    let z = 2.0 / (1.0 + dot(slope, slope));
    return float3(slope * z, z - 1.0);
}

float2 OwNormalSlope(float3 normal)
{
    return normal.xy / (1.0 + normal.z);
}

// The normal @p slope makes, on a surface whose own is @p normal.
float3 OwNormalOver(float3 normal, float2 slope)
{
    let t = normal + float3(0.0, 0.0, 1.0);
    let u = OwSlopeNormal(slope) * float3(-1.0, -1.0, 1.0);
    return normalize(t * dot(t, u) / t.z - u);
}

// The packed map's green.
float OwRoughness(float gloss)
{
    return (1.0 - gloss) * 0.985 + 0.015;
}

// The G-buffer's normal: a sphere map around the view axis, singular where the
// normal looks along +z. That is away from the camera in the left-handed view
// both functions take it in.
float2 OwPackNormal(float3 viewNormal)
{
    let z = sqrt(max(8.0 - 8.0 * viewNormal.z, 1e-6));
    return saturate(viewNormal.xy / z + 0.5);
}

float3 OwUnpackNormal(float2 packed)
{
    let e = packed * 4.0 - 2.0;
    let d = dot(e, e);
    return float3(e * sqrt(max(1.0 - d * 0.25, 0.0)), d * 0.5 - 1.0);
}

// OwLightModel in eight bits.
float OwPackLightModel(int model)
{
    return float(model) / 255.0;
}

int OwUnpackLightModel(float packed)
{
    return int(packed * 255.0 + 0.5);
}
