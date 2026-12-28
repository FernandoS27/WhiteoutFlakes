// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: light that is all there is of a solid thing: signs
// that a bump map stirs, noise in the colours of curves, and more of what heroes carry.
//
// The game gives these its light too; they show little of it, as they glow.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.heroes_k_me;
import ow_graphs.heroes_mi_r;
import ow_graphs.heroes_s_z;
import ow_graphs.maps_light_stirred;
import ow_graphs.maps_screens;
import ow_graphs.solid_screens;

// ---- Signs that a bump map stirs ---------------------------------------------------------

// As StirredLight of maps_light_stirred.slang without a mask, on signs of Neon Junction and
// a machine. The loop runs up to @p end.
float3 StirredBoard(OwAt at, float end)
{
    let stir = StirBump(at, 3) * StirLoop(at, K(2).x, end).x;
    return M<2>(StirUv(at, 5) + stir).xyz * M<3>(StirUv(at, 0) + stir).x * StirRim(at, 7) * K(10).xyz;
}

// @program 0610becb9e08fbb6
struct OwTowerStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredBoard(at, K(2).y);
        o.glow = K(5).x;
    }
}

// @program 0610dd5119c0a334
struct OwBannerStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredBoard(at, K(0).x);
        o.glow = K(0).x;
    }
}

// @program 0610adb366cca415
struct OwRollerStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredBoard(at, K(3).x);
        o.glow = K(2).y;
    }
}

// Always as hard, each of the two maps by a number of its own.
float3 StirredEvenly(OwAt at)
{
    let bump = Bump(M<0>(StirUv(at, 3))).xy;
    return M<1>(bump * K(7).xy + StirUv(at, 5)).xyz * M<2>(StirUv(at, 0) + bump * K(2).xy).x *
           StirRim(at, 8) * K(11).xyz;
}

// @program 0610cd1dcc359a1d
struct OwSlabStirredEvenly : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredEvenly(at);
        o.glow = K(5).x;
    }
}

// @program 06109c9e616ae74b
struct OwMonitorStirredEvenly : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredEvenly(at);
        o.glow = K(0).x;
    }
}

// @program 0610f6283dcf4564
struct OwFrameStirredEvenly : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredEvenly(at);
        o.glow = K(3).x;
    }
}

// @program 0610c438dc17d49b
struct OwFrameStirredEvenlyToo : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = StirredEvenly(at);
        o.glow = K(1).x;
    }
}

// On a tank, behind a mask. It is OwScreenWobblingMasked with other numbers.
// @program 0610f6b9984e50d0
struct OwTankWobblingMasked : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let now = StirLoop(at, K(0).y, K(0).y);
        let stir = Bump(M<2>(OwScreenWobblingMasked::Streamed(at, 8, 7, 9, 6))).xy * now.x;
        let lines = M<4>(stir + OwScreenWobblingMasked::Streamed(at, 4, 3, 5, 2)).x;
        let picture = M<3>(stir + OwScreenWobblingMasked::Streamed(at, 12, 11, 13, 10)).xyz;
        let mask = M<1>(K(0).xy * at.uv0 + K(1).xy).x;
        o.color = ScreenFaced(at, 16, 15, 17) * lines * now.y * picture * mask * K(18).xyz * K(19).xyz;
        o.reflectance = K(1).x;
        o.gloss = K(1).x;
        o.occlusion = K(0).y;
        o.glow = K(14).x;
    }
}

// A shape with a noise in it over a noise in colours, and nothing where the shape is dim.
// Its normal is that of its bump map in the view, as OwGlowDot's.
// @program 0610bab31a9cb6fd
struct OwPanelShapeStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<2>(StirUv(at, 3))) * StirLoop(at, K(2).x, K(3).x).x;
        let shape = M<1>(at.uv0).x * M<4>(StirUv(at, 5) + stir.xy).x;
        if (shape <= K(2).y)
            discard;
        o.normal = stir;
        o.color = (shape + M<3>(StirUv(at, 0) + stir.xy).xyz) * K(7).xyz;
        o.reflectance = K(2).z;
        o.gloss = K(3).x;
        o.occlusion = K(3).x;
        o.glow = K(2).x;
    }
}

