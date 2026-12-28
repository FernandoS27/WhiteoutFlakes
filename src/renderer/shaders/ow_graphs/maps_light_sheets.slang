// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: sheets of light on the maps' things, laid over what
// is there: a mask, and one or two maps that scroll behind it.
// ============================================================================

import ow_graphs.ow_graph;

// The game throws dice for each thing it draws. Ours always fall the same.
static const float3 kSheetDice = float3(0.28894, 0.077442, 0.83009);

float3 SheetRim(OwAt at, int row)
{
    return Power(saturate(at.Facing(K(row + 1).xyz)) + K(row).xyz, K(row + 2).xyz);
}

// ---- One map -------------------------------------------------------------------------

// @program 0610fb7bc09292df
struct OwBallGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = M<0>(at.uv0);
        o.color = light.x * light.y * K(0).xyz;
    }
}

// @program 0610b477d8a80f40
struct OwTeleporterMark : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = MBorder<0>(at.uv0).x * lerp(K(1).xyz, K(2).xyz, Same(K(0).x, Live(0)));
    }
}

// One of two colours, by what the game says.
// @program 0610abc9ab1bfe20
struct OwRollerLight : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = MClamp<0>(at.uv0).x * ((saturate(Live(0)) - K(0).x) * K(0).yzw + K(1).xyz);
    }
}

// @program 0610bb366da962fa
struct OwTrianglePanel : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.uv0).xyz * Live(0) * K(2).xyz * saturate(Power(at.Facing(K(0).xyz), K(1).xyz));
    }
}

// @program 0610fcb2d7a6ca33
struct OwFlagGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = MClampV<1>(at.uv0);
        o.color = light.xyz * light.w * Curve<0>(at.Facing(K(0).xyz), 0.5).x * K(1).xyz;
    }
}

float2 SheetUv(OwAt at)
{
    return at.Moved(at.uv0, 1, 2) + K(0).xy;
}

// @program 0610f74dc298bd8e
struct OwUfoGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = MClamp<0>(SheetUv(at)).x * K(6).xyz * K(7).xyz * SheetRim(at, 3);
    }
}

// @program 06109fff674bbd8e
struct OwTableGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(SheetUv(at)).x * K(6).xyz * K(7).xyz * SheetRim(at, 3);
    }
}

// ---- One map that scrolls behind another ---------------------------------------------

// @program 0610cc0cd18ef99e
struct OwPlaneGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<1>(SheetUv(at)).x * M<0>(at.uv0).x * K(3).xyz * K(4).xyz;
    }
}

// @program 0610d94a6ce3d12f
struct OwRailingGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = M<0>(K(0).xy * at.time + K(1).xy * at.uv0).xyz * MBorder<1>(at.uv0).x;
        o.color = lerp(light * K(2).xyz, light * at.color.w * K(3).xyz, K(4).xyz);
    }
}

// A lamp whose colour stays, and a sweep in another over the part the mask has.
// @program 0610cb149e37625e
struct OwCraneLamp : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<1>(at.uv0).x;
        let sweep = M<2>(at.Moved(at.uv0, 0, 1)).x;
        o.color = ((K(3).xyz - mask) * K(2).xyz + sweep * mask * K(4).xyz) * M<0>(at.uv0).xyz * Live(0);
    }
}

// @program 0610cc6b91804206
struct OwCableRings : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = MClamp<1>(at.uv0).x * M<0>(at.Moved(at.uv0, 1, 0)).x * at.Soft(K(7).x);
        o.color = light * K(5).xyz * K(6).xyz * SheetRim(at, 2);
    }
}

// @program 061090afba1955b1
struct OwCableRingsDim : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = M<1>(at.Moved(at.uv0, 1, 0)).x * Curve<0>(0.0, 0.5).x * M<2>(at.uv0).x;
        o.color = light * K(5).xyz * SheetRim(at, 2);
    }
}

// @program 0610f18cf0dbc539
struct OwScaffoldLight : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Moved(at.uv0, 1, 0);
        o.color = M<1>(uv).xyz * MClamp<2>(uv).x * Curve<0>(0.0, 0.5).x * K(2).xyz;
    }
}

// How full a canister is moves the mask.
// @program 0610de433208669a
struct OwCanisterLevel : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let level = (saturate(Live(0)) - K(0).x) * K(0).yz;
        o.color = M<1>(K(1).xy + at.uv0 + level).x * M<0>(K(2).xy * at.uv0).xyz * K(6).xyz * SheetRim(at, 3);
    }
}

// ---- Two that scroll -----------------------------------------------------------------

// @program 06108ee2c00c7d41
struct OwScaffoldStream : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let share = M<2>(at.Moved(at.uv0, 1, 0)).x * Curve<0>(0.0, 0.5).x;
        o.color = M<1>(at.Moved(at.uv0, 3, 2)).xyz * share * K(4).xyz;
    }
}

// Along roads and paths, in the vertices' colours.
// @program 0610de64d2d603de
struct OwRoadGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = M<0>(K(2).xy * at.time + K(3).xy * at.uv0).xyz;
        let second = M<2>(K(0).xy * at.time + K(1).xy * at.uv0).x;
        o.color = first * second * M<1>(at.uv0).x * at.color.xyz * K(4).xyz;
    }
}

// @program 0610e5880f108af5
struct OwOrnamentGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = M<0>(at.Moved(at.uv0, 3, 2)).x * M<1>(at.Moved(at.uv0, 1, 0)).x * at.Soft(K(0).y);
        o.color = light * Live(0) * K(4).xyz * K(5).xyz;
    }
}

// Rings that hang, in a colour the game takes from the curves.
float3 RingLight(OwAt at)
{
    let noise = M<1>(at.Moved(at.uv0, 3, 2)).x * M<2>(at.Moved(at.uv0, 1, 0)).x;
    return Curve<0>(Live(0), 0.5).xyz * noise * Live(1);
}

// @program 0610d886ced31d50
struct OwRingStreams : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = RingLight(at) * K(4).xyz;
    }
}

// The game turns through a row of the first map, of which this is the first.
// @program 0610ccd0c70fbdde
struct OwRingStreamsSoft : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = RingLight(at) * at.Soft(K(0).x) * K(5).xyz;
    }
}

// Two streams on UV sets of their own, brighter as the game says.
// @program 06109b0910a4dfa8
struct OwStripStreams : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let streams = M<1>(K(1).xy * at.time + at.uv2).x + M<2>(K(0).xy * at.time + at.uv1).x;
        let bright = (K(4).xyz - K(3).xyz) * Live(0) + K(3).xyz;
        o.color = M<0>(at.uv0).x * streams * at.Soft(K(3).x) * K(2).xyz * bright;
    }
}

// ---- Noise in the colours of a curve -------------------------------------------------

float SheetNoise(OwAt at)
{
    return M<2>(at.time * K(0).xy + at.uv0).x * K(3).x * (M<1>(at.time * K(1).xy + at.uv0).x + K(2).x);
}

// @program 0610a0c65c5ccb43
struct OwBarrierNoise : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = Curve<0>(SheetNoise(at), 0.5).xyz;
    }
}

// A second curve is as strong as the dice say.
// @program 0610af2de0f175d8
struct OwConeNoise : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let level = SheetNoise(at);
        o.color = Curve<0>(level, 0.25).xyz + Curve<0>(level, 0.75).xyz * kSheetDice;
    }
}
