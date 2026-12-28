// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: the last of the maps' monitors and pictures, and what noises
// in a ramp's colours, patterns on the screen and shines cover.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.lit_heroes_k_r;
import ow_graphs.lit_liquids;
import ow_graphs.plain_by_state;
import ow_graphs.plain_screens;
import ow_graphs.plain_signs;
import ow_graphs.solid_light;
import ow_graphs.walls_glowing;
import ow_inputs;

// ---- Monitors ------------------------------------------------------------------------------------
//
// As those of plain_screens.slang.

// The picture is in a colour of dice that changes with time, and the lines come up as it starts.
// @program 0610dc183d532612
struct OwMonitorArrayTinted : IOwGraph
{
    static const float3 kThrown = float3(0.75376, 0.27506, 0.59054);

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MonitorPicture(at);
        let lines = Curve<5>(at.time, 1.0 / 6.0).y * MonitorLines(at);
        let mask = MBorder<8>(MonitorMaskUv(at)).x;
        let now = fmod(at.time, K(3).y);
        let tint = Curve<5>(now, 0.5).xyz + Curve<5>(now, 5.0 / 6.0).xyz * kThrown;
        DrawMonitor(at, 12, at.uv1, (picture * tint + lines * K(10).xyz) * mask, o);
        o.glow = MonitorGlow(at, 12, MonitorFlicker(at, 1.0 / 6.0) * (picture.x + lines * mask),
                             K(9).x - mask, o.gloss);
    }
}

// Both its patterns run at one pace.
// @program 0610c947531d7294
struct OwMonitorFlatOnePace : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let run = at.Moved(at.uv2, 2, 1);
        let picture = MClamp<7>(K(6).xy * at.uv2).xyz;
        let lines = M<9>(run).x * M<10>(run).x;
        let mask = MBorder<8>(at.Moved(at.uv2, 4, 5) + K(3).xy).x;
        let shown = (picture * K(9).xyz + lines * K(10).xyz * K(11).xyz) * mask;
        DrawMonitor(at, 13, at.uv1, shown, o);
        o.glow = MonitorGlow(at, 13, MonitorFlicker(at, 0.5) * (picture.x + lines * mask * K(7).x),
                             K(8).x - mask, o.gloss);
    }
}

// Several displays in one, whose pictures lie over each other: writing in two windows, a line, a
// picture that is stirred, and two marks that show it.
// @program 0610e578eb6a7636
struct OwScreenPanelDark : IOwGraph
{
    static const float2 kThrown = float2(0.072064, 0.28181);

    static const bool kLit = true;
    static const bool kDepth = false;

    // What a window lets through, by rows @p row on.
    static float Window(OwAt at, int row)
    {
        return MBorder<8>((K(row).xy + at.uv0) * K(row + 1).xy * K(row + 2).xy).x;
    }

    // A map that runs by the product of rows @p row and the next, scaled by the one after.
    static float2 Running(OwAt at, int row)
    {
        return (K(row).xy * at.time * K(row + 1).xy + at.uv0) * K(row + 2).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let onward = (fmod(K(8).x * at.time, K(9).y) - K(9).x) * K(9).zw + K(10).xy;
        let first = Window(at, 0) * M<7>((K(3).xy + at.uv0) * K(4).xy + onward).x;
        let second = Window(at, 5) * M<7>((K(11).xy + at.uv0) * K(12).xy + K(13).xy + onward).x;
        let line = MBorder<11>(Running(at, 23) + K(26).xy).x;

        let stirred = Curve<5>(fmod(at.time, K(9).y), 1.0 / 6.0).x;
        let stir = Bump(M<10>(K(14).xy * at.uv0 + at.time * K(15).xy)).xy * stirred;
        let picture = saturate(M<9>(stir + at.uv0).x) - K(9).x;

        // The second mark lies where dice say.
        let start = Curve<5>(0.0, 1.0 / 6.0);
        let place = start.yz + Curve<5>(0.0, 0.5).xy * kThrown;
        let marks = MBorder<2>(Running(at, 16) + K(19).xy).x + MBorder<1>(place + Running(at, 20)).x;

        DrawOrdinary(at, 33, at.uv1, o);
        o.color = first + second + Curve<5>(line, 5.0 / 6.0).xyz +
                  (picture * K(27).xyz + K(28).xyz) * (marks + line * start.w) + K(30).xyz * K(31).xyz;
        o.glow = MBorder<12>(at.uv0).x * K(29).x;
    }
}