// ---- Noise in a curve's colours -------------------------------------------------------------

// How much a die that falls toward the ends of its range, thrown as @p thrown, leaves of what
// a curve allows it.
float DieToEnds(float thrown)
{
    let off = thrown - 0.5;
    let near = 2.0 * off * off;
    return off > 0.0 ? 1.0 - near : near;
}

// More of Sigma's spheres, as OwSigmaSphere.
// @program 06108879dc1a2f55
struct OwSigmaDrake : IOwGraph
{
    static const float kEdgeDie = 0.79663;
    static const float3 kThrown = float3(0.28569, 0.11201, 0.19938);

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(6).y, K(6).x);
        let life = Curve<0>(0.0, 1.0 / 6.0);
        let bends = life.y + life.z * DieToEnds(0.5429);
        let bend = bends * (M<1>(at.Moved(uv, 1, 2)).x - K(5).xy);
        let noise = M<2>(at.Moved(uv, 7, 8)).x * M<3>(bend + at.Moved(uv, 3, 4)).x;
        let facing = at.Facing(K(0).xyz);
        let edge = Curve<0>(facing, 1.0 / 6.0);
        let level = noise * K(9).x * (kEdgeDie * Curve<0>(facing, 0.5).x + edge.w);
        o.color = Curve<0>(level, 0.5).yzw + Curve<0>(level, 5.0 / 6.0).xyz * kThrown;
        o.reflectance = K(0).x;
        o.gloss = K(6).z;
        o.glow = edge.x * Live(0) * K(10).x;
    }
}

// Toward the middle it goes over to what a second noise sparks.
// @program 0610c8591d82392f
struct OwSigmaCaptain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(2).x, K(0).w);
        let shape = M<2>(uv).x;
        let level = lerp(Curve<0>(at.Facing(K(7).xyz), 1.0 / 6.0).w,
                         M<1>(at.Moved(uv, 5, 6)).x * Power(shape, K(8).x), K(9).x);
        let faced = saturate(at.Facing(K(7).xyz)) - K(0).x;
        let middle = faced * K(10).x + K(9).x;
        let sparks = middle * M<3>(at.Moved(uv, 1, 2)).x * K(3).x * Power(shape, K(4).x);
        o.color = lerp(SigmaColor(level), Curve<0>(sparks, 1.0 / 6.0).xyz, middle);
        o.reflectance = K(2).x;
        o.gloss = K(10).y;
        o.glow = (faced * K(0).y + K(0).z) * K(11).x * Live(0);
    }
}

// Its edge goes from one colour to another along the second UV set.
// @program 0610d5f715382d2c
struct OwSigmaVoidwalker : IOwGraph
{
    static const float3 kThrown = float3(0.54216, 0.062395, 0.97288);

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(2).x, K(5).x);
        let life = Curve<0>(0.0, 1.0 / 6.0);
        let bend = (life.y + life.z * DieToEnds(0.31606)) * M<3>(at.Moved(uv, 1, 2)).xy;
        let noise = M<1>(at.Moved(uv, 6, 7)).x * M<2>(bend + at.Moved(uv, 3, 4)).x;
        let faced = saturate(at.Facing(K(0).xyz)) - K(0).x;
        let level = noise * K(8).x * (faced * K(5).y + K(5).z);
        let edge = Curve<0>(at.Facing(K(0).xyz), 1.0 / 6.0);
        o.color = Curve<0>(level, 0.5).xyz + Curve<0>(level, 5.0 / 6.0).xyz * kThrown +
                  lerp(K(11).xyz, K(12).xyz, max(at.uv1.x, at.uv1.y)) * edge.w;
        o.reflectance = K(0).x;
        o.gloss = K(5).w;
        o.glow = edge.x * Live(0) * K(10).x;
    }
}

