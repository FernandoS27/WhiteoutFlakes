// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: barriers and shields on the maps, spheres of light
// and crystals.
// ============================================================================

import ow_graphs.ow_graph;

// The game throws dice for each thing it draws. Ours always fall the same.
static const float3 kBarrierDice = float3(0.28894, 0.077442, 0.83009);
static const float3 kConeDicePicture = float3(0.54216, 0.062395, 0.97288);
static const float3 kConeDiceEdge = float3(0.21279, 0.1925, 0.71391);

// ---- Barriers of tiles that flash ----------------------------------------------------------

struct BarrierLook
{
    float mask;
    float noise;
    float cells;  // The tiles' borders.
    float grain;  // When each of them flashes.
    float flow;
    float seam;   // Where the barrier meets the scene.
    float cracks; // Once it is hit,
    float gap;    // and how near the scene they end.
}

// How bright the barrier is, by the numbers from row @p row on. @p flash is how strongly
// the tiles do.
float BarrierLevel(OwAt at, BarrierLook s, int row, float flash)
{
    let blink = abs(abs(sin(K(row + 5).x * at.time)) - s.grain) + K(row + 6).x;
    let tiles = abs(K(row + 2).x - s.cells) * s.flow * K(row + 3).x + K(row + 4).x;
    let lines = s.noise * s.cells * K(row + 1).x + s.seam;
    return s.mask * (lines + blink * tiles * K(row + 7).x * flash) + abs(K(row).x - s.gap) * s.cracks;
}

float BarrierCracks(OwAt at, int row)
{
    return saturate(M<4>(K(row + 1).xy * at.uv0).x + Live(5)) * M<5>(K(row).xy * at.uv0).x * Live(4);
}

// It opens from row @p row + 2 on, as wide as the curves say of a number between two ends.
float BarrierOpening(OwAt at, float opened, int row, float size)
{
    let level = (clamp(opened, K(row).x, K(row + 1).x) - K(row).x) * K(row + 1).y;
    return MBorder<3>((at.uv1 - K(row + 3).xy) / Curve<0>(level, size).xy + K(row + 2).xy + K(row + 4).xy).x;
}

// The rows that make its colour come once more for how much there is of it, and once for
// where there is none.
// @program 06108cff23fba859
struct OwSpawnBarrier : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stretch = float2(Live(2), Live(3));
        BarrierLook s;
        s.mask = M<2>(K(17).xy * at.uv1 + K(16).xy).x;
        s.noise = MMirror<6>(at.Moved(at.uv0, 22, 23) + K(21).xy).x;
        s.cells = MMirror<7>(stretch * at.uv0 * K(20).xy).x;
        s.grain = M<1>(stretch * at.uv0 * K(18).xy).x;
        s.flow = MMirror<8>(K(19).xy * at.time + at.uv1).x;
        s.seam = Curve<0>(at.behind - K(24).x, 0.5).w;
        s.gap = Curve<0>(at.behind - K(24).x, 0.83333).z;
        s.cracks = BarrierCracks(at, 25);
        let opening = BarrierOpening(at, Curve<0>(Live(1), 0.16667).w, 11, 0.83333);
        if (opening * (BarrierLevel(at, s, 39, K(47).x) + K(48).x) < 0.001)
            discard;
        let level = BarrierLevel(at, s, 0, K(8).x) + K(9).x;
        o.color = lerp(Curve<0>(level, 0.5).xyz, Curve<0>(level, 0.16667).xyz, Live(0)) +
                  at.Around() * K(10).xyz * K(11).xyz;
        o.opacity = opening * K(37).x * (BarrierLevel(at, s, 27, K(35).x) + K(36).x);
    }
}

