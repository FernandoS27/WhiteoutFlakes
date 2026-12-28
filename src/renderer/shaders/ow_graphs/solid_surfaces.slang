// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: solid surfaces artists made, on the maps and in what
// the game shows on its own: pictures laid out on the world, ground, rocks and ice under
// snow, and plain shapes.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.maps_basins;
import ow_graphs.solid_screens;

// ---- Laid out on the world ---------------------------------------------------------------
//
// Cubes that builders pull into any size: a picture is as large on all of them.

// @p on is the place in the world along two of its axes.
void DrawWorldTiles(OwAt at, float2 on, inout OwDrawn o)
{
    let base = M<1>(on * K(0).xy).xyz;
    let packed = M<0>(on * K(0).xy);
    o.color = lerp(base, base * K(1).xyz * K(2).xyz, K(3).xyz);
    o.reflectance = packed.x;
    o.gloss = packed.y;
}

// @program 0610c832c0b47eec
struct OwCubeTilesAcross : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawWorldTiles(at, at.place.zy, o);
    }
}

// @program 0610fb0596856094
struct OwCubeTilesAlong : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawWorldTiles(at, at.place.xy, o);
    }
}

// @program 0610f1a40b902a91
struct OwCubeTilesFlat : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawWorldTiles(at, at.place.xz, o);
    }
}

// Water as OwWorldShallows, with shade: what is seen under its waves is at @p base.
void DrawWorldWater(OwAt at, float2 base, inout OwDrawn o)
{
    let place = at.place.xz;
    let stir = M<2>(place * K(12).xy + at.time * K(13).xy).x;
    let wide = M<6>(place * K(10).xy + at.time * K(11).xy).x;
    let first = Bump(M<4>(place * K(15).xy + stir * K(14).xy + at.time * K(16).xy +
                          (wide + K(17).xy) * K(18).xy));
    let second = Bump(M<5>(place * K(6).xy + stir * K(5).xy + at.time * K(7).xy +
                           (wide + K(8).xy) * K(9).xy));
    let waves = (lerp(first, second, K(1).xyz) - K(0).xyz) * lerp(K(2).xyz, K(3).xyz, wide) + K(0).xyz;
    let bend = (lerp(first.xy, second.xy, K(22).xy) - K(21).xy) * lerp(K(23).xy, K(24).xy, wide) + K(21).xy;
    let packed = M<1>(bend * K(25).xy + base);
    // The game's world has Y up, and the renderer's Z.
    o.normal = OwGameView(float3(waves.y * K(4).x, waves.x, waves.z));
    o.color = M<0>(bend * K(25).xy + base).xyz;
    o.reflectance = packed.x;
    o.gloss = packed.y * lerp(K(27).x, K(28).x, wide);
    o.occlusion = max(M<3>(base).x, K(26).x);
}

// @program 0610806f72f18847
struct OwWorldWaterTiles : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawWorldWater(at, at.place.xz * K(19).xy + K(20).xy, o);
    }
}

// Its waves are on the world, and what is under them is not.
// @program 0610b67921e475f4
struct OwWorldWaterOnUvs : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawWorldWater(at, at.uv0, o);
    }
}

// A block that a grid of light is seen in: lines on the walls of cells, as far behind the
// surface as the eye's ray meets them. The surface itself has its maps from three sides, by
// which way it looks, and a noise shoves them while a curve beats.
// @program 0610f75033b08ff6
struct OwGridInBlock : IOwGraph
{
    static const float kBeatDie = 0.11213;

    static const bool kLit = true;
    static const bool kDepth = false;

    // How far along the ray from @p eye through @p to the next wall is, on one axis.
    static float NextWall(float eye, float to, int axis)
    {
        let ahead = to - eye >= K(10)[axis] ? 1.0 : 0.0;
        let wall = (floor(to * (K(12)[axis] + K(13)[axis])) + ahead) / (K(14)[axis] + K(15)[axis]);
        return (wall - eye) / (to - eye);
    }

