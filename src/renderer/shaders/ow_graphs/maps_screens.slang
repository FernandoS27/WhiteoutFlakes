// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: screens, displays and arcades on the maps, that
// draw themselves: pictures that stream, flicker and are stirred.
// ============================================================================

import ow_graphs.ow_graph;

// A screen is brighter, or darker, where it is looked at along: rows @p lean, what is
// added, and the power.
float3 ScreenFaced(OwAt at, int lean, int add, int by)
{
    return Power(saturate(at.Facing(K(lean).xyz)) + K(add).xyz, K(by).xyz);
}

// A picture with an alpha over another.
float3 ScreenOver(float3 under, float4 over)
{
    return lerp(under, over.xyz, over.w);
}

// ---- Pictures that a bump map stirs -------------------------------------------------------

void DrawStirredScreen(OwAt at, inout OwDrawn o)
{
    let stir = Bump(M<3>(at.Moved(at.uv0, 5, 4))).xy;
    let picture = M<1>(at.Moved(at.uv0, 7, 6) + stir * K(8).xy);
    let lines = M<2>(at.Moved(at.uv0, 1, 0) + stir * K(2).xy).x;
    if (picture.w < 0.001)
        discard;
    let flicker = Curve<0>(fmod(at.time / K(3).x, K(3).y), 0.5).x;
    o.color = ScreenFaced(at, 10, 9, 11) * flicker * picture.xyz * lines;
}

// @program 0610dab35227a014
struct OwScreenStirred : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawStirredScreen(at, o);
        o.glow = K(3).z;
    }
}

// @program 0610fb8835befdf0
struct OwScreenStirredBooth : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawStirredScreen(at, o);
        o.glow = K(3).x;
    }
}

// @program 06109726e40b561e
struct OwScreenStirredPlain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawStirredScreen(at, o);
        o.glow = K(0).x;
    }
}

// Now it is stirred more and now less: a curve says how much, and how bright it is.
// @p stirred is that much of the stirring.
float3 WobblingScreen(OwAt at, float stirred)
{
    let stir = Bump(M<1>(at.Moved(at.uv0, 3, 2))).xy * stirred;
    return M<2>(stir + at.Moved(at.uv0, 5, 4)).xyz * M<3>(stir + at.Moved(at.uv0, 1, 0)).x *
           ScreenFaced(at, 8, 7, 9);
}

// @program 0610d67d10c444f9
struct OwScreenWobbling : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let now = Curve<0>(fmod(at.time / K(6).x, K(0).x), 0.5);
        o.color = WobblingScreen(at, now.x) * now.y;
        o.glow = K(6).y;
    }
}

// @program 0610bb3173418222
struct OwScreenWobblingCurved : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    // What the game's dice come to.
    static const float kMore = 0.64457;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let now = Curve<0>(fmod(at.time / K(6).x, K(0).y), 0.5);
        o.color = WobblingScreen(at, now.x + kMore * now.y) * now.z;
        o.glow = K(1).x;
    }
}

// @program 06108f3546d11fd9
struct OwScreenWobblingMasked : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static float2 Streamed(OwAt at, int scale, int speed, int offset, int by)
    {
        return (K(scale).xy * at.uv0 + K(speed).xy * at.time + K(offset).xy) * K(by).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let now = Curve<0>(fmod(at.time / K(0).x, K(0).x), 0.5);
        let stir = Bump(M<2>(Streamed(at, 8, 7, 9, 6))).xy * now.x;
        let lines = M<4>(stir + Streamed(at, 4, 3, 5, 2)).x;
        let picture = M<3>(stir + Streamed(at, 12, 11, 13, 10)).xyz;
        let mask = M<1>(K(0).xy * at.uv0 + K(1).xy).x;
        o.color = ScreenFaced(at, 16, 15, 17) * lines * now.y * picture * mask * K(18).xyz * K(19).xyz;
        o.reflectance = K(14).y;
        o.gloss = K(14).y;
        o.occlusion = K(0).x;
        o.glow = K(14).x;
    }
}

// An arcade machine: only the picture on it wobbles.
// @program 0610a8f8b3cad0ee
struct OwArcade : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static const float kMore = 0.54216;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let now = Curve<0>(fmod(at.time / K(0).x, K(0).y), 0.5);
        let stir = Bump(M<6>(K(1).xy * at.time + at.uv0)).xy * (now.x + kMore * now.y);
        let packed = M<2>(at.uv0);
        o.normal = at.Bend(Bump(M<4>(at.uv0)));
        o.color = M<1>(stir + at.uv0).xyz;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<5>(at.uv1).x;
        o.glow = M<3>(at.uv0).x * K(2).x;
    }
}

