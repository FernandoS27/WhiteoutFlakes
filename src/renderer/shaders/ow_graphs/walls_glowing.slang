// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: walls, signs and props of the maps, ordinary surfaces but
// for a picture, a light or a wear of their own.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.lit_heroes_k_r;
import ow_graphs.mixed_signs;
import ow_graphs.plain_by_state;
import ow_graphs.walls_rain;
import ow_inputs;

// ---- Houses, whose windows are lit where a map says -------------------------------------------

float LitWindows(float mask)
{
    return lerp(K(0).x, K(1).x, mask);
}

// @program 0610f8702ff35b39
struct OwHouseLit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 3, PlainStill(at, 3), o);
        o.color = M<1>(PlainUv(at, 3)).xyz;
        o.glow = LitWindows(M<6>(at.uv0).x);
    }
}

// With a finer picture and bump over it.
// @program 0610a8d33120c5b9
struct OwTowerLit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawWallFiner<0>(at, 3, o);
        o.occlusion = at.color.x;
        o.glow = LitWindows(M<5>(at.uv0).x);
    }
}

// ---- Signs and pictures -----------------------------------------------------------------------

// A pane as those of mixed_signs.slang, in one colour where two streams and its lamps are.
// @program 0610a51749c2106f
struct OwColumnSign : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<6>(at.uv0));
        let room = M<5>(SignBehind(at, bump, K(13).w, 12));
        let curtain = M<4>(SignBehind(at, bump, K(13).w, 11));
        let lit = M<11>(at.uv1).x * SignStreams<9, 10>(at, K(0).x, 0.5, 0.38741) +
                  M<3>(K(13).xy * at.uv0).x * K(13).z;
        DrawSignSurface(at, bump, M<7>(at.uv0), M<0>(at.uv1).x, o);
        o.color = lerp(SignPane(room, curtain, M<1>(at.uv0)), K(8).xyz, saturate(lit * K(9).xyz));
        o.glow = lit * K(7).x;
    }
}

// A banner that flickers, and whose picture a bump map stirs as far as it does.
// @program 061083f8968f0f59
struct OwBannerFlickering : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let flicker = Curve<5>(fmod(at.time / K(14).x, K(0).x), 0.5).xy;
        let bend = flicker.x * Bump(M<7>((K(8).xy * at.uv0 + K(7).xy * at.time + K(9).xy) * K(6).xy)).xy;
        let picture = M<8>((K(11).xy * at.time + K(13).xy + K(12).xy * at.uv0) * K(10).xy + bend).xyz;
        let noise = M<9>((K(3).xy * at.time + K(5).xy + K(4).xy * at.uv0) * K(2).xy + bend).x;
        DrawOrdinary(at, 17, PlainStill(at, 17), o);
        o.color = M<10>(K(0).xy * at.uv0 + K(1).xy).x * flicker.y * picture * noise * K(15).xyz;
        o.glow = PlainGlow(at, 17);
    }
}

// A picture that runs along, and nothing where it is dark.
// @program 0610bccd98c4af2a
struct OwPanelRunning : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<6>(K(0).xy * at.time + at.uv0).xyz;
        DrawOrdinary(at, 5, PlainStill(at, 5), o);
        o.color = picture * K(3).xyz;
        o.glow = picture.x * K(2).x;
        if (saturate(picture.x) <= K(1).x)
            discard;
    }
}

// The colours of two curves, the one along the strip, the other by a noise that runs over it and
// tears it.
// @program 0610c02d4481a494
struct OwStripTorn : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = M<9>(at.time * K(1).xy + K(0).xy * at.uv0).x;
        DrawOrdinary(at, 5, PlainStill(at, 5), o);
        o.color = Curve<5>(M<7>(at.uv0).x, 0.75).xyz * Curve<5>(noise, 0.25).xyz;
        o.glow = MClamp<8>(at.uv0).x * K(3).x;
        if (saturate(noise * M<10>(at.uv0).x) <= K(2).x)
            discard;
    }
}

// One colour in the shape two noises leave of it. A third stirs both, and dice say where they start.
// @program 0610904759960dca
struct OwPlaneTorn : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static float2 Start(float of, float2 dice)
    {
        let start = Curve<5>(0.0, of);
        return start.xy + start.zw * dice;
    }
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = M<11>(at.Moved(at.uv0, 4, 5)).x;
        let first = M<8>((stir - K(2).xy) * K(3).xy + Start(0.25, float2(0.012199, 0.31342)) +
                         at.Moved(at.uv0, 0, 1)).x;
        let second = M<7>((stir - K(6).xy) * K(7).xy + Start(0.75, float2(0.79663, 0.009302)) +
                          at.Moved(at.uv0, 8, 9)).x;
        let shape = (MClamp<9>(at.uv0).x * K(11).x + first + second) * MClamp<10>(at.uv0).x;
        DrawOrdinary(at, 14, PlainStill(at, 14), o);
        o.color = K(10).yzw;
        o.glow = K(10).x;
        if (shape - K(12).x < 0.001)
            discard;
    }
}