// ---- Pictures with maps of their own ----------------------------------------------------------------

// A picture in the middle of a strip, which jumps as a loop says. Colour, shine, glow and bump each go
// over to its own at a width of their own; outside of them it is a shade across the strip.
// @program 061090bf7acd2644
struct OwPictureInStrip : IOwGraph
{
    static const float2 kThrown = float2(0.91705, 0.342);

    static const bool kLit = true;
    static const bool kDepth = false;

    // Row @p row says from where the strip is measured back, and the next how wide it is there.
    static float3 Within(float along, int row)
    {
        return Ge(float4(along * (K(row).xyz - along), 0.0), K(row + 1)).xyz;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let jump = Curve<5>(fmod(K(5).x * at.time, K(1).x), 0.5);
        let from = jump.xy + jump.zw * kThrown + at.uv0;
        let given = MClamp<7>(at.uv0).xy;
        let uv = lerp(from, given, K(0).xy) * K(1).xy - K(2).xy / K(3).xy + K(4).xy;
        let along = lerp(from.x, given.x, K(6).x);
        let shade = (saturate(along * (K(7).x - along)) - K(0).x) * K(8).xyz + K(0).xyz;
        DrawOrdinary(at, 23, PlainStill(at, 23), o);
        o.normal = lerp(o.normal, at.Bend(Bump(M<8>(uv))), Within(along, 12));
        o.color = lerp(shade, MClamp<10>(uv).xyz, Within(along, 20));
        o.reflectance = lerp(shade.x, K(17).x, Within(along, 18).x);
        o.gloss = lerp(shade.x, K(14).x, Within(along, 15).x);
        o.glow = lerp(shade.x, M<9>(uv).x * K(9).x, Within(along, 10).x);
    }
}

// Where all the maps of a picture are looked up that a noise stirs: as hard as a curve says at
// @p now, and by row 3 less.
float2 PictureStirredUv(OwAt at, float noise, float now)
{
    return Curve<5>(now, 0.5).x * (noise - K(3).xy) + at.uv0;
}

// The game goes through a row of pictures, each with maps of its own. Ours stays at the first.
// @program 0610f543e2c48084
struct OwPicturesStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = PictureStirredUv(at, M<11>(K(1).xy * at.uv0).x, fmod(K(0).x * at.time, K(2).x));
        let picture = M<7>(uv);
        let packed = M<8>(uv);
        o.normal = at.Bend(Bump(M<9>(uv)));
        o.color = picture.xyz;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = picture.w;
        o.glow = M<10>(uv).x;
    }
}

// The same, and light in its own colours runs over it, stronger to one end.
// @program 0610e44be47fd06f
struct OwPicturesStirredLit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = PictureStirredUv(at, M<8>(K(2).xy * at.uv0).x, fmod(K(1).x * at.time, K(0).y));
        let picture = M<11>(uv);
        let packed = M<7>(uv);
        let shade = M<12>(float2(K(8).x * at.uv0.x + K(7).x, K(6).x + at.uv0.y)).x;
        let pattern = M<0>(at.time * K(5).xy + K(4).xy * at.uv0).x;
        let end = saturate(Power(K(11).xyz - at.uv0.y, K(12).xyz) * (K(10).xyz - shade) * K(13).xyz);
        o.normal = at.Bend(Bump(M<9>(uv)));
        o.color = picture.xyz * (1.0 + K(15).xyz * end * Power(pattern, K(14).xyz));
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = picture.w;
        o.glow = saturate(Power(pattern, K(9).x)) * M<10>(uv).x + PlainGlow(at, 17);
    }
}

// A codex that is all another picture, whose maps drift within a mask and are pulled toward where a map
// says. By a number the game gives back what is the codex's own outside of the mask.
// @program 0610e9f1d12b69ab
struct OwCodexDrifting : IOwGraph
{
    static const float2 kThrown = float2(0.012892, 0.38701);
    static const float kThrownPull = 0.91705;

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let within = MClamp<12>(at.uv0).x;
        let now = K(0).x * at.time;
        let drifts = fmod(now, K(1).y);
        let drift = Curve<5>(drifts, 0.25).zw + kThrown * Curve<5>(drifts, 0.75).xy;
        let pulls = Curve<5>(fmod(now, K(1).x), 0.25).xy;
        let toward = MClamp<8>(at.uv0).xy - (at.uv0 + drift);
        let uv = within * (drift + (pulls.x + kThrownPull * pulls.y) * toward) + at.uv0;

