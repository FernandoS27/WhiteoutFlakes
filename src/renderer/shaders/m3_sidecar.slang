// ============================================================================
// WhiteoutFlakes Renderer — the M3 G-buffer sidecar's packing, written by
// m3_standard.slang and read by m3_deferred_light.slang.
//
// The game keeps the albedo and the coloured specular map in a target each
// (psmainshading.fx b_emitMRTDiffuse, b_emitMRTSpecular). Attachment 3 here is
// an R32G32_FLOAT holding both, 8 bits a channel: 24 bits are an integer a
// float holds exactly. Never blended, never filtered.
// ============================================================================

public float M3PackColor(float3 c)
{
    let v = uint3(saturate(c) * 255.0 + 0.5);
    return float(v.x | (v.y << 8) | (v.z << 16));
}

public float3 M3UnpackColor(float value)
{
    let v = uint(value);
    return float3(float(v & 255u), float((v >> 8) & 255u), float((v >> 16) & 255u)) / 255.0;
}

// The Blinn exponent in the normal target's 8-bit alpha: even steps of its
// logarithm, about 3.5% each, up to 8191.
static const float kM3ExponentBits = 13.0;

public float M3PackExponent(float power)
{
    return saturate(log2(1.0 + max(power, 0.0)) / kM3ExponentBits);
}

public float M3UnpackExponent(float value)
{
    return exp2(value * kM3ExponentBits) - 1.0;
}