// Light in the grid of a window, under a line that waves as sounds do.
// @program 0610a336de67b0bb
struct OwWindowWaves : IOwGraph
{
    static const float3 kThrown = float3(0.75376, 0.27506, 0.59054);

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let along = at.uv1.x;
        let up = at.uv1.y;
        let wave = sin(at.time * K(4).x + along + (at.time * K(2).x + along) * K(3).x -
                       cos((K(5).x + along) * K(6).x) + sin((K(7).x + along) * K(8).x));
        let from = saturate(K(1).x + up);
        let line = smoothstep(0.0, K(0).x - from, Power(wave * K(9).x + K(10).x, K(11).x) - from);
        let tint = Curve<6>(K(12).x - up, 0.25).xyz + Curve<6>(K(12).x - up, 0.75).xyz * kThrown;
        DrawPierced(at, 19, o);
        let lit = o.glow;
        o.color = lerp(M<1>(PlainStill(at, 19)).xyz, tint, lit * Power(K(17).xyz - line, K(18).xyz));
        o.glow = (K(15).x - up) * K(16).x + Power(K(13).x - line, K(14).x) * lit;
    }
}

// ---- Lamps and machines -----------------------------------------------------------------------

// Its lamps are of one colour or, as the game says, of another.
// @program 06109c6cee1a0e59
struct OwArmorPack : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 3, PlainStill(at, 3), o);
        o.glow = PlainGlow(at, 3);
        let lamp = lerp(K(1).xyz, K(2).xyz, Same(K(0).x, Live(0)));
        o.color = lerp(M<1>(PlainUv(at, 3)).xyz, lamp, saturate(o.glow));
    }
}

// A pattern runs through its lit tubes.
// @program 0610e712da24fe67
struct OwBrassTubes : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPierced(at, 3, o);
        o.color = M<1>(PlainStill(at, 3)).xyz;
        o.occlusion = M<0>(at.uv1).x;
        o.glow *= M<6>(K(0).xy * at.time + at.uv2).x * K(1).x;
    }
}

// Light stirred by a noise on a painted door, in the UV set the material says.
// @program 0610b106024a08a8
struct OwDoorStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        // 0, 1 or 2, as rows 1, 0 and 4 have those numbers.
        let set = K(4).y;
        let uv = set <= K(1).x             ? at.uv0
                 : Same(set, K(0).y) > 0.0 ? at.uv1
                 : set >= K(4).x           ? at.uv2
                                           : float2(0.0, 0.0);
        let on = at.Moved(uv, 6, 7) + K(5).xy;
        let stirred = M<8>(on).x * M<7>(at.Moved(at.uv0, 2, 3) + K(1).xy).x;
        let light = stirred * M<6>(on).xyz;
        DrawOrdinary(at, 18, at.uv1, o);
        o.color = M<9>(uv * K(0).xy).x * M<1>(PlainUv(at, 18)).xyz * K(16).xyz +
                  light * K(13).xyz * K(14).xyz * K(15).xyz;
        o.glow = saturate(saturate(light.x * K(8).x * K(9).x * K(10).x) * K(11).x - K(12).x);
    }
}

// A dark block that two noises light, bent by the bump of a third map.
// @program 0610e24990c5d245
struct OwBlockStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = Bump(M<6>(at.Moved(at.uv0, 5, 4))).xy;
        let first = M<9>(bend * K(3).xy + at.Moved(at.uv0, 2, 1)).x;
        let second = M<8>(bend * K(8).xy + at.Moved(at.uv0, 7, 6)).x;
        let noise = first * second * M<10>(K(0).xy * at.uv1).x * K(9).x;
        DrawOrdinary(at, 12, PlainStill(at, 12), o);
        o.color = K(10).xyz;
        o.glow = (noise + PlainGlow(at, 12)) * MClamp<7>(at.uv2).x;
    }
}

// A loom seen through its own bars: two pictures behind the surface, the one over the other, and
// a third on it.
// @program 0610a8b7034cdc63
struct OwLoom : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static float2 Behind(OwAt at, float3 bump, int row)
    {
        return (at.Aside() + bump.xy * K(row + 1).xy) * K(row).xy * K(row + 2).xy * K(row + 3).xy +
               at.Moved(at.uv0, row + 5, row + 4);
    }
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<11>(at.uv0));
        let back = M<8>(Behind(at, bump, 8)).xyz;
        let middle = M<9>(Behind(at, bump, 2));
        let front = M<10>(K(1).xy * at.time + at.uv0);
        let packed = M<6>(at.uv0);
        o.normal = at.Bend(bump);
        o.color = lerp(lerp(back, middle.xyz, middle.w), front.xyz, front.w);
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<0>(at.uv1).x;
        o.glow = M<7>(K(0).xy * at.uv0).x * K(14).x;
        if (M<3>(PlainStill(at, 16)).x < 0.5)
            discard;
    }
}

