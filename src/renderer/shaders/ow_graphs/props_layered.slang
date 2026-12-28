// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: things of the maps that are ordinary but for what runs
// on their screens, burns in them or lies behind their glass.
// ============================================================================

import ow_graphs.mixed_gear;
import ow_graphs.ow_graph;
import ow_graphs.plain_by_state;
import ow_inputs;
import ow_light;
import ow_nodes;

// ---- Screens ----------------------------------------------------------------------------------

// The console on a cart: two windows on the third UV set, in which waves run in a curve's colours, a
// gauge and a line that scrolls. While a number is 1 it is off. Its rows as an ordinary surface begin at
// 25; the map of its lamps is left out, as they never glow.
// @program 0610b6305c675688
// @maps 0 1 3 4 5 7 8 9 10 11 12 13 14
struct OwConsoleCart : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // Where a wave is looked up: rows @p row on are its speed, its scale and its offset.
    static float2 WaveUv(OwAt at, int row)
    {
        return at.Moved(at.uv2, row, row + 1) + K(row + 2).xy;
    }

    static float3 FirstWindow(OwAt at)
    {
        static const float3 kDice = float3(0.012892, 0.38701, 0.61374);
        let slow = M<8>(WaveUv(at, 7)).x;
        let fast = M<10>(WaveUv(at, 4)).x;
        let waves = Curve<4>(slow, 7.0 / 16.0).xyz + Curve<4>(fast, 3.0 / 16.0).xyz +
                    Curve<4>(fast, 5.0 / 16.0).xyz * kDice;
        return waves * MBorder<11>(K(2).xy * at.uv2 + K(3).xy).x * K(23).xyz;
    }

    static float3 SecondWindow(OwAt at)
    {
        static const float3 kDice = float3(0.54216, 0.062395, 0.97288);
        let slow = MBorderV<7>(WaveUv(at, 12)).x;
        let fast = MBorderV<6>(WaveUv(at, 15)).x;
        let waves = Curve<4>(slow, 11.0 / 16.0).xyz * kDice + Curve<4>(slow, 9.0 / 16.0).xyz +
                    Curve<4>(fast, 13.0 / 16.0).xyz;
        return waves * MBorder<11>(K(10).xy * at.uv2 + K(11).xy).x;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float kDice = 0.72331;
        let uv = PlainUv(at, 25);
        let packed = M<3>(uv).xyz;
        let gauge = Curve<4>(MClamp<5>(K(21).xy * at.uv2).x * K(22).x, 15.0 / 16.0).xyz;
        let lines = M<9>(at.Moved(at.uv2, 20, 19)).x * M<12>(K(18).xy * at.uv2).x;
        let shown = FirstWindow(at) + SecondWindow(at) + gauge + Curve<4>(0.0, 1.0 / 16.0).z * lines;
        let beat = Curve<4>(fmod(K(0).x * at.time, K(1).x), 1.0 / 16.0);
        let on = 1.0 - Live(0);
        o.color = M<1>(uv).xyz + shown * on;
        o.normal = at.Bend(Bump(M<2>(uv)));
        o.reflectance = packed.x;
        o.gloss = OwGloss(packed);
        o.occlusion = M<0>(at.uv1).x;
        o.glow = MBorder<11>(at.uv2).x * (beat.x + kDice * beat.y) * o.gloss * on;
    }
}

// The column of a dispenser with a stripe and a picture running on it, which end while a number is 1.
// @program 0610a9b7f470fa73
struct OwDispenserColumn : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 9, at.uv1, o);
        let level = Curve<5>(0.0, 0.5).xy;
        let stripe = level.y * M<9>(at.Moved(at.uv2, 3, 2)).x * M<10>(K(1).xy * at.uv2).x;
        let picture = M<8>((K(5).xy * at.time + K(6).xy + at.uv2) * K(4).xy).xyz * K(7).xyz;
        o.color = M<1>(PlainUv(at, 9)).xyz + (stripe + picture) * (1.0 - Live(0));
        o.glow = lerp(MBorder<7>(at.uv2).x * level.x * o.gloss, PlainGlow(at, 9), Live(0));
    }
}

// The map of Toronto's subway: a picture on glass, two more that lie deeper, and light that streams
// across, shoved about by a normal map.
// @program 0610e7f6f88f9dd9
struct OwSubwayMapSign : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // A picture @p row .zw deep behind the glass.
    static float2 DeepUv(OwAt at, float2 look, int row)
    {
        return (look * K(row).zw + at.uv0) * K(row).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float kDice = 0.55779;
        let bump = Bump(M<6>(at.uv0));
        let packed = M<7>(at.uv0).xyz;
        let look = (at.Aside() + bump.xy * K(15).w) * float2(1.0, -1.0);
        let near = MClamp<4>(DeepUv(at, look, 13));
        let paint = M<1>(at.uv0);
        let back = lerp(lerp(MClamp<5>(DeepUv(at, look, 14)).xyz, near.xyz, near.w), paint.xyz, paint.w);

        let pace = Curve<2>(fmod(at.time / K(2).x, K(2).y), 0.5).xy;
        let shove = Bump(M<8>(at.Moved(at.uv0, 4, 3))).xy * (pace.x + pace.y * kDice);
        let light = M<10>(at.Moved(at.uv0, 6, 5) + shove).x * M<11>(at.Moved(at.uv0, 1, 0) + shove).x *
                    M<12>(at.uv1).x;
        let picture = MClamp<9>(K(8).xy * at.uv0 + K(7).xy).xyz;
        o.color = lerp(back, picture + K(10).xyz, saturate((picture + light) * K(11).xyz));
        o.normal = at.Bend(bump);
        o.reflectance = packed.x;
        o.gloss = OwGloss(packed);
        o.occlusion = M<0>(at.uv0).x;
        o.glow = (picture.x + light) * K(9).x + M<3>(K(15).xy * at.uv0).x * K(15).z;
    }
}

// ---- Lamps and candles ------------------------------------------------------------------------

// Pumpkins with a candle in them, seen through what is carved and, by how thin it is, the skin.
// @program 0610b02fd3b30536
struct OwPumpkinCarved : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = HeroSkin(at, K(8).y, o);
        let thin = M<9>(at.uv1).x;
        let beat = Curve<7>(fmod(K(0).x * at.time, K(2).x), 0.5).x;
        let light = MClamp<8>(float2(Power(thin, K(1).x), Power(thin, K(1).y))).xyz;
        g.color = lerp(g.color, light, beat * saturate(Power(thin, K(5).xyz) * K(6).xyz));
        g.glow = beat * K(3).x * Power(thin, K(4).x);
        g.Draw(o);
    }
}

// The lamps of a sleigh have the colours of one of two ramps.
// @program 0610c4b6b010e807
struct OwSleighOfGifts : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 2, at.uv1, o);
        o.glow = PlainGlow(at, 2);
        let one = MClamp<7>(float2(o.glow, 0.0)).xyz;
        let other = MClamp<6>(float2(o.glow, 0.0)).xyz;
        o.color = M<1>(PlainUv(at, 2)).xyz + (Live(0) <= K(0).x ? one : other);
    }
}

// A post with a lantern that flickers.
// @program 06108dce53c811fd
struct OwLanternPost : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float kDice = 0.33226;
        DrawOrdinary(at, 2, at.uv1, o);
        o.color = M<1>(PlainUv(at, 2)).xyz;
        let beat = Curve<5>(fmod(K(0).x * at.time, K(1).x), 0.5).xy;
        o.glow = (beat.x + kDice * beat.y) * PlainGlow(at, 2);
    }
}
