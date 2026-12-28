// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: the last of the maps' things that are ordinary but for one
// step: a colour the game changes, a picture that runs over them, light that a noise stirs.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.plain_by_state;
import ow_graphs.solid_light;
import ow_graphs.walls_glowing;

// ---- Colours the game changes ------------------------------------------------------------------

// A trap that shows its picture, tinted, in one state, and a single colour in all others.
// @program 0610cd3caafd7327
struct OwTrapByState : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let own = M<1>(PlainUv(at, 3)).xyz * K(2).xyz;
        DrawOrdinary(at, 3, PlainStill(at, 3), o);
        o.color = lerp(K(1).xyz, own, Same(K(0).x, Live(0)));
        o.glow = K(0).y;
    }
}

// Tinted where a mask says, and lit in parts by a second one.
// @program 061084e92202870d
struct OwTintedByMask : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let base = M<1>(PlainUv(at, 3)).xyz;
        let tinted = M<6>(at.uv0).x;
        let lit = M<7>(at.uv0).x;
        DrawOrdinary(at, 3, at.uv1, o);
        o.color = lerp(base, base * K(0).xyz, tinted * K(1).xyz);
        o.glow = lit * PlainGlow(at, 3) * Live(0);
    }
}

// The game fills it from the far end of the UV set on: there its picture is, and elsewhere a single
// colour.
// @program 0610ba9f57a441ed
struct OwFilledByState : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let filled = saturate(Live(0) + at.uv0.y);
        let base = M<1>(PlainUv(at, 2)).xyz;
        DrawOrdinary(at, 2, PlainStill(at, 2), o);
        o.color = select(filled >= K(1).xyz, base, K(0).xyz);
        o.glow = PlainGlow(at, 2);
    }
}

// All its colour is that of its light, in three ramps the game goes through: from the third to the
// second channel by channel, then to the first.
// @program 06109c801b619849
struct OwLampThreeRamps : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = PlainGlow(at, 3);
        let first = Curve<5>(light, 1.0 / 6.0).xyz;
        let second = Curve<5>(light, 0.5).xyz;
        let third = Curve<5>(light, 5.0 / 6.0).xyz;
        let gone = K(0).xyz - Power(K(1).xyz - Live(0), K(2).xyz);
        DrawOrdinary(at, 3, at.uv1, o);
        o.color = lerp(lerp(third, second, gone), first, Live(1)) * Live(3);
        o.glow = light;
    }
}

// A blade that is heated from one end on: there a stirred noise glows in a ramp's colours, as far as
// the game says. It is as bright as it is red.
// @program 0610a471dfadf5dc
struct OwSwordHeated : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let base = M<1>(PlainUv(at, 8)).xyz;
        let stir = M<8>(at.time * K(1).xy + K(0).xy * at.uv0).x;
        let noise = M<7>(at.time * K(4).xy + (stir * K(2).xy + at.uv0) * K(3).xy).x;
        let heated = lerp(base, Curve<5>(noise, 0.5).xyz, noise * Live(1)) * Live(0);
        let blade = saturate(Power(K(5).xyz - at.uv0.x, K(6).xyz));
        DrawOrdinary(at, 8, PlainStill(at, 8), o);
        o.color = lerp(base, heated, blade);
        o.glow = o.color.x;
    }
}

// ---- By how it faces the eye ---------------------------------------------------------------------

// A golden ornament, redder toward its edge, over which two lights run, each turned about its own
// middle.
// @program 061086bc34c68542
struct OwOrnamentGold : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // An angle by rows @p row on: how fast it turns, and where it starts, a product.
    static float Angle(OwAt at, int row)
    {
        return K(row).x * at.time + K(row + 1).x * K(row + 2).x;
    }

    // Rows @p row on: an offset, a speed, a scale and the middle; the angles of the four shares of the
    // turn; and where the middle goes back to.
    static float2 Turning(OwAt at, int row)
    {
        let from = at.Moved(at.uv0, row + 1, row + 2) + K(row).xy - K(row + 3).xy;
        return float2(cos(Angle(at, row + 10)) * from.x - sin(Angle(at, row + 13)) * from.y,
                      sin(Angle(at, row + 4)) * from.x + cos(Angle(at, row + 7)) * from.y) +
               K(row + 16).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = M<8>(Turning(at, 0)).x * K(39).x;
        let second = M<7>(Turning(at, 17)).x * K(38).x;
        DrawOrdinary(at, 44, PlainStill(at, 44), o);
        let faced = saturate(Power(dot(K(41).xyz + at.v, o.normal), K(42).xyz));
        let rim = K(35).x - saturate(Power(dot(K(36).xyz + at.v, o.normal), K(37).x));
        o.color = M<1>(PlainUv(at, 44)).xyz * lerp(faced, float3(1.0, 1.0, 1.0), K(40).xyz) +
                  Curve<5>(at.Facing(K(34).xyz), 0.5).x;
        o.glow = max(rim, max(first, second)) + PlainGlow(at, 44);
    }
}

