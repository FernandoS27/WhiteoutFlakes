// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: solid screens that draw themselves: arcade machines
// and monitors with pictures laid over each other, some of which spin, and signs that go
// through a stack of pictures. As in maps_screens.slang, we have the first of a stack.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.maps_screens;

// ---- Pictures over each other ---------------------------------------------------------
//
// Each scrolls at a pace of its own, and is there as far as its alpha says. Where the one
// at the back has none there is no screen.

// Rows @p row on: where a picture starts, how fast it scrolls, and its scale.
float2 LayerUv(OwAt at, int row)
{
    return at.Moved(at.uv0, row + 1, row + 2) + K(row).xy;
}

// Where a picture has jumped to by now.
float2 LayerJump(OwAt at)
{
    return Curve<0>(fmod(K(0).x * at.time, K(1).x), 0.5).xy;
}

// Seven of them, two of which stay where a curve starts.
// @program 0610f18bc3638b59
struct OwArcadeSevenLayers : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let place = Curve<0>(0.0, 0.5);
        let back = MClampV<1>(LayerUv(at, 17));
        if (back.w < 0.001)
            discard;
        float3 color = ScreenOver(back.xyz, MClampV<4>(LayerUv(at, 13)));
        color = ScreenOver(color, MClamp<5>(at.Moved(at.uv0, 11, 12) + place.zw));
        color = ScreenOver(color, MClamp<6>(at.Moved(at.uv0, 9, 10) + place.xy));
        color = ScreenOver(color, MClamp<7>(LayerUv(at, 6)));
        color = ScreenOver(color, MClampV<2>(LayerUv(at, 3)));
        o.color = ScreenOver(color, MClamp<3>(LayerUv(at, 0)));
        o.glow = K(15).x;
    }
}

// Six, the front one of which jumps.
// @program 0610fb4a0e400f4d
struct OwArcadeSixLayers : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let back = MClampV<1>(LayerUv(at, 16));
        if (back.w < 0.001)
            discard;
        float3 color = ScreenOver(back.xyz, MClampV<3>(LayerUv(at, 13)));
        color = ScreenOver(color, MClamp<4>(LayerUv(at, 10)));
        color = ScreenOver(color, MClamp<5>(LayerUv(at, 7)));
        color = ScreenOver(color, M<6>(LayerUv(at, 4)));
        o.color = ScreenOver(color, MClamp<2>(at.Moved(at.uv0, 2, 3) + LayerJump(at)));
        o.glow = K(1).y;
    }
}

// The game turns it on.
// @program 0610c24ebbeb5eab
struct OwArcadeFourLayers : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let back = M<1>((K(13).xy * at.time + lerp(at.uv0, at.uv1, K(12).xy)) * K(14).xy + K(11).xy);
        let second = MClampU<2>(LayerUv(at, 8));
        let third = MClamp<3>(LayerUv(at, 5));
        let front = MClamp<4>((K(2).xy * at.time * K(3).xy + at.uv0) * K(4).xy + LayerJump(at));
        if (back.w < 0.001)
            discard;
        let two = lerp(back.xyz, second.xyz, second.w * K(16).xyz);
        o.color = ScreenOver(lerp(two, third.xyz, third.w * K(17).xyz), front);
        o.glow = K(15).x * Live(0);
    }
}

// ---- Arcade machines, whose picture wobbles ----------------------------------------------

// The machine around it.
void DrawArcadeMachine(OwAt at, float glow, inout OwDrawn o)
{
    let packed = M<2>(at.uv0);
    o.normal = at.Bend(Bump(M<4>(at.uv0)));
    o.reflectance = packed.x;
    o.gloss = packed.y;
    o.occlusion = M<5>(at.uv1).x;
    o.glow = M<3>(at.uv0).x * glow;
}

float2 ArcadeStir(OwAt at)
{
    return Bump(M<6>(K(1).xy * at.time + at.uv0)).xy;
}

// @program 0610da7c858cb566
struct OwArcadeWobbling : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stirred = Curve<0>(fmod(at.time / K(0).x, K(0).y), 0.5).x;
        DrawArcadeMachine(at, K(2).x, o);
        o.color = M<1>(ArcadeStir(at) * stirred + at.uv0).xyz;
    }
}

