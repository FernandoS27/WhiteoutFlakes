// ============================================================================
// WhiteoutFlakes Renderer — Overwatch graphs of gear that goes over what is behind it.
//
// Their materials say they are solid; that the game blends them only their programs tell.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.ow_graph;

// ---- Gear --------------------------------------------------------------------------

// Its lamps scroll by row @p row where row @p row + 1 says so, some more than others by map
// @p kSpeeds, which row @p weighs may also have dim them.
[ForceInline]
void SeenLamps<let kSpeeds : int>(OwAt at, int row, float runs, float weighs, inout GearLook g)
{
    var uv = GearUv(at, K(0).z);
    var bright = K(0).x;
    if (asint(runs) != 0)
    {
        let share = M<kSpeeds>(at.uv0).x;
        uv = uv * K(row).zw + share * K(row).xy * at.time;
        bright *= asint(weighs) != 0 ? share : 1.0;
    }
    g.lamp = Power(M<1>(uv).x, 2.2);
    g.glow = g.lamp * bright;
}

// What drifts over it, from row @p row, on the set @p set picks.
float2 SeenDrift(OwAt at, int row, float set)
{
    return K(row).xy * at.time + GearUv(at, set) * K(row).zw;
}

// The wings of a Mercy, which thin out by a map.
// @program 06109fa0a20338eb
// @over
struct OwMercyFeathers : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        SeenLamps<5>(at, 8, K(9).y, K(9).z, g);
        g.Tints(M<4>(at.uv0).xy, 1);
        g.Draw(o);
        o.opacity = saturate(M<6>(SeenDrift(at, 7, K(9).x)).x);
    }
}

// How much there is of it: by a ramp of the angle, all up to a line along it, where a picture
// drifts over it, and no more than its lamps have.
float SeenByLamps<let kRamp : int, let kDrift : int>(OwAt at, GearLook g, int row, int how)
{
    let drift = SeenDrift(at, row, K(how).z);
    let picture = M<kDrift>(drift).x;
    let angle = GearRamp<kRamp>(saturate(dot(g.normal, at.v))).x + (K(how).x >= drift.y ? 1.0 : 0.0);
    return min(saturate((g.glow + K(how).y) * saturate(angle) * picture), saturate(picture));
}

// @program 0610ad4221acc9e7
// @over
struct OwHologramGear : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        SeenLamps<7>(at, 33, K(34).w, K(35).x, g);
        g.Tints(M<4>(at.uv0).xy, 26);
        g.Draw(o);
        o.opacity = SeenByLamps<6, 8>(at, g, 32, 34);
    }
}

// With a shimmer on it.
// @program 0610f63ca5776641
// @over
struct OwHologramShimmer : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        SeenLamps<11>(at, 34, K(35).w, K(36).x, g);
        g.Tints(M<4>(at.uv0).xy, 26);
        GearAddShimmer<6>(at, 32, g);
        g.Draw(o);
        o.opacity = SeenByLamps<10, 12>(at, g, 33, 35);
    }
}

// ---- The coat tails of a Widowmaker, a night sky that shines by itself --------------------

// Of 1 at @p full, 0 at @p none.
float TailBetween(float x, float full, float none)
{
    return smoothstep(0.0, 1.0, saturate((x - none) / (full - none)));
}

// The angle's row of the curves, by which its edges fade.
float TailEdge(OwAt at, int lean)
{
    let normal = at.Bend(Bump(M<2>(at.uv0)));
    return Curve<4>(dot(K(lean).xyz + at.v, normal), 0.5).x;
}

// The game goes by the vertices' own places, left and right of the middle, which here are
// those of a thing that stands at the origin.
float TailAside(OwAt at, int row)
{
    return saturate(Power(abs(at.place.x) * K(row).x, K(row + 1).x) * K(row + 2).x);
}

// Stars that stream down it, brighter in a band.
// @program 061084add02b4d68
struct OwWidowTails : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let down = float2(at.uv0.x, Power(K(10).x - at.uv0.y, K(11).x));
        let side = Ge(at.place.xxxx, K(13)).xy * K(12).xy;
        let stream = M<8>(K(14).xy * down + at.time * K(15).xy + side).x;
        let stars = MBorder<9>((K(16).xy + at.uv0) * K(17).xy).x;
        let band = TailBetween(K(20).x - at.uv0.y - K(18).y, K(19).x, K(19).y);
        let sky = Curve<4>(saturate(stars * stream * TailAside(at, 21)) + stars * band, 0.5).yzw;
        let noise = MBorderU<10>((K(7).xy + at.uv0) * K(8).xy + at.time * K(9).xy).x;
        o.color = (sky - K(24).xyz) * (K(26).xyz - TailBetween(at.uv0.y, K(3).z, K(3).w)) *
                      Power(noise, K(25).xyz) + K(24).xyz;

        let shape = MBorder<9>(K(2).xy + at.uv0).x;
        let top = TailBetween(TailBetween(at.uv0.y, K(1).x, K(1).y) * shape, K(1).z, K(1).w);
        let ends = TailBetween(stream * TailAside(at, 4) + shape, K(3).x, K(3).y);
        o.opacity = saturate(TailEdge(at, 0) * (top + ends * shape));
    }
}

// @program 0610e113a2be3b09
struct OwWidowTailsInside : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let side = Ge(at.place.xxxx, K(6)).xy * K(5).xy;
        let stream = M<9>(side + K(7).xy * at.uv0 + at.time * K(8).xy).x;
        let dark = stream * K(10).xyz;
        let down = Power(TailBetween(at.uv0.y, K(4).w, K(1).x), K(11).xyz);
        let low = stream * TailBetween(at.uv0.y, K(2).y, K(4).z);
        o.color = (lerp(dark, Curve<4>(stream, 0.5).yzw, down) + low * K(12).xyz) * K(13).xyz;

        let seen = TailBetween(stream, K(0).z, K(0).w) * TailBetween(at.uv0.y, K(0).x, K(0).y);
        let noise = M<8>(K(2).xy * at.uv0 + at.time * K(3).xy).x;
        let ends = K(9).x - TailBetween(at.uv0.y, K(4).x, K(4).y);
        o.opacity = saturate(ends * seen * noise * TailEdge(at, 1));
    }
}
