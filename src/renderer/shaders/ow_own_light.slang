// ============================================================================
// WhiteoutFlakes Renderer — Overwatch surfaces with a light of their own.
//
// What a plain surface has besides the usual light, or in its place
// (io::OwOwnLightDesc): leaves that light comes through, cloth, far scenery
// whose shadow is baked, and snow with crystals in it. ow_light.slang lights the
// first two and the crystals' flashes; what is left is here.
// ============================================================================

import ow_inputs;
import ow_light;
import ow_nodes;

// Of OwMaterialData::values: [5] .rgb a colour, .w which of these; [6] cloth's glossiness
// and whether light wraps around it; crystals: [5] .x the mip their cube is seen at, .y
// which layers have some, a bit each, [6] by layer what is left of the light around, and
// how strongly the cube is mirrored.
static const int kOwnNothing = 0;
static const int kOwnLeaves = 1;
static const int kOwnCloth = 2;
static const int kOwnBackdrop = 3;
static const int kOwnGlints = 4;

int OwOwnLight()
{
    // A window and gear have these values for something else.
    return OwKind() == kKindStandard && material.options.z <= 2.0 ? int(material.values[5].w) : kOwnNothing;
}

struct OwOwnShine
{
    float shade;   // How much of the sun a baked shadow leaves.
    float mirrors; // How strongly crystals mirror their cube.
}

// Which way crystals of one square of their map flash, as the squares all repeat it.
float OwGlintTurn(float2 square)
{
    let at = floor(square) + material.uv[kMapGlints].xy * 29.0;
    let mixed = fmod(float(uint(abs(at.x * at.y))), max(abs(fmod(at.x, at.y)) * 231.0, 1e-3));
    return float(uint(mixed) % 255u) / 255.0;
}

// @p alpha is the base colour's, @p upper how much there is of the upper layer.
OwOwnShine OwReadOwnLight(PSInput input, float alpha, float gloss, float upper, inout OwSurface s)
{
    OwOwnShine o = { 1.0, 0.0 };
    let color = material.values[5].rgb;
    let how = material.values[6];
    switch (OwOwnLight())
    {
    case kOwnLeaves:
        s.model = kOwLightLeaves;
        s.sheen = saturate(color * s.base);
        s.held = saturate(alpha);
        break;
    case kOwnCloth:
        s.model = kOwLightCloth;
        s.sheen = saturate(color * s.reflectance);
        s.held = how.y;
        s.roughness = OwRoughness(saturate(saturate(how.x) * 0.51 + gloss * 0.49) * 0.3);
        break;
    case kOwnBackdrop:
        if (OwBound(kMapOwnShadow))
            o.shade = texExtra0.Sample(sampWrap, OwUv(input, kMapOwnShadow)).r;
        break;
    case kOwnGlints:
    {
        if (!OwBound(kMapGlints))
            break;
        let uv = OwUv(input, kMapGlints);
        let glint = texEmission.Sample(sampWrap, uv).rg;
        let layers = int(material.values[5].y);
        // One layer's crystals begin where there is more of it than of the other.
        let there = layers == 3 ? 1.0 : saturate(2.0 * (layers == 1 ? upper : 1.0 - upper) - 1.0);
        if (there <= 0.0)
            break;
        s.model = kOwLightGlint;
        s.glint = float2(glint.r * there, frac(glint.g + OwGlintTurn(uv)));
        let share = layers == 3 ? upper : layers == 1 ? 1.0 : 0.0;
        s.held = 1.0 + (lerp(how.y, how.x, share) - 1.0) * there;
        o.mirrors = lerp(how.w, how.z, share) * there;
        break;
    }
    default:
        break;
    }
    return o;
}

// The cube a surface brings along, in the place of the surroundings'.
bool OwBringsCube()
{
    return draw.bound.y != 0u;
}

// Far scenery's surroundings: all of the light around, and its cube, which has six sizes
// from sharp to rough.
void OwLightBackdropAround(OwSurface s, OwReflectance r, float3 v, inout OwLit o)
{
    let env = OwEnvironmentTerm(s.roughness, saturate(dot(s.normal, v)));
    let dir = reflect(-v, s.normal);
    let mip = (s.roughness - 0.015) / 0.985 * 6.0;
    let seen = OwBringsCube() ? texSurroundings.SampleLevel(sampClamp, float3(dir.y, dir.z, -dir.x), mip).rgb
                              : OwReflected(dir, s.roughness);
    o.diffuse += s.base * (1.0 - r.metal) * OwIrradiance(s.normal) * (s.occlusion * pass.surroundings.z);
    o.specular += seen * (r.f0 * env.x + env.y) *
                  (r.strength * OwMirrorShare(s.occlusion, dot(s.normal, v), s.roughness));
}

// What crystals mirror besides the surroundings, as bright as the light around is.
float3 OwGlintsMirrored(OwSurface s, OwReflectance r, float mirrors, float3 v)
{
    let env = OwEnvironmentTerm(s.roughness, saturate(dot(s.normal, v)));
    let dir = reflect(-v, s.normal);
    let seen = texSurroundings.SampleLevel(sampClamp, float3(dir.y, dir.z, dir.x), material.values[5].x).rgb;
    return seen * (r.f0 * env.x + env.y) * OwIrradiance(s.normal) *
           (mirrors * s.occlusion * pass.surroundings.z);
}
