// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: sheets on the maps that are drawn over what is
// behind: glowing panels and rims, projections, steam, ripples.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.maps_screens;

// ---- Panels that a bump map stirs ---------------------------------------------------------------

// A curve gives a seam of light its shape where the sheet meets the scene, and then its
// colours.
float4 SheetSeam(OwAt at, float from, float shape, float color)
{
    return Curve<0>(Curve<0>(at.behind - from, shape).x, color);
}

// How much a bump map moves the pictures of a wall now, by the curve at @p shape.
float2 WallStir(OwAt at, float shape)
{
    return Bump(M<1>(at.Moved(at.uv0, 5, 4))).xy * Curve<0>(fmod(at.time / K(3).x, K(4).x), shape).y;
}

// @program 0610d3fdcf4805aa
struct OwWallInCurve : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = WallStir(at, 0.16667);
        let picture = Curve<0>(M<4>(at.Moved(at.uv0, 7, 6) + stir).x, 0.83333).xyz;
        let share = M<2>(at.Moved(at.uv0, 2, 1) + stir).x * M<3>(at.uv0).x;
        o.color = SheetSeam(at, K(0).x, 0.16667, 0.5).xyz +
                  picture * share * K(11).xyz * ScreenFaced(at, 9, 8, 10);
    }
}

// @program 0610eb8dcda8343b
struct OwWallTinted : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = WallStir(at, 0.25);
        let picture = (M<4>(at.Moved(at.uv0, 7, 6) + stir).x - K(2).x) * K(3).yzw + K(8).xyz;
        let share = M<2>(at.Moved(at.uv0, 2, 1) + stir).x * M<3>(at.uv0).x;
        o.color = SheetSeam(at, K(0).x, 0.25, 0.75).xyz +
                  picture * share * K(12).xyz * ScreenFaced(at, 10, 9, 11);
    }
}

// @p stirred is how much it is stirred now.
float3 StirredSheet(OwAt at, float stirred)
{
    let stir = Bump(M<1>(at.Moved(at.uv0, 3, 2))).xy * stirred;
    return M<2>(at.Moved(at.uv0, 5, 4) + stir).xyz * M<3>(at.Moved(at.uv0, 1, 0) + stir).x * M<4>(at.uv0).x *
           K(10).xyz * ScreenFaced(at, 8, 7, 9);
}

// @program 06109a125af72c2d
struct OwSheetSoft : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    // What the game's dice come to.
    static const float kMore = 0.012199;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let now = Curve<0>(fmod(at.time / K(6).x, K(2).x), 0.5);
        o.color = StirredSheet(at, now.x + kMore * now.y) * now.z * at.Soft(K(6).y);
    }
}

// @program 0610805df58c8fd9
struct OwSheetTower : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static const float kMore = 0.28569;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let now = Curve<0>(fmod(at.time / K(6).x, K(0).x), 0.5);
        o.color = StirredSheet(at, now.x) * (now.y + kMore * now.z);
    }
}

// @program 0610cd1eb22aede5
struct OwSheetCup : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<1>(at.Moved(at.uv0, 4, 3))).xy * Curve<0>(fmod(at.time / K(2).x, K(0).y), 0.5).x;
        let picture = M<2>(at.Moved(at.uv0, 6, 5) + stir).xyz * M<3>(at.Moved(at.uv0, 1, 0) + stir).x;
        o.color = picture * M<4>(at.uv0).x * K(10).xyz * K(11).xyz * ScreenFaced(at, 8, 7, 9);
    }
}

// @program 0610b80b49a8d72f
struct OwSheetMonitorWall : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let still = MClamp<1>(K(4).xy * at.uv0 + K(3).xy).x;
        let stir = Bump(M<3>(at.Moved(at.uv0, 6, 5))).xy;
        let picture = M<0>(stir * K(9).xy + at.Moved(at.uv0, 8, 7)).xyz;
        let lines = M<2>(stir * K(2).xy + at.Moved(at.uv0, 1, 0)).x;
        o.color = (still * K(11).xyz + picture) * lines * K(10).xyz * K(12).xyz;
    }
}

