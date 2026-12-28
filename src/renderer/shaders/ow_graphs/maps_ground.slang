// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: grounds and roads of several layers, rocks of ice
// and crystal, and what flows and glows between them.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.surfaces;

// ---- Two layers and a picture painted over them ------------------------------------------

// The painted share has two layers of its own: rows @p under, with another edge between
// them than the plain one's, rows @p over. The row after those says how much is painted.
float3 PaintedGround(OwAt at, float shift, float3 lower, float3 upper, float3 picture, int under, int over)
{
    let ground = lerp(lower, upper, UpperShare(at, shift, K(under).xyz, K(under + 1).xyz));
    let plain = lerp(lower, upper, UpperShare(at, shift, K(over).xyz, K(over + 1).xyz));
    return saturate(lerp(plain, Overlay(ground, picture), K(over + 2).xyz));
}

// @program 0610842f58085c42
struct OwRoadPainted : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(6).xy * at.uv0;
        let shift = HeightShift(at, M<0>(K(5).xy * at.uv0).x);
        let packed = M<2>(uv);
        o.normal = at.Bend(Bump(M<3>(uv)));
        o.color = PaintedGround(at, shift, M<4>(uv).xyz, M<5>(uv).xyz, M<1>(K(2).xy * at.uv0).xyz, 3, 9);
        o.reflectance = packed.x;
        o.gloss = packed.y;
    }
}

// Each layer has a bump map and a gloss of its own.
// @program 0610a02f2f581b4e
struct OwRoadLayersPainted : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(6).xy * at.uv0;
        let shift = HeightShift(at, M<0>(K(5).xy * at.uv0).x);
        let share = UpperShare(at, shift, float3(K(0).xy, 0.0), float3(K(1).xy, 0.0)).xy;
        let packed = lerp(M<2>(uv).xy, M<3>(uv).xy, share);
        o.normal = at.Bend(lerp(Bump(M<4>(uv)), Bump(M<5>(uv)), UpperShare(at, shift, K(7).x, K(8).x)));
        o.color = PaintedGround(at, shift, M<6>(uv).xyz, M<7>(uv).xyz, M<1>(K(2).xy * at.uv0).xyz, 3, 9);
        o.reflectance = packed.x;
        o.gloss = packed.y;
    }
}

// @program 0610af3a87444e3c
struct OwPavementPainted : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(5).xy * at.uv0;
        let wide = K(4).xy * at.uv0;
        let shift = HeightShift(at, M<0>(wide).x);
        let packed = M<2>(uv);
        o.normal = at.Bend(lerp(Bump(M<3>(uv)), Bump(M<4>(uv)), UpperShare(at, shift, K(6).x, K(7).x)));
        o.color = PaintedGround(at, shift, M<5>(uv).xyz, M<6>(uv).xyz, M<1>(wide).xyz, 2, 8);
        o.reflectance = packed.x;
        o.gloss = packed.y;
    }
}

// Under a shallow puddle: the ground is tinted there, and two waves cross over it.
// @program 061081421535ff35
struct OwPuddleTerrace : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(16).xy * at.uv0;
        let shift = HeightShift(at, M<0>(uv).x);
        let waves = Bump(M<5>(at.time * K(1).xy + K(0).xy * at.uv0)) +
                    Bump(M<4>(K(2).xy * at.uv0 + at.time * K(3).xy));
        let base = M<6>(uv).xyz;
        let picture = M<1>(lerp(at.uv0, at.uv1, Ge(K(11), K(12)).xy) * K(10).xy).xyz;
        let painted = Overlay(lerp(base, base * K(13).xyz, UpperShare(at, shift, K(14).xyz, K(15).xyz)),
                              picture);
        let plain = lerp(base, base * K(17).xyz, UpperShare(at, shift, K(18).xyz, K(19).xyz));
        let share = UpperShare(at, shift, float3(K(8).xy, 0.0), float3(K(9).xy, 0.0)).xy;
        let packed = lerp(M<2>(uv).xy, K(7).xy, share);
        o.normal = at.Bend(lerp(Bump(M<3>(uv)), waves * K(4).xyz, UpperShare(at, shift, K(5).xyz, K(6).xyz)));
        o.color = saturate(lerp(plain, painted, K(20).xyz));
        o.reflectance = packed.x;
        o.gloss = packed.y;
    }
}

// ---- Layers by what is highest --------------------------------------------------------------

// How much of a layer comes through at the height @p height, where @p painted says how
// much there is, over as long an edge as the vertices' green.
float RisenShare(OwAt at, float height, float painted)
{
    return saturate((height - painted) / at.color.y + 1.0 - painted);
}

