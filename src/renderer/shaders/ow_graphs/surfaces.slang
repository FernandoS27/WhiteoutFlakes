// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: layered and tinted surfaces artists made.
// ============================================================================

import ow_graphs.ow_graph;

// A tint a material sets, over its whole colour.
// @program 0610bb100596eb6f
struct OwTinted : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let base = M<2>(at.uv0).xyz;
        let packed = M<0>(at.uv0);
        o.normal = at.Bend(Bump(M<1>(at.uv0)));
        o.color = lerp(base, base * K(0).xyz * K(1).xyz, K(2).xyz);
        o.reflectance = packed.x;
        o.gloss = packed.y;
    }
}

// How much there is of the upper of two layers: what the vertices' alpha says, moved by
// a height map where that is halfway.
float HeightShift(OwAt at, float height)
{
    return Overlay(at.color.w, height) - at.color.w;
}

float UpperShare(OwAt at, float shift, float edge, float sharp)
{
    return saturate((edge - at.color.y) * shift * sharp + at.color.w);
}

float3 UpperShare(OwAt at, float shift, float3 edge, float3 sharp)
{
    return saturate((edge - at.color.y) * shift * sharp + at.color.w);
}

// Two layers by a height map, and a picture painted over both.
// @program 0610ab5c651d3c9a
struct OwTwoLayersPainted : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(6).xy * at.uv0;
        let lower = M<5>(uv).xyz;
        let upper = M<6>(uv).xyz;
        let shift = HeightShift(at, M<0>(K(5).xy * at.uv0).x);
        let painted = Overlay(lerp(lower, upper, UpperShare(at, shift, K(3).xyz, K(4).xyz)),
                              M<1>(K(2).xy * at.uv0).xyz);
        let packed = lerp(M<2>(uv).xy, M<3>(uv).xy,
                          UpperShare(at, shift, float3(K(0).xy, 0.0), float3(K(1).xy, 0.0)).xy);
        o.normal = at.Bend(Bump(M<4>(uv)));
        o.color = saturate(lerp(lerp(lower, upper, UpperShare(at, shift, K(9).xyz, K(10).xyz)), painted,
                                K(11).xyz));
        o.reflectance = packed.x;
        o.gloss = packed.y;
    }
}

// A puddle on a painted ground: where it is the ground is tinted and two waves cross.
// @program 06108e69b4dcdd36
struct OwPuddle : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(17).xy * at.uv0;
        let shift = HeightShift(at, M<0>(K(16).xy * at.uv0).x);
        let waves = Bump(M<5>(at.time * K(1).xy + K(0).xy * at.uv0)) +
                    Bump(M<4>(K(2).xy * at.uv0 + at.time * K(3).xy));
        let base = M<6>(uv).xyz;
        let painted = Overlay(lerp(base, base * K(13).xyz, UpperShare(at, shift, K(14).xyz, K(15).xyz)),
                              M<1>(lerp(at.uv0, at.uv1, Ge(K(11), K(12)).xy) * K(10).xy).xyz);
        let share = UpperShare(at, shift, float3(K(8).xy, 0.0), float3(K(9).xy, 0.0)).xy;
        let packed = lerp(M<2>(uv).xy, K(7).xy, share);
        o.normal = at.Bend(lerp(Bump(M<3>(uv)), waves * K(4).xyz, UpperShare(at, shift, K(5).xyz, K(6).xyz)));
        o.color = saturate(lerp(lerp(base, base * K(18).xyz, UpperShare(at, shift, K(19).xyz, K(20).xyz)),
                                painted, K(21).xyz));
        o.reflectance = packed.x;
        o.gloss = packed.y;
    }
}

// Water in a basin: three waves cross, its picture moves with them and is seen where it
// is looked at steeply, foam where the vertices say.
// @program 061081815ffef066 0610918a987b2912
struct OwBasinWater : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = Bump(M<0>(K(4).zw * at.uv0 + (K(0).xy + K(5).xy) * at.time));
        let second = Bump(M<1>(K(3).zw * at.uv0 + (K(0).xy + K(4).xy) * at.time));
        let third = Bump(M<2>(K(1).yz * at.uv0 + (K(0).xy + K(3).xy) * at.time));
        let waves = lerp(lerp(first, second, 0.5), third, 0.5);
        let deep = M<4>(waves.xy * K(6).xy + at.uv0).xyz;
        let steep = smoothstep(0.0, 1.0, (at.Facing(K(2).xyz) - 1.0 + K(1).x) / K(1).x);
        let foam = M<5>(K(0).xy * at.time + at.uv0);
        o.normal = lerp(at.n, at.Bend(waves), K(7).xyz);
        o.color = lerp(lerp(K(8).xyz, deep, steep * (1.0 - K(0).x)), foam.xyz, foam.w * at.color.w);
        o.reflectance = K(1).w;
        o.gloss = K(1).y;
        o.occlusion = M<3>(at.uv1).x;
    }
}

// Two pictures that a bump map stirs, the second where the vertices say.
// @program 0610dd6551b32fae
struct OwStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<0>(K(6).xy * at.uv0));
        let share = M<4>(at.time * K(1).xy + K(0).xy * at.uv0 + bump.xy * K(2).xy).x;
        let over = M<3>(at.time * K(4).xy + K(3).xy * at.uv0 + bump.xy * K(5).xy).xyz;
        let under = M<2>(at.time * K(8).xy + K(7).xy * at.uv0 + bump.xy * K(9).xy).xyz;
        let shade = M<1>(at.uv1).x;
        o.color = lerp(under, over, share * at.color.w);
        o.reflectance = K(11).y;
        o.gloss = K(11).x;
        o.occlusion = shade;
        o.glow = shade * K(10).x;
    }
}

// A screen that shines in a colour the game sets, on something ordinary.
// @program 0610d2dee8de1a64
struct OwLitByCurve : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(1).xy * at.uv0 + K(2).xy;
        let lit = pow(max(M<5>(K(0).y == 0.0 ? uv : at.uv1).x, 0.0), 2.2);
        let packed = M<1>(uv);
        o.normal = at.Bend(Bump(M<2>(uv)));
        o.color = lerp(M<4>(uv).xyz, Curve<0>(Live(0), 0.5).xyz, saturate(lit * K(4).xyz));
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<3>(K(0).x == 0.0 ? uv : at.uv1).x;
        o.glow = lit * K(3).x;
    }
}