// The same, brighter toward the edge.
// @program 0610df53519063a8
struct OwSpawnBarrierRim : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stretch = float2(Live(2), Live(3));
        let edge = Curve<0>(at.Facing(K(16).xyz), 0.625).w;
        let rim = Curve<0>(at.Facing(K(16).xyz), 0.375).w;
        BarrierLook s;
        s.mask = M<2>(K(15).xy * at.uv1 + K(14).xy).x;
        s.noise = MMirror<6>(at.Moved(at.uv0, 21, 22) + K(20).xy).x;
        s.cells = MMirror<7>(stretch * at.uv0 * K(19).xy).x;
        s.grain = M<1>(stretch * at.uv0 * K(17).xy).x;
        s.flow = MMirror<8>(K(18).xy * at.time + at.uv1).x;
        s.seam = Curve<0>(at.behind - K(23).x, 0.625).z;
        s.gap = Curve<0>(at.behind - K(23).x, 0.875).x;
        s.cracks = BarrierCracks(at, 24);
        let opening = BarrierOpening(at, Curve<0>(Live(1), 0.125).w, 9, 0.625);
        if (opening * (BarrierLevel(at, s, 36, edge) + rim) < 0.001)
            discard;
        let level = BarrierLevel(at, s, 0, edge) + rim;
        o.color = lerp(Curve<0>(level, 0.375).xyz, Curve<0>(level, 0.125).xyz, Live(0)) +
                  at.Around() * K(8).xyz * K(9).xyz;
        o.opacity = opening * K(34).x * (BarrierLevel(at, s, 26, edge) + rim);
    }
}

// A ball of the same, without cracks.
// @program 06109d28c7b59e45
struct OwFacetedShield : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<0>(at.Facing(K(3).xyz), 0.16667);
        BarrierLook s;
        s.mask = M<1>(K(1).xy * at.uv0 + K(0).xy).x;
        s.noise = MMirror<3>(at.Moved(at.uv1, 7, 8) + K(6).xy).x;
        s.cells = MMirror<2>(K(9).xy * at.uv0).x;
        s.grain = M<5>(K(4).xy * at.uv0).x;
        s.flow = MMirror<4>(K(5).xy * at.time + at.uv1).x;
        s.seam = Curve<0>(at.behind - K(2).x, 0.16667).y;
        s.cracks = 0.0;
        s.gap = 0.0;
        let level = BarrierLevel(at, s, 10, edge.z) * K(18).x + edge.x + s.cells * K(10).x;
        o.color = Curve<0>(level, 0.5).xyz + Curve<0>(level, 0.83333).xyz * kBarrierDice;
    }
}

// How much there is of a wall of light: three layers one behind the other, and noise in
// its frame, but not where it comes near the scene.
float WallLevel(OwAt at, float3 layers, float noise, float frame, float window, int row)
{
    let light = saturate(dot(layers, float3(K(row).x, K(row + 1).x, K(row + 2).x)) * K(row + 3).x);
    let from = lerp(noise * K(row + 5).x + K(row + 6).x, K(row + 7).x, window);
    return (light + noise * frame * K(row + 4).x) * saturate((at.behind - from) * K(row + 8).x);
}

// In one of two rows of colours.
// @program 0610ab8ded2a453f
// @over
struct OwHologramWall : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = M<2>(at.time * K(7).xy + K(6).xy * at.uv1).x;
        let aside = at.Aside() * float2(1.0, K(14).x) * Live(1);
        let end = K(4).y;
        let loop = end != 0.0 ? fmod(K(13).x * at.time, end) : 0.0;
        let beat = Curve<0>(loop, 0.16667);
        let near = M<1>(K(8).xy * at.uv0 * K(9).xy).x * beat.z;
        let middle = M<1>(K(10).xy * at.uv0 * K(11).xy + aside * K(12).xy).x * beat.w;
        let far = M<1>(K(15).xy * at.uv0 * K(16).xy + aside * K(17).xy).x * Curve<0>(loop, 0.5).x;
        let layers = float3(far, middle, near);
        let frame = MBorder<3>(at.uv0).x;
        let window = MBorder<4>((at.uv0 - K(3).xy) / K(4).xy + K(5).xy).x;
        let along = Curve<0>(at.uv0.x, 0.16667).y;

        let off = at.behind - lerp(noise * K(0).x + K(1).x, K(2).x, window);
        let seam = Curve<0>((clamp(off, K(7).y, end) - K(7).y) * K(3).x, 0.16667).x;
        let level = WallLevel(at, layers, noise, frame, window, 18) * along + seam;
        let around = at.Around();
        let first = Curve<0>(level, 0.83333).xyz + around * K(27).xyz * K(28).xyz;
        let second = Curve<0>(level, 0.5).yzw + around * K(29).xyz * K(30).xyz;
        o.color = lerp(first, second, Live(2));
        o.glow = K(3).x;
        o.reflectance = K(27).x;
        o.gloss = K(27).x;
        // It takes the light around alone.
        o.sun = 0.0;
        o.mirrors = 0.0;
        o.opacity = (WallLevel(at, layers, noise, frame, window, 31) * along + seam) * K(40).x * Live(0);
    }
}

