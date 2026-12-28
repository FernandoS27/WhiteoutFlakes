// ============================================================================
// WhiteoutFlakes Renderer — Overwatch surfaces drawn into the scene.
//
// The pixel half of OwStandardShading where a surface is lit as it is drawn:
// what blends, fades or has a light the G-buffer cannot carry (hair, eyes, a
// colour of its own). Its shadow casters and its debug views too. The rest goes
// through ow_gbuffer.slang and ow_lights.slang, and the same OwReadMaterial.
// ============================================================================

import ow_inputs;
import ow_material;
import ow_point;
import ow_shade;

[shader("fragment")]
float4 psOwStandard(PSInput input) : SV_Target0
{
    return OwShade<OwFamilies>(input).color;
}

[shader("fragment")]
MrtOut psOwStandardMrt(PSInput input)
{
    return OwShadeMrt<OwFamilies>(input);
}

// A key-light shadow caster: depth only, cut where the colour draw cuts.
[shader("fragment")]
void psOwShadowCaster(PSInput input)
{
    OwCut(OwOpacity(input));
}

[shader("fragment")]
float4 psOwStandardDebug(PSInput input) : SV_Target0
{
    return OwShadeDebug<OwFamilies>(input);
}