    // From the three sides: along Z, along X and from above.
    static float2 Sides(float2 front, float2 side, float2 top, float2 share)
    {
        return lerp(lerp(front, side, share.x), top, share.y);
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let eye = at.place - OwGameWorld(at.pos);
        let to = at.place + OwGameWorld(K(11).xyz);
        let alongX = NextWall(eye.x, to.x, 0);
        let alongZ = NextWall(eye.z, to.z, 2);
        let onX = lerp(eye.zy, to.zy, alongX);
        let onZ = lerp(eye.xy, to.xy, alongZ);
        let lines = max((K(16).x - saturate(alongX * K(17).x)) * M<11>(onX * K(9).xy).x,
                        (K(16).z - saturate(alongZ * K(17).z)) * M<11>(onZ * K(8).xy).x);
        let noise = M<1>(onZ * K(2).xy + at.time * K(3).xy * K(4).xy).x *
                    M<1>(onX * K(5).xy + at.time * K(6).xy * K(7).xy).x;

        let far = length(at.pos);
        let beat = Curve<0>(fmod(K(21).x * at.time, K(16).x), 0.5);
        let stir = M<5>(K(23).xy * at.time + K(22).xy * at.uv0).x;
        let shoved = max(beat.x + beat.y * kBeatDie, K(27).xyz);
        let shove = lerp(K(24).xyz, (stir + K(25).xyz) * K(26).xyz, shoved);
        let on = at.place * K(30).xyz + shove * (K(28).xyz - saturate(far * K(29).xyz));

        let normal = OwGameWorld(at.n);
        let up = lerp(abs(normal.y), saturate(normal.y), K(18).y);
        let share = saturate((float2(abs(normal.x), up) + K(19).xy) * K(20).xy);
        let level = Sides(M<2>(on.xy).xx, M<3>(on.zy).xx, M<4>(on.xz).xx, share);
        let base = MClamp<6>(level).xyz;
        let packed = Sides(M<7>(on.xy).xy, M<8>(on.zy).xy, M<9>(on.xz).xy, share);
        let drops = M<10>(on.xz * K(1).xy).w;
        let wet = lerp(packed.y, lerp(K(40).x, packed.y * drops * K(41).x, K(42).x),
                       lerp(abs(normal.y), saturate(normal.y), K(0).y));

        let light = lerp(float3(lines, lines, lines), noise * lines * K(48).xyz, K(49).xyz);
        o.color = (light * (K(46).xyz - saturate(far * K(47).xyz)) * (K(45).xyz - base) * K(50).xyz + base) *
                  K(51).xyz;
        o.reflectance = packed.x * K(44).x;
        o.gloss = lerp(K(37).x, K(38).x, K(39).x - wet) * K(43).x;
        o.occlusion = K(16).x;
        o.glow = lerp(lines, noise * lines * K(33).x, K(34).x) * K(35).x * K(36).x *
                 (K(31).x - saturate(far * K(32).x));
    }
}

// ---- Snow, ice and water -------------------------------------------------------------------

// Snow on a cliff of ice: it lies where a height map has room for it and the rock faces up,
// but where the vertices' green says it shall not. How much there is of it for the normal,
// the colour and the rest has rows of its own each.
float3 CliffSnow(OwAt at, float height, float up, int row)
{
    return saturate(Power(height, K(row).xyz) * Power(up, K(row + 1).xyz) * (K(row + 2).xyz - at.color.y) *
                    K(row + 3).xyz);
}

// Two bump maps on one surface: how steep they are adds up.
float3 CliffBump(float3 first, float3 second)
{
    return normalize(float3(first.xy * second.z + second.xy * first.z, first.z * second.z));
}