// A frame that has one colour or the other by how far a noise and a map lie from two
// numbers: how much the noise counts, and from where on it is the other, the game says.
// @program 0610b95741eab172
struct OwSheetNeon : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<3>(at.Moved(at.uv0, 4, 3))).xy;
        let picture = M<4>(stir * K(7).xy + at.Moved(at.uv0, 6, 5)).xyz;
        let lines = M<5>(at.Moved(at.uv0, 1, 0) + stir * K(2).xy).x;
        let flicker = Curve<0>(fmod(at.time / K(8).x, K(0).x), 0.5).y;
        let spread = Curve<0>(Live(0), 0.5).xyz;
        let away = length(M<1>(K(9).xy * at.uv0).x * spread.x - (K(10).xy - M<2>(at.uv0).x));
        o.color = M<6>(at.uv0).x * flicker * picture * lines * (away >= spread.z ? K(12).xyz : K(11).xyz) *
                  K(16).xyz * ScreenFaced(at, 14, 13, 15);
    }
}

// ---- Panels in the vertices' light ------------------------------------------------------------------

// @program 06109b1649c541fb
struct OwPanelSeam : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let seam = SheetSeam(at, K(1).x, 0.5, 0.5).yzw;
        o.color = (seam * K(2).xyz + M<1>(K(0).xy * at.uv0).x * K(3).xyz * K(4).xyz) * at.color.w;
    }
}

// @program 061094b6874a83f5
struct OwPanelSeamInCurve : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let seam = SheetSeam(at, K(2).x, 0.25, 0.75).xyz;
        let picture = Curve<0>(M<1>(K(1).xy * at.uv0).x, 0.25).yzw;
        o.color = (seam * K(3).xyz + picture * K(4).xyz * K(5).xyz) * at.color.w;
        o.opacity = Curve<0>(at.Facing(K(0).xyz), 0.75).w;
    }
}

// @program 061096f97a8da188
struct OwPanelSliding : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.time * K(1).xy + K(0).xy * at.uv0).xyz * at.color.w * K(2).xyz;
        o.opacity = Live(0);
    }
}

// Light on a tall wall: it swells and fades, all over or where the vertices say.
// @program 0610f31e19e3267c
struct OwWallSwelling : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let swell = Curve<0>((fmod(at.time, K(2).x) - K(2).y) * K(2).z, 0.5).x;
        let light = M<2>(at.uv0).x * M<1>(K(0).xy * at.time + K(1).xy * at.uv0).xyz * swell;
        o.color = lerp(light * K(3).xyz, light * at.color.w * K(4).xyz, K(5).xyz);
    }
}

// A picture painted over a noise that runs along a road.
// @program 06109b777cb6f1ce
struct OwRoadLight : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = M<1>(K(0).xy * at.time + K(1).xy * at.uv0).xyz;
        let base = M<0>(at.uv1).xxx;
        o.color = saturate(lerp(base, Overlay(base, noise), K(3).xyz)) * K(2).xyz * at.color.xyz;
    }
}

// ---- Rims, glass and steam -----------------------------------------------------------------------------

// @program 0610bfac24580e2b
struct OwRailingLight : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shape = M<3>(at.uv0).x;
        o.color = Curve<0>(shape, 0.25).xyz +
                  Curve<0>(M<2>(at.time * K(1).xy + K(0).xy * at.uv1).x, 0.75).xyz;
        o.opacity = M<1>(at.uv1).x * shape * K(2).x;
    }
}

// Light that runs along the third UV set in a curve's colours, and moves a picture as it
// comes by.
// @program 0610dc36853b8cbb
struct OwBeaconLight : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let along = K(2).x * at.time + K(3).x * at.uv2.y;
        let picture = M<1>(Curve<0>(fmod(along, K(1).x), 0.25).xy + at.uv0).x;
        o.color = M<2>(K(0).xy * at.uv0).x * picture * Curve<0>(fmod(along, K(1).y), 0.75).xyz * K(4).xyz;
    }
}

// @program 06109632ebc7e854
struct OwBarrierLight : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let life = Curve<0>(0.0, 0.5).x;
        o.color = M<1>(at.uv0).xyz * lerp(K(0).xyz, float3(life, life, life), Live(0));
    }
}