        let picture = M<11>(uv);
        let packed = M<7>(uv);
        let light = Power(M<10>(uv).x, 2.2);
        DrawOrdinary(at, 7, PlainStill(at, 7), o);
        o.normal = lerp(o.normal, at.Bend(Bump(M<9>(uv))), within);
        o.color = lerp(picture.xyz, M<1>(PlainUv(at, 7)).xyz, (K(5).xyz - within) * Live(0));
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = picture.w;
        o.glow = lerp(light * K(2).x, light * K(3).x + PlainGlow(at, 7), (K(4).x - within) * Live(0));
    }
}

// ---- Noises in a ramp's colours ----------------------------------------------------------------------

// A bottle of juice: two noises, moved by a third, and its edge.
// @program 0610b4ab626b76bb
struct OwJuiceBottle : IOwGraph
{
    static const float3 kThrown = float3(0.28894, 0.077442, 0.83009);

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = M<7>(at.Moved(at.uv0, 7, 8) + K(6).xy).x;
        let first = M<9>((stir - K(1).xy) * K(2).xy + K(3).xy + at.Moved(at.uv0, 4, 5)).x;
        let second = M<8>((stir - K(12).xy) * K(13).xy + K(9).xy + at.Moved(at.uv0, 10, 11)).x;
        let noise = first * second;
        DrawOrdinary(at, 19, PlainStill(at, 19), o);
        let level = Curve<5>(dot(K(0).xyz + at.v, o.normal), 0.25).x + noise * K(14).x;
        o.color = Curve<5>(level, 0.25).yzw + Curve<5>(level, 0.75).xyz * kThrown;
        o.glow = noise * K(15).x * K(16).x + K(17).x;
    }
}

// How far a noise has run by now that has its pace from a curve and dice, @p pace and what they add
// to it.
float2 GeneratorRun(OwAt at, float2 pace, float2 more, float2 thrown)
{
    return (pace + more * float2(DieToEnds(thrown.x), DieToEnds(thrown.y))) * at.time;
}

// What boils in a generator. As in Sigma's spheres of heroes_s_z.slang, but each noise runs at a pace
// that dice say. As they run they repeat a hundred times and more, so every digit of the dice shows, and
// of the rows their paces are in: those are as the game has them, a hair off the twelfths.
// @program 0610ce220e9ce5d0
struct OwGeneratorBoiling : IOwGraph
{
    static const float3 kThrown = float3(0.28569, 0.11201, 0.19938);
    static const float4 kPaceRows = float4(0.083333, 0.24999967, 0.41666633, 0.583333);

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(5).y, K(5).x);
        let edge = Curve<5>(at.Facing(K(0).xyz), 1.0 / 12.0);
        let paces = Curve<5>(0.0, kPaceRows.x);
        let pacesNext = Curve<5>(0.0, kPaceRows.y);
        let pacesThird = Curve<5>(0.0, kPaceRows.z);
        let pacesLast = Curve<5>(0.0, kPaceRows.w);
        let stirRun = GeneratorRun(at, paces.yz, pacesNext.xy, float2(0.364666, 0.854136));
        let firstRun = GeneratorRun(at, pacesNext.zw, pacesThird.xy, float2(0.36937, 0.691783));
        let secondRun = GeneratorRun(at, pacesThird.zw, pacesLast.xy, float2(0.072064, 0.281812));

        let stir = M<7>((stirRun + uv) * K(1).xy).x;
        let first = M<9>((stir - K(3).xy) * K(4).xy + (firstRun + uv) * K(2).xy).x;
        let second = M<8>((secondRun + uv) * K(6).xy).x;
        let level = edge.w * first * second * K(7).x;
        DrawOrdinary(at, 10, at.uv1, o);
        o.color = Curve<5>(level, 9.0 / 12.0).xyz + Curve<5>(level, 11.0 / 12.0).xyz * kThrown;
        o.reflectance = K(7).x;
        o.gloss = K(3).x;
        o.glow = edge.x * K(8).x;
    }
}