// @program 0610c1a7d51f5ecd
struct OwIceCliffSnowy : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let rockUv = K(5).xy * at.uv0;
        let snowUv = K(4).xy * at.uv0;
        let rock = at.Bend(CliffBump(Bump(M<2>(at.uv0)), Bump(M<1>(rockUv))));
        let snow = at.Bend(Bump(M<7>(snowUv)));
        let up = saturate(OwGameWorld(rock).y);
        let height = M<8>(snowUv).x;
        let base = M<5>(rockUv).xyz;
        let painted = saturate(lerp(base, Overlay(base, M<0>(at.uv0).xyz), K(10).xyz));
        let faced = saturate(Power(dot(K(12).xyz + at.v, snow), K(13).xyz));
        let packed = lerp(M<3>(rockUv).xy, M<4>(snowUv).xy, CliffSnow(at, height, up, 0).xy);
        o.normal = lerp(rock, snow, CliffSnow(at, height, up, 6));
        o.color = lerp(painted, lerp(K(11).xyz, M<6>(snowUv).xyz, faced), CliffSnow(at, height, up, 14));
        o.reflectance = packed.x;
        o.gloss = packed.y;
    }
}

// Snow or sand lies on it from the ground up and on what faces up, as large everywhere.
// @program 0610d8382ba80882
struct OwDiscDrifted : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let on = at.place.xz / K(9).xy;
        let bent = at.Bend(Bump(M<1>(at.uv0)));
        let up = saturate(OwGameWorld(bent).y);
        let drift = Bump(M<5>(on));
        // The game's world has Y up, and the renderer's Z.
        let lying = OwGameView(normalize(float3((drift.y - K(0).x) * K(1).x, drift.x - K(3).x, K(2).x)));
        let bare = (K(4).x - Power(up, K(5).x)) * M<0>(at.uv0).x;
        let share = saturate(2.0 - bare - 2.0 * saturate(at.place.y / K(6).x + K(7).x * K(8).x));
        let stains = M<4>(at.place.xz / K(10).xy).xyz;
        let packed = lerp(M<2>(at.uv0).xy, M<3>(on).xy, share);
        o.normal = lerp(bent, lying, share * share);
        o.color = stains * lerp(M<6>(at.uv0).xyz * K(11).xyz, M<7>(on).xyz * K(12).xyz, share);
        o.reflectance = packed.x;
        o.gloss = packed.y;
    }
}

// Ice under snow, as OwIceUnderSnow, with one picture deep in it and cracks deeper still.
// @program 0610f39484bd1b5a
struct OwIcePillarSplit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<0>(at.uv0));
        let aside = at.Aside();
        let deep = K(5).xy * K(7).xy * (aside + bump.xy * K(6).xy) * K(8).xy + K(9).xy * at.uv0;
        let deeper = K(0).xy * K(2).xy * (aside + bump.xy * K(1).xy) * K(3).xy + K(4).xy * at.uv0;
        let snow = M<3>(at.uv0);
        let tint = M<6>(at.uv0);
        let cracks = M<5>(deeper);
        let share = snow.w * snow.w * snow.w * snow.w;
        let ice = (lerp(cracks.y, cracks.x, share) + M<4>(deep).xyz) * K(13).xyz *
                  lerp(tint.xyz, K(14).xyz, at.color.z);
        let bare = saturate(1.0 - 2.0 * at.color.w + M<1>(at.uv0).x);
        o.normal = at.Bend(bump);
        o.color = lerp(snow.xyz, ice, bare);
        o.reflectance = K(12).x;
        o.gloss = lerp(M<2>(at.uv0).y, snow.w, bare);
        o.glow = (K(10).x - at.color.w) * tint.w * K(11).x;
    }
}

// Water on a floor, as OwBasinCorner with its numbers in other rows.
// @program 0610b64f41cbf670
struct OwBasinSlab : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = StreetWaves(at);
        let under = (waves.xy * K(6).xy + at.uv0) * K(5).zw + 2.0 * K(0).xy * K(0).x;
        DrawBasin(at, waves, K(8).xyz, under, BasinSteep(at, K(2).xyz, K(1).y) * (1.0 - K(1).x), K(9).xyz, o);
        o.reflectance = K(1).z;
        o.gloss = K(4).z;
        o.glow = K(7).x;
    }
}

// ---- Furniture, trims and boxes ----------------------------------------------------------------

// Tinted where its picture's alpha says.
// @program 0610e5f336f3de73
struct OwBeanbagTinted : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(2).xy * at.uv0 + K(3).xy;
        let base = M<3>(uv);
        let packed = M<0>(uv);
        o.normal = at.Bend(Bump(M<1>(uv)));
        o.color = lerp(base.xyz, base.xyz * K(4).xyz * K(5).xyz, base.w);
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<2>(at.Pick(0, 1)).x;
    }
}

