// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: leaves, cloth and streams that a map cuts out.
// ============================================================================

import ow_graphs.ow_graph;
import ow_inputs;
import ow_light;

void DrawLeafSurface(OwAt at, float3 normal, float4 packed, float shade, inout OwDrawn o)
{
    o.normal = normal;
    o.reflectance = packed.x;
    o.gloss = OwGloss(packed.xyz);
    o.occlusion = shade;
}

// ---- What runs ---------------------------------------------------------------------------------

// A stream in a machine, coffee and the like: its picture runs, and where that is dark there
// is none.
// @program 0610f83054a4ebf4
struct OwPouredStream : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(5).xy * at.uv0 + K(5).zw;
        let stream = M<6>(K(0).xy * at.time + at.uv0).xyz;
        if (M<3>(uv).x < 0.5 || saturate(stream.x) <= K(1).x)
            discard;
        DrawLeafSurface(at, at.Bend(Bump(M<4>(uv))), M<5>(uv), M<0>(uv).x, o);
        o.color = stream * K(3).xyz;
        o.glow = stream.x * K(2).x;
    }
}

// A cable whose colour runs along it, seen where two masks are bright, one of which runs too.
// @program 0610f4c39d6c3096
struct OwCableRunning : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(4).xy * at.uv0 + K(4).zw;
        let running = K(0).xy * at.time + K(1).xy * at.uv0;
        let shown = saturate(M<8>(at.uv0).x * M<7>(running).x);
        if (M<3>(uv).x < 0.5 || shown <= K(2).x)
            discard;
        DrawLeafSurface(at, at.Bend(Bump(M<4>(uv))), M<5>(uv), M<0>(uv).x, o);
        o.color = M<6>(running).xyz;
        o.glow = K(2).y;
    }
}

// Lily pads, over which light runs as from the water.
// @program 061099430818142a
struct OwLilyPads : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(6).xy * at.uv0 + K(6).zw;
        if (M<3>(uv).x < 0.5)
            discard;
        DrawLeafSurface(at, at.Bend(Bump(M<4>(uv))), M<5>(uv), M<0>(uv).x, o);
        o.color = M<1>(uv).xyz + M<6>(at.Moved(at.uv0, 1, 2) + K(0).xy).x * K(4).xyz;
        o.glow = K(3).x;
    }
}

// ---- Leaves -------------------------------------------------------------------------------------
//
// Light comes through these: row @p row has its colour, and the picture's alpha how much of
// it they hold back.
void LetThrough(float4 picture, int row, inout OwDrawn o)
{
    o.model = kOwLightLeaves;
    o.sheen = saturate(K(row).xyz * picture.xyz);
    o.held = picture.w;
}

// Cloth with the sky behind it: it glows where it is seen from the side, and is of another
// colour where it is faced.
// @program 0610c81d211fb627 0610a1e036a85f75
struct OwClothLitThrough : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<3>(at.uv0).x < 0.5)
            discard;
        let normal = at.Bend(Bump(M<2>(at.uv0)));
        let base = M<1>(at.uv0);
        let faced = saturate(Power(dot(K(5).xyz + at.v, normal), K(6).xyz));
        DrawLeafSurface(at, normal, M<4>(at.uv0), M<0>(at.uv1).x, o);
        LetThrough(base, 7, o);
        o.color = base.xyz * lerp(faced, float3(1.0, 1.0, 1.0), K(4).xyz);
        o.glow = (K(0).x - saturate(Power(dot(K(1).xyz + at.v, normal), K(2).x))) * K(3).x;
    }
}

// The usual leaves, with their shade over the second UV set.
// @program 0610f8358903af8a
struct OwPalmLeaves : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<3>(at.uv0).x < 0.5)
            discard;
        DrawLeafSurface(at, at.Bend(Bump(M<2>(at.uv0))), M<4>(at.uv0), M<0>(at.uv1).x, o);
        let base = M<1>(at.uv0);
        LetThrough(base, 0, o);
        o.color = base.xyz;
    }
}

// Its leaves and its bark are two layers, which the vertices' green picks from.
// @program 0610e98768300f1a
struct OwTreeRed : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<3>(at.uv0).x < 0.5)
            discard;
        let bump = lerp(Bump(M<2>(at.uv0)), Bump(M<5>(at.uv0)), at.color.y);
        DrawLeafSurface(at, at.Bend(bump), M<4>(at.uv0), M<0>(at.uv1).x, o);
        let leaves = M<1>(at.uv0);
        LetThrough(leaves, 1, o);
        o.color = lerp(leaves.xyz, M<6>(at.uv0).xyz, at.color.y);
    }
}
