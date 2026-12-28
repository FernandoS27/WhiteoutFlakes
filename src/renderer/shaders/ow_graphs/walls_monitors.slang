// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: more machines and furniture with a monitor in them, as
// plain_screens.slang has them: the picture, what runs over it and its mask are in the third
// UV set, and the game turns most of them off by a number.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.plain_by_state;
import ow_graphs.plain_screens;

// @program 0610f3d4cdf685ae
struct OwMonitorFlat : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MonitorPicture(at);
        let lines = MonitorLines(at);
        let mask = MBorder<8>(MonitorMaskUv(at)).x;
        let shown = (picture * K(11).xyz + lines * K(12).xyz * K(13).xyz) * mask;
        DrawMonitor(at, 15, at.uv1, shown, o);
        o.glow = MonitorGlow(at, 15, MonitorFlicker(at, 0.5) * (picture.x + lines * mask * K(9).x),
                             K(10).x - mask, o.gloss);
    }
}

// As OwStartingMonitor, with a mask that repeats.
// @program 0610d4bd8f1d15e9
struct OwStartingPanel : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MonitorPicture(at);
        let lines = Curve<5>(at.time, 0.5).y * MonitorLines(at);
        let mask = M<8>(MonitorMaskUv(at)).x;
        DrawMonitor(at, 13, at.uv1, (lines * K(11).xyz + picture * K(10).xyz) * mask, o);
        o.glow = MonitorGlow(at, 13, MonitorFlicker(at, 0.5) * (picture.x + lines * mask), K(9).x - mask,
                             o.gloss);
    }
}

// It starts, and does not flicker.
// @program 0610f6e1a08f34df
struct OwMonitorOnStand : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MClamp<7>(K(7).xy * at.uv2).xyz;
        let lines = Curve<5>(at.time, 0.5).x * M<9>(at.Moved(at.uv2, 3, 2)).x *
                    M<10>(at.Moved(at.uv2, 1, 0)).x;
        let mask = MBorder<8>(at.Moved(at.uv2, 5, 6) + K(4).xy).x;
        DrawMonitor(at, 13, at.uv1, (lines * K(11).xyz + picture * K(10).xyz) * mask, o);
        o.glow = MonitorGlow(at, 13, (picture.x + lines * mask) * K(8).x, K(9).x - mask, o.gloss);
    }
}

// @program 0610d28e827b1f32
struct OwKioskMonitor : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MClamp<6>(K(7).xy * at.uv2).xyz;
        let lines = M<8>(at.Moved(at.uv2, 3, 2)).x * M<9>(at.Moved(at.uv2, 1, 0)).x;
        let mask = M<7>(at.Moved(at.uv2, 5, 6) + K(4).xy).x;
        let shown = (picture * K(11).xyz + lines * K(12).xyz * K(13).xyz) * mask;
        DrawMonitor(at, 15, at.uv1, shown, o);
        o.glow = MonitorGlow(at, 15, (picture.x + lines * mask * K(8).x) * K(9).x, K(10).x - mask, o.gloss);
    }
}

// ---- Displays that are all light --------------------------------------------------------------

// A picture and two patterns over it, the one of which runs.
float3 DisplayShown(OwAt at)
{
    let lines = Curve<5>(0.0, 0.5).y * M<9>(at.Moved(at.uv2, 3, 2)).x * M<10>(K(1).xy * at.uv2).x;
    return MClamp<8>(K(4).xy * at.uv2).xyz * K(5).xyz + lines;
}

// Its light has a mask of its own, and is as strong as the pane is smooth.
float DisplayGlow(OwAt at, float gloss)
{
    return MBorder<7>(at.uv2).x * Curve<5>(0.0, 0.5).x * gloss;
}

// @program 06108464241542c7
struct OwBenchDisplay : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawOrdinary(at, 7, at.uv1, o);
        o.color = M<1>(PlainUv(at, 7)).xyz + DisplayShown(at);
        o.glow = DisplayGlow(at, o.gloss);
    }
}

// The game can turn it off. It goes through a row of pictures on one of its two materials;
// ours stays at the first.
// @program 0610a4702e991862
struct OwLiftDisplay : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawMonitor(at, 7, at.uv1, DisplayShown(at), o);
        o.glow = lerp(DisplayGlow(at, o.gloss), PlainGlow(at, 7), Live(0));
    }
}