// In large squares, as OwScreenBroken.
// @program 0610c6850941e573
struct OwPanelBroken : IOwGraph
{
    // What the game's dice come to.
    static const float kMoreSquares = 0.79663;
    static const float kMoreStir = 0.54216;

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let size = Curve<0>(fmod(at.time / K(0).x, K(0).y), 0.5);
        let much = Curve<0>(fmod(at.time / K(0).x, K(0).z), 0.5);
        let squares = size.x + size.y * kMoreSquares;
        let stirred = much.z + much.w * kMoreStir;
        let square = lerp(ceil(squares * at.uv0) / squares, ceil(K(2).xy * at.uv0) / K(3).xy,
                          saturate(stirred));
        DrawArcadeMachine(at, K(4).x, o);
        o.color = M<1>(square + ArcadeStir(at) * stirred).xyz;
    }
}

// ---- Pictures that spin ----------------------------------------------------------------

// One picture, that turns about its middle and has holes. The angle of each of the four
// shares of the turn has rows of its own: how fast, and of what a half turn is made.
float PanelAngle(OwAt at, int row)
{
    return K(row).x * at.time * K(row + 1).x / K(row + 2).x;
}

float2 PanelTurned(OwAt at)
{
    let from = LayerUv(at, 0) - K(3).xy;
    return float2(cos(PanelAngle(at, 10)) * from.x - sin(PanelAngle(at, 13)) * from.y,
                  sin(PanelAngle(at, 4)) * from.x + cos(PanelAngle(at, 7)) * from.y) + K(16).xy;
}

void DrawTurningPanel(float4 picture, float holes, inout OwDrawn o)
{
    if (picture.w <= holes)
        discard;
    o.color = picture.xyz * K(18).xyz;
}

// @program 0610a40109cae12b
struct OwTurningPanel : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawTurningPanel(M<0>(PanelTurned(at)), K(0).x, o);
        o.glow = K(17).x;
    }
}

// It is not repeated past its edges.
// @program 0610abad6b48caa9
struct OwTurningPanelOnce : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawTurningPanel(MBorder<0>(PanelTurned(at)), K(0).x, o);
        o.glow = K(17).x;
    }
}

// @program 0610fa635178fa14
struct OwTurningPanelOnceToo : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawTurningPanel(MBorder<0>(PanelTurned(at)), K(17).x, o);
        o.glow = K(17).y;
    }
}

// Two on a monitor turn over a third, under lines that run across: rows @p row on are
// where one is, its middle, the paces of the four shares of its turn and where it goes back.
float2 WheelUv(OwAt at, int row)
{
    let from = LayerUv(at, row) - K(row + 3).xy;
    return float2(from.x * cos(K(row + 6).x * at.time) - from.y * sin(K(row + 7).x * at.time),
                  from.x * sin(K(row + 4).x * at.time) + from.y * cos(K(row + 5).x * at.time)) +
           K(row + 8).xy;
}

float3 MonitorWheels(OwAt at, float3 back)
{
    let first = MClamp<1>(WheelUv(at, 11));
    let second = MClamp<2>(WheelUv(at, 2));
    return ScreenOver(ScreenOver(back, first), second) * M<3>(at.Moved(at.uv0, 0, 1)).x * K(23).xyz;
}

// @program 061093c9d0ddadb6
struct OwMonitorWheels : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let back = M<0>(LayerUv(at, 20));
        if (back.w < 0.001)
            discard;
        o.color = MonitorWheels(at, back.xyz);
        o.glow = K(1).x;
    }
}

// The third is grey.
// @program 06108b7748f9fa22
struct OwMonitorWheelsGrey : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = MonitorWheels(at, M<0>(LayerUv(at, 20)).xxx) * K(24).xyz;
        o.glow = K(1).x;
    }
}

// ---- Stacks of pictures ------------------------------------------------------------------

// @program 0610fb8b65f8776e
struct OwScreenInTurnDark : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<3>(at.uv0).x;
        o.color = TurningPicture(at, M<1>(at.uv0).xyz, mask);
        o.reflectance = K(4).x;
        o.gloss = K(0).y;
        o.occlusion = K(1).x;
        o.glow = TurningGlow(at, mask);
    }
}

