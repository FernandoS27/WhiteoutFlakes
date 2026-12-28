// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: signs, neon, ornaments and what else shines on the
// maps, on surfaces that are ordinary but for it.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.lit_heroes_k_r;
import ow_graphs.plain_by_state;
import ow_inputs;

// ---- Neon ------------------------------------------------------------------------------

// From the one colour in the middle to the other at the edge, brighter and dimmer with time.
void DrawNeon(OwAt at, float2 shadeUv, inout OwDrawn o)
{
    static const float kDice = 0.33226;
    let edge = Curve<5>(at.Facing(K(0).xyz), 0.5).x;
    let beat = Curve<5>(fmod(at.time * K(1).x, K(2).x), 0.5);
    let bright = saturate(beat.y + kDice * beat.z);
    DrawOrdinary(at, 7, shadeUv, o);
    o.color = lerp(K(5).xyz, K(6).xyz, saturate(edge)) * bright;
    o.glow = edge * K(3).x * K(4).x * bright;
}

// @program 06109db42124fd97
struct OwNeonSign : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawNeon(at, PlainStill(at, 7), o);
    }
}

// @program 0610edf2a217404f
struct OwNeonSignShaded : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawNeon(at, at.uv1, o);
    }
}

// Paragliders: the same colours, which stay as bright as they are.
// @program 0610f2b39951c8d7
struct OwNeonSteady : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<5>(at.Facing(K(0).xyz), 0.5).x;
        DrawOrdinary(at, 7, at.uv1, o);
        o.color = lerp(K(5).xyz, K(6).xyz, saturate(edge)) * saturate(K(4).xyz);
        o.glow = saturate(K(1).x) * edge * K(2).x * K(3).x;
    }
}

// ---- Patterns that run ---------------------------------------------------------------

// A logo in which a colour streams, stirred by a bump map.
// @program 061093914c38b5a5
struct OwStreamingLogo : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<9>((K(8).xy * at.time + K(10).xy + K(9).xy * at.uv0) * K(7).xy)).xy;
        let logo = M<8>(K(0).xy * at.uv0 + K(1).xy).x;
        let stream = M<7>(stir * K(6).xy + (K(3).xy * at.time + K(5).xy + K(4).xy * at.uv0) * K(2).xy).x;
        let tint = M<6>((K(12).xy * at.time + K(14).xy + K(13).xy * at.uv0) * K(11).xy + stir * K(15).xy).xyz;
        DrawOrdinary(at, 19, PlainStill(at, 19), o);
        o.color = logo * stream * tint * K(16).xyz * K(17).xyz;
        o.glow = PlainGlow(at, 19);
    }
}

// A tower's column: light streams over it behind a mask.
// @program 0610a9f12cf8f5ad
struct OwStreamingColumn : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<6>(at.Moved(at.uv0, 5, 4))).xy;
        let first = M<9>(stir * K(3).xy + at.Moved(at.uv0, 2, 1)).x;
        let second = M<8>(at.Moved(at.uv0, 7, 6) + stir * K(8).xy).x;
        let light = first * second * M<10>(K(0).xy * at.uv1).x * K(9).x;
        DrawOrdinary(at, 12, at.uv1, o);
        o.color = K(10).xyz;
        o.glow = (light + PlainGlow(at, 12)) * MClamp<7>(at.uv2).x;
    }
}

// Windows in a golden wall: two streams, each moved by a noise, light them in the colours of a
// curve.
// @program 0610b300764116dc
struct OwGoldenWindows : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = M<10>(at.Moved(at.uv0, 1, 0)).x;
        let first = M<8>((stir - K(2).xy) * K(3).xy + at.Moved(at.uv0, 5, 4)).x;
        let stirToo = M<9>(at.Moved(at.uv0, 7, 6)).x;
        let second = M<7>((stirToo - K(8).xy) * K(9).xy + K(12).xy + at.Moved(at.uv0, 11, 10)).x;
        let panes = Curve<5>(M<11>(at.uv0).x, 0.5).x;
        DrawOrdinary(at, 14, PlainStill(at, 14), o);
        o.color = Curve<5>((first + second) * panes, 0.5).yzw + M<1>(PlainUv(at, 14)).xyz;
        o.glow = PlainGlow(at, 14);
    }
}

// A roof whose colours jump along it with time, and go where the game says.
// @program 0610eb73afda4529
struct OwKioskRoof : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let step = Curve<5>(fmod(at.time / K(0).x, K(0).y), 0.5).xy;
        DrawOrdinary(at, 5, PlainStill(at, 5), o);
        o.color = M<7>((K(1).xy * Live(0) + at.uv0) * K(2).xy + step).xyz * K(3).xyz;
        o.glow = PlainGlow(at, 5);
    }
}

