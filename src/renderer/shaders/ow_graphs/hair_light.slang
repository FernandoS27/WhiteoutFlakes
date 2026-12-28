// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: light on a hero that the game keeps with its hair:
// nets, writing and lines that beat over the body.
// ============================================================================

import ow_graphs.ow_graph;
import ow_inputs;

// The game draws what hides all behind it in a pass of its own, and here only the rest. Ours
// draws both at once.

// Up and down with the time.
float LightBeat(OwAt at, int row)
{
    return abs(sin(K(row).x * at.time));
}

// Where the light is, by map @p kMask that the slopes of map @p kBump bend.
float LightMask<let kMask : int, let kBump : int>(OwAt at, float2 uv, int row)
{
    return M<kMask>(Bump(M<kBump>(uv)).xy * K(row).xy + at.uv0).x;
}

// The net on Reaper of eight bits.
// @program 06108be59ced9206
// @over
struct OwReaperNet : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = LightMask<7, 9>(at, at.Moved(at.uv0, 8, 7), 9);
        let noise = M<6>(at.Moved(at.uv0, 1, 2) + K(0).xy).x;
        let there = saturate((noise - K(11).x) / max(K(12).x - K(13).x, K(14).x));
        let level = (LightBeat(at, 18) + K(19).x) * (there * (K(15).x - K(16).x) + K(17).x) + K(10).x;
        o.color = (M<8>(at.Moved(at.uv0, 4, 5) + K(3).xy + K(6).xy).x + K(22).xyz) * mask * K(21).xyz;
        o.opacity = saturate(level * mask * K(20).x);
    }
}

// The picture on Roadhog's belly.
// @program 0610f2af5ff632e2
// @over
struct OwRoadhogBelly : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = LightMask<7, 9>(at, K(4).xy * at.uv0 + K(5).xy * at.time, 6);
        let noise = M<6>(K(0).xy * at.uv0 + K(1).xy * at.time).x;
        o.color = (M<8>(K(2).xy * at.uv0 + K(3).xy * at.time).x + K(11).xyz) * mask * K(10).xyz;
        o.opacity = saturate(mask * ((LightBeat(at, 7) + K(8).x) * noise + K(9).x));
    }
}

// Tracer's ear pieces, whose light starts where dice say.
// @program 0610a616c54f4ada
// @over
struct OwTracerEars : IOwGraph
{
    static const float2 kThrown = float2(0.025353, 0.440204);
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = LightMask<8, 10>(at, at.Moved(at.uv0, 7, 6), 8);
        let noise = M<7>(at.Moved(at.uv0, 1, 2) + K(0).xy).x;
        let life = Curve<1>(0.0, 0.5);
        let drift = (K(4).xy * at.time + at.uv0) * (life.xy + life.zw * kThrown) + K(3).xy + K(5).xy;
        o.color = (M<9>(drift).x + K(14).xyz) * mask * K(13).xyz;
        o.opacity = saturate(mask * K(12).x * ((LightBeat(at, 10) + K(11).x) * noise + K(9).x));
    }
}

// Lines that run down Shion's shoulders, in two colours with a map each.
float ShionLine(float along, int row)
{
    return pow(max(sin(along * K(row).x) * K(row + 1).x + K(row + 2).x, 1e-6), K(row + 3).x);
}

// @program 0610d27c49609cc5
// @over
struct OwShionShoulders : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bent = K(7).xy * at.time + K(6).xy * at.uv0;
        let one = LightMask<8, 9>(at, bent, 8);
        let two = LightMask<7, 9>(at, bent, 8);
        let along = (K(3).y + at.uv0.y) * K(4).y + K(5).y * at.time;
        let inOne = ShionLine(along, 26) + ShionLine(along, 21) * K(25).x;
        let inTwo = ShionLine(along, 9) * K(13).x + ShionLine(along, 14);
        let levelOne = saturate(inOne) * K(30).x + saturate(LightBeat(at, 31) + K(32).x);
        let levelTwo = saturate(inTwo) * K(18).x + saturate(LightBeat(at, 19) + K(20).x);
        let noise = M<6>(K(2).xy * at.time + (K(0).xy + at.uv0) * K(1).xy).x;
        o.color = one * K(36).xyz * K(37).xyz + two * K(34).xyz * K(35).xyz;
        o.opacity = saturate((one * levelOne + two * levelTwo) * noise * K(33).x);
    }
}

// What Junkrat's launcher is loaded with, brighter toward an end.
// @program 0610efb33d9ac183
// @over
struct OwJunkratLoad : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let beat = abs(sin(at.time));
        let bent = at.Bend(Bump(M<6>(K(7).xy * at.time + K(8).xy * at.uv1)));
        let mask = M<8>(beat * bent.xy * K(9).xy * K(10).xy + at.uv0).x;
        let turned = K(3).yx + K(6).yx + (K(4).yx * at.time + at.uv1.yx) * K(5).yx;
        let shade = saturate((M<9>(turned).x + K(11).x) * mask * at.uv0.y) - K(0).x;
        let noise = M<7>(at.Moved(at.uv1, 1, 2) + K(0).xy).x;
        let color = shade * K(12).xyz + K(13).xyz;
        o.color = color + color * noise * (beat + K(16).xyz);
        o.opacity = saturate((noise * (beat + K(15).x) + K(14).x) * mask);
    }
}
