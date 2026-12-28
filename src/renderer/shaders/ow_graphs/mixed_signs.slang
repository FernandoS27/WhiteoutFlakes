// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: houses, windows and signs with pictures behind the
// pane, whose light a map of its own or a stream tells.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.windows;
import ow_inputs;

// Where a picture behind the surface is looked up. Row @p depth has its scale and how far a
// look from the side moves it, @p bend is how far the pane's bump map does.
float2 SignBehind(OwAt at, float3 bump, float bend, int depth)
{
    let aside = (at.Aside() + bump.xy * bend) * float2(1.0, -1.0);
    return (aside * K(depth).zw + at.uv0) * K(depth).xy;
}

// The room, before it the curtain, and the frame over both.
float3 SignPane(float4 room, float4 curtain, float4 frame)
{
    return lerp(lerp(room.xyz, curtain.xyz, curtain.w), frame.xyz, frame.w);
}

void DrawSignSurface(OwAt at, float3 bump, float4 packed, float shade, inout OwDrawn o)
{
    o.normal = at.Bend(bump);
    o.reflectance = packed.x;
    o.gloss = OwGloss(packed.xyz);
    o.occlusion = shade;
}

// ---- Houses and towers ---------------------------------------------------------------------

// Their windows are lit where a map says, which repeats as often as row 2 has it.
void DrawLitHouse(OwAt at, float3 bump, float4 room, float4 curtain, inout OwDrawn o)
{
    DrawSignSurface(at, bump, M<6>(at.uv0), M<0>(at.uv0).x, o);
    o.color = SignPane(room, curtain, M<1>(at.uv0));
    o.glow = M<2>(K(2).xy * at.uv0).x * K(2).z;
}

// @program 0610aff4ca615b5d
struct OwHouseDistant : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<5>(at.uv0));
        let room = MClamp<4>(SignBehind(at, bump, K(2).w, 1));
        DrawLitHouse(at, bump, room, MClamp<3>(SignBehind(at, bump, K(2).w, 0)), o);
    }
}

// Its pictures repeat.
// @program 0610b0947be36acd
struct OwTowerWhite : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<5>(at.uv0));
        let room = M<4>(SignBehind(at, bump, K(2).w, 1));
        DrawLitHouse(at, bump, room, M<3>(SignBehind(at, bump, K(2).w, 0)), o);
    }
}

// One map has its lamps and another, over the whole tower, which of them burn.
// @program 0610c71efd2be506
struct OwTowerMast : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<5>(at.uv0));
        let room = M<4>(SignBehind(at, bump, K(4).w, 3));
        let curtain = M<3>(SignBehind(at, bump, K(4).w, 2));
        DrawSignSurface(at, bump, M<6>(at.uv0), M<0>(at.uv0).x, o);
        o.color = SignPane(room, curtain, M<1>(at.uv0));
        o.glow = M<8>(at.uv1).x * M<7>(at.uv0).x * K(0).x;
    }
}

// A room of an inn, as bright as its picture and as the vertices' alpha says.
// @program 06109af13a74453f
struct OwInnRoom : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<5>(at.uv0));
        let room = MClamp<4>(SignBehind(at, bump, K(4).w, 3));
        let curtain = MClamp<3>(SignBehind(at, bump, K(4).w, 2));
        DrawSignSurface(at, bump, M<6>(at.uv0), M<0>(at.uv0).x, o);
        o.color = SignPane(room, curtain, M<1>(at.uv0));
        o.glow = o.color.x * at.color.w * M<7>(at.uv0).x * K(0).x;
    }
}

// ---- windows.slang's, with their shade in a map of its own -----------------------------------

void DrawShadedWindow(OwAt at, float3 bump, float4 room, float4 curtain, inout OwDrawn o)
{
    let frame = M<10>(PaneUv(at));
    let packed = M<7>(PaneUv(at));
    let light = M<9>(RoomLightUv(at, bump)).x;
    let seen = lerp(room.xyz * K(34).xyz, curtain.xyz * K(35).xyz, curtain.w);
    o.normal = at.Bend(bump);
    o.color = lerp(frame.xyz, seen, saturate(Power(at.Facing(K(36).xyz), K(37).xyz)) * (K(38).xyz - frame.w));
    o.reflectance = packed.x;
    o.gloss = packed.y;
    o.occlusion = M<0>(at.uv0).x;
    o.glow = light * (K(31).x - frame.w) * lerp(room.x * K(32).x, curtain.w * K(33).x, curtain.w) *
             saturate(Power(at.Facing(K(29).xyz), K(30).x));
}