// @program 0610936c2b04b0fa
struct OwGroundThreeLayers : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let second = M<7>(at.uv0);
        let third = M<8>(at.uv0);
        let share = RisenShare(at, second.w, at.color.z);
        let last = RisenShare(at, third.w, at.color.w);
        let bump = lerp(lerp(Bump(M<3>(at.uv0)), Bump(M<4>(at.uv0)), share), Bump(M<5>(at.uv0)), last);
        let packed = lerp(lerp(M<0>(at.uv0).xy, M<1>(at.uv0).xy, share), M<2>(at.uv0).xy, last);
        o.normal = at.Bend(bump);
        o.color = lerp(lerp(M<6>(at.uv0).xyz, second.xyz, share), third.xyz, last);
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = at.color.x;
    }
}

// Snow where a map says so, on whatever is under it.
// @program 06108cadfc025737
struct OwSnowPatch : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let under = K(1).xy * at.uv1;
        let share = M<7>(at.uv0).x;
        let snow = M<6>(K(0).xy * at.uv0).xyz;
        let painted = saturate(lerp(snow, Overlay(snow, M<0>(at.uv0).xyz), K(2).xyz));
        let packed = lerp(M<1>(under).xy, M<2>(at.uv0).xy, share);
        o.normal = at.Bend(lerp(Bump(M<3>(under)), Bump(M<4>(at.uv0)), share));
        o.color = lerp(M<5>(under).xyz, painted, share);
        o.reflectance = packed.x;
        o.gloss = packed.y;
    }
}

// ---- Ice and crystal ----------------------------------------------------------------------

// A frozen floor under snow, two pictures and their cracks deep in it.
// @program 0610d55f3c5382cb
struct OwIceFloor : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(at.uv0));
        let aside = at.Aside();
        let deep = K(5).xy * K(7).xy * (aside + bump.xy * K(6).xy) * K(8).xy + K(9).xy * at.uv0;
        let deeper = K(0).xy * K(2).xy * (aside + bump.xy * K(1).xy) * K(3).xy + K(4).xy * at.uv0;
        let snow = M<4>(at.uv0);
        let tint = M<0>(at.uv0);
        let cracks = M<7>(deeper);
        let share = snow.w * snow.w * snow.w * snow.w;
        let ice = (lerp(M<5>(deep).xyz, M<6>(deep).xyz, share) + lerp(cracks.y, cracks.x, share)) *
                  K(12).xyz * lerp(tint.xyz, K(13).xyz, at.color.z);
        let bare = saturate(1.0 - 2.0 * at.color.w + M<2>(at.uv0).x);
        o.normal = at.Bend(bump);
        o.color = lerp(snow.xyz, ice, bare);
        o.reflectance = K(8).x;
        o.gloss = lerp(M<3>(at.uv0).y, snow.w, bare);
        o.glow = (K(10).x - at.color.w) * tint.w * K(11).x;
    }
}

// Rocks of ice shine by a picture that lies in the world around them as much as on them,
// in the colours of a curve. The snow on them is plain: a picture, with a tint, a level
// and a contrast in the rows from @p row on.
float3 SnowOnRock(float picture, int row)
{
    return (picture * K(row + 1).xyz + K(row + 2).xyz - K(row + 3).xyz) * K(row).xyz;
}

// How much snow there is, and what is in it, by how far @p normal faces @p up.
float4 SnowShare(float3 normal, float3 up, float least, float most, float scale, float at)
{
    return Curve<0>((clamp(dot(up, normal), least, most) - least) * scale, at);
}

// It has other colours while the game says so.
// @program 0610eaf3c5c912bc
struct OwIceRock : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    // What the game's dice come to.
    static const float3 kMore = float3(0.79663, 0.009302, 0.25819);
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<5>(K(3).xy * at.uv0).x;
        let around = OwGameWorld(at.n).xy * K(6).xy * K(7).xy + at.Aside() * float2(1.0, K(4).x) * K(5).xy;
        let shine = M<1>((around * K(8).xy + at.uv0) * K(9).xy).x;
        let level = lerp(shine * K(11).x * at.Facing(K(12).xyz) + K(10).x, K(13).x, M<2>(at.uv0).x * K(14).x);
        let still = lerp(Curve<0>(level, 0.83333).xyz, SnowOnRock(picture, 15), saturate(K(19).xyz));
        let other = lerp(Curve<0>(level, 0.16667).yzw + Curve<0>(level, 0.5).xyz * kMore,
                         SnowOnRock(picture, 20), saturate(K(24).xyz));
        o.normal = at.Bend(lerp(Bump(M<3>(at.uv0)), Bump(M<4>(K(1).xy * at.uv0)), saturate(K(27).xyz)));
        o.color = lerp(still, other, Same(K(2).x, Live(0)));
        o.reflectance = K(31).x;
        o.gloss = lerp(K(28).x, picture * K(29).x, saturate(K(30).x));
        o.glow = lerp(Curve<0>(at.Facing(K(0).xyz), 0.16667).x, K(25).x, saturate(K(26).x));
    }
}