// A rod with a noise in its colour, under a rim of light. The game has a second set of colours for
// both, and a pulse for the noise. Dice say where the first noise lies.
// @program 0610a491fa7fa6a4
struct OwRodNoised : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let place = Curve<5>(0.0, 0.25).zw +
                    Curve<5>(0.0, 0.75).xy * float2(DieToEnds(0.64193), DieToEnds(0.82384));
        let noise = M<7>(place + at.uv0 * K(4).xy).x * M<8>(at.Moved(at.uv0, 1, 2) + K(0).xy).x;
        let level = saturate(noise) - K(0).x;
        let tint = lerp(level * K(7).xyz + K(8).xyz, level * K(5).xyz + K(6).xyz, Live(1));
        DrawOrdinary(at, 20, PlainStill(at, 20), o);
        let edge = 1.0 - saturate(Power(dot(K(11).xyz + at.v, o.normal), K(12).xyz));
        let faced = saturate(Power(dot(K(16).xyz + at.v, o.normal), K(17).x));
        let pulse = lerp(K(13).x, Curve<5>(at.time, 0.25).x * K(14).x, Live(0));
        o.color = noise * tint * M<1>(PlainUv(at, 20)).xyz + edge * lerp(K(9).xyz, K(10).xyz, Live(1));
        o.glow = noise * pulse + PlainGlow(at, 20) + K(15).x - faced;
    }
}

// ---- What runs over it -----------------------------------------------------------------------------

// The front of a brass cabinet, whose picture slides.
// @program 0610ad91a770a6b1
struct OwCabinetSliding : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 4, PlainStill(at, 4), o);
        o.color = M<6>(K(0).xy * at.time + K(1).xy * at.uv0).xyz;
        o.glow = K(2).x;
    }
}

// @program 0610d46507c399c9
struct OwScytheGlowing : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = M<6>(at.time * K(1).xy + K(0).xy * at.uv0).x;
        DrawOrdinary(at, 4, PlainStill(at, 4), o);
        o.color = M<1>(PlainUv(at, 4)).xyz;
        o.glow = light * light * K(2).x;
    }
}

// A ledge that shines in its own colour; what it is made of is in the second UV set, and the
// smoother it is there the brighter it is.
// @program 0610d0899b718147
struct OwLedgeTrim : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let packed = M<6>(at.uv1);
        DrawOrdinary(at, 1, PlainStill(at, 1), o);
        o.glow = PlainGlow(at, 1);
        o.color = MClamp<7>(at.uv1).x * M<1>(PlainUv(at, 1)).xyz * o.glow * packed.y;
        o.reflectance = packed.x;
        o.gloss = packed.y;
    }
}

// A strip that a noise breaks up. The curve that dims it would run from when the thing came to be:
// it is at its start.
// @program 0610d34164d4c0d8
struct OwStripBroken : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = M<9>(at.Moved(at.uv0, 1, 0)).xyz;
        DrawOrdinary(at, 5, PlainStill(at, 5), o);
        o.color = MClamp<7>(at.uv0).xyz * noise * K(3).xyz;
        o.glow = MClamp<8>(at.uv0).x * Curve<5>(0.0, 0.5).x * noise.x;
        if (saturate(noise.x) <= K(2).x)
            discard;
    }
}

// Little pieces in a ramp's colours, along which a stream moves them, between two edges. They glow
// brighter and dimmer with time.
// @program 0610a89fce383dc1
struct OwPiecesStreaming : IOwGraph
{
    static const float kThrown = 0.91705;

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let level = M<9>(at.uv0).x;
        let stream = M<8>((K(2).xy * at.time * K(3).xy + at.uv0) * K(4).xy + K(5).xy).x;
        let band = MBorderV<7>(at.uv0).x;
        let beat = Curve<5>(fmod(at.time * K(0).x, K(1).x), 0.25);
        DrawOrdinary(at, 10, PlainStill(at, 10), o);
        o.color = Curve<5>(level + stream * K(6).x, 0.75).xyz * (band + K(7).xyz) + band * K(8).xyz;
        o.glow = level + beat.x + kThrown * beat.y;
    }
}

// A flat panel that looks deep: three pictures behind each other, of which the front one is the shape
// of a single colour. Dice say where that lies.
// @program 0610c1f77d602227
struct OwPanelLightDeep : IOwGraph
{
    static const float2 kThrown = float2(0.012199, 0.31342);

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let aside = at.Aside() * float2(1.0, K(5).x);
        let place = Curve<5>(0.0, 0.5);
        let back = MClamp<7>(aside * K(8).xy + K(6).xy * at.uv0 + K(7).xy).xyz;
        let middle = MBorder<8>(aside * K(4).xy + K(2).xy * at.uv0 + K(3).xy);
        let front = MBorder<9>(aside * K(1).xy + K(0).xy * at.uv0 + place.xy + place.zw * kThrown).x;
        DrawOrdinary(at, 12, PlainStill(at, 12), o);
        o.color = lerp(lerp(back, middle.xyz, middle.w), K(10).xyz, front);
        o.glow = middle.x + front + K(9).x;
    }
}