// ---- Spheres and beings of light -----------------------------------------------------

// What a flickering hologram looks like: its picture and its edge in the colours of the
// curves, each a bit different for every thing, under lines that run over the screen.
struct ConeLook
{
    float3 still;   // By where it faces, and where it breaks up.
    float3 picture;
    float3 edge;
    float2 lines;
    float broken;
}

float3 ConeColor(ConeLook s, int row)
{
    let lines = saturate(lerp(s.lines.xxx, s.lines.yyy, K(row).xyz) * K(row + 1).xyz);
    let whole = lines * lerp(s.picture, s.edge, K(row + 2).xyz);
    return lerp(s.still, whole, saturate(K(row + 3).xyz - s.broken));
}

// The game draws the lines over the thing's place on the screen, which we do not have: they
// are as at its middle. And its lamps light it, here only what is around does.
// @program 0610f49423f9dad0
// @over
struct OwHologramCone : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let time = at.time;
        let jump = MMirror<3>(K(35).xy * time * K(36).xy).x * MMirror<5>(K(39).xy * time * K(40).xy).x;
        let shift = float2(jump * Curve<0>(frac(time) * K(41).x, 0.083333).z, K(20).x);
        let bent = at.Bend(Bump(M<1>(at.uv0 + shift)));
        let level = dot(K(24).xyz, M<4>(at.uv0 + shift).xyz);
        let leaned = lerp(bent, K(20).xyz, K(21).xyz);
        let edge = Power(abs(dot(K(22).xyz + at.v, leaned)), K(23).x);
        let tears = MMirror<5>(shift * K(8).xy + K(11).xy * time * K(12).xy).x *
                    MMirror<5>(shift * K(19).xy + K(17).xy * time * K(18).xy).x;

        ConeLook s;
        s.still = Curve<0>(0.5 + 0.5 * bent.x, 0.91667).xyz;
        s.picture = Curve<0>(level, 0.58333).xyz + Curve<0>(level, 0.75).xyz * kConeDicePicture;
        s.edge = Curve<0>(edge, 0.25).yzw + Curve<0>(edge, 0.41667).xyz * kConeDiceEdge;
        s.lines = float2(M<2>(K(31).xy * time * K(32).xy).x, M<3>(K(27).xy * time * K(28).xy).x);
        s.broken = Curve<0>(frac(time) * K(6).x * K(7).x, 0.083333).w * Curve<0>(tears, 0.25).x;

        let there = saturate(K(44).x - Curve<0>(edge, 0.083333).x * Curve<0>(K(5).x - s.broken, 0.083333).y);
        let bright = saturate((dot(K(4).xyz, ConeColor(s, 0)) - K(45).x) / max(K(46).x - K(47).x, K(48).x));
        o.color = ConeColor(s, 58);
        o.light = ConeColor(s, 53) * K(57).xyz;
        o.normal = bent;
        o.sun = 0.0;
        o.mirrors = 0.0;
        o.opacity = saturate(K(52).x - s.broken) * there * lerp(K(42).x, at.color.w, K(43).x) *
                    ((K(49).x - K(50).x) * bright + K(51).x);
    }
}

// One colour, and none where that has no red.
// @program 0610ee4beb1e17b4
struct OwPlainLight : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (K(0).x < 0.001)
            discard;
        o.color = K(0).xyz;
    }
}

// @program 0610f45950420c13
struct OwPlainPane : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = K(0).yzw;
        o.opacity = K(0).x;
    }
}

