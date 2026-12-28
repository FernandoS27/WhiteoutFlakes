// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: the light, screens and gauges on heroes and what
// they carry, drawn over what is behind.
// ============================================================================

import ow_graphs.ow_graph;

// Reinhardt's shoulder: hexagons that flash one after another, a scan line, seams where
// it meets the scene, and a hole that opens in it.
struct ShieldRows
{
    int deep; // Four pairs of rows,
    int deepBy;
    int scan; // the scan line's,
    int scanBy;
    int flash; // the hexagons',
    int flashBy;
    int blink;
    int hole; // and the hole's.
}

float ShieldSeams(OwAt at, int row)
{
    let d = at.behind;
    return (K(row).x - saturate(d - K(row + 1).x)) * (K(row + 2).x - saturate(d - K(row + 3).x)) *
           (K(row + 4).x - saturate(d - K(row + 5).x)) * (K(row + 6).x - saturate(d - K(row + 7).x));
}

float Wave(float x, int row)
{
    return sin(x * K(row).x - K(row + 1).x) * K(row + 2).x + K(row + 3).x;
}

// @program 061096c269f8de60 0610af256afaa4ba
struct OwReinhardtShield : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stretch = float2(Live(4), Live(5));
        let grain = M<3>(stretch * at.uv0 * K(1).xy).x;
        let cells = MMirror<2>(stretch * at.uv0 * K(3).xy * K(4).xy).x;
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.16667);
        let mask = M<4>(at.uv0).x;
        let still = lerp(at.uv1, at.uv0, K(10).xy) * K(11).xy;
        let stretched = lerp(at.uv1, at.uv0, K(12).xy) * K(13).xy * stretch;
        let cracks = M<1>(lerp(still, stretched, K(14).xy) + K(9).xy).xy;
        let along = at.time * K(2).x + at.uv1.x;
        let scan = (at.time + K(6).xy) * K(5).xy + abs(lerp(at.uv1, at.uv0, K(7).xy) + K(8).xy);

        // How far the hole has come here.
        let off = length(K(57).xy * at.uv0 - K(17).xy);
        let inside = K(58).x - off * K(59).x / K(60).x;
        float hole = K(10).x;
        if (inside > K(0).x)
            hole = K(47).x / Power(K(48).x, (K(53).x - off * K(54).x / K(55).x) * K(52).x * K(56).x *
                                                (K(49).x - off * K(50).x / K(51).x));
        let opened = Curve<0>(Live(7), 0.16667).w;
        if (hole - opened - K(95).x + 0.001 > 0.0)
            discard;
        let seen = Curve<0>(Live(0), 0.16667).x;
        let base = edge.y + mask + cracks.x * Live(1) * saturate(cracks.y + Live(2));

        // Once for the colour, and once for how much there is.
        let blinks = abs(abs(sin(K(40).x * at.time)) - grain);
        let flash = (blinks + K(41).x) * edge.z * K(42).x *
                    (Wave(along, 31) * abs(K(30).x - cells) * Wave(along, 35) + K(39).x);
        let level = flash + base + K(43).x +
                    Power(Wave(scan.x + scan.y, 15), K(19).x) * cells * K(20).x +
                        ShieldSeams(at, 21) * K(29).x +
                    seen * (saturate(hole - opened + K(44).x - K(45).x) * K(46).x - K(43).x);
        let blinksToo = abs(abs(sin(K(86).x * at.time)) - grain);
        let flashToo = (abs(K(76).x - cells) * Wave(along, 77) * Wave(along, 81) + K(85).x) * edge.z *
                       K(88).x *
                       (blinksToo + K(87).x);
        let share = flashToo + base + K(89).x +
                    Power(Wave(scan.x + scan.y, 61), K(65).x) * cells * K(66).x +
                        ShieldSeams(at, 67) * K(75).x +
                    seen * (saturate(hole - opened + K(90).x - K(91).x) * K(92).x - K(89).x);
        o.color = lerp(Curve<0>(level, 0.83333).xyz, Curve<0>(level, 0.5).xyz, Live(6));
        o.opacity = share * K(93).x;
    }
}

// ---- Plain -------------------------------------------------------------------------

// @program 0610c184b6ca6566
struct OwMechPanel : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = lerp(K(1).xyz, K(2).xyz * K(3).xyz, Live(0)) + K(4).xyz;
        o.opacity = K(0).x;
    }
}

// @program 06108426e98df0d9
struct OwMechGauge : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = K(2).xyz;
        o.opacity = (M<1>(at.uv0 - float2(0.0, Live(0))).x + Live(1)) * K(1).x + M<0>(at.uv0).x * K(0).x;
    }
}

// @program 0610c09463b3deb1
struct OwSticker : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MClamp<0>(at.uv0);
        o.color = picture.xyz;
        o.opacity = picture.w;
    }
}

// @program 061099293c3e93f9
struct OwScopeGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.uv0).xyz * K(0).xyz * K(1).xyz;
    }
}

// ---- Brigitte ----------------------------------------------------------------------

