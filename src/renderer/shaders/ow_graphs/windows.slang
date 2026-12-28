// ============================================================================
// WhiteoutFlakes Renderer — Overwatch's windows, with a room behind the pane, and ice
// with things in it.
// ============================================================================

import ow_graphs.ow_graph;

// ---- Behind a frame a room, before it a curtain, and a light seen through both ------

float2 PaneUv(OwAt at)
{
    return at.Pick(26, 27) * K(28).xy;
}

float2 PaneAside(OwAt at)
{
    return at.Aside() * float2(1.0, K(18).x);
}

float2 CurtainUv(OwAt at, float3 bump)
{
    return (PaneAside(at) + bump.xy * K(12).xy) * K(13).xy * K(14).xy + at.Pick(16, 17) * K(15).xy;
}

float2 RoomUv(OwAt at, float3 bump)
{
    return (PaneAside(at) + bump.xy * K(19).xy) * K(20).xy * K(21).xy +
           (at.Pick(23, 24) + K(25).xy) * K(22).xy;
}

float2 RoomLightUv(OwAt at, float3 bump)
{
    let behind = (PaneAside(at) + bump.xy * K(0).xy) * K(1).xy * K(2).xy +
                 (at.Pick(4, 5) + K(6).xy) * K(3).xy;
    return lerp(behind, at.Pick(7, 8), Ge(K(9), K(10)).xy) * K(11).xy;
}

void DrawWindow(OwAt at, float3 bump, float4 frame, float4 room, float4 curtain, inout OwDrawn o)
{
    let packed = M<0>(PaneUv(at));
    let light = M<2>(RoomLightUv(at, bump)).x;
    let seen = lerp(room.xyz * K(34).xyz, curtain.xyz * K(35).xyz, curtain.w);
    o.normal = at.Bend(bump);
    o.color = lerp(frame.xyz, seen, saturate(Power(at.Facing(K(36).xyz), K(37).xyz)) * (K(38).xyz - frame.w));
    o.reflectance = packed.x;
    o.gloss = packed.y;
    o.glow = light * (K(31).x - frame.w) * lerp(room.x * K(32).x, curtain.w * K(33).x, curtain.w) *
             saturate(Power(at.Facing(K(29).xyz), K(30).x));
}

// @program 0610c4d655bfce8e 0610c25db8480b14
struct OwWindow : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(PaneUv(at)));
        DrawWindow(at, bump, M<3>(PaneUv(at)), M<4>(RoomUv(at, bump)), M<5>(CurtainUv(at, bump)), o);
    }
}

// Its pictures of the room and the curtain end at their edges.
// @program 0610f4d274dcb5b7
struct OwWindowOnce : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(PaneUv(at)));
        DrawWindow(at, bump, M<3>(PaneUv(at)), MClamp<4>(RoomUv(at, bump)), MClamp<5>(CurtainUv(at, bump)), o);
    }
}

// The room is dark above and below its picture.
// @program 061084a60db57283
struct OwWindowBand : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(PaneUv(at)));
        let uv = RoomUv(at, bump);
        let room = uv.y >= 0.0 && uv.y <= 1.0 ? MClampU<4>(uv) : float4(0.0, 0.0, 0.0, 0.0);
        DrawWindow(at, bump, M<3>(PaneUv(at)), room, M<5>(CurtainUv(at, bump)), o);
    }
}

// The plain kind: one UV set, the frame over all, and a light that is only where its
// own map has one.
// @program 0610e34f8e5882a9
struct OwWindowPlain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(at.uv0));
        let aside = at.Aside();
        let room = M<3>(K(12).xy * at.uv0 + (aside + bump.xy * K(9).xy) * K(10).xy * K(8).xy * K(11).xy);
        let curtain = M<4>(K(7).xy * at.uv0 + (aside + bump.xy * K(4).xy) * K(3).xy * K(5).xy * K(6).xy);
        let frame = M<5>(at.uv0);
        let packed = M<0>(at.uv0);
        o.normal = at.Bend(bump);
        o.color = lerp(frame.xyz, lerp(room.xyz, curtain.xyz, curtain.w),
                       Power(saturate(at.Facing(K(1).xyz)), K(2).xyz) * (1.0 - frame.w));
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.glow = M<2>(K(0).xy * at.uv0).x * K(13).x;
    }
}

// ---- Ice and crystal ----------------------------------------------------------------

// Snow over ice, two pictures deep in it; the vertices say how much snow.
// @program 0610c2e796ca1d81
struct OwIceUnderSnow : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(at.uv0));
        let aside = at.Aside();
        let deep = K(5).xy * K(7).xy * (aside + bump.xy * K(6).xy) * K(8).xy + K(9).xy * at.uv0;
        let deeper = K(0).xy * K(2).xy * (aside + bump.xy * K(1).xy) * K(3).xy + K(4).xy * at.uv0;
        let snow = M<4>(at.uv0);
        let tint = M<0>(at.uv0);
        let cracks = M<7>(deeper);
        let share = snow.w * snow.w * snow.w * snow.w;
        let ice = (lerp(M<5>(deep).xyz, M<6>(deep).xyz, share) + lerp(cracks.y, cracks.x, share)) *
                  K(13).xyz *
                  lerp(tint.xyz, K(14).xyz, at.color.z);
        let bare = saturate(1.0 - 2.0 * at.color.w + M<2>(at.uv0).x);
        o.normal = at.Bend(bump);
        o.color = lerp(snow.xyz, ice, bare);
        o.reflectance = K(12).x;
        o.gloss = lerp(M<3>(at.uv0).y, snow.w, bare);
        o.glow = (K(10).x - at.color.w) * tint.w * K(11).x;
    }
}
