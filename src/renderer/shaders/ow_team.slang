// ============================================================================
// WhiteoutFlakes Renderer — the colours of an Overwatch League team.
//
// What a team wears is grey: a map of whole numbers says which of the team's eight
// dyes a texel has, and where dyes meet, which up to four there are and in which of
// many little tiles it is written how much of each.
//
// OwMaterialData::dyes, seven rows each: [0] and [1] a ramp's offset and slope up to a
// kink and [2] and [3] over it, [4] what the shade goes over to, .w the kink, [5] what
// the gear's tints have there and .w the reflectance, [6] their cloth's sheen.
// ============================================================================

import ow_inputs;
import ow_light;

static const int kTeamDyeRows = 7;
static const int kTeamTile = 10; // The shares' texels along V; its layers lie under one another.

struct OwTeamLook
{
    float4 base; // Its reflectance in .w.
    // Of both the tints of gear, which only stay its own where nothing is dyed.
    float3 tint;
    float3 sheen;
    bool dyed;
}

// @p share of dye @p i, on what is this grey and this deep in the shade.
void OwAddTeamDye(int i, float2 shades, float share, inout OwTeamLook look)
{
    let row = i * kTeamDyeRows;
    let shade = material.dyes[row + 4];
    let over = shades.r > shade.w ? 2 : 0;
    let offset = material.dyes[row + over];
    let slope = material.dyes[row + over + 1];
    let c = saturate(shades.r * slope.w + offset.w) * slope.xyz + offset.xyz;
    let tint = material.dyes[row + 5];
    look.base += float4(lerp(c, shade.rgb, shades.g), tint.w) * share;
    look.tint += tint.rgb * share;
    look.sheen += material.dyes[row + 6].rgb * share;
}

// What the team has of @p plain, whose tint and sheen are the first of the material's own.
OwTeamLook OwWearTeam(PSInput input, OwTeamLook plain)
{
    if (!OwBound(kMapTeamIndex) || !OwBound(kMapTeamShade) || !OwBound(kMapTeamShares))
        return plain;
    uint w, h;
    texExtra3.GetDimensions(w, h);
    let size = float2(w, h);
    let at = frac(input.uv) * size;
    let within = frac(at);
    let index = int4(round(texExtra3.Load(int3(int2(min(at, size - 1.0)), 0)) * 255.0));
    let shades = texExtra4.Sample(sampWrap, input.uv).rg;
    uint across, down;
    texExtra5.GetDimensions(across, down);
    let u = float(index.z & 63) * 0.02 + 0.003 + within.x * 0.016;
    let v = float(index.w) + 0.125 + within.y * 0.666667;
    let shares = texExtra5.SampleLevel(sampClamp, float2(u, v * float(kTeamTile) / float(down)), 0.0);
    if (index.x == 0 && index.y == 0 && index.z == 0 && index.w == 0)
        return plain;
    OwTeamLook look;
    look.base = float4(0.0, 0.0, 0.0, 0.0);
    look.tint = float3(0.0, 0.0, 0.0);
    look.sheen = float3(0.0, 0.0, 0.0);
    look.dyed = true;
    if ((index.z & 64) != 0)
    {
        OwAddTeamDye(index.x & 7, shades, 1.0, look);
        return look;
    }

    // Four numbers of four bits, 0 for none; or first what lies under them, and three.
    let packed = index.x | (index.y << 8);
    let dyed = (index.z & 128) != 0;
    let number = dyed ? int4((packed >> 3) & 7, (packed >> 6) & 7, (packed >> 9) & 7, packed >> 12)
                      : int4(packed & 15, (packed >> 4) & 15, (packed >> 8) & 15, packed >> 12);
    float rest = 1.0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        let share = number[i] != 0 ? shares[i] : 0.0;
        OwAddTeamDye(dyed ? number[i] & 7 : clamp(number[i] - 1, 0, 7), shades, share, look);
        rest -= share;
    }
    if (dyed)
    {
        OwAddTeamDye(packed & 7, shades, rest, look);
        return look;
    }
    look.base += plain.base * rest;
    look.tint += plain.tint * rest;
    look.sheen += plain.sheen * rest;
    return look;
}

// The base colour alone and its reflectance, as skin has them.
float4 OwTeamColor(PSInput input, float4 plain)
{
    OwTeamLook look;
    look.base = plain;
    look.tint = float3(0.0, 0.0, 0.0);
    look.sheen = float3(0.0, 0.0, 0.0);
    look.dyed = false;
    return OwWearTeam(input, look).base;
}