// A trim across which a shade jumps from place to place.
// @program 0610fa664931d1fe
struct OwTrimJumpingShade : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<1>(at.uv0).x;
        let jump = Curve<0>(fmod(K(0).x * at.time, K(1).x), 0.5).xy;
        o.color = mask * mask * M<2>(at.uv0).xyz * MClampU<3>(K(2).xy * at.uv1 + jump).x * K(3).xyz;
    }
}

// A loot box with holes and lamps. The game has its edge glow while a number is 1, 2 or 4,
// which ours never is.
// @program 0610c6be43e91d9e
struct OwLootBoxWhite : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (MClamp<7>(at.uv0).x <= K(4).x)
            discard;
        let packed = M<4>(at.uv0);
        o.normal = at.Bend(Bump(M<5>(at.uv0)));
        o.color = M<1>(at.uv0).xyz;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<6>(K(0).x == 0.0 ? at.uv0 : at.uv1).x;
        o.glow = Power(M<3>(at.uv0).x, 2.2) * K(6).x;
    }
}

// ---- Plain shapes ----------------------------------------------------------------------------------

// @program 0610f45fa726ac39
struct OwBoxOneColour : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = K(0).xyz;
        o.reflectance = K(1).x;
        o.gloss = K(0).x;
        o.glow = K(0).x;
    }
}

// From one colour in the middle to another outside.
// @program 0610b102112cf6bc
struct OwDiscShadedOut : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let off = dot(at.uv0 - K(1).xy, at.uv0 - K(0).xy) - K(2).x * K(3).x;
        o.color = (saturate(off / (K(4).x - K(5).x)) - K(6).y) * K(7).xyz + K(8).xyz;
        o.reflectance = K(6).x;
        o.gloss = K(4).x;
    }
}

// The inside of a dome, in the colours of a curve along a line across its UVs.
// @program 0610ef97ec50ff25
struct OwDomeGradient : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = Curve<0>(dot(K(0).xy, at.uv0), 0.5).xyz;
        o.reflectance = K(0).x;
        o.occlusion = K(0).x;
        o.glow = K(0).y;
    }
}

// A map says at which colour of a strip each part of the dome is, and when: the strip runs
// on, each part from a start of its own.
// @program 0610899cf219f7da
struct OwDomeStrip : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let parts = Power(M<1>(K(3).xy * at.uv0 * K(4).xy).xyz, float3(2.2, 2.2, 2.2));
        let now = Curve<0>(frac(K(0).x * at.time * K(1).x), 0.5).x;
        let along = K(5).xy - Curve<0>(parts.x, 0.5).y - frac(parts.y * K(2).xy + now);
        o.color = M<3>(along).xyz * M<2>(at.uv0).xyz * K(6).xyz;
        o.occlusion = K(3).z;
        o.glow = K(5).x;
    }
}

// A picture that is there as far as the game has slid a second one over it.
// @program 0610a90bc66fa04b
struct OwFoldedPlaneShown : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<1>(at.uv0).xyz;
        let mask = M<2>(at.uv0).x;
        let slid = MClamp<3>(at.uv1 * K(2).xy + K(0).xy + float2(Live(1), Live(2))).x;
        if (saturate(saturate(mask) + K(3).x) * slid < 0.001)
            discard;
        o.color = picture * Curve<0>((mask + Live(0)) * slid, 0.5).xyz;
    }
}

// @program 0610911813b1ee92
struct OwNotchedPlaneCut : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<0>(at.uv0).xyz;
        if (saturate(lerp(K(0).x, M<1>(at.uv1).x, Live(0))) < 0.001)
            discard;
        o.color = picture;
    }
}

// One colour as bright as a noise that runs over it.
// @program 0610b5624706082b
struct OwSphereNoiseGlow : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(LayerUv(at, 0)).x * K(3).xyz * K(4).xyz;
        o.occlusion = K(0).x;
        o.glow = o.color.x;
    }
}
