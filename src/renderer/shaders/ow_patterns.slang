// ============================================================================
// WhiteoutFlakes Renderer — the small patterns of an Overwatch surface.
//
// The weave of a cloth, the pores of a skin: up to eight little maps in one stack,
// which repeat over the surface and are seen from near only. Either the mask has a
// channel for each of up to three, or its three colours say which of the eight a
// texel has, and its alpha how much.
// ============================================================================

import ow_inputs;
import ow_light;

// @p texel, a normal, occlusion and glossiness, over @p s where it is @p weight, by how
// much each counts.
void OwAddTexel(inout OwLayer s, float4 texel, float3 counts, float weight)
{
    let bump = counts.x < 0.0 ? 1.0 - texel.rg : texel.rg;
    let xy = bump * 2.0 - 1.0 + s.normal.xy;
    let bent = normalize(float3(xy, 1.0 - 0.6 * dot(xy, xy)));
    s.normal = normalize(lerp(s.normal, bent, abs(counts.x) * weight));
    s.occlusion = lerp(s.occlusion, s.occlusion * texel.b, counts.y * weight);
    let g = counts.z < 0.0 ? 1.0 - texel.a : texel.a;
    let mixed = g < 0.5 ? 2.0 * s.gloss * g : 1.0 - 2.0 * (1.0 - s.gloss) * (1.0 - g);
    s.gloss = lerp(s.gloss, mixed, abs(counts.z) * weight);
}

// Picture @p layer of the stack @p from its middle, turned by @p turn, and in @p left how much
// is left of it by how small it is seen.
float4 OwPatternAt(float2 from, float4 turn, float layer, out float left)
{
    let uv = float2(dot(from, turn.xz), dot(from, turn.yw)) + 0.5;
    let dx = ddx(uv * 64.0);
    let dy = ddy(uv * 64.0);
    let size = log2(clamp(max(dot(dx, dx), dot(dy, dy)), 1.0, 1024.0));
    left = 1.0 - smoothstep(0.0, 1.0, saturate(size * 0.125 - 0.25));
    return texPatterns.SampleLevel(sampWrap, float3(uv, layer), size * 0.5);
}

void OwAddPattern(PSInput input, int i, float weight, inout OwLayer s)
{
    let moved = material.patterns[i * 3 + 1];
    float left;
    let texel = OwPatternAt(OwUv(input, kMapPatterns) + moved.xy, material.patterns[i * 3], moved.z, left);
    OwAddTexel(s, texel, material.patterns[i * 3 + 2].xyz, weight * left);
}

// Which of the eight a texel of the mask has.
int OwPatternOf(float3 mask)
{
    return (mask.r > 0.5 ? 1 : 0) + (mask.g > 0.5 ? 2 : 0) + (mask.b > 0.5 ? 4 : 0);
}

// @p shares is what counts of each of the mask's channels, where each has a pattern.
void OwAddPatterns(PSInput input, float3 shares, inout OwLayer s)
{
    if (!OwBound(kMapDetailMask) || !OwBound(kMapPatterns))
        return;
    let mask = texExtra6.Sample(sampWrap, OwUv(input, kMapDetailMask));
    let range = material.patternRange;
    let seen = 1.0 - smoothstep(range.x, range.y, OwLinearDepth(input.worldPos));
    if (range.z != 0.0)
    {
        OwAddPattern(input, OwPatternOf(mask.rgb), min(mask.a, seen), s);
        return;
    }
    [unroll]
    for (int i = 0; i < 3; ++i)
        OwAddPattern(input, i, min(mask[i] * shares[i], seen), s);
}
