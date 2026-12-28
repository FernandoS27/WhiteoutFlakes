// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: ordinary things on the maps with one thing about
// them that is not: a light, a hole, a tint by the angle, a picture that slides.
// ============================================================================

import ow_graphs.ow_graph;

// ---- As every surface is, but for ... ----------------------------------------------------

// The common maps of a thing: its colour, its reflectance and gloss, its bump map.
void DrawPlain(OwAt at, float3 base, float4 packed, float4 bump, inout OwDrawn o)
{
    o.normal = at.Bend(Bump(bump));
    o.color = base;
    o.reflectance = packed.x;
    o.gloss = packed.y;
}

// ... that it has holes.
// @program 0610dad2b4b891a3
struct OwCutOut : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPlain(at, M<1>(at.uv0).xyz, M<2>(at.uv0), M<3>(at.uv0), o);
        o.occlusion = M<4>(at.uv0).x;
        if (M<0>(at.uv0).x < 0.001)
            discard;
    }
}

// @program 0610e7a4d6b42e41
struct OwCutOutByAlpha : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let base = M<0>(at.uv0);
        DrawPlain(at, base.xyz, M<1>(at.uv0), M<2>(at.uv0), o);
        if (base.w < 0.001)
            discard;
    }
}

// ... that all of it slides.
// @program 0610e12e634f1843
struct OwConveyor : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.time * K(0).xy + at.uv0;
        DrawPlain(at, M<0>(uv).xyz, M<1>(uv), M<2>(uv), o);
        o.occlusion = M<3>(at.uv1).x;
        o.glow = M<4>(uv).x * K(1).x;
    }
}

// ... that its light has two parts, one of which the game turns on.
// @program 0610941f4dac3ba6
struct OwHullLights : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPlain(at, M<0>(at.uv0).xyz, M<1>(at.uv0), M<2>(at.uv0), o);
        o.occlusion = M<3>(at.uv1).x;
        o.glow = M<4>(at.uv0).x * lerp(K(0).x, Live(0) * K(1).x, M<5>(at.uv2).x);
    }
}

// ... that it is of one reflectance.
// @program 0610ce250ef8d641
struct OwRod : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(0).xy * at.uv0;
        o.normal = at.Bend(Bump(M<2>(uv)));
        o.color = M<0>(uv).xyz;
        o.reflectance = K(1).x;
        o.gloss = M<1>(uv).x;
    }
}

// Where it shines it has a colour the material sets.
// @program 0610807495c66478
struct OwLitByTint : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(1).xy * at.uv0 + K(2).xy;
        let lit = pow(max(M<4>(K(0).y == 0.0 ? uv : at.uv1).x, 0.0), 2.2);
        DrawPlain(at, lerp(M<3>(uv).xyz, K(4).xyz, saturate(lit * K(5).xyz)), M<0>(uv), M<1>(uv), o);
        o.occlusion = M<2>(K(0).x == 0.0 ? uv : at.uv1).x;
        o.glow = lit * K(3).x;
    }
}

// Two tints, the second the more the brighter its light is, which the game turns on.
// @program 0610991881c4c389
struct OwNeonTube : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = M<2>(at.uv0).x;
        let tint = lerp(K(1).xyz, K(2).xyz, lerp(K(3).xyz, light, K(4).xyz));
        DrawPlain(at, tint * M<3>(at.uv0).xyz, M<0>(at.uv0), M<1>(at.uv0), o);
        // Below 1 the game would have it as bright as the lights of the map are.
        o.glow = saturate(K(1).x) * light * Live(0) * K(0).x;
    }
}

// ---- By how it faces the eye --------------------------------------------------------------

// Two streams of a picture over each other, tinted where they are looked at along.
// @program 0610fcb1e1cc50b8
struct OwTintedAlong : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(0).xy * at.uv0;
        let under = M<3>(K(4).xy * at.uv0 + at.time * K(3).xy).xyz;
        let over = M<4>(at.time * K(2).xy + K(1).xy * at.uv0);
        let picture = lerp(under, over.xyz, over.w);
        let faced = saturate(Power(at.Facing(K(11).xyz), K(12).xyz));
        DrawPlain(at, lerp(picture, picture * K(9).xyz, K(10).xyz - faced), M<0>(uv), M<1>(uv), o);
        o.glow = saturate(Power(at.Facing(K(6).xyz), K(7).x)) * K(8).x + M<2>(uv).x * K(5).x;
    }
}

