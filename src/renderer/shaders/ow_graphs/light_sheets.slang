// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: sheets of light, neon, signs and streams on the maps.
// ============================================================================

import ow_graphs.ow_graph;

// Neon frames: the light runs along them in a colour the game sets, over a dim ground.
// @program 0610c9e111dbde32
struct OwNeonFrame : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let time = at.time * Live(0);
        let tint = Curve<0>(Live(1), 0.25).xyz * M<1>((time * K(7).xy + at.uv0) * K(8).xy + K(6).xy).xyz;
        let band = MClampV<2>((time * K(4).xy + at.uv0) * K(5).xy + K(3).xy).x;
        let noise = M<3>((time * K(1).xy + at.uv0) * K(2).xy + K(0).xy).x;
        let lit = Curve<0>(0.0, 0.75).x * at.Soft(K(7).x) * (band + band * noise) * Live(3);
        let life = Curve<0>(0.0, 0.25).w;
        o.color = tint * (lit + lerp(K(12).xyz, float3(life, life, life), Live(2)));
        o.opacity = saturate(lerp(K(10).x, life, Live(2)) + saturate(at.behind * K(11).x) + lit);
    }
}

// @program 061097a6d35cfcf2
struct OwNeonFrameMasked : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let band = MClampV<1>(at.Moved(at.uv0, 4, 5) + K(3).xy).x;
        let noise = M<2>(at.Moved(at.uv0, 1, 2) + K(0).xy).x;
        o.color = Curve<0>(Live(1), 0.5).xyz * MClamp<4>(at.Moved(at.uv0, 7, 8) + K(6).xy).xyz;
        o.opacity = at.Soft(K(9).x) * M<3>(at.uv1).x * Live(0) * K(11).x * (band + band * noise * K(10).x);
    }
}

// A wall of light: two pictures that a third stirs, now more and now less, and a seam of
// light where it meets the scene.
// @program 0610eab92ac9e98e
struct OwLightWall : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<1>(at.Moved(at.uv0, 5, 4))).xy * Curve<0>(fmod(at.time / K(3).x, K(4).x), 0.125).y;
        let picture = M<2>(at.Moved(at.uv0, 7, 6) + stir).xyz;
        let share = M<3>(at.Moved(at.uv0, 2, 1) + stir).x * M<4>(at.uv0).x;
        let seam = Curve<0>(Curve<0>(at.behind - K(0).x, 0.125).x, 0.625).xyz;
        o.color = picture * Curve<0>(Live(0), 0.875).xyz * share * K(11).xyz *
                      Power(saturate(at.Facing(K(9).xyz)) + K(8).xyz, K(10).xyz) +
                  seam * Curve<0>(Live(0), 0.375).xyz;
    }
}

// The same without the seam, on lamps.
// @program 0610c0ae7120f89e 0610a027897ef6f2
struct OwLampGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<1>(at.Moved(at.uv0, 4, 3))).xy * Curve<0>(fmod(at.time / K(2).x, K(2).y), 0.5).x;
        o.color = Power(saturate(at.Facing(K(8).xyz)) + K(7).xyz, K(9).xyz) *
                  M<3>(at.Moved(at.uv0, 1, 0) + stir).x *
                  M<2>(at.Moved(at.uv0, 6, 5) + stir).xyz * M<4>(at.uv0).x * K(10).xyz * K(11).xyz;
    }
}

// @program 0610d6c83addf462
struct OwScrolledLine : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<0>(K(0).xy * at.time + at.uv0);
        o.color = picture.xyz * K(1).xyz;
        o.opacity = picture.w * M<1>(at.uv1).x;
    }
}

// Foam on far water, and steam.
// @program 0610971eed29c6a4
struct OwFoamSheet : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.uv0).xyz * K(2).xyz * K(3).xyz;
        o.opacity = M<2>(at.uv0).x * M<1>(K(0).xy * at.time + at.uv0).x * K(1).x;
    }
}

// @program 0610e5258dc07855 0610ad18a0ffe2e3 0610d69627df9174
struct OwFoamSheetSoft : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.uv0).xyz * K(3).xyz * K(4).xyz;
        o.opacity = M<2>(at.uv0).x * at.Soft(K(1).x) * M<1>(K(0).xy * at.time + at.uv0).x * K(2).x;
    }
}

// Two pictures the game moves over each other.
// @program 0610fad1e4582d34
struct OwTwoSlides : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = M<0>((K(4).xy * Live(0) + at.uv0) * K(5).xy + K(3).xy).xyz;
        let second = M<1>((K(1).xy * Live(0) + at.uv0) * K(2).xy + K(0).xy).xyz;
        o.color = (first + second) * K(6).xyz * K(7).xyz;
    }
}

// @program 061093112b769056
struct OwPipeGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = M<0>(K(0).xy * at.time + K(1).xy * at.uv0).xyz * M<1>(at.uv0).x;
        o.color = lerp(light * K(2).xyz, light * at.color.w * K(3).xyz, K(4).xyz);
    }
}

// A gate of light: a pattern as large as the screen lets it be goes over it, in the colours of
// a curve, and a sheet that runs along says where it is seen. At rest it hardly is.
// @program 0610cc4547099941
struct OwGateOfLight : IOwGraph
{
    static const float2 kDice = float2(0.64457, 0.36385);

    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let rim = Curve<4>(dot(K(0).xyz + at.v, at.Bend(Bump(M<2>(at.uv0)))), 1.0 / 6.0);
        let start = Curve<4>(0.0, 0.5);
        let pattern = M<5>(K(4).xy * at.time * K(5).xy + start.xy + kDice * start.zw).x;
        let slide = Curve<4>(K(1).x * at.time, 1.0 / 6.0).yz;
        let sheet = MClamp<6>((K(2).xy * at.time + at.uv0) * K(3).xy + slide).x;
        let plain = (saturate(pattern) - K(0).x) * K(6).xyz + K(7).xyz;
        o.color = (rim.w + lerp(plain, Curve<4>(pattern, 5.0 / 6.0).xyz, Live(0)) * K(10).xyz) * sheet;
        o.opacity = rim.x * sheet * K(9).x;
    }
}
