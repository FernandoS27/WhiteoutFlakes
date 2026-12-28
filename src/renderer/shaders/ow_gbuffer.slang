// ============================================================================
// WhiteoutFlakes Renderer — Overwatch's G-buffer.
//
// What OwReadMaterial says of a solid surface, into OwGBuffer's four targets,
// for ow_lights.slang to light. The decals change them in between.
//
//   0  colour; .a spare
//   1  .r the packed map's red, .g the emission as a share of the colour,
//      .b roughness, .a spare
//   2  .rg the normal (OwPackNormal), .ba spare
//   3  .r occlusion, .g the light model, .b spare, .a a decal's weight
//
// The spare values belong to the light model: 1.a is skin's bend, a coat's glossiness,
// how strongly crystals flash, or the red of OwSurface::sheen; 2.ba the coat's normal,
// the crystals' angle, or the sheen's green and blue; 3.b OwSurface::held.
//
// The game's own G-buffer groups its values otherwise. Here every value a decal
// writes with one weight shares a target, which is what blending needs.
// ============================================================================

import ow_inputs;
import ow_light;
import ow_material;
import ow_nodes;
import ow_point;
import ow_shade;

[shader("fragment")]
OwTargets psOwGBuffer(PSInput input)
{
    return OwFillGBuffer<OwFamilies>(input);
}

// A decal over them. Each target's alpha is the weight of what it holds; which of that
// counts, and how, is in the blend state (OwStandardShading's SetDecalBlend). A colour
// that multiplies is doubled there, so that a grey of a half changes nothing.
[shader("fragment")]
OwTargets psOwGBufferDecal(PSInput input)
{
    let p = OwReadMaterial(input);
    let s = p.surface;
    let color = OwDecalHas(kDecalMultiplies) ? lerp(float3(0.5, 0.5, 0.5), s.base, p.opacity) : s.base;
    OwTargets o;
    o.color = float4(color, p.opacity);
    o.surface = float4(s.reflectance, p.glow, s.roughness, p.opacity);
    o.normal = float4(OwPackNormal(OwViewNormal(s.normal)), 0.0, p.bumps);
    o.lighting = float4(s.occlusion, 0.0, 0.0, p.bumps);
    return o;
}