// The lacquer of a flying car: a curve makes its edges darker, and a second one shines in
// a colour of its own, as wide as a map says.
// @program 06109a1464bd062d
struct OwHoverCar : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shade = clamp(Curve<0>(at.Facing(K(2).xyz), 0.5).y, K(7).xyz, K(6).xyz);
        let sheen = Curve<0>(Power(at.Facing(K(1).xyz), M<2>(K(0).xy * at.uv0).y), 0.5).x;
        let occlusion = M<4>(at.uv1).x;
        DrawPlain(at, shade * lerp(M<5>(at.uv0).xyz, K(8).xyz, clamp(sheen, K(10).xyz, K(9).xyz)),
                  M<1>(at.uv0), M<3>(at.uv0), o);
        o.occlusion = occlusion;
        o.glow = clamp(sheen, K(4).x, K(3).x) * occlusion * K(5).x;
    }
}

// Rods that dissolve: a front moves along the second UV set, with a ragged edge, and
// another one lights them. The two differ by a row.
void DrawDissolving(OwAt at, float ragged, inout OwDrawn o)
{
    let base = M<5>(at.uv0);
    let packed = pow(max(M<1>(at.uv0).xy, 0.0), 2.2);
    let edge = Curve<0>(dot(K(0).xyz + at.v, at.Bend(Bump(M<2>(at.uv0)))), 0.5);
    let light = MClamp<3>(Live(0) + at.uv1).x * K(8).x + M<4>(at.uv0).x * K(9).x;
    let front = MClamp<6>(Live(1) + at.uv1).x;
    let noise = M<7>(at.Moved(at.uv1, 5, 6)).x * M<8>(at.Moved(at.uv1, 3, 4)).x;
    if (base.w * front * (front - noise * ragged) < 0.001)
        discard;
    o.color = base.xyz + edge.y * K(1).xyz + edge.x * K(2).xyz;
    o.reflectance = packed.x;
    o.gloss = packed.y;
    o.glow = light * K(7).x;
}

// @program 0610fdc2dc49632f
struct OwDissolving : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawDissolving(at, K(11).x, o);
    }
}

// @program 0610d6219e623e50
struct OwDissolvingToo : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawDissolving(at, K(10).x, o);
    }
}

// ---- Plain --------------------------------------------------------------------------------

// @program 06109513976523ff
struct OwPlainPaint : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = K(1).xyz;
        o.reflectance = K(0).y;
        o.gloss = K(0).x;
    }
}

// Rings about a point of the UV set, in a curve's colours.
float3 DiscRings(OwAt at)
{
    // What the game's dice come to.
    static const float3 kMore = float3(0.28894, 0.077442, 0.83009);
    let away = (dot(at.uv0 - K(1).xy, at.uv0 - K(0).xy) - K(2).x * K(3).x) / (K(4).x - K(5).x);
    return Curve<0>(away, 0.25).xyz + kMore * Curve<0>(away, 0.75).xyz;
}

// @program 0610eb236b1eba90
struct OwDisc : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = DiscRings(at);
        o.reflectance = K(6).x;
        o.gloss = K(4).x;
    }
}

// @program 0610e04cd62a90eb
struct OwDiscOnWall : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = DiscRings(at);
        o.reflectance = K(6).x;
        o.gloss = K(5).x;
    }
}

// ---- The sea monster's eye ----------------------------------------------------------------

// It looks at who looks at it, sways, and now and then jerks. The game knows where the
// monster is and which way it is turned: ours stands where its model does.
// @program 0610804414385161
struct OwMonsterEye : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let toEye = normalize(at.place - OwGameWorld(at.pos));
        let looks = toEye.xy * float2(K(7).x, 1.0) * Live(0) * K(13).xy;
        let jerk = (Curve<0>(frac(at.time * K(5).x), 0.5).xy + K(15).xy) * K(14).xy * K(16).xy * K(17).xy;
        let sway = float2(sin(at.time * K(3).x), cos(at.time * K(1).x)) / K(18).xy;
        let uv = saturate(((K(8).xy + at.uv0) * K(9).xy / K(10).xy + K(11).xy) * K(12).xy + looks + jerk +
                          sway);
        o.normal = at.Bend(Bump(M<1>(uv)));
        o.color = M<4>(uv).xyz;
        o.reflectance = K(19).y;
        o.gloss = K(19).x;
        o.occlusion = M<3>(at.uv0).x;
        o.glow = M<2>(uv).x;
    }
}