// Snow lies on what faces up. Toward a point of the view, which the game moves and we do
// not, it is brighter.
// @program 06109c4015b63d32
struct OwIceRockSnowed : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static const float3 kMore = float3(0.012892, 0.38701, 0.61374);
    static void Read(OwAt at, inout OwDrawn o)
    {
        let normal = OwGameWorld(at.n);
        let picture = M<4>(K(2).xy * at.uv0).x;
        let around = normal.xy * K(5).xy * K(6).xy + at.Aside() * float2(1.0, K(3).x) * K(4).xy;
        let shine = M<1>((around * K(7).xy + at.uv0) * K(8).xy).x;
        let spot = Curve<0>(length(K(9).xy * K(10).xy), 0.125).y;
        let level = lerp(shine * K(11).x * at.Facing(K(12).xyz) + spot, K(13).x, M<2>(at.uv0).x * K(14).x);
        let snow = SnowShare(normal, K(1).xyz, K(3).x, K(1).y, K(9).y, 0.125).z;
        let still = lerp(Curve<0>(level, 0.875).xyz, SnowOnRock(picture, 15), snow);
        let other = lerp(Curve<0>(level, 0.375).xyz + kMore * Curve<0>(level, 0.625).xyz,
                         SnowOnRock(picture, 19), snow);
        o.normal = at.Bend(Bump(M<3>(at.uv0)));
        o.color = lerp(still, other, Same(K(0).x, Live(0)));
        o.reflectance = lerp(K(26).x, K(27).x, snow);
        o.gloss = lerp(K(24).x, picture * K(25).x, snow);
        o.glow = lerp(Curve<0>(at.Facing(K(0).xyz), 0.125).x, K(23).x, snow);
    }
}

// A hollow boulder: veins light up in it as the game says.
// @program 0610d154a408a2ac
struct OwIceBoulder : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static const float3 kMore = float3(0.54216, 0.062395, 0.97288);
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bent = at.Bend(Bump(M<2>(at.uv0)));
        let normal = OwGameWorld(bent);
        let picture = M<7>(K(3).xy * at.uv0).x;
        let around = normal.xy * K(9).xy * K(10).xy + at.Aside() * float2(1.0, K(7).x) * K(8).xy;
        let shine = M<1>((at.uv0 + around * K(11).xy) * K(12).xy).x;
        let lit = Curve<0>(Live(0), 0.16667);
        let veins = lit.z * M<4>(at.uv0 * K(4).xy).x + lit.y * M<4>(at.uv0 * K(5).xy + K(6).xy).x;
        let faced = lerp(K(13).x, shine * lerp(K(14).x, K(15).x, lit.z), dot(K(16).xyz + at.v, bent));
        let level = lerp(lerp(faced, K(17).x, M<3>(at.uv0).x * K(18).x), K(19).x, veins);
        let snow = SnowShare(normal, K(2).xyz, K(7).x, K(2).y, K(20).x, 0.16667).w;
        o.normal = at.Bend(lerp(Bump(M<5>(at.uv0)), Bump(M<6>(K(1).xy * at.uv0)), snow));
        o.color = lerp(Curve<0>(level, 0.5).xyz + kMore * Curve<0>(level, 0.83333).xyz,
                       SnowOnRock(picture, 21), snow);
        o.reflectance = lerp(K(28).x, K(29).x, snow);
        o.gloss = lerp(K(26).x, picture * K(27).x, snow);
        o.glow = lerp(Curve<0>(dot(K(0).xyz + at.v, bent), 0.16667).x, K(25).x, snow);
    }
}

// ---- What flows ---------------------------------------------------------------------------

// Where a picture that streams and is stirred by a bump map is looked up: its scale, its
// speed and how much it is stirred are three rows.
float2 StreamUv(OwAt at, float3 bump, int row)
{
    return at.time * K(row + 1).xy + K(row).xy * at.uv0 + bump.xy * K(row + 2).xy;
}