// The light in the cables of Aatlis.
// @program 0610e9d5c49dee96
struct OwCableNoise : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(1).x, K(3).x);
        let bend = (M<1>(at.Moved(uv, 0, 1)).x - K(4).xy) * K(5).xy;
        let noise = M<3>(bend + at.Moved(uv, 2, 3)).x * M<2>(at.Moved(uv, 6, 7)).x;
        o.color = Curve<0>(noise * K(8).x * K(9).x, 0.5).xyz;
        o.reflectance = K(0).x;
        o.gloss = K(4).x;
        o.glow = K(10).x;
    }
}

// As OwCanisterNoise, on the dome of a tank.
// @program 0610ed8cd83f5ad8
struct OwTankDomeNoise : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(2).x, K(7).x);
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.25);
        let bend = (M<1>(at.Moved(uv, 1, 2)).x - K(5).xy) * K(6).xy;
        let noise = M<3>(at.Moved(uv, 3, 4) + bend).x * M<2>(at.Moved(uv, 8, 9)).x;
        o.color = Curve<0>(noise * edge.y * K(10).x, 0.75).xyz;
        o.reflectance = K(2).x;
        o.gloss = K(5).x;
        o.glow = edge.x * K(11).x;
    }
}

// @program 0610e1a1f00ccb5f
struct OwNoiseSphere : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shape = MClamp<2>(LayerUv(at, 9)).x;
        let bend = (M<1>(LayerUv(at, 1)).x - K(7).xy) * K(8).xy;
        let noise = M<3>(LayerUv(at, 4) + bend).xyz;
        let edge = Curve<0>(0.0, 0.25).x * Curve<0>(at.Facing(K(0).xyz), 0.25).y;
        o.color = edge * Curve<0>(shape * noise.x * K(13).x + K(12).x, 0.75).xyz * K(17).xyz *
                  (shape * noise * K(16).xyz + K(15).xyz);
        o.glow = K(14).x;
    }
}

// A planet or a sun. What covers it streams outward as a map of directions has it, in two
// phases that go over into each other, so that it never seems to start again.
// @program 0610da7da2654cb7
struct OwStreamingSphere : IOwGraph
{
    static const float kPushDie = 0.72331;

    static const bool kLit = true;
    static const bool kDepth = false;

    // Rows @p row on: how fast the map scrolls, its scale, and the power of the edge by which
    // @p push moves it.
    static float Stream(OwAt at, float2 uv, float2 push, float edge, int row)
    {
        return M<1>(push * Power(edge, K(row + 2).xyz).xy + at.Moved(uv, row, row + 1)).x;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(5).x, K(4).x, K(3).y);
        let edge = Curve<0>(at.Facing(K(30).xyz), 0.25).z;
        let life = Curve<0>(0.0, 0.25);
        let push = (life.x + life.y * kPushDie) * M<4>(at.Moved(uv, 0, 1)).x;
        let rim = Power(K(4).xyz - at.Facing(K(5).xyz), K(6).xyz).xy + K(8).xy;
        let spots = M<2>(push * rim + at.Moved(uv, 2, 3)).x;

        let toward = MClamp<3>(uv + K(16).xy).xy;
        let phase = fmod(K(20).xy * at.time, K(21).xy) * K(22).xy;
        let other = fmod(K(13).xy * at.time + K(14).xy, K(15).xy) * K(12).xy;
        let first = Stream(at, uv, phase * toward, edge, 17);
        let second = Stream(at, uv, other * toward, edge, 9);
        let over = abs(fmod(K(23).x * at.time, K(24).x) * K(25).x - K(26).x);
        let level = lerp(K(27).x, spots * K(28).x, K(29).x) * lerp(first, second, over);

        let inner = saturate((Power(edge, K(37).xyz) - K(38).xyz) / max(K(39).xyz - K(40).xyz, K(41).xyz));
        let halo = Power(K(46).xyz - at.Facing(K(47).xyz), K(48).xyz) * K(50).xyz * K(51).xyz;
        o.color = halo * Live(0) + Power(inner * (K(42).xyz - K(43).xyz) + K(44).xyz, K(45).xyz) *
                                       Curve<0>(level, 0.75).xyz;
        o.reflectance = K(8).x;
        o.gloss = K(29).x;
        o.glow = Power(K(31).x - at.Facing(K(32).xyz), K(33).x) * K(35).x * Live(0) * K(36).x;
    }
}

