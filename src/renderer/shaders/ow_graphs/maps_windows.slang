// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: more windows, shops and glass on the maps, with
// what stands behind the pane.
//
// Pictures lie at a depth behind the surface: a look from the side moves them, and so
// does the pane's bump map.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.windows;

// 1 on a picture's height, 0 above and below it.
float OnHeight(float v)
{
    return v >= 0.0 && v <= 1.0 ? 1.0 : 0.0;
}

// Turned over at its sides, and nothing above and below.
float4 RoomTurned<let n : int>(float2 uv)
{
    return MClamp<n>(float2(Turned(uv.x), uv.y)) * OnHeight(uv.y);
}

// How far a pane is seen through, by how it faces the eye.
float PaneShare(OwAt at, int lean, int by)
{
    return saturate(Power(at.Facing(K(lean).xyz), K(by).x));
}

float3 PaneShares(OwAt at, int lean, int by)
{
    return saturate(Power(at.Facing(K(lean).xyz), K(by).xyz));
}

// ---- windows.slang's, by how the pictures of the room and the curtain end ---------------

// @program 0610c4d9d3faddab
struct OwWindowShop : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(PaneUv(at)));
        let curtainAt = CurtainUv(at, bump);
        let curtain = MClamp<5>(curtainAt) * OnHeight(curtainAt.y);
        DrawWindow(at, bump, M<3>(PaneUv(at)), RoomTurned<4>(RoomUv(at, bump)), curtain, o);
    }
}

// @program 0610b1f325390bc3
struct OwWindowDoorway : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(PaneUv(at)));
        DrawWindow(at, bump, M<3>(PaneUv(at)), MBorder<4>(RoomUv(at, bump)), MClamp<5>(CurtainUv(at, bump)),
                   o);
    }
}

// @program 0610892ee27f8d47
struct OwWindowSliding : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(PaneUv(at)));
        DrawWindow(at, bump, M<3>(PaneUv(at)), RoomTurned<4>(RoomUv(at, bump)), M<5>(CurtainUv(at, bump)), o);
    }
}

// @program 0610a84e8c555ab4
struct OwWindowTallDoorway : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(PaneUv(at)));
        DrawWindow(at, bump, M<3>(PaneUv(at)), MClamp<4>(RoomUv(at, bump)), MBorder<5>(CurtainUv(at, bump)),
                   o);
    }
}

// @program 0610a7ff39fe8b81
struct OwWindowThinFrame : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(PaneUv(at)));
        DrawWindow(at, bump, M<3>(PaneUv(at)), M<4>(RoomUv(at, bump)), MBorder<5>(CurtainUv(at, bump)), o);
    }
}

// ---- Skyscrapers ---------------------------------------------------------------------------

// The frame is two pictures over each other, one of them the whole tower's.
// @program 0610b0610a01db97
struct OwWindowTower : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let pane = at.Pick(28, 29) * K(30).xy;
        let bump = Bump(M<1>(pane));
        let picture = M<3>(pane);
        let frame = picture.xyz * M<4>(at.Pick(26, 27)).xyz * K(36).xyz;
        let curtain = M<6>(CurtainUv(at, bump));
        let room = M<5>(RoomUv(at, bump));
        let packed = M<0>(pane);
        let light = M<2>(RoomLightUv(at, bump)).x;
        let seen = lerp(room.xyz * K(37).xyz, curtain.xyz, curtain.w);
        o.normal = at.Bend(bump);
        o.color = lerp(frame, seen, PaneShares(at, 38, 39) * (K(40).xyz - picture.w));
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.glow = PaneShare(at, 31, 32) * lerp(room.x * K(34).x, curtain.w * K(35).x, curtain.w) *
                 (K(33).x - picture.w) * light;
    }
}

// Where a picture behind the pane is looked up: @p uv, and moved by the bend of the pane
// and the look from aside.
float2 BehindPane(OwAt at, float2 uv, float3 bump, int bend, float2 depth)
{
    return uv + (at.Aside() * float2(1.0, K(22).x) + bump.xy * K(bend).xy) * depth;
}

