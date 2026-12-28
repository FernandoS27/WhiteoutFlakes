// ============================================================================
// WhiteoutFlakes Renderer — Overwatch's hard light: Echo's looks and what is made as she
// is (lit_echo.slang), and a hologram. What is behind is darkened by how thick the light
// is, and its own comes on top.
// ============================================================================

import ow_graphs.ow_graph;

// What its maps say at a point.
struct HardLight
{
    float4 paint;    // Its colour, and how much of it is there.
    float3 bent;
    float thick;
    float threads;   // Bright, and there before the rest is.
    float runs;      // A noise that shines where a pulse passes.
    float lines;
    float veins;
    float3 edge;     // By the angle: a colour of its own,
    float bright;    // and how bright.
}

// Four of its maps have their numbers here. By the angle row @p tint of the curves colours its edge, and row
// @p shine lights it up.
HardLight HardLightAt<let runs : int, let bump : int, let depth : int, let paint : int>(OwAt at, float tint,
                                                                                        float shine)
{
    HardLight h;
    h.paint = M<paint>(at.uv0);
    h.bent = at.Bend(Bump(M<bump>(at.uv0)));
    h.thick = M<depth>(at.uv1).x;
    h.threads = MClamp<1>(at.uv2).x;
    h.runs = M<runs>(K(3).xy * at.uv1).x;
    h.lines = M<2>(at.uv0).x;
    h.veins = M<3>(at.uv1).x;
    let facing = dot(K(0).xyz + at.v, h.bent);
    h.edge = Curve<0>(facing, tint).xyz;
    h.bright = Curve<0>(facing, shine).x;
    return h;
}

// How much of it is there yet: it comes together along the third UV set as Live(0) falls to 0. @p from
// is the row of where that is, and the next how softly.
float HardLightGrown(OwAt at, int from)
{
    return saturate((K(from).x - at.uv2.x - Live(0)) / K(from + 1).x);
}

// Row @p of the curves is the pulse. The sun does not reach it.
void DrawHardLight(OwAt at, HardLight h, float of, inout OwDrawn o)
{
    if (lerp(K(26).x, HardLightGrown(at, 27), h.threads) < 0.001)
        discard;

    // What is bright around it makes it brighter.
    let around = at.Around().x;
    let pulse = Curve<0>(frac(at.time * K(1).x + K(2).x * at.uv2.x), of).w;
    var glow = lerp(K(18).x, K(19).x, around) + h.bright;
    glow += h.runs * pulse * K(15).x * lerp(K(16).x, K(17).x, around) * Power(K(13).x - h.thick, K(14).x);
    glow += h.lines * K(7).x * lerp(K(8).x, K(9).x, around);
    glow += h.veins * K(10).x * lerp(K(11).x, K(12).x, around);
    glow = h.paint.w * glow + h.threads * lerp(K(20).x, K(21).x, HardLightGrown(at, 22));

    let color = h.edge * (K(5).xyz - h.thick + K(6).xyz) + h.paint.xyz;
    o.color = color * h.thick * h.paint.w;
    o.light = color * glow;
    o.through = float3(1.0, 1.0, 1.0) * (1.0 - h.thick);
    o.normal = h.bent;
    o.gloss = K(4).x;
    o.headOn = 0.04;
    o.mirrors = h.paint.w;
    o.sun = 0.0;
}

// The same in the sun, whose highlight only what is thin shows.
void DrawHardLightInSun(OwAt at, HardLight h, float of, inout OwDrawn o)
{
    DrawHardLight(at, h, of, o);
    o.sun = 1.0;
    o.clear = h.paint.w * (1.0 - h.thick);
}

// Echo where she hides.
// @program 0610b669a5ad3c56
// @over
struct OwEchoCamo : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var h = HardLightAt<3, 4, 5, 6>(at, 0.25, 0.75);
        h.veins = h.thick;
        DrawHardLight(at, h, 0.25, o);
    }
}

// Echo as a moth.
// @program 06109047d5e7aa2e
// @over
struct OwEchoMoth : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var h = HardLightAt<4, 5, 6, 7>(at, 0.25, 0.75);
        h.threads = M<1>(at.uv2).x;
        DrawHardLight(at, h, 0.25, o);
    }
}

// Echo as a butterfly, whose edge has a colour of its own throw of dice.
// @program 0610b6d36e2d36ad
// @over
struct OwEchoButterfly : IOwGraph
{
    static const float3 kThrown = float3(0.21892, 0.50929, 0.16411);
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var h = HardLightAt<4, 5, 6, 7>(at, 0.16667, 0.83333);
        h.threads = M<1>(at.uv2).x;
        h.edge += Curve<0>(dot(K(0).xyz + at.v, h.bent), 0.5).xyz * kThrown;
        DrawHardLight(at, h, 0.16667, o);
    }
}

// Hanzo's bow of light, and the cyber looks of Cassidy and Moira.
// @program 06109a84236b8bc7 0610a5bb9e0cac9f
// @over
struct OwHardLightGear : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawHardLightInSun(at, HardLightAt<4, 5, 6, 7>(at, 0.25, 0.75), 0.25, o);
    }
}

// A gamepad and a turntable that are nothing but a shine: all of what is behind is seen.
// @program 0610b1f702315243
// @over
struct OwHologramGloss : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.light = Curve<0>(at.Facing(K(0).xyz), 0.5).x * K(1).xyz;
        o.through = float3(1.0, 1.0, 1.0);
        o.normal = at.Bend(Bump(M<1>(at.uv0)));
        o.headOn = 0.04;
    }
}