// Two pictures the game moves over each other, as OwTwoSlides. Where both are dim there is
// nothing.
// @program 0610d98043b23826
struct OwCableTwoSlides : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = M<0>((K(4).xy * Live(0) + at.uv0) * K(5).xy + K(3).xy).xyz;
        let second = M<1>((K(1).xy * Live(0) + at.uv0) * K(2).xy + K(0).xy).xyz;
        o.color = (first + second) * K(7).xyz * K(8).xyz;
        o.glow = K(6).y;
        if (o.color.x <= K(6).x)
            discard;
    }
}

// ---- Heroes ---------------------------------------------------------------------------------

// @program 06109e8c6b39c1f7
struct OwAmplifierKeroppi : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = (M<4>(at.Moved(at.uv0, 0, 1)).x - K(2).xy) * K(3).xy;
        let full = MClamp<2>(at.uv0 - float2(0.0, Live(0))).x;
        DrawAmplifierSongs(at, MClamp<3>(bend + at.uv0).x, full, o);
    }
}

// Two parts, one on either side of a line: up to it a gauge on the second UV set, that a
// curve starts; past it a noise that rises along it.
// @program 0610ef727a744d37
struct OwAmplifierStreetwear : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let start = Curve<0>(0.0, 0.5);
        let full = MClampV<1>(K(3).xy * at.uv1 + float2(start.x, start.y - Live(0) - K(2).x)).x;
        let gauge = MClampV<6>(K(4).xy * at.uv1).x * full;
        let noise = M<2>(at.Moved(at.uv0, 0, 1)).x;
        let mask = M<3>(at.uv0).x;
        let risen = ((noise - K(6).x) * K(7).x + at.uv0.x) * mask;
        let level = float2(at.uv0.x >= K(9).x ? risen * K(8).x : gauge * K(5).x, 0.0);
        let risenGlow = ((noise - K(12).x) * K(13).x + at.uv0.x) * mask;
        o.color = lerp(MClamp<4>(level).xyz, MClamp<5>(level).xyz, Live(1));
        o.glow = at.uv0.x >= K(16).x ? risenGlow * K(14).x * K(15).x : gauge * K(10).x * K(11).x;
    }
}

// With glitter in it: one map over the surface and once more as it lies on the screen.
// @program 0610aa416ccab65b
struct OwMoiraMadeMyNight : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // How much of it is at the edge, by rows @p row on.
    static float Edge(OwAt at, int row)
    {
        return Power(K(row).x - at.Facing(K(row + 1).xyz), K(row + 2).x) * K(row + 3).x;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let slid = Live(0) + Live(1);
        let bend = (M<3>(MoiraSlideUv(at, K(10).x, slid, 9, 11)).x - K(18).xy) * K(19).xy;
        let noise = M<1>(MoiraSlideUv(at, K(10).z, slid, 20, 21)).x *
                    M<2>(bend + MoiraSlideUv(at, K(10).y, slid, 14, 15)).x;
        let life = Curve<0>(0.0, 0.125);
        let facing = Curve<0>(at.Facing(K(8).xyz), 0.125);
        let level = saturate((noise * K(31).x + K(30).x) * facing.y * K(29).x) * noise * K(28).x +
                    Edge(at, 24);
        let harm = saturate((noise * K(7).x + K(6).x) * facing.x * K(5).x) * noise * K(4).x + Edge(at, 0);
        let glitter = M<4>(K(32).xy * at.uv0).x *
                      M<4>((at.time * K(33).xy * K(34).xy + at.pos.xy) * K(35).xy).x;
        let rest = life.w * Curve<0>(level, 0.875).xyz;
        let healing = lerp(K(39).xyz, life.w * Curve<0>(level, 0.375).xyz, Live(2));
        let harming = lerp(K(38).xyz, life.z * Curve<0>(harm, 0.625).xyz, Live(3));
        o.color = lerp(rest, healing + harming, MoiraShare(Live(2), Live(3), noise, 40)) +
                  glitter * K(36).xyz * K(37).xyz;
        o.glow = lerp(K(43).x, K(44).x, Live(3));
    }
}