// @program 0610e2712f2483d8
struct OwPictureOnce : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = MBorder<0>(at.uv0).xyz;
        o.opacity = K(0).x;
    }
}

// Mist on a plane: thicker the farther what is behind it lies, and gone far from the eye.
// @program 0610a5e5506c0641
struct OwMistPlane : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<2>(at.Moved(at.uv0, 2, 1))).xy * Curve<0>(0.0, 0.25).x;
        let noise = M<1>((stir * K(3).xy + at.uv0) * K(4).xy + at.time * K(5).xy).x;
        let thick = saturate(at.behind - K(6).x) * noise + Curve<0>(at.behind - K(0).x, 0.25).y;
        let near = saturate(K(7).x - (K(8).x + at.pos.z) * K(9).x);
        o.color = Curve<0>(near * thick, 0.75).xyz;
    }
}

// @program 0610ea6357ec7cfe
struct OwDomeHaze : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.uv0).xyz;
        o.opacity = saturate(Power(at.Facing(K(2).xyz), K(3).x)) * M<1>(at.uv0).x * at.Soft(K(0).x) * K(1).x;
    }
}

// Cold air that sinks from a column of ice.
// @program 06109128118950f3
struct OwIceSteam : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static const float kMore = 0.79663;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let life = Curve<0>((clamp(0.0, K(0).x, K(2).x) - K(0).x) * K(2).y, 0.5);
        o.color = M<1>(at.uv0).xyz * K(3).xyz * K(4).xyz;
        o.opacity = M<3>(K(0).xy * at.time + at.uv0).x * M<2>(K(1).xy * at.time + at.uv0).x *
                    at.Soft(K(2).z) * at.color.w * (life.x + kMore * life.y);
    }
}

// Rings go out from a point of the second UV set.
// @program 0610ef4985deddc5
struct OwBowlRipples : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let ring = (sin(at.time * K(1).x + length(K(0).xy - at.uv1) * K(2).x) + K(3).x) * K(4).x;
        o.color = Curve<0>(ring, 0.5).y * Curve<0>(at.uv0.x, 0.5).x * Live(0) * K(5).xyz;
    }
}

// @program 0610b06db144867d
struct OwOutlineSwelling : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = K(0).xy * at.time + at.uv0;
        let picture = M<1>(uv);
        o.color = M<0>(uv).w * (sin(K(2).xyz * at.time) * K(3).xyz + K(4).xyz) + picture.xyz * K(5).xyz;
        o.opacity = picture.w * M<2>(at.uv1).x * K(1).x;
    }
}

// @program 0610fbdf65ccf3af
struct OwSphereLight : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.time * K(2).xy + K(1).xy * at.uv0).x * M<1>(K(0).xy * at.uv0).xyz *
                  M<2>(at.uv1).x * K(3).xyz * K(4).xyz;
    }
}

// ---- A picture that hangs in a figure ------------------------------------------------------

// Mercy's: not on her, but on a plane through a point of hers, where the look through
// her surface meets it. It turns there. The game knows where she stands: ours stands
// where her model does.
// @program 0610d896aa6174ca
struct OwPictureWithin : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        // From the surface to the point; the game's world has Y up, and the renderer's Z.
        let toPoint = OwGameView((K(0).xyz - at.place).zxy);
        let ahead = dot(K(2).xyz, toPoint + K(1).xyz) / dot(K(3).xyz, -at.v);
        let on = (-toPoint.xy - K(4).xy - at.v.xy * ahead) * K(5).xy - K(6).xy;
        let uv = float2(on.x * cos(K(14).x * K(15).x + K(13).x * at.time) -
                        on.y * sin(K(16).x * at.time + K(17).x * K(18).x),
                        on.y * cos(K(11).x * K(12).x + K(10).x * at.time) +
                        on.x * sin(K(7).x * at.time + K(8).x * K(9).x));
        let picture = M<0>(uv + K(19).xy).xyz;
        let grey = dot(K(21).xyz, picture);
        o.color = lerp(picture, float3(grey, grey, grey), K(22).xyz) * K(23).xyz;
        o.opacity = K(20).x;
    }
}