// A picture in large squares, whose size jumps; where it is stirred they are as large as
// the material says. A curve's colours break into it.
// @program 0610916c7b51f14e
struct OwScreenBroken : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static const float kMoreSquares = 0.91705;
    static const float kMoreStir = 0.012892;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let size = Curve<0>(fmod(at.time / K(5).x, K(5).y), 0.25);
        let much = Curve<0>(fmod(at.time / K(5).x, K(5).z), 0.25);
        let squares = size.x + size.y * kMoreSquares;
        let stirred = much.z + much.w * kMoreStir;
        let stir = Bump(M<7>(K(6).xy * at.time + at.uv0)).xy * stirred;
        let square = lerp(ceil(squares * at.uv0) / squares, ceil(K(7).xy * at.uv0) / K(8).xy,
                          saturate(stirred));
        let picture = M<5>(square + stir).xyz;
        let noise = MMirror<6>(stir +
                               (at.time * K(3).xy + K(2).xy + ceil(K(0).xy * at.uv0) / K(1).xy) * K(4).xy).x;
        let packed = M<1>(at.uv0);
        o.normal = at.Bend(Bump(M<3>(at.uv0)));
        o.color = lerp(picture, Curve<0>(noise, 0.75).xyz, noise);
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<4>(at.uv1).x;
        o.glow = M<2>(at.uv0).x * K(9).x;
    }
}

// ---- Pictures in turn -----------------------------------------------------------------------
//
// The game goes through a stack of pictures; we have the first.

float3 TurningPicture(OwAt at, float3 picture, float mask)
{
    return saturate(mask + K(6).xyz) * at.Facing(K(5).xyz) * picture * M<2>(at.Moved(at.uv0, 2, 1)).x;
}

float TurningGlow(OwAt at, float mask)
{
    return saturate(mask + K(4).x) * Curve<0>(fmod(at.time, K(0).x), 0.5).x;
}

void DrawTurningSign(OwAt at, inout OwDrawn o)
{
    let mask = M<3>(at.uv0).x;
    o.color = TurningPicture(at, MClampU<1>(float2(Turned(at.uv0.x), at.uv0.y)).xyz, mask);
    o.gloss = K(0).z;
    o.occlusion = K(0).x;
    o.glow = TurningGlow(at, mask);
}

// @program 0610b1b36fa48301
struct OwScreenInTurn : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawTurningSign(at, o);
        o.reflectance = K(0).w;
    }
}

// @program 0610d81db493ec68
struct OwScreenInTurnBarrier : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawTurningSign(at, o);
        o.reflectance = K(0).x;
    }
}

// @program 0610ae27a0632360
struct OwScreenInTurnFrame : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<3>(at.uv0).x;
        o.color = TurningPicture(at, M<1>(at.uv0).xyz, mask);
        o.reflectance = K(0).z;
        o.gloss = K(0).y;
        o.occlusion = K(1).x;
        o.glow = TurningGlow(at, mask);
    }
}

// @program 0610d8105fc5dad4
struct OwScreenFilm : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MClamp<0>((K(2).xy * Live(0) + at.uv0) * K(3).xy + K(1).xy).xyz;
        o.color = picture * K(4).xyz * K(5).xyz + M<1>(at.uv0).x * K(6).xyz;
        o.reflectance = K(1).x;
        o.gloss = K(3).x;
        o.occlusion = K(3).x;
        o.glow = K(3).x;
    }
}

// On the third UV set, under a noise.
// @program 0610d89444f26cc6
struct OwScreenConsole : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MBorder<3>((K(2).xy + at.uv2) * K(3).xy).xyz;
        let noise = M<2>(at.Moved(at.uv2, 5, 4)).x;
        let flicker = Curve<0>(fmod(at.time * K(0).x / K(1).y, K(1).x), 0.5).x;
        o.color = picture + noise * K(7).xyz;
        o.glow = flicker * (MBorder<1>(at.uv2).x + K(6).x);
    }
}

// ---- Pictures over each other ----------------------------------------------------------------

// Four that slide sideways at their own paces.
// @program 0610ee2dad8db15f
struct OwScreenFourSlides : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let lines = M<4>(at.Moved(at.uv0, 0, 1)).x;
        let back = MClampV<0>(at.Moved(at.uv0, 13, 14) + K(12).xy);
        let second = MClampV<1>(at.Moved(at.uv0, 10, 11) + K(9).xy);
        let third = MClampV<2>(at.Moved(at.uv0, 7, 8) + K(6).xy);
        let front = MClampV<3>((K(3).xy * at.time * K(4).xy + at.uv0) * K(5).xy + K(2).xy);
        if (back.w < 0.001)
            discard;
        o.color = lines * ScreenOver(ScreenOver(ScreenOver(back.xyz, second), third), front) * K(15).xyz;
        o.glow = K(1).x;
    }
}