// @program 0610a9bba4fb1805
struct OwWindowGolden : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<8>(PaneUv(at)));
        DrawShadedWindow(at, bump, M<11>(RoomUv(at, bump)), M<12>(CurtainUv(at, bump)), o);
    }
}

// @program 0610e2c4e7a1b7c1
struct OwWindowShutter : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<8>(PaneUv(at)));
        DrawShadedWindow(at, bump, MBorder<11>(RoomUv(at, bump)), M<12>(CurtainUv(at, bump)), o);
    }
}

// Panes in a floor, whose light the game turns up.
// @program 0610fee03d410db8
struct OwFloorPanes : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // Where what lies under it is looked up: @p uv, and moved by the pane's bump map and the
    // look from the side, by three rows from @p bend on.
    static float2 Under(OwAt at, float2 uv, float3 bump, int bend)
    {
        let aside = at.Aside() * float2(1.0, K(19).x);
        return uv + (aside + bump.xy * K(bend).xy) * K(bend + 1).xy * K(bend + 2).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let pane = at.Pick(27, 28) * K(29).xy;
        let bump = Bump(M<8>(pane));
        let frame = M<10>(pane);
        let packed = M<7>(pane);
        let curtain = M<12>(Under(at, (K(18).xy + at.Pick(16, 17)) * K(15).xy, bump, 12));
        let room = M<11>(Under(at, (K(26).xy + at.Pick(24, 25)) * K(23).xy, bump, 20));
        let lightUnder = Under(at, (K(6).xy + at.Pick(4, 5)) * K(3).xy, bump, 0);
        let light = M<9>(lerp(lightUnder, at.Pick(7, 8), Ge(K(9), K(10)).xy) * K(11).xy).x;
        o.normal = at.Bend(bump);
        o.color = lerp(frame.xyz, lerp(room.xyz, curtain.xyz, curtain.w),
                       (K(40).xyz - frame.w) * saturate(Power(at.Facing(K(38).xyz), K(39).xyz)));
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<0>(at.uv1).x;
        o.glow = lerp(room.x * K(33).x, curtain.w * K(34).x, curtain.w) * (K(32).x - frame.w) * light *
                 K(35).x * saturate(Power(at.Facing(K(30).xyz), K(31).x)) *
                 max(K(36).x * Live(0), K(37).x);
    }
}

// ---- Signs and screens -------------------------------------------------------------------------

// Two noises that run over a sign, bent by a bump map, now more and now less: row @p of its
// curves says how much, over and over after @p every, and @p dice is how the game's fell.
float SignStreams<let first : int, let second : int>(OwAt at, float every, float of, float dice)
{
    let swing = Curve<2>(fmod(at.time / K(2).x, every), of).xy;
    let bend = Bump(M<8>(at.Moved(at.uv0, 4, 3))).xy * (swing.x + swing.y * dice);
    return M<first>(bend + at.Moved(at.uv0, 6, 5)).x * M<second>(bend + at.Moved(at.uv0, 1, 0)).x;
}

float2 SignPictureUv(OwAt at)
{
    return K(8).xy * at.uv0 + K(7).xy;
}

// A picture on the pane, lit with the streams.
void DrawFramedSign(OwAt at, float3 bump, float4 room, float4 curtain, float4 picture, inout OwDrawn o)
{
    let lit = M<12>(at.uv1).x * SignStreams<10, 11>(at, K(0).x, 0.5, 0.55779);
    DrawSignSurface(at, bump, M<7>(at.uv0), M<0>(at.uv0).x, o);
    o.color = lerp(SignPane(room, curtain, M<1>(at.uv0)), picture.xyz + K(10).xyz,
                   saturate((lit + picture.xyz) * K(11).xyz));
    o.glow = (lit + picture.x) * K(9).x + M<3>(K(15).xy * at.uv0).x * K(15).z;
}

