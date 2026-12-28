// ============================================================================
// WhiteoutFlakes Renderer — an Overwatch surface at one point.
//
// What a material says of it, for whoever lights it (ow_shade.slang): the families of
// ow_material.slang, or a graph an artist made (ow_graphs/).
// ============================================================================

import ow_inputs;
import ow_light;
import ow_own_light;

struct OwPoint
{
    OwSurface surface;
    OwStrands strands;   // Hair's,
    OwFur fur;           // or an animal's fur,
    float furGloss;      // and its glossiness; under 0 it is hair.
    OwEyeball eye;       // An eye's.
    float3 vertexNormal;
    float opacity;
    // The emission as a share of the base colour, which is how the G-buffer
    // carries it.
    float glow;
    float2 mirrors; // How much it shows of a light's highlight, and of its surroundings.
    float headOn;   // What it reflects head on, where its reflectance does not say; else 0.
    bool wholeSun;  // The sun lights its colour as if it mirrored nothing.
    OwOwnShine shine;
    float3 through; // Glass's, and a decal's drawn as a sheet: what it leaves of what is behind it.
    float bumps;    // A decal's: how much of its normal there is, as the opacity is of the rest.
}

void OwCut(float opacity)
{
    let at = draw.how.x;
    if (at > 0.0 ? opacity < at : at < 0.0 && opacity >= -at)
        discard;
}

interface IOwMaterial
{
    // kKind..., and kOwn...
    static int Kind();
    static int OwnLight();
    // With two colours, whether what it leaves of what is behind it is OwPoint::through
    // and not its own colour.
    static bool Through();
    static float Opacity(PSInput input);
    // Where its colour is looked up, for a debug view.
    static float2 Uv(PSInput input);
    static OwPoint Read(PSInput input);
}