// @program 0610e8e9356e18cd
struct OwRimGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = Curve<0>(at.Facing(K(0).xyz), 0.5).x * K(3).xyz + K(2).xyz;
        o.opacity = K(1).x;
    }
}

// One of two rows of colours, as the game says; its material has it off.
// @program 0610eeea8e9ecb7c
struct OwRimTwoColours : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (K(0).x < 0.001)
            discard;
        let first = Curve<0>(at.Facing(K(0).xyz), 0.75);
        let second = Curve<0>(at.Facing(K(0).xyz), 0.25);
        o.color = lerp(first.xyz, second.xyz, Live(0));
        o.opacity = second.w;
    }
}

// @program 0610dfa8ae2daf5d
struct OwHologramArm : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.5);
        o.color = lerp(K(2).xyz, K(3).xyz, Live(2)) * edge.y + K(1).xyz;
        o.opacity = Live(0) * at.color.x * edge.x;
    }
}

// @program 0610eca542b32654
struct OwHologramHand : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.5);
        o.color = lerp(K(1).xyz, K(2).xyz, Live(1)) + edge.z;
        o.opacity = (edge.x + K(3).x) * M<1>(at.uv0).x * Curve<0>(Live(0), 0.5).y * K(4).x;
    }
}

// @program 0610e96dd210cc0f
struct OwOrbStreams : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let first = M<1>(at.Moved(at.uv0, 7, 8) + K(6).xy).x;
        let second = M<2>(at.Moved(at.uv0, 4, 5) + K(3).xy).x;
        let third = M<3>(at.Moved(at.uv0, 1, 2) + K(0).xy).x;
        let streams = first + second * third;
        o.color = Curve<0>(at.Facing(K(9).xyz), 0.5).x * streams * K(11).xyz * K(12).xyz;
        o.opacity = streams * K(10).x;
    }
}

// @program 0610bcea28e67bd7
struct OwCylinderStreams : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<0>(at.Facing(K(10).xyz), 0.5);
        let band = MClamp<2>(at.Moved(at.uv0, 8, 9) + K(7).xy).x;
        let bend = M<1>(at.Moved(at.uv0, 1, 2) + K(0).xy).x;
        let noise = M<3>((bend - K(5).xy) * K(6).xy + K(4).xy * at.time + K(3).xy + at.uv0).x;
        o.color = edge.y * K(13).xyz * K(14).xyz * (band + noise * K(15).xyz);
        o.opacity = (K(12).x + Live(0)) * edge.x * K(11).x;
    }
}

// One noise bends two streams and the mask they are seen through.
// @program 0610b8807368fafe
struct OwBallTwoStreams : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bend = M<3>(at.Moved(at.uv0, 10, 11) + K(9).xy).x;
        let first = M<2>(at.Moved(at.uv0, 5, 6) + (bend - K(7).xy) * K(8).xy).xyz;
        let second = M<2>(at.Moved(at.uv0, 3, 4) + (bend - K(1).xy) * K(2).xy).xyz;
        let mask = MBorder<1>((bend - K(12).xy) * K(13).xy + at.uv0).x;
        let share = Curve<0>(at.Facing(K(0).xyz), 0.5).x * mask;
        o.color = share * first * second * K(14).xyz * K(15).xyz * K(16).xyz;
    }
}

// A die that falls toward its ends less often.
float2 BallFall(float2 die)
{
    let off = die - 0.5;
    return select(off > 0.0, 1.0 - 2.0 * off * off, 2.0 * off * off);
}

// Its noise starts where the dice say and runs as fast, and bends more toward the top.
// @program 0610b69f6569ee0a
struct OwBallDiced : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let speed = Curve<0>(0.0, 0.16667);
        let from = Curve<0>(0.0, 0.5);
        let runs = speed.xy + speed.zw * BallFall(float2(0.012892, 0.38701));
        let starts = from.xy + from.zw * BallFall(float2(0.79663, 0.009302));
        let uv = (runs * at.time + at.uv0) * K(6).xy + starts;
        let bend = MClampV<3>(float2(uv.x, Turned(uv.y))).x;
        let above = K(9).x - at.uv0.y;
        let noise = M<2>(at.Moved(at.uv0, 4, 5) + (bend - K(1).xy) * K(2).xy * (K(3).xy - at.uv0.y)).x;
        let mask = MBorder<1>(float2(above * (bend - K(7).x) * K(8).x + at.uv0.x,
                                     lerp(at.uv0.y, K(9).y, (bend - K(7).y) * K(8).y))).x;
        o.color = Curve<0>(noise, 0.83333).yzw * mask * Curve<0>(at.Facing(K(0).xyz), 0.83333).x;
    }
}