// The light behind each window blinks, the faster the brighter its map has it, which
// knows a few steps alone.
// @program 06108c95b74fdd35
struct OwWindowBlinking : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let pane = at.Pick(30, 31) * K(32).xy;
        let bump = Bump(M<3>(pane));
        let frame = M<4>(pane);
        let curtain = M<6>(BehindPane(at, (at.Pick(19, 20) + K(21).xy) * K(18).xy, bump, 15,
                                      K(16).xy * K(17).xy));
        let room = M<5>(BehindPane(at, (at.Pick(27, 28) + K(29).xy) * K(26).xy, bump, 23,
                                   K(24).xy * K(25).xy));
        let behind = BehindPane(at, (at.Pick(7, 8) + K(9).xy) * K(6).xy, bump, 3, K(4).xy * K(5).xy);
        let lightAt = lerp(behind, at.Pick(10, 11), Ge(K(12), K(13)).xy) * K(14).xy;
        let level = M<2>(lightAt).x;
        let pace = floor(level * K(1).x) * K(0).x * K(2).x;
        let blink = Curve<0>(fmod(pace * at.time, K(4).x), 0.5).x * M<7>(lightAt).x;
        let packed = M<1>(pane);
        let seen = lerp(room.xyz, curtain.xyz, curtain.w);
        let light = blink * K(43).xyz * K(50).xyz * floor(level * K(49).xyz) *
                    lerp(room.xyz * K(47).xyz, curtain.w * K(48).xyz, curtain.w);
        o.normal = at.Bend(bump);
        o.color = lerp(frame.xyz, seen, PaneShares(at, 40, 41) * (K(42).xyz - frame.w)) +
                  light * PaneShares(at, 44, 45) * (K(46).xyz - frame.w);
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.glow = blink * K(39).x * floor(level * K(38).x) *
                 lerp(room.x * K(36).x, curtain.w * K(37).x, curtain.w) *
                 PaneShare(at, 33, 34) * (K(35).x - frame.w);
    }
}

// Two lights run behind it, each at a pace of its own.
// @program 0610f04de9b7cb71
struct OwWindowRunningLights : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let pane = at.Pick(30, 31) * K(32).xy;
        let bump = Bump(M<3>(pane));
        let frame = M<4>(pane);
        let roomAt = BehindPane(at, (at.Pick(27, 28) + K(29).xy) * K(26).xy, bump, 23, K(24).xy * K(25).xy);
        let room = M<5>(roomAt).xyz;
        let packed = M<1>(roomAt);
        let firstAt = BehindPane(at, at.Pick(14, 15) + K(16).xy, bump, 12, K(13).xy);
        let first = M<6>(at.time * K(11).xy +
                         lerp(firstAt, at.Pick(17, 18), Ge(K(19), K(20)).xy) * K(21).xy).x *
                    Curve<0>((fmod(at.time, K(33).z) - K(0).y) * K(19).x, 0.5).y;
        let secondAt = BehindPane(at, at.Pick(3, 4) + K(5).xy, bump, 1, K(2).xy);
        let second = M<2>(at.time * K(0).xy + lerp(secondAt, at.Pick(6, 7), Ge(K(8), K(9)).xy) * K(10).xy).x *
                     Curve<0>((fmod(at.time, K(33).x) - K(0).y) * K(33).y, 0.5).x;
        o.normal = at.Bend(bump);
        o.color = lerp(frame.xyz, room, PaneShares(at, 42, 43) * (K(44).xyz - frame.w)) +
                  first * K(45).xyz * K(49).xyz * PaneShares(at, 46, 47) * (K(48).xyz - frame.w) +
                  second * K(50).xyz * K(54).xyz * PaneShares(at, 51, 52) * (K(53).xyz - frame.w);
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.glow = first * K(37).x * PaneShare(at, 34, 35) * (K(36).x - frame.w) +
                 second * K(41).x * PaneShare(at, 38, 39) * (K(40).x - frame.w);
    }
}

// ---- Shop windows: a back wall, goods before it, and the frame over both ----------------

float2 BackWallUv(OwAt at, float3 bump)
{
    return (K(13).xy * at.time + at.uv0) * K(12).xy +
           (at.Aside() + bump.xy * K(9).xy) * K(8).xy * K(10).xy * K(11).xy;
}

float2 GoodsUv(OwAt at, float3 bump)
{
    return (K(7).xy * at.time + at.uv0) * K(6).xy +
           (at.Aside() + bump.xy * K(3).xy) * K(2).xy * K(4).xy * K(5).xy;
}

void DrawShopWindow(OwAt at, float3 bump, float4 wall, float4 goods, inout OwDrawn o)
{
    let frame = M<4>(K(1).xy * at.time + at.uv0);
    let packed = M<0>(at.uv0);
    o.normal = at.Bend(bump);
    o.color = lerp(lerp(wall.xyz, goods.xyz, goods.w), frame.xyz, frame.w);
    o.reflectance = packed.x;
    o.gloss = packed.y;
    o.glow = M<1>(K(0).xy * at.uv0).x * K(14).x;
}

// @program 0610c7026ebeb793
struct OwShopWindow : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<5>(at.uv0));
        DrawShopWindow(at, bump, M<2>(BackWallUv(at, bump)), M<3>(GoodsUv(at, bump)), o);
    }
}