// The same on a white sphere, whose edge is as bright as the place it is in.
// @program 0610bc2a5500d161
struct OwSphereBoiling : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(6).x, K(7).x);
        let stir = M<7>(at.Moved(uv, 5, 6)).xx;
        let noise = LiquidNoise<9, 8>(at, uv, stir, 1, 3, 8, 10);
        let edge = Curve<1>(at.Facing(K(0).xyz), 0.25);
        o.normal = at.Bend(StilledBump(at, 17));
        o.color = Curve<1>(edge.y * noise * K(12).x, 0.75).xyz;
        o.reflectance = K(6).x;
        o.gloss = K(6).x;
        o.glow = LiquidGlow(at, K(13).x, K(14).x) * edge.x;
    }
}

// ---- Patterns on the screen --------------------------------------------------------------------------

// Wisps of smoke: a pattern that stays where it is on the screen shows through them, in a ramp's
// colours, which dice add to.
struct WispLight
{
    float pattern;
    float3 tint;
    float4 rim;

    // Rows 1 and 2 are the pattern's scale and speed; what is ordinary begins at @p row.
    static WispLight Of(OwAt at, int row, inout OwDrawn o)
    {
        static const float3 kThrown = float3(0.33226, 0.28826, 0.38272);
        DrawOrdinary(at, row, at.uv1, o);
        WispLight w;
        w.pattern = M<7>(K(2).xy * at.time + PlaceOnScreen(at) * K(1).xy).x;
        let level = w.pattern * M<1>(PlainUv(at, row)).x;
        w.tint = Curve<5>(level, 0.5).xyz + Curve<5>(level, 5.0 / 6.0).xyz * kThrown;
        w.rim = Curve<5>(dot(K(0).xyz + at.v, o.normal), 1.0 / 6.0);
        return w;
    }
}

// @program 061094e0cc50e77e
struct OwWispTinted : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let w = WispLight::Of(at, 5, o);
        let edge = w.pattern * w.rim.y;
        o.color = (edge + w.tint + w.rim.z) * w.pattern * K(3).xyz;
        o.glow = edge + w.rim.x;
    }
}

// @program 0610aa94ad8b9726
struct OwWispDiced : IOwGraph
{
    static const float kThrown = 0.45083;

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let w = WispLight::Of(at, 4, o);
        let edge = w.pattern * (w.rim.y + kThrown * w.rim.z);
        o.color = (edge + w.tint + w.rim.w) * w.pattern;
        o.glow = edge + w.rim.x;
    }
}

// A cup of bubble tea, that shows what the game says by a number, 1, 2 or 4, as patterns over its place
// on the screen. That is 0 in ours, and they are one colour.
// @program 06108588752fe128
struct OwBubbleTea : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = M<9>(K(5).xy).x;
        let first = Curve<1>(M<7>(stir * K(3).xy + K(0).xy).x, 0.25).xyz;
        let second = Curve<1>(M<8>(stir * K(12).xy + K(9).xy).x, 0.75).xyz;
        let light = first.x * second.x;
        let packed = M<6>(PlainStill(at, 21));
        o.normal = at.Bend(StilledBump(at, 21));
        o.color = saturate(first * second * K(18).xyz + K(19).xyz);
        o.reflectance = packed.x;
        o.gloss = OwGloss(packed.xyz);
        o.glow = (light * K(13).x + K(14).x) * K(15).x * saturate(light * K(16).x + K(17).x);
    }
}

// A hat with the band of OwPaddleBand in walls_glowing.slang; its shade lies as its other maps.
// @program 06109042f3566cd0
struct OwHatBandByNumber : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        OwPaddleBand::Read(at, o);
        o.occlusion = M<0>(PlainStill(at, 19)).x;
    }
}

// ---- Strips --------------------------------------------------------------------------------------------