// Genji's dragon in other colours, as OwDragon: scales and veins that shine at the edge, and
// it comes out of a plane the game sets, whose edge is smoke.
// @program 0610f883f9906bf8
struct OwDragonOfColours : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // The picture of its scales, with less of its own colours the more row @p row + 1 says.
    static float3 Scales(float3 picture, int row)
    {
        let grey = dot(K(row).xyz, picture);
        return lerp(picture, float3(grey, grey, grey), K(row + 1).xyz);
    }

    // Bright toward the edge.
    static float3 Edge(OwAt at, int row)
    {
        return Power(K(row).xyz - at.Facing(K(row + 1).xyz), K(row + 2).xyz);
    }

    static float2 Smoke(OwAt at, float2 stir, int by, int row)
    {
        return at.time * K(row + 1).xy + stir * K(by).xy * K(by + 1).xy + K(row).xy * at.uv1;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let shown = M<4>(at.uv0).x + Live(0);
        let noise = M<3>(K(4).xy * at.uv1).x;
        let picture = M<2>(K(5).xy * at.uv1 + at.time * K(6).xy).xyz;
        let veins = M<1>(at.uv0).x;
        let stir = Bump(M<0>(at.uv1)).xy;
        let smoke = M<6>(Smoke(at, stir, 13, 11)).x * M<6>(Smoke(at, stir, 7, 9)).x;
        let past = dot(at.place - float3(Live(2), Live(3), Live(4)), float3(Live(5), Live(6), Live(7)));
        let there = MClampU<5>(Live(1) + at.uv1).x * saturate((past - smoke * K(57).x) / K(58).x) / K(59).x;
        if (there < 0.001)
            discard;

        let body = saturate(saturate(shown) *
                            (Edge(at, 40) * K(43).xyz +
                             Power(at.Facing(K(44).xyz), K(45).xyz) * noise * K(46).xyz)) *
                   Scales(picture, 38) * K(47).xyz;
        let rim = K(53).xyz * K(54).xyz * Scales(picture, 48) * Edge(at, 50);
        let burning = smoothstep(K(0).y, K(0).x, saturate((past - smoke * K(1).x) / K(2).x) / K(3).x);
        o.color = (body + rim) * K(55).xyz + burning * K(56).xyz + veins * K(37).xyz;
        o.reflectance = K(0).z;
        o.gloss = K(0).z;

        let bodyGlow = saturate((Edge(at, 18).x * K(21).x +
                                 Power(at.Facing(K(22).xyz), K(23).x) * noise * K(24).x) *
                                saturate(shown)) *
                       Scales(picture, 16).x * K(25).x;
        let rimGlow = Edge(at, 28).x * K(31).x * K(32).x * Scales(picture, 26).x;
        o.glow = (veins * K(15).x + (rimGlow + bodyGlow) * K(33).x) * K(34).x + burning * K(36).x + K(35).x;
    }
}

// The screen on a robot cat: one of three pictures by what the game says, of which we have the
// first alone, and rings about its middle that a noise eats at.
// @program 0610c8e96bba55eb
struct OwZenyattaCatScreen : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // How bright the rings are @p off from the middle, rows @p row on: a power and a strength
    // for each, and what the noise takes off the second.
    static float3 Rings(float off, float noise, int row)
    {
        return Power(off, K(row).xyz) * K(row + 1).xyz +
               Power(off, K(row + 2).xyz) * (K(row + 4).xyz - noise) * K(row + 3).xyz;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<0>(at.uv0).x;
        let noise = M<1>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        let off = length(at.uv0 - K(2).x);
        let face = picture * lerp(lerp(K(14).xyz, K(15).xyz, Live(1)), K(16).xyz, Live(0));
        o.color = lerp(face, Rings(off, noise, 17) * K(22).xyz, saturate(Rings(off, noise, 23)));
        o.glow = lerp(K(3).x, Rings(off, noise, 4).x, saturate(Rings(off, noise, 9).x));
    }
}