// ---- Light stirred by a noise on paint ---------------------------------------------------------------

// As OwDoorStirred of walls_glowing.slang, with the UV set it is in as @p uv. Rows @p row on: an
// offset, a speed and a scale; what the glow is times, thrice, then what it is times and less; the
// tints of the light, thrice, and of the paint; and what is ordinary.
void DrawPaintStirred(OwAt at, float2 uv, int row, inout OwDrawn o)
{
    let on = at.Moved(uv, row + 1, row + 2) + K(row).xy;
    let stirred = M<8>(on).x * M<7>(at.Moved(at.uv0, 2, 3) + K(1).xy).x;
    let light = stirred * M<6>(on).xyz;
    let paint = M<9>(uv * K(0).xy).x * M<1>(PlainUv(at, row + 13)).xyz;
    let level = saturate(light.x * K(row + 3).x * K(row + 4).x * K(row + 5).x);
    DrawOrdinary(at, row + 13, at.uv1, o);
    o.color = paint * K(row + 11).xyz + light * K(row + 8).xyz * K(row + 9).xyz * K(row + 10).xyz;
    o.glow = saturate(level * K(row + 6).x - K(row + 7).x);
}

// The UV set the number @p set says: the first up to @p first, the second at @p second, and the third
// from @p third on.
float2 PaintUv(OwAt at, float set, float first, float second, float third)
{
    return set <= first             ? at.uv0
           : Same(set, second) > 0.0 ? at.uv1
           : set >= third           ? at.uv2
                                    : float2(0.0, 0.0);
}

// @program 06109382cc9960c7
struct OwCrateStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPaintStirred(at, at.uv0, 5, o);
    }
}

// @program 0610a21e1e19adb8
struct OwContainerStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPaintStirred(at, PaintUv(at, K(4).y, K(1).x, K(0).x, K(4).x), 5, o);
    }
}

// @program 0610c19da81ae533
struct OwDoorGreenStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPaintStirred(at, PaintUv(at, K(0).x, K(1).x, K(0).y, K(0).x), 4, o);
    }
}

// The same light, to which a second noise adds.
// @program 0610da825f66bb38
struct OwCableStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = PaintUv(at, K(6).y, K(0).x, K(2).x, K(6).x);
        let on = at.Moved(uv, 8, 9) + K(7).xy;
        let share = M<8>(on).x;
        let light = share * M<6>(on).xyz;
        let first = share * M<7>(at.Moved(uv, 4, 5) + K(3).xy).x;
        let second = M<9>(at.Moved(at.uv1, 1, 2) + K(0).xy).x;
        let paint = M<10>(uv).x * M<1>(PlainUv(at, 22)).xyz;
        let level = saturate((first * K(11).x + second * K(12).x) * light.x * K(10).x * K(13).x);
        DrawOrdinary(at, 22, at.uv1, o);
        o.color = light * K(16).xyz * K(19).xyz * (second * K(18).xyz + first * K(17).xyz) +
                  paint * K(20).xyz;
        o.glow = saturate(level * K(14).x - K(15).x);
    }
}

// ---- One colour in a torn shape ------------------------------------------------------------------------

// The shape of OwPlaneTorn in walls_glowing.slang.
// @program 06108a3bfae3743c
struct OwPlaneTornWide : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        OwPlaneTorn::Read(at, o);
        o.color = K(10).xyz;
        o.glow = K(8).x;
    }
}

// @program 0610a0a7ee8f579a
struct OwPlaneTornWhite : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        OwPlaneTorn::Read(at, o);
        o.color = K(1).xyz;
        o.glow = K(10).x;
    }
}

// The same steps by other rows.
void DrawTornOutline(OwAt at, inout OwDrawn o)
{
    let stir = M<11>(K(5).xy * at.uv0 + at.time * K(6).xy + K(7).xy).x;
    let first = M<8>((stir - K(3).xy) * K(4).xy + OwPlaneTorn::Start(0.25, float2(0.012199, 0.31342)) +
                     (at.time * K(1).xy + K(0).xy * at.uv0) * K(2).xy).x;
    let second = M<7>((stir - K(8).xy) * K(9).xy + OwPlaneTorn::Start(0.75, float2(0.79663, 0.009302)) +
                      (K(10).xy * at.uv0 + at.time * K(11).xy) * K(12).xy).x;
    let shape = MClamp<10>(at.uv0).x * (first + second + MClamp<9>(at.uv0).x * K(14).x);
    DrawOrdinary(at, 17, PlainStill(at, 17), o);
    if (shape - K(15).x < 0.001)
        discard;
}

// @program 061089307f977e72
struct OwOutlineTorn : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawTornOutline(at, o);
        o.color = K(13).xyz;
        o.glow = K(1).y;
    }
}

// @program 0610dd604ac837fe
struct OwOutlineTornPlane : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawTornOutline(at, o);
        o.color = K(13).yzw;
        o.glow = K(13).x;
    }
}