// A curved strip that is a hole into something deep: its colours are pictures on planes behind it, which
// stand by a point of the thing's. Noises that run from its middle to both ends tear it. The game knows where
// the thing stands: ours stands where its model does.
// @program 0610b0026a370b45
struct OwStripDeep : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // Where the look through the surface meets a plane, seen from its middle: rows @p row on are what
    // the plane is off the point, which way it lies, twice, and its middle.
    static float2 OnPlane(OwAt at, float3 toPoint, int row)
    {
        let ahead = dot(K(row + 1).xyz, toPoint + K(row).xyz) / dot(K(row + 2).xyz, -at.v);
        return -toPoint.xy - at.v.xy * ahead - K(row + 3).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let toPoint = OwGameView((K(1).xyz - at.place).zxy);
        let stir = M<8>((K(5).xy * at.time + OnPlane(at, toPoint, 6) * K(10).xy) * K(11).xy + K(12).xy).x;
        let deep = (K(13).xy * at.time + OnPlane(at, toPoint, 14) * K(18).xy * K(19).xy) * K(20).xy;
        let picture = M<7>(deep + stir * K(22).xy + K(21).xy).x;
        let noise = M<10>((OnPlane(at, toPoint, 32) * K(36).xy + K(31).xy * at.time) * K(37).xy +
                          K(38).xy).x;

        // How far toward one of its ends, and across.
        let ends = float2(abs(at.uv0.x - K(29).x) * K(30).x, at.uv0.y);
        let bend = M<12>((K(23).xy * at.time + ends) * K(24).xy + K(25).xy).x +
                   M<11>((K(26).xy * at.time + ends) * K(27).xy + K(28).xy).x;
        let shape = MClamp<9>(noise * K(39).xy + K(42).xy + (ends + K(40).xy * at.time) * K(41).xy -
                              bend * K(43).xy).x;

        let sparks = noise * K(0).x + K(3).x + (ends.x + K(1).x * at.time) * K(2).x;
        let bright = saturate(Power(sparks, K(46).x) * K(47).x);
        DrawOrdinary(at, 50, PlainStill(at, 50), o);
        o.color = Curve<5>(picture, 0.5).yzw;
        o.glow = Curve<5>(at.Facing(K(4).xyz), 0.5).x + lerp(K(44).x, K(45).x, bright);
        if (shape - K(48).x < 0.001)
            discard;
    }
}

// A strip that waves and shines, as OwWavingPipe in plain_signs.slang, with sparks along it in colours
// that dice add to.
// @program 0610de1abd643e8b
struct OwStripSparkling : IOwGraph
{
    static const float3 kThrown = float3(0.54216, 0.062395, 0.97288);

    static const bool kLit = true;
    static const bool kDepth = false;

    // Rows @p row on: two colours, how soon the shine @p level goes from the one to the other, the
    // colour of the sparks on them, and how narrow the line @p line is where those are.
    static float3 Shining(float level, float3 sparks, float line, int row)
    {
        let color = lerp(K(row).xyz, K(row + 1).xyz, saturate(level * K(row + 2).xyz));
        return lerp(color, K(row + 3).xyz, sparks * Power(line, K(row + 4).xyz));
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<9>(K(34).xy * at.uv0)).xy;
        let waves = Bump(M<8>(stir * K(33).xy + at.time * K(32).xy + K(31).xy * at.uv0)) +
                    Bump(M<7>(stir * K(37).xy + at.time * K(36).xy + K(35).xy * at.uv0));
        let world = OwGameWorld(at.Bend(Bump(M<12>(at.uv0))));
        let shines = M<10>(WorldShineUv(at, world, 23, K(22).x) + K(30).xy).x +
                     M<10>(WorldShineUv(at, world, 14, K(22).x) + K(21).xy).x;
        let cut = M<11>(waves.xy + K(12).xy * at.uv0 + at.time * K(13).xy).x;
        let level = cut * shines;

        let line = M<3>(K(2).xy * at.uv0 + at.time * K(3).xy + K(4).xy).x;
        let first = M<1>(at.time * K(9).xy + K(8).xy * at.uv0 + K(10).xy + waves.xy * K(11).xy).x;
        let second = M<1>(waves.xy * K(5).xy + K(6).xy * at.uv0 + at.time * K(7).xy).x;
        let sparks = Curve<5>(first, 0.5).xyz + Curve<5>(first, 5.0 / 6.0).xyz * kThrown +
                     Curve<5>(second, 1.0 / 6.0).xyz;

        let across = smoothstep(K(0).y, K(0).x, (K(1).x - at.uv0.x) * at.uv0.x);
        let ends = Shining(level, sparks, line, 45) * K(50).xyz;
        let middle = Shining(level, sparks, line, 51);
        let bright = lerp(ends, middle, across) * Shining(level, sparks, line, 56);
        o.normal = at.Bend(waves * K(38).xyz);
        let faced = saturate(Power(dot(K(43).xyz + at.v, o.normal), K(44).xyz));
        o.color = lerp(lerp(K(41).xyz, K(42).xyz, faced), bright, K(61).xyz);
        o.reflectance = K(40).x;
        o.gloss = lerp(K(39).x, cut, K(40).x);
        o.occlusion = M<0>(PlainStill(at, 63)).x;
        o.glow = PlainGlow(at, 63);
    }
}