// Two bands of light on a body, each let through by its number.
// @program 061094600158a39f
struct OwBrigitteBands : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let which = MBorder<2>(at.uv2).x;
        let noise = M<1>(at.Moved(at.uv2, 0, 1)).x * M<4>(at.Moved(at.uv2, 2, 3)).x;
        let from = lerp((K(7).x - Live(1)) * K(6).x, (K(5).x - Live(0)) * K(4).x, which);
        let band = MBorder<3>(at.uv2 * K(9).xy + float2(K(0).x, from)).x;
        if (K(1).x < 0.001)
            discard;
        o.color = lerp(saturate(K(11).xyz + Live(1)), saturate(K(12).xyz + Live(0)), which) *
                  Curve<0>(noise * band * K(10).x, 0.5).xyz;
        o.opacity = K(1).x;
    }
}

// Her shield's rim, in the light around it or in a colour of its own.
// @program 0610a83494d2c7b5
struct OwBrigitteRim : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = MClamp<1>(at.uv0).x;
        if (mask < 0.001)
            discard;
        o.color = lerp(Curve<0>(mask, 0.25).xyz + at.Around() * K(4).xyz * K(5).xyz, Curve<0>(mask, 0.75).xyz,
                       Live(1));
        o.opacity = mask * MClamp<2>(at.Moved(at.uv0, 2, 3) + float2(K(1).x, saturate(abs(Live(0) - K(0).x)))).x;
    }
}

// ---- Wrecking Ball -------------------------------------------------------------------

// @program 0610eb184c830221
struct OwWreckingBallCore : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let glass = saturate(M<3>(at.uv0).x);
        let veins = M<1>(at.uv0).x;
        let spin = Curve<0>(Live(0), 0.5).x;
        let bend = veins * M<2>(at.Moved(at.uv0, 1, 2) + K(0).xy).x * spin;
        let streams = saturate(veins * MBorderV<4>(at.Moved(at.uv0, 4, 5) + bend + K(3).xy).x);
        let shown = (glass - K(0).xyz) * K(6).xyz + (streams - K(0).xyz) * K(7).xyz + 2.0 * K(0).xyz;
        o.color = shown * lerp(spin * K(8).xyz + K(9).xyz, K(10).xyz, saturate(glass * K(11).xyz));
    }
}

// ---- A gate's gear -------------------------------------------------------------------

// @program 0610a6595fc03f6a
struct OwGateGear : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<1>(K(3).xy * at.time + at.uv0)).xy;
        let noise = M<3>(at.Moved(at.uv0, 1, 0) + bump * K(2).xy).x;
        let color = M<2>(at.Moved(at.uv0, 5, 4) + bump * K(6).xy).xyz;
        let beat = Curve<0>(fmod(at.time / K(7).x, K(0).x), 0.5).x;
        let edge = Power(saturate(at.Facing(K(9).xyz)) + K(8).xyz, K(10).xyz);
        o.color = noise * color * beat * M<4>(at.uv0).x * Live(0) * edge;
    }
}

// ---- Screens on guns -----------------------------------------------------------------

// Juno's: one of three pictures, by a number.
// @program 0610af8e8af03c86 0610d3b1c5e20356
struct OwJunoScreen : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<1>(at.uv0);
        let which = Live(0);
        if (Same(which, K(0).y) != 0.0)
            o.color = picture.x * K(1).xyz;
        else if (Same(which, K(0).z) != 0.0)
            o.color = Curve<0>(picture.y, 0.75).xyz;
        else if (Same(which, K(0).x) != 0.0)
            o.color = Curve<0>(picture.z, 0.25).xyz;
        o.opacity = K(0).z;
    }
}

// Soldier: 76's: how many shots are left, and it blinks when they are few.
void DrawShots(OwAt at, float left, float line, float ends, inout OwDrawn o)
{
    let many = left > K(0).w ? 1.0 : 0.0;
    let frame = MClamp<4>(at.uv0).x;
    let blink = Curve<0>((fmod(at.time, K(0).x) - K(0).y) * K(0).z, 0.5).x;
    o.color = lerp(M<2>(at.uv0).xyz, M<3>(at.uv0).xyz, many) * (ends + frame) * K(1).xyz;
    o.opacity = (lerp(K(2).x, K(3).x, Live(1)) * line * ends * lerp(K(4).x, blink, many) + frame) * K(5).x;
}

// @program 0610a68e9cbd8dec 0610858e3e4ae14c
struct OwSoldierShots : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawShots(at, Live(0), MBorder<1>(at.uv0 - float2(0.0, Live(0))).x, MClampV<5>(at.uv0).x, o);
    }
}

// @program 0610975d1df33838 0610f511846f96a8
struct OwSoldierShotsBeside : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawShots(at, Live(2), MBorderV<1>(at.uv0 - float2(0.0, Live(0))).x, MClamp<5>(at.uv0).x, o);
    }
}

// Sombra's: a digit of a number, whose maps are one behind the other. At rest it is the
// first.
// @program 0610d33854406d5c 061095d7fbd2f217
struct OwSombraDigit : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let few = (K(1).x - Live(1)) * Live(0) >= K(0).y ? 1.0 : 0.0;
        o.color = lerp(K(3).xyz, K(4).xyz, few);
        o.opacity = lerp(Curve<0>(0.0, 0.5).x, K(2).x, few) * MClamp<1>(at.uv0).x;
    }
}