// ---- Ice, a balloon, a fish, a pumpkin and a paddle -------------------------------------------

// Tinted, and lit from within, where the vertices' alpha lets a map say.
// @program 06108a35523f2dfb
struct OwIceWallLit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    // From one number to another as the map goes down, by the rows from @p row on.
    static float3 Ramp(float level, int row)
    {
        let along = (K(row).xyz - level - K(row + 1).xyz) /
                    max(K(row + 2).xyz - K(row + 3).xyz, K(row + 4).xyz);
        return (K(row + 5).xyz - K(row + 6).xyz) * saturate(along) + K(row + 7).xyz;
    }
    static void Read(OwAt at, inout OwDrawn o)
    {
        let base = M<1>(PlainUv(at, 18)).xyz;
        let level = M<6>(at.uv0).x;
        DrawOrdinary(at, 18, PlainStill(at, 18), o);
        o.color = lerp(base, base * K(8).xyz, at.color.w * Ramp(level, 9));
        o.glow = Ramp(level, 0).x * at.color.w;
    }
}

// Another shade, and a glow, where it is looked at from the side, as OwGlowingTank.
// @program 0610cd3c5b4ddef1
struct OwBalloonGiant : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawWallFiner<0>(at, 7, o);
        let faced = saturate(Power(dot(K(5).xyz + at.v, o.normal), K(6).xyz));
        o.color *= lerp(faced, float3(1.0, 1.0, 1.0), K(4).xyz);
        o.glow = (K(0).x - saturate(Power(dot(K(1).xyz + at.v, o.normal), K(2).x))) * K(3).x;
    }
}

// A koi of light. The game lays its pattern over the fish's place on the screen, which we do not
// have: ours is as at its middle, one value at a time over all of it.
// @program 0610d7bb51b1c1f9
struct OwKoiHologram : IOwGraph
{
    static const float3 kThrown = float3(0.33226, 0.28826, 0.38272);

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let base = M<1>(PlainUv(at, 6)).xyz;
        let pattern = M<7>(K(2).xy * at.time).x;
        DrawOrdinary(at, 6, at.uv1, o);
        let rim = Curve<5>(dot(K(0).xyz + at.v, o.normal), 1.0 / 6.0).xy;
        let tint = Curve<5>(pattern * base.x, 0.5).xyz + Curve<5>(pattern * base.x, 5.0 / 6.0).xyz * kThrown;
        o.color = pattern * base * (pattern * K(4).xyz + tint + rim.y);
        o.glow = pattern * K(3).x + rim.x;
    }
}

// The game burns it away by a noise, from embers to nothing. Its candle flickers.
// @program 06109ab903573eb1
struct OwPumpkinBurning : IOwGraph
{
    static const float kThrown = 0.012892;

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let burnt = M<7>(K(2).xy * at.uv0).x + Live(0);
        let candle = Curve<5>(fmod(K(0).x * at.time, K(1).x), 0.5).xy;
        DrawOrdinary(at, 11, at.uv1, o);
        o.color = M<1>(PlainUv(at, 11)).xyz + saturate((burnt - K(6).xyz) / K(7).xyz) * K(5).xyz;
        o.glow = saturate((burnt - K(3).x) / K(4).x) + (candle.x + candle.y * kThrown) * PlainGlow(at, 11);
        if (saturate((burnt - K(8).x) / K(9).x) > 0.999)
            discard;
    }
}

// A band that shows what the game says by a number, 1, 2 or 4, as patterns over its place on the
// screen. That is 0 in ours: one colour of a curve, but where a map leaves the paddle's own.
// @program 0610a522c659c0f9
struct OwPaddleBand : IOwGraph
{
    static const float3 kThrown = float3(0.79663, 0.009302, 0.25819);

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = M<8>(K(7).xy).x * K(12).xy;
        let level = M<8>(bend - K(1).x * K(10).xy + K(10).zw).x * Curve<5>(0.0, 1.0 / 6.0).w;
        let tint = Curve<5>(level, 0.5).xyz + Curve<5>(level, 5.0 / 6.0).xyz * kThrown;
        DrawOrdinary(at, 19, at.uv1, o);
        o.color = lerp(tint, M<1>(PlainUv(at, 19)).xyz, M<9>(at.uv0).x);
        o.glow = K(9).x;
    }
}
