// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: what stands in basins, fountains and pools on the
// maps.
//
// Three waves cross. They bend the light and move a picture that is seen where it is
// looked at steeply; foam lies over it where the vertices say.
// ============================================================================

import ow_graphs.ow_graph;

float3 BasinWave<let n : int>(OwAt at, float2 scale, float2 speed)
{
    return Bump(M<n>(scale * at.uv0 + speed * at.time));
}

float3 Crossed(float3 first, float3 second, float3 third)
{
    return lerp(lerp(first, second, 0.5), third, 0.5);
}

// 1 where it is looked at from above, over @p edge.
float BasinSteep(OwAt at, float3 lean, float edge)
{
    return smoothstep(0.0, 1.0, (at.Facing(lean) - 1.0 + edge) / edge);
}

void DrawBasin(OwAt at, float3 waves, float3 bent, float2 under, float steep, float3 far, inout OwDrawn o)
{
    let foam = M<5>(K(0).xy * at.time + at.uv0);
    o.normal = lerp(at.n, at.Bend(waves), bent);
    o.color = lerp(lerp(far, M<4>(under).xyz, steep), foam.xyz, foam.w * at.color.w);
    o.occlusion = M<3>(at.uv1).x;
}

// ---- The common kind, on the ground and in fountains -----------------------------------

float3 StreetWaves(OwAt at)
{
    return Crossed(BasinWave<0>(at, K(4).zw, K(0).xy + K(5).xy), BasinWave<1>(at, K(3).zw, K(0).xy + K(4).xy),
                   BasinWave<2>(at, K(1).zw, K(0).xy + K(3).xy));
}

void DrawStreetBasin(OwAt at, float reflectance, float gloss, inout OwDrawn o)
{
    let waves = StreetWaves(at);
    DrawBasin(at, waves, K(7).xyz, waves.xy * K(6).xy + at.uv0,
              BasinSteep(at, K(2).xyz, K(1).y) * (1.0 - K(1).x), K(8).xyz, o);
    o.reflectance = reflectance;
    o.gloss = gloss;
}

// @program 0610d6c535c772a5
struct OwBasinPavement : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawStreetBasin(at, K(5).z, K(1).z, o);
    }
}

// @program 0610f66c5a4df823
struct OwBasinPump : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawStreetBasin(at, K(1).z, K(3).z, o);
    }
}

// @program 061088dcc088fe11
struct OwBasinGarden : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawStreetBasin(at, K(5).w, K(5).z, o);
    }
}

// @program 06109b6bc83b508e
struct OwBasinFountain : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawStreetBasin(at, K(7).x, K(1).y, o);
    }
}

// @program 061099683a9dbd2d
struct OwBasinGrass : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawStreetBasin(at, K(3).z, K(1).z, o);
    }
}

// Its picture is scaled once more, and all of it shines a little.
// @program 061091dc7e0421f8
struct OwBasinCorner : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = StreetWaves(at);
        let under = (waves.xy * K(6).xy + at.uv0) * K(5).zw + 2.0 * K(0).xy * K(0).x;
        DrawBasin(at, waves, K(7).xyz, under, BasinSteep(at, K(2).xyz, K(1).y) * (1.0 - K(1).x), K(8).xyz, o);
        o.reflectance = K(1).z;
        o.gloss = K(4).z;
        o.glow = K(6).x;
    }
}

// ---- With their numbers in other rows ---------------------------------------------------

// @program 0610f29fa7fedf5b
struct OwBasinGilded : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = Crossed(BasinWave<0>(at, K(4).xy, K(0).xy + K(4).zw),
                            BasinWave<1>(at, K(1).yz, K(0).xy + K(3).zw),
                            BasinWave<2>(at, K(1).zw, K(0).xy + K(3).xy));
        DrawBasin(at, waves, K(6).xyz, waves.xy * K(5).xy + at.uv0,
                  BasinSteep(at, K(2).xyz, K(1).y) * (1.0 - K(1).x), K(8).xyz, o);
        o.reflectance = K(7).x;
        o.gloss = K(1).y;
    }
}