// A panel's stream in the colours of a curve: two patterns, cut by a third.
// @program 0610c1c9a269eb08
struct OwGreenPanel : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = M<9>((K(2).xy + at.uv2) * K(3).xy).x;
        let second = M<7>(Curve<1>(0.0, 0.25).xy + (K(0).xy + at.uv2) * K(1).xy).x;
        let stream = first * M<8>(at.uv0).x * second;
        let packed = M<6>(PlainStill(at, 6));
        o.normal = at.Bend(StilledBump(at, 6));
        o.color = Curve<1>(stream, 0.75).xyz;
        o.reflectance = packed.x;
        o.gloss = OwGloss(packed.xyz);
        o.glow = stream * K(4).x;
    }
}

// A bronze ornament that hangs: light flows where two patterns meet, and glows at its edge.
// @program 0610f53ccb45c7d2
struct OwHangingOrnament : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let base = M<1>(PlainUv(at, 19)).xyz;
        let stir = Bump(M<7>(at.Moved(at.uv2, 6, 5))).xy;
        let sway = Curve<5>(fmod(at.time / K(4).x, K(4).y), 0.5).x;
        let flow = M<8>(stir * sway + at.Moved(at.uv2, 8, 7)).x;
        let edge = Curve<5>(at.Facing(K(9).xyz), 0.5);
        let spots = M<9>(at.Moved(at.uv2, 3, 2)).x;
        let share = spots * M<10>(at.Moved(at.uv0, 1, 0)).x;
        DrawOrdinary(at, 19, at.uv1, o);
        o.color = lerp((base + flow * K(15).xyz) * edge.z * K(14).xyz,
                       base + edge.y * K(16).xyz * (spots + flow * K(17).xyz), share);
        o.glow = lerp((base.x + flow * K(11).x) * edge.z * K(10).x,
                      base.x + edge.y * K(12).x * (spots + flow * K(13).x), share) +
                 PlainGlow(at, 19);
    }
}

// Small pieces of a screen: a pattern in a frame, streams in a curve's colours, bars, and a
// light that jumps along them.
// @program 0610d4426f191034
struct OwScreenPieces : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float kDice = 0.55779;
        let pattern = M<12>((K(2).xy * at.time * K(3).xy + at.uv0) * K(4).xy + K(5).xy).x *
                      MBorder<11>(K(6).xy * at.uv0 + K(7).xy).x;
        let stream = M<7>((K(10).xy * at.time * K(11).xy + at.uv0) * K(12).xy + K(13).xy).x;
        let bars = MBorderV<9>(at.uv0).x;
        let sweep = MBorderV<8>((K(15).xy * at.time * K(16).xy + at.uv0) * K(17).xy + K(18).xy).x;
        let step = Curve<5>(fmod(K(8).x * at.time, K(6).x), 0.25).zw;
        let spot = MBorder<10>(step + K(9).xy * at.uv0).x;
        let beat = Curve<5>(fmod(K(0).x * at.time, K(1).x), 0.25);
        DrawOrdinary(at, 30, PlainStill(at, 30), o);
        o.color = pattern * K(27).xyz * K(28).xyz +
                  Curve<5>(stream * K(14).x, 0.75).xyz * (bars + K(22).xyz) + bars * K(23).xyz + sweep +
                  spot * ((pattern * K(24).xyz + sweep) * K(25).xyz + K(26).xyz);
        o.glow = spot * ((sweep + pattern * K(19).x) * K(20).x + K(21).x) + beat.x + kDice * beat.y;
    }
}

// Toys on the water, with holes that two noises tear in them where a map lets them.
// @program 0610c3cd445bfef8
struct OwTornToy : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float2 kDice = float2(0.012199, 0.31342);
        static const float2 kDiceToo = float2(0.79663, 0.009302);
        let stir = M<11>(at.Moved(at.uv0, 4, 5)).x;
        let place = Curve<5>(0.0, 0.25);
        let placeToo = Curve<5>(0.0, 0.75);
        let first = M<8>((stir - K(2).xy) * K(3).xy + place.xy + place.zw * kDice +
                         at.Moved(at.uv0, 0, 1)).x;
        let second = M<7>((stir - K(6).xy) * K(7).xy + placeToo.xy + placeToo.zw * kDiceToo +
                          at.Moved(at.uv0, 8, 9)).x;
        let left = (MClamp<9>(at.uv0).x * K(11).x + first + second) * MClamp<10>(at.uv0).x;
        if (left - K(12).x < 0.001)
            discard;
        DrawOrdinary(at, 14, PlainStill(at, 14), o);
        o.color = K(10).xyz;
        o.glow = K(0).y;
    }
}