// @program 0610e4bf688c901a
struct OwSignRepeated : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<6>(at.uv0));
        let room = M<5>(SignBehind(at, bump, K(15).w, 14));
        let curtain = M<4>(SignBehind(at, bump, K(15).w, 13));
        DrawFramedSign(at, bump, room, curtain, M<9>(SignPictureUv(at)), o);
    }
}

// @program 0610e793332b615e
struct OwSignOnce : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<6>(at.uv0));
        let room = M<5>(SignBehind(at, bump, K(15).w, 14));
        let curtain = M<4>(SignBehind(at, bump, K(15).w, 13));
        DrawFramedSign(at, bump, room, curtain, MClamp<9>(SignPictureUv(at)), o);
    }
}

// @program 0610abdc59ce0085
struct OwSignAllOnce : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<6>(at.uv0));
        let room = MClamp<5>(SignBehind(at, bump, K(15).w, 14));
        let curtain = MClamp<4>(SignBehind(at, bump, K(15).w, 13));
        DrawFramedSign(at, bump, room, curtain, MClamp<9>(SignPictureUv(at)), o);
    }
}

// Its lamps lighten the picture as the streams do.
// @program 0610f52bcc161e12
struct OwScreenPanels : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<6>(at.uv0));
        let room = M<5>(SignBehind(at, bump, K(15).w, 14));
        let curtain = M<4>(SignBehind(at, bump, K(15).w, 13));
        let picture = MClamp<9>((K(0).y > K(1).x ? at.uv1 : at.uv0) * K(8).xy + K(7).xy).xyz;
        let lit = M<3>(K(15).xy * at.uv0).x * K(15).z +
                  SignStreams<10, 11>(at, K(0).y, 0.5, 0.5429) * MClamp<12>(at.uv1).x;
        DrawSignSurface(at, bump, M<7>(at.uv0), M<0>(at.uv1).x, o);
        o.color = lerp(SignPane(room, curtain, M<1>(at.uv0)), picture + K(10).xyz,
                       saturate((picture + lit) * K(11).xyz));
        o.glow = (picture.x + lit) * K(9).x;
    }
}

// Where it is lit it has a colour of a curve's on top, which settles in its first second.
// @program 06108bc8cdd259f8
struct OwInfoKiosk : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.28569, 0.11201, 0.19938);
        let bump = Bump(M<6>(at.uv0));
        let room = MClamp<5>(SignBehind(at, bump, K(14).w, 13));
        let curtain = MClamp<4>(SignBehind(at, bump, K(14).w, 12));
        let picture = MClamp<9>(SignPictureUv(at)).xyz;
        let lit = SignStreams<10, 11>(at, K(2).y, 0.16667, 0.5429) * M<12>(at.uv1).x;
        let tint = Curve<2>(at.time, 0.5).xyz + Curve<2>(at.time, 0.83333).xyz * kDice;
        DrawSignSurface(at, bump, M<7>(at.uv0), M<0>(at.uv0).x, o);
        o.color = lerp(SignPane(room, curtain, M<1>(at.uv0)), picture + tint,
                       saturate((picture + lit) * K(10).xyz));
        o.glow = (picture.x + lit) * K(9).x + M<3>(K(14).xy * at.uv0).x * K(14).z;
    }
}

// The top of a tower: streams and lamps in a curve's colour, and no picture.
// @program 0610eaa5d8e9aced
struct OwTowerSpire : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.75376, 0.27506, 0.59054);
        let bump = Bump(M<6>(at.uv0));
        let room = M<5>(SignBehind(at, bump, K(12).w, 11));
        let curtain = M<4>(SignBehind(at, bump, K(12).w, 10));
        let lit = SignStreams<9, 10>(at, K(0).y, 0.16667, 0.91705) * MClamp<11>(at.uv1).x +
                  M<3>(K(12).xy * at.uv0).x * K(12).z;
        let tint = Curve<2>(at.time, 0.5).xyz + Curve<2>(at.time, 0.83333).xyz * kDice;
        DrawSignSurface(at, bump, M<7>(at.uv0), M<0>(at.uv1).x, o);
        o.color = lerp(SignPane(room, curtain, M<1>(at.uv0)), tint, saturate(lit * K(8).xyz));
        o.glow = lit * K(7).x;
    }
}