// @program 0610b4a7e1dc63fc
struct OwBasinWinding : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = Crossed(BasinWave<0>(at, K(4).xy, K(0).xy + K(4).zw),
                            BasinWave<1>(at, K(1).xy, K(0).xy + K(3).zw),
                            BasinWave<2>(at, K(1).zw, K(0).xy + K(3).xy));
        DrawBasin(at, waves, K(6).xyz, waves.xy * K(5).xy + at.uv0,
                  BasinSteep(at, K(2).xyz, K(1).y) * (1.0 - K(1).x), K(8).xyz, o);
        o.reflectance = K(7).x;
        o.gloss = K(1).x;
    }
}

// @program 0610b5ad0a494685
struct OwBasinCircle : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = Crossed(BasinWave<0>(at, K(1).xy, K(0).xy + K(4).xy),
                            BasinWave<1>(at, K(1).xy, K(0).xy + K(3).zw),
                            BasinWave<2>(at, K(1).yz, K(0).xy + K(3).xy));
        DrawBasin(at, waves, K(6).xyz, waves.xy * K(5).xy + at.uv0,
                  BasinSteep(at, K(2).xyz, K(1).x) * (1.0 - K(0).x), K(7).xyz, o);
        o.reflectance = K(1).w;
        o.gloss = K(1).x;
    }
}

// @program 061087f18b74192e
struct OwBasinChannel : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = Crossed(BasinWave<0>(at, K(4).zw, K(0).xy + K(2).xy),
                            BasinWave<1>(at, K(3).zw, K(0).xy + K(4).xy),
                            BasinWave<2>(at, K(1).zw, K(0).xy + K(3).xy));
        DrawBasin(at, waves, K(6).xyz, waves.xy * K(5).xy + at.uv0,
                  BasinSteep(at, K(2).xyz, K(1).y) * (1.0 - K(1).x), K(8).xyz, o);
        o.reflectance = K(7).x;
        o.gloss = K(4).z;
    }
}

// In a machine, where what is under the waves streams as well.
// @program 0610a39c74d61134
struct OwBasinMachine : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = Crossed(BasinWave<0>(at, K(4).xy, K(0).xy + K(4).zw),
                            BasinWave<1>(at, K(3).zw, 2.0 * K(0).xy),
                            BasinWave<2>(at, K(1).yz, K(0).xy + K(3).xy));
        DrawBasin(at, waves, K(8).xyz, (waves.xy * K(5).xy + at.uv0) * K(6).xy + at.time * K(7).xy,
                  BasinSteep(at, K(2).xyz, K(1).x) * (1.0 - K(0).x), K(9).xyz, o);
        o.reflectance = K(1).w;
        o.gloss = K(1).y;
    }
}

// ---- With foam in a curve's colours -----------------------------------------------------

// Two noises that a third stirs.
float BasinFoam(OwAt at)
{
    let stir = M<4>(at.time * K(5).xy + K(4).xy * at.uv0).x;
    return M<7>(stir * K(8).xy + at.time * K(7).xy + K(6).xy * at.uv0).x +
           M<8>(at.time * K(1).xy + K(0).xy * at.uv0 + K(2).xy + stir * K(3).xy).x;
}

void DrawFoamingBasin(OwAt at, float3 waves, float steep, float3 bent, float3 far, float2 aside, float3 by,
                      float3 share, inout OwDrawn o)
{
    let under = Power(M<6>(waves.xy * aside + at.uv0).xyz, by);
    let foam = BasinFoam(at);
    o.normal = lerp(at.n, at.Bend(waves), bent);
    o.color = lerp(lerp(far, under, steep), Curve<0>(foam, 0.5).xyz, foam * at.color.w * share);
    o.occlusion = M<5>(at.uv1).x;
}

// @program 0610cc875f01a048
struct OwBasinFoaming : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = Crossed(BasinWave<1>(at, K(13).xy, K(12).zw + K(13).zw),
                            BasinWave<2>(at, K(11).zw, K(12).zw + K(12).xy),
                            BasinWave<3>(at, K(9).yz, K(12).zw + K(11).xy));
        DrawFoamingBasin(at, waves, BasinSteep(at, K(10).xyz, K(9).x) * (1.0 - K(1).x), K(15).xyz, K(16).xyz,
                         K(14).xy, K(17).xyz, K(18).xyz, o);
        o.reflectance = K(4).y;
        o.gloss = K(4).x;
    }
}