// A back that jumps, a still picture on it, and one that spins and grows.
// @program 0610aed8afdbdb5c
struct OwScreenSpinning : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let turn = fmod(K(11).x / K(12).x * at.time, K(1).x);
        let jump = Curve<0>(turn, 0.75).xy;
        let grown = Curve<0>(turn, 0.25);
        let from = grown.xy * (K(2).xy * at.time + at.uv0) + grown.zw - K(3).xy;
        let spun = float2(from.x * cos(K(6).x * at.time) - from.y * sin(K(7).x * at.time),
                          from.x * sin(K(4).x * at.time) + from.y * cos(K(5).x * at.time)) + K(8).xy;
        let lines = M<3>(at.Moved(at.uv0, 0, 1)).x;
        let back = M<1>(jump + K(13).xy * at.uv0);
        let still = M<4>(K(10).xy * at.uv0 + K(9).xy);
        let spinning = MClamp<2>(spun) * (spun.y >= 0.0 && spun.y <= 1.0 ? 1.0 : 0.0);
        if (back.w < 0.001)
            discard;
        o.color = lines * ScreenOver(ScreenOver(back.xyz, still), spinning) * K(15).xyz;
        o.glow = K(14).x;
    }
}

// @program 0610c05a07a59219
struct OwScreenKiosk : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let back = M<0>((K(12).xy * at.time + lerp(at.uv0, at.uv1, K(11).xy)) * K(13).xy + K(10).xy);
        let second = M<1>(at.Moved(at.uv0, 8, 9) + K(7).xy);
        let third = M<2>(at.Moved(at.uv0, 5, 6) + K(4).xy);
        let front = M<3>((K(1).xy * at.time * K(2).xy + at.uv0) * K(3).xy + K(0).xy);
        if (back.w < 0.001)
            discard;
        let two = lerp(back.xyz, second.xyz, second.w * K(15).xyz);
        o.color = ScreenOver(lerp(two, third.xyz, third.w * K(16).xyz), front);
        o.glow = K(14).x * Live(0);
    }
}

// A curve moves it about as the game counts. We do not, and it stays at its first place.
// @program 0610a75d3d9eacac
struct OwScreenKioskMoved : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<1>(Curve<0>(0.0, 0.5).xy + at.Moved(at.uv0, 1, 2));
        if (picture.w < 0.001)
            discard;
        o.color = picture.xyz;
        o.glow = K(3).x;
    }
}

// ---- Numbers -------------------------------------------------------------------------------

// Which digit of a number: how often the first row goes into it, or, by the third, what
// the second leaves of it. The digits are one below the other.
float DigitRow(float number)
{
    return ceil(lerp(number / K(0).x, fmod(number, K(1).x), K(2).x) - K(3).x) * K(4).x;
}

// @program 0610b97534f500d7
struct OwScreenDigit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let digit = MBorder<1>(float2(K(2).x, DigitRow(Live(0))) + at.uv0).x;
        let shape = MBorder<0>(at.uv0).x;
        o.color = (digit + K(9).xyz) * shape * K(8).xyz;
        o.glow = shape * K(5).x * (digit + K(6).x) * K(7).x;
    }
}

// @program 0610ac7a8b25a58d
struct OwScreenDigitBeside : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let digit = MBorder<1>(float2(K(5).x, DigitRow(Live(0))) + at.uv0).x;
        let shape = MBorder<0>(at.uv0).x;
        o.color = (digit + K(10).xyz) * shape * K(9).xyz;
        o.glow = shape * K(6).x * (digit + K(7).x) * K(8).x;
    }
}

// Four lines of writing in one picture, each its own part of it and moved along by a
// number of its own, in colours that go over from the top of a line to its foot.
// @program 0610829e590d1d8b
struct OwScreenFourLines : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // 1 between the two heights that rows @p row on say.
    static float3 Line(float v, int row)
    {
        let foot = K(row).xyz * K(row + 1).xyz;
        let top = K(row + 2).xyz * K(row + 3).xyz + K(row + 4).xyz;
        return Ge(float4(foot, 0.0), v).xyz - Ge(float4(top, 0.0), v).xyz;
    }

    // Where the writing of a line is: rows @p step how far a number moves it, and @p row
    // its scale and its line.
    static float2 Writing(OwAt at, float number, int step, int row)
    {
        let moved = float2(K(step).x / K(step + 1).x * number, K(8).x);
        return (moved + K(row).xy * at.uv0) * Line(at.uv0.y, row + 1).xy;
    }

    static float3 Tint(OwAt at, int from, float3 slope, float3 base, int row)
    {
        let down = saturate((at.uv0.y - K(from).x) * K(from + 1).x) - K(8).x;
        return (down * slope + base) * Line(at.uv0.y, row);
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = Writing(at, Live(0), 16, 42) + Writing(at, Live(1), 18, 36) + Writing(at, Live(2), 20, 30) +
                 Writing(at, Live(3), 22, 24);
        let writing = M<0>(uv).x;
        if (writing < K(69).x)
            discard;
        let tint = Tint(at, 0, K(8).yzw, K(9).xyz, 63) + Tint(at, 2, K(10).xyz, K(11).xyz, 58) +
                   Tint(at, 4, K(12).xyz, K(13).xyz, 53) + Tint(at, 6, K(14).xyz, K(15).xyz, 48);
        o.color = Ge(float4(writing, writing, writing, 0.0), K(68)).xyz * tint;
        o.glow = K(32).x;
    }
}