// Each picture goes over into the next, which for us is the same.
// @program 0610db0872809646
struct OwScreenInTurnFading : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<3>(at.uv0).x;
        o.color = TurningPicture(at, MClampU<1>(float2(Turned(at.uv0.x), at.uv0.y)).xyz, mask);
        o.reflectance = K(0).z;
        o.gloss = K(0).y;
        o.occlusion = K(1).x;
        o.glow = TurningGlow(at, mask);
    }
}

// It does not flicker.
// @program 0610c82da2257af9
struct OwBillboardInTurn : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<2>(at.uv0).x;
        let lines = M<1>(at.Moved(at.uv0, 1, 0)).x;
        o.color = saturate(mask + K(7).xyz) * lines * M<0>(at.uv0).xyz * at.Facing(K(6).xyz);
        o.reflectance = K(4).x;
        o.gloss = K(5).x;
        o.occlusion = K(0).x;
        o.glow = saturate(mask + K(4).x) * K(3).x;
    }
}

// ---- Others --------------------------------------------------------------------------------

// A picture the game slides, and a light of its own over it, as OwScreenFilm.
// @program 0610f6f7d2a6cd1c
struct OwLijiangFilm : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MClamp<0>((K(1).xy * Live(0) + at.uv0) * K(2).xy + K(0).xy).xyz;
        o.color = picture * K(3).xyz * K(4).xyz + M<1>(at.uv0).x * K(5).xyz;
        o.reflectance = K(0).x;
        o.gloss = K(2).x;
        o.occlusion = K(2).x;
        o.glow = K(2).x;
    }
}

// A picture in a band that a noise brightens, on while the game says so.
// @program 061081c613dde3a3
struct OwConsoleBand : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<0>(LayerUv(at, 3)).xyz;
        let band = MClampV<1>(at.uv1).x;
        let noise = M<2>(LayerUv(at, 0)).x;
        o.color = picture * (band * noise + band) * Live(0) * K(7).xyz * K(8).xyz;
        o.glow = K(6).x;
    }
}

// Two patterns that run across each other behind a mask. The curve that dims them would run
// from when the thing came to be: it is at its start.
// @program 0610df6f8f981bc7
struct OwMonitorPatterns : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let patterns = M<2>(at.Moved(at.uv0, 1, 0)).x * M<1>(at.Moved(at.uv0, 3, 2)).x;
        o.color = patterns * Curve<0>(0.0, 0.5).x * M<3>(at.uv0).x * K(5).xyz;
        o.glow = K(4).x;
    }
}

// A grey picture that is stirred, in the colours of the curve that says how much.
// @program 06108f93d73e1e1c
struct OwScreenByCurve : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stirred = Curve<0>(fmod(at.time, K(0).y), 0.5).x;
        let stir = Bump(M<2>(K(0).xy * at.uv0 + at.time * K(1).xy)).xy * stirred;
        o.color = Curve<0>(M<1>(stir + at.uv0).x, 0.5).yzw;
        o.glow = K(2).x;
    }
}

// A stirred picture, one that comes and goes where a curve puts it, and two windows in
// which the same writing runs on.
// @program 0610ccd1f1a6e11d
struct OwScreenTwoWindows : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // Rows @p row on: where the writing is from, and its scale.
    static float Writing(OwAt at, int row)
    {
        let onward = fmod(K(7).x * at.time, K(2).x) - K(8).x;
        return M<4>((K(row).xy + at.uv0) * K(row + 1).xy + onward * K(8).yz + K(9).xy).x;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let stirred = Curve<0>(fmod(at.time / K(8).x, K(2).x), 0.75).x;
        let back = M<2>(Bump(M<1>(at.Moved(at.uv0, 15, 14))).xy * stirred + at.Moved(at.uv0, 17, 16)).xyz;
        let turn = fmod(K(12).x * at.time, K(2).x);
        let place = Curve<0>(turn, 0.25);
        let comes = MBorder<3>(place.xy + place.zw * at.uv0 * K(13).xy);
        let first = MBorder<5>((K(5).xy + at.uv0) * K(6).xy).x;
        let second = MBorder<5>((K(0).xy + at.uv0) * K(1).xy * K(2).xy).x;
        o.color = lerp(back, comes.xyz, comes.w * Curve<0>(turn, 0.75).y) + first * Writing(at, 10) +
                  second * Writing(at, 3);
        o.glow = K(8).w;
    }
}