// @program 0610ccc51bc0cf5d
struct OwBasinFoamingToo : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = Crossed(BasinWave<1>(at, K(12).zw, K(12).xy + K(13).xy),
                            BasinWave<2>(at, K(11).zw, K(12).xy + K(11).xy),
                            BasinWave<3>(at, K(9).yz, K(12).xy + K(11).xy));
        DrawFoamingBasin(at, waves, BasinSteep(at, K(10).xyz, K(9).x) * (1.0 - K(1).x), K(15).xyz, K(16).xyz,
                         K(14).xy, K(17).xyz, K(18).xyz, o);
        o.reflectance = K(4).y;
        o.gloss = K(4).x;
    }
}

// @program 0610b5ce24a9aa19
struct OwBasinFoamingWall : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = Crossed(BasinWave<1>(at, K(12).xy, K(11).zw + K(12).zw),
                            BasinWave<2>(at, K(0).xy, K(11).zw + K(11).xy),
                            BasinWave<3>(at, K(0).xy, K(11).zw + K(9).yz));
        DrawFoamingBasin(at, waves, BasinSteep(at, K(10).xyz, K(0).x) * (1.0 - K(9).x), K(14).xyz, K(15).xyz,
                         K(13).xy, K(16).xyz, K(17).xyz, o);
        o.reflectance = K(9).w;
        o.gloss = K(0).x;
    }
}

// A ring whose water and whose foam are both a noise in a curve's colours.
// @program 0610ca9b7487186b
struct OwBasinRing : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    // What the game's dice come to.
    static const float3 kMore = float3(0.54216, 0.062395, 0.97288);
    static void Read(OwAt at, inout OwDrawn o)
    {
        let waves = Crossed(BasinWave<1>(at, K(7).zw, K(7).xy + K(8).xy),
                            BasinWave<2>(at, K(0).yz, K(6).zw + K(7).xy),
                            BasinWave<3>(at, K(0).yz, K(6).xy + K(7).xy));
        let under = Curve<0>(M<6>(waves.xy * K(9).xy + at.uv0).x, 0.83333).xyz;
        let steep = BasinSteep(at, K(5).xyz, K(0).y) * (1.0 - K(3).x);
        let stir = M<4>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        let foam = M<5>(stir * K(4).xy + at.time * K(3).xy + K(2).xy * at.uv0).x;
        o.normal = lerp(at.n, at.Bend(waves), K(10).xyz);
        o.color = lerp(lerp(K(11).xyz, under, steep),
                       kMore * Curve<0>(foam, 0.5).xyz + Curve<0>(foam, 0.16667).xyz, foam * K(12).xyz);
        o.reflectance = K(4).x;
        o.gloss = K(0).y;
        o.glow = K(8).z;
    }
}

// ---- Still pools --------------------------------------------------------------------------

// One wave, and two colours: the one it has where it is looked at along, and the other.
void DrawPool(OwAt at, float3 along, float3 faced, float3 lean, float3 by, inout OwDrawn o)
{
    o.normal = at.Bend(Bump(M<0>(K(0).xy * at.uv0 + at.time * K(1).xy)) * K(2).xyz);
    o.color = lerp(along, faced, saturate(Power(dot(lean + at.v, o.normal), by)));
}

// @program 0610f247caf1eb47
struct OwPoolCourtyard : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPool(at, K(5).xyz, K(6).xyz, K(7).xyz, K(8).xyz, o);
        o.reflectance = K(4).x;
        o.gloss = K(3).w;
    }
}

// @program 0610ddb700eb52fa
struct OwPoolCounter : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawPool(at, K(4).xyz, K(5).xyz, K(6).xyz, K(7).xyz, o);
        o.reflectance = K(3).w;
        o.gloss = K(0).x;
    }
}