// Two pictures, the second where the vertices say, and as much light as they are red.
// @program 0610f9d27482ec8b
struct OwStreamTwo : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<0>(K(6).xy * at.uv0));
        let share = M<3>(StreamUv(at, bump, 0)).x * at.color.w;
        o.color = lerp(M<1>(StreamUv(at, bump, 7)).xyz, M<2>(StreamUv(at, bump, 3)).xyz, share);
        o.reflectance = K(1).x;
        o.gloss = K(5).x;
        o.occlusion = K(0).x;
        o.glow = o.color.x * K(10).x;
    }
}

// @program 0610f827363df42d
struct OwStreamTwoShaded : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<0>(K(6).xy * at.uv0));
        let share = M<4>(StreamUv(at, bump, 0)).x * at.color.w;
        o.color = lerp(M<2>(StreamUv(at, bump, 7)).xyz, M<3>(StreamUv(at, bump, 3)).xyz, share);
        o.reflectance = K(11).y;
        o.gloss = K(11).x;
        o.occlusion = M<1>(at.uv1).x;
        o.glow = o.color.x * K(10).x;
    }
}

// In a curve's colours, and brighter along the second UV set.
// @program 06108806abe9f796
struct OwStreamByCurve : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<2>(K(6).xy * at.uv0));
        let share = M<1>(StreamUv(at, bump, 0)).x * at.color.w;
        let level = lerp(M<4>(StreamUv(at, bump, 7)).x, M<5>(StreamUv(at, bump, 3)).x, share);
        let shade = M<3>(at.uv1).x;
        o.color = Curve<0>(level * K(10).x, 0.5).xyz;
        o.reflectance = K(12).y;
        o.gloss = K(12).x;
        o.occlusion = shade;
        o.glow = shade * at.uv1.x * K(11).x;
    }
}

// Under a crust.
// @program 0610d5b03f88a708
struct OwStreamUnderCrust : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(K(7).xy * at.uv1 + at.time * K(8).xy));
        let under = M<2>(StreamUv(at, bump, 9));
        let over = M<3>(StreamUv(at, bump, 4));
        let share = M<4>(StreamUv(at, bump, 1)).x * at.color.w;
        let crust = M<0>(K(0).xy * at.uv0).x * at.color.x;
        o.color = lerp(lerp(under.xyz * K(15).xyz, over.xyz * K(16).xyz, share), M<5>(K(0).xy * at.uv0).xyz,
                       saturate((K(18).xyz - K(17).xyz + K(19).xyz) * crust + K(17).xyz));
        o.reflectance = K(14).x;
        o.gloss = K(3).x;
        o.glow = lerp(lerp(under.x * K(12).x, over.x * K(13).x, share), K(14).x, crust);
    }
}

// It lies on the world instead of on the thing: a wide noise bends two waves, says which
// of them is how strong, and they bend what is seen under them.
// @program 0610c305eed630d1
struct OwWorldShallows : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let place = at.place.xz;
        let stir = M<3>(place * K(12).xy + at.time * K(13).xy).x;
        let wide = M<2>(at.time * K(11).xy + place * K(10).xy).x;
        let first = Bump(M<4>(place * K(15).xy + stir * K(14).xy + at.time * K(16).xy +
                              (wide + K(17).xy) * K(18).xy));
        let second = Bump(M<5>(place * K(6).xy + stir * K(5).xy + at.time * K(7).xy +
                               (wide + K(8).xy) * K(9).xy));
        let waves = (lerp(first, second, K(1).xyz) - K(0).xyz) * lerp(K(2).xyz, K(3).xyz, wide) + K(0).xyz;
        let bend = (lerp(first.xy, second.xy, K(22).xy) - K(21).xy) * lerp(K(23).xy, K(24).xy, wide) +
                   K(21).xy;
        let under = bend * K(25).xy + place * K(19).xy + K(20).xy;
        let packed = M<1>(under);
        // The game's world has Y up, and the renderer's Z.
        o.normal = OwGameView(float3(waves.y * K(4).x, waves.x, waves.z));
        o.color = M<0>(under).xyz;
        o.reflectance = packed.x;
        o.gloss = packed.y * lerp(K(27).x, K(28).x, wide);
        o.glow = K(26).x;
    }
}

// Wet cables and stones: what runs down them is in their normal alone.
// @program 061093794c82a7df
struct OwRainRunning : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = Bump(M<2>(K(4).xy * at.time + K(5).xy * at.uv0));
        let second = Bump(M<3>(K(2).xy * at.time + K(3).xy * at.uv0));
        let packed = M<1>(at.uv0);
        o.normal = at.Bend(lerp(first, second, M<4>(K(0).xy * at.time + K(1).xy * at.uv0).x));
        o.color = M<0>(at.uv0).xyz;
        o.reflectance = packed.x;
        o.gloss = packed.y;
    }
}