// Strips of light with holes in them, more of them where they are looked at from the front or
// from the side, as a curve says. Their patterns stay where they are on the screen.
// @program 0610df12e98e8844
struct OwStripOnScreen : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let place = PlaceOnScreen(at);
        let pattern = M<8>(place * float2(K(5).x, K(4).x) + at.time * float2(K(6).x, K(3).x)).x;
        let stir = M<7>(place * float2(K(7).x, K(10).x) + at.time * float2(K(8).x, K(9).x)).x;
        let taken = M<10>(place * float2(K(11).x, K(10).x) + at.time * float2(K(12).x, K(9).x) +
                          stir * K(13).xy).x;
        let left = Curve<5>(at.Facing(K(14).xyz), 0.16667).w * K(15).x - taken - K(16).x;
        if (left < 0.001)
            discard;
        let bright = lerp(Curve<5>(pattern, 0.5).xyz, Curve<5>(pattern, 0.16667).xyz, Live(0));
        DrawOrdinary(at, 18, PlainStill(at, 18), o);
        o.color = M<9>(at.Moved(at.uv0, 0, 1) + K(2).xy).x *
                  lerp(Curve<5>(left, 0.83333).xyz, bright, pattern);
        o.reflectance = K(0).x;
        o.gloss = K(1).x;
        o.glow = PlainGlow(at, 18);
    }
}

// ---- What shines as the surface turns ----------------------------------------------------

// Where a picture of a shine is looked up: by which way the surface looks in the world, and
// by the eye. Of the seven rows from @p row the first is how far the eye moves it, the next
// two how far the world does, then the scale of both, two of all, and how it scrolls; where
// the object stands moves it too, which is not known here.
float2 WorldShineUv(OwAt at, float3 world, int row, float squeezed)
{
    let moved = world.xy * K(row + 1).xy * K(row + 2).xy + at.Aside() * float2(1.0, squeezed) * K(row).xy;
    return (at.uv0 + moved * K(row + 3).xy) * K(row + 4).xy * K(row + 5).xy + at.time * K(row + 6).xy;
}

// A disc with an emblem: two shines over dark colours that a pattern on the world's axes gives.
// @program 0610b49515ece9c7
struct OwDiscEmblem : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let world = OwGameWorld(at.Bend(Bump(M<7>(at.uv0))));
        let first = M<10>(WorldShineUv(at, world, 3, K(10).x)).x;
        let second = M<9>(WorldShineUv(at, world, 11, K(10).x)).x;
        let shares = M<11>(at.time * K(1).xy + K(0).xy * at.uv0 + K(2).xy).x;
        // Two waves of the same map, which lean along X and along Y.
        let across = at.Bend(Bump(M<7>(K(21).xy * at.uv0 + at.time * K(22).xy))).x;
        let along = at.Bend(Bump(M<7>(K(19).xy * at.uv0 + at.time * K(20).xy))).y;
        let pattern = M<8>(at.time * K(25).xy + K(24).xy * at.uv0 + float2(across, along) * K(23).xy).x;
        let shine = Curve<5>(second + (first + K(18).x) * shares, 0.25).xyz;
        DrawOrdinary(at, 29, PlainStill(at, 29), o);
        o.color = lerp(Curve<5>(pattern, 0.75).xyz, shine,
                       saturate(((first + K(27).xyz) * shares + second) * K(26).xyz) * pattern);
        o.reflectance = K(0).x;
        o.occlusion = K(0).x;
        o.glow = PlainGlow(at, 29);
    }
}

// Pipes full of something that waves: two waves cross on them, and two shines, cut by a
// third pattern, take their colours from one pair at the ends and another in between.
// @program 0610f8d78bf73c8a
struct OwWavingPipe : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<8>(K(24).xy * at.uv0)).xy;
        let waves = Bump(M<7>(stir * K(23).xy + K(21).xy * at.uv0 + at.time * K(22).xy)) +
                    Bump(M<6>(stir * K(27).xy + K(25).xy * at.uv0 + at.time * K(26).xy));
        let world = OwGameWorld(at.Bend(Bump(M<11>(at.uv0))));
        let shines = M<9>(WorldShineUv(at, world, 13, K(12).x) + K(20).xy).x +
                     M<9>(WorldShineUv(at, world, 4, K(12).x) + K(11).xy).x;
        let cut = M<10>(waves.xy + K(2).xy * at.uv0 + at.time * K(3).xy).x;
        let level = cut * shines;
        let across = (K(1).x - at.uv0.x) * at.uv0.x;
        let middle = lerp(K(39).xyz, K(40).xyz, saturate(level * K(41).xyz));
        let ends = lerp(K(35).xyz, K(36).xyz, saturate(level * K(37).xyz)) * K(38).xyz;
        let bright = lerp(ends, middle, smoothstep(K(0).y, K(0).x, across)) *
                     lerp(K(42).xyz, K(43).xyz, saturate(level * K(44).xyz));
        o.normal = at.Bend(waves * K(28).xyz);
        let faced = saturate(Power(dot(K(33).xyz + at.v, o.normal), K(34).xyz));
        o.color = lerp(lerp(K(31).xyz, K(32).xyz, faced), bright, K(45).xyz);
        o.reflectance = K(30).x;
        o.gloss = lerp(K(29).x, cut, K(30).x);
        o.occlusion = M<0>(PlainStill(at, 47)).x;
        o.glow = PlainGlow(at, 47);
    }
}