// @program 061080a15afdcb9f
struct OwShopWindowBand : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<5>(at.uv0));
        DrawShopWindow(at, bump, MBorderV<2>(BackWallUv(at, bump)), MBorderV<3>(GoodsUv(at, bump)), o);
    }
}

// @program 0610d2f49adbfe62
struct OwShopWindowTurned : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<5>(at.uv0));
        let wallAt = BackWallUv(at, bump);
        DrawShopWindow(at, bump, MClampV<2>(float2(wallAt.x, Turned(wallAt.y))),
                       MClamp<3>(GoodsUv(at, bump)), o);
    }
}

// Its colours are deeper than its pictures'.
// @program 0610cfc49c3b8599
struct OwShopWindowDeep : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<5>(at.uv0));
        DrawShopWindow(at, bump, MClampV<2>(BackWallUv(at, bump)), MClampV<3>(GoodsUv(at, bump)), o);
        o.color = lerp(o.color, o.color * o.color * K(15).xyz, K(16).xyz);
    }
}

// Two shops in one: a map says whose goods and whose wall are where.
// @program 06109c7ceb9375fc
struct OwShopWindowPair : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<2>(at.uv0));
        let which = M<6>(at.uv0).x;
        let goodsAt = K(7).xy * at.uv0 + (at.Aside() + bump.xy * K(4).xy) * K(3).xy * K(5).xy * K(6).xy;
        let wallAt = K(12).xy * at.uv0 + (at.Aside() + bump.xy * K(9).xy) * K(8).xy * K(10).xy * K(11).xy;
        let goods = lerp(M<7>(goodsAt), MClamp<8>(goodsAt), which);
        let wall = lerp(MClamp<4>(wallAt).xyz, MClamp<5>(wallAt).xyz, which);
        let frame = M<1>(at.uv0);
        let packed = M<0>(at.uv0);
        let through = (1.0 - frame.w) * Power(saturate(at.Facing(K(1).xyz)), K(2).xyz);
        o.normal = at.Bend(bump);
        o.color = lerp(frame.xyz, lerp(wall, goods.xyz, goods.w), through);
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.glow = M<3>(K(0).xy * at.uv0).x * K(13).x;
    }
}

// ---- Glass and pictures deep in things --------------------------------------------------

// Stained glass in arches: nine panes behind each other. The farther it is the fewer of
// them are seen, and from afar the light on it alone.
// @program 0610943777fe3b30
struct OwArchGlass : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    [ForceInline]
    static float4 Pane<let n : int>(OwAt at, int row)
    {
        return M<n>(at.Aside() * K(row).xy * K(row + 1).xy * K(row + 2).xy + at.uv0);
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        // From the first on: how much of the next is seen through each is its alpha.
        let first = Pane<7>(at, 21);
        let second = Pane<0>(at, 12);
        let third = Pane<1>(at, 9);
        let fourth = Pane<8>(at, 18);
        let fifth = Pane<3>(at, 6);
        let sixth = Pane<4>(at, 3);
        let seventh = Pane<9>(at, 15);
        let eighth = Pane<5>(at, 0);
        let last = M<6>(at.uv0).xyz;
        float3 all = lerp(first.xyz, second.xyz, first.w);
        all = lerp(all, third.xyz, second.w);
        all = lerp(all, fourth.xyz, third.w);
        all = lerp(all, fifth.xyz, fourth.w);
        all = lerp(all, sixth.xyz, fifth.w);
        all = lerp(all, seventh.xyz, sixth.w);
        all = lerp(all, eighth.xyz, seventh.w);
        all = lerp(all, last, eighth.w);
        let few = lerp(lerp(first.xyz, fourth.xyz, first.w), seventh.xyz, fourth.w);

        let light = M<2>(at.uv1).xyz;
        let away = at.pos.z;
        let near = lerp(all * light * K(24).xyz, few * light * K(25).xyz, saturate(0.5 * (away - 1.0)));
        o.color = lerp(near, light, saturate((away - 3.0) / 12.0));
    }
}

// A picture that moves deep behind the surface, but where a mask says a plain colour.
void DrawDeepPicture(OwAt at, inout OwDrawn o)
{
    let aside = at.Aside() * float2(1.0, K(0).x) * K(1).xy * K(2).xy;
    let picture = M<0>(((K(4).xy + at.uv1) * K(3).xy + aside) * K(5).xy + at.time * K(6).xy).xyz;
    o.color = lerp(picture, K(7).xyz * K(8).xyz, M<1>(at.uv0).x);
}

// @program 0610999d91d2dda3
struct OwDeepPicture : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawDeepPicture(at, o);
        o.glow = K(2).x;
    }
}

// @program 061091ed8c00fda7
struct OwDeepPictureBlock : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawDeepPicture(at, o);
        o.glow = K(2).y;
    }
}