// ---- Glass and crystal, which darken what is behind and shine ------------------------

// @program 0610cc98e891c5e8
struct OwGlassPane : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let there = saturate(K(0).x);
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.5).x;
        o.color = max((edge + M<4>(at.uv0).xyz) * (there + M<3>(at.uv0).x * K(1).x), 0.0);
        o.through = 1.0 - there;
    }
}

// @program 06108d7d40e5bb4a
struct OwFacetedCrystal : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let there = saturate(K(0).x);
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.5).x;
        o.color = max((edge + M<1>(at.uv2).xyz) * (there + M<4>(at.uv2).x * K(2).x), 0.0);
        o.through = 1.0 - there;
    }
}

// @program 061091d6c70caee3
struct OwPyramidCrystal : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (Live(0) < 0.001)
            discard;
        let there = saturate(K(0).x);
        let stream = M<4>(K(0).xy * at.time + at.uv1).x * K(1).xyz * K(2).xyz;
        o.color = max((stream + M<1>(at.uv0).xyz) * (there + M<0>(at.uv0).x * K(3).x), 0.0);
        o.through = 1.0 - there;
    }
}

// @program 0610a749944c56ca
struct OwCrystalPieces : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let there = saturate(K(0).x);
        let mask = MBorder<4>(Curve<0>(0.0, 0.5).yz + at.uv1).x;
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.5).x * mask;
        let sparks = M<7>(K(4).xy * at.time + at.uv1);
        let stream = M<6>(K(5).xy * at.time + at.uv1).x;
        let light = edge + M<3>(at.uv2).xyz + sparks.xyz * sparks.w * K(1).xyz + stream * K(2).xyz * K(3).xyz;
        o.color = max(mask * light * (M<1>(at.uv2).x * mask * K(7).x + there), 0.0);
        o.through = 1.0 - there;
    }
}

// @program 0610f5d8869ec734
struct OwHexagonGlass : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let there = saturate(K(4).x);
        let first = M<4>(at.Moved(at.uv1, 4, 5)).x;
        let second = M<3>(K(6).xy * at.time + at.uv1).x;
        let third = M<5>(K(2).xy * at.time + at.uv1).x;
        let streams = Curve<0>(saturate(first * K(8).x + second * K(7).x) * K(9).x, 0.625).xyz;
        let still = Curve<0>(M<2>(at.uv0).x * K(10).x, 0.875).xyz;
        let share = Curve<0>(first * K(1).x + second * K(0).x, 0.125).xyz;
        let over = Curve<0>(third * K(3).x, 0.375).xyz * share;
        o.color = max((streams + still + over) * (there + K(3).x), 0.0);
        o.through = 1.0 - there;
    }
}

// Its colour is from one of two ramps, as the game says.
// @program 0610b0302f6ba8d1
struct OwOvalDisc : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let there = saturate(K(2).y);
        let edge = Curve<0>(at.Facing(K(5).xyz), 0.5);
        let seam = Curve<0>(at.behind - K(3).x, 0.5);
        let cells = M<6>(K(4).xy * at.uv0).x * M<1>(K(2).xy * at.time + at.uv1).x;
        let lines = M<8>(at.uv0).x + M<7>(K(4).xy * at.uv0).x * (M<5>(at.uv0).x + edge.w) + seam.z;
        let level = float2(cells * K(0).x + edge.x + lines, 0.0);
        let light = there + (cells * K(7).x + lines) * seam.y * K(8).x;
        o.color = max(lerp(MClamp<4>(level).xyz, MClamp<3>(level).xyz, Live(0)) * seam.y * light, 0.0);
        o.through = 1.0 - there;
    }
}
