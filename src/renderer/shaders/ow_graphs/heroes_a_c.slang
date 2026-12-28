// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: what glows on the heroes and their gear, Ana to
// Cassidy.
// ============================================================================

import ow_graphs.ow_graph;

// Ana's rifle, in a colour of the material's or in one the game sets.
// @program 0610e13266150bee
struct OwAnaRifleGlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<1>(at.uv0).xyz;
        o.color = lerp(picture * K(0).xyz * K(1).xyz, Curve<0>(picture.x, 0.5).xyz, Live(0));
    }
}

// The fire on Anran's body: two noises run up it, each card from another place, and move
// the edge of its shape. The vertices say how fast it is, how much it is moved and which
// card it is.
// @program 0610b6022e124856
struct OwAnranFire : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.72044, 0.17501, 0.20878);
        let card = frac(K(14).xy * at.color.x) + at.uv0;
        let first = M<3>(lerp(K(17).xy, K(18).xy, at.color.y) * (card * K(15).xy + at.time * K(16).xy)).x;
        let second = M<4>((card * K(12).xy + at.time * K(13).xy) * lerp(K(10).xy, K(11).xy, at.color.y)).x;
        let noise = max(first, second);
        let still = MClamp<1>(at.uv0).xy;
        let moves = lerp(lerp(K(19).xy, K(20).xy, at.color.y), K(21).xy, at.color.z);
        let flame = MClamp<2>((K(22).xy - noise) * (K(23).xy - still.x) * moves + at.uv0).x;
        let left = still.y * (flame - K(34).x);
        if (left < 0.001)
            discard;

        let tip = lerp(K(1).x, K(2).x, saturate(Power(at.uv1.x, K(3).x) * K(4).x));
        let heat = saturate((flame - K(7).x) * tip * still.y *
                            saturate(noise + K(5).x + Power(still.y, K(6).x)));
        let edge = Curve<0>(at.Facing(K(8).xyz), 0.83333).xyz;
        let mask = still.y * at.color.w * smoothstep(K(0).y, K(0).x, left);
        o.color = edge * K(9).xyz * (Curve<0>(heat, 0.16667).xyz + kDice * Curve<0>(heat, 0.5).xyz);
        o.opacity = saturate((K(31).x + at.pos.z) / K(32).x) * saturate(mask * K(27).x * K(28).x * K(24).x);
    }
}

// ---- Ashe --------------------------------------------------------------------------

// How hot her rifle is: noise over a mask, which cuts it.
float AsheHeat(float noise, float mask, float share)
{
    return saturate((noise * share + mask) * mask);
}

void DrawAsheHeat(float heat, float3 color, inout OwDrawn o)
{
    o.color = max(color + color * heat, 0.0);
    o.through = float3(1.0, 1.0, 1.0) * (1.0 - heat);
}

// @program 061091acd211dff8
struct OwAsheRifleHeat : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let heat = AsheHeat(M<2>(at.Moved(at.uv0, 1, 2) + K(0).xy).x, M<3>(at.uv0).x, K(4).x);
        DrawAsheHeat(heat, (heat - K(0).x) * K(3).xyz + K(0).xyz, o);
    }
}

// @program 0610dbafe948a806
struct OwAsheRifleHeatTinted : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let heat = AsheHeat(M<2>(at.Moved(at.uv0, 1, 2) + K(0).xy).x, M<3>(at.uv0).x, K(5).x);
        DrawAsheHeat(heat, (heat - K(0).x) * K(3).xyz + K(4).xyz, o);
    }
}

// @program 0610cf51610c430f
struct OwAsheRifleHeatByCurve : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.80885, 0.73611, 0.73887);
        let heat = AsheHeat(M<3>(at.Moved(at.uv0, 1, 2) + K(0).xy).x, M<4>(at.uv0).x, K(3).x);
        DrawAsheHeat(heat, Curve<0>(heat, 0.25).xyz + Curve<0>(heat, 0.75).xyz * kDice, o);
    }
}

// @program 0610d150903bda41
struct OwAsheRifleStream : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = Curve<0>(M<1>(K(0).xy * at.uv0 + at.time * K(1).xy).x, 0.5).xyz;
        o.opacity = K(0).x;
    }
}

// Her dynamite: a burning line that runs down the fuse.
// @program 06108de6c3c9de27
struct OwAsheFuseLine : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let burned = Live(0);
        let line = MClamp<1>(at.Moved(at.uv0, 3, 4) + float2(K(2).x * burned, K(1).x)).x;
        o.color = (lerp((line - K(1).x) * K(5).xyz, (line - K(3).x) * K(1).yzw, Live(1)) + K(3).xyz) *
                  Curve<0>(abs(K(0).x - burned), 0.5).x;
        o.opacity = line * line;
    }
}

// Lights on her festival dress: they beat, and a spot of light goes from one to the next.
// @program 0610bfe70a0dec54
struct OwAsheFestivalLights : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let beat = fmod(at.time, K(0).x) - K(0).y;
        let bright = Curve<0>(K(0).z * beat, 0.75).xy;
        let scale = Curve<0>(K(0).z * beat, 0.25).xy;
        let offset = Curve<0>(K(0).w * beat, 0.25).zw;
        let spot = MClamp<2>(offset + scale * at.uv1).x;
        let lamps = M<1>(at.uv0).xy;
        let color = lerp(lamps.y * K(2).xyz + lamps.x * K(1).xyz, lamps.y * K(4).xyz + lamps.x * K(3).xyz,
                         bright.y);
        o.color = bright.x * spot * K(5).xyz * color * saturate(Power(at.Facing(K(6).xyz), K(7).xyz));
    }
}

// Her void body: a noise that flows where a map says, once and again half a turn later,
// so that no jump is seen where one of them starts over, and light toward the edge.
// @program 0610c013fcb6af18
struct OwAsheVoid : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float kDice = 0.052037;
        let uv = at.Sets(K(5).x, K(4).x, K(3).y);
        let edge = Curve<0>(at.Facing(K(28).xyz), 0.25).z;
        let flow = edge * MClamp<3>(uv + K(15).xy).xy;
        let first = M<1>(flow * fmod(K(18).xy * at.time, K(19).xy) * K(20).xy +
                         (uv + K(16).xy * at.time) * K(17).xy).x;
        let second = M<1>(flow * fmod(K(12).xy * at.time + K(13).xy, K(14).xy) * K(11).xy +
                          (uv + K(9).xy * at.time) * K(10).xy).x;
        let turn = abs(fmod(K(21).x * at.time, K(22).x) * K(23).x - K(24).x);

        let life = Curve<0>(0.0, 0.25);
        let bend = (life.x + life.y * kDice) * M<4>(at.Moved(uv, 0, 1)).x *
                   (Power(K(4).xyz - at.Facing(K(5).xyz), K(6).xyz).xy + K(8).xy);
        let streams = M<2>(bend + at.Moved(uv, 2, 3)).x;
        let level = lerp(first, second, turn) * lerp(K(25).x, streams * K(26).x, K(27).x);
        let inner = saturate((edge - K(35).xyz) / max(K(36).xyz - K(37).xyz, K(38).xyz));
        o.color = Curve<0>(level, 0.75).xyz * Power((K(39).xyz - K(40).xyz) * inner + K(41).xyz, K(42).xyz) +
                  Power(K(43).xyz - at.Facing(K(44).xyz), K(45).xyz) * K(47).xyz * K(48).xyz;
        o.reflectance = K(5).x;
        o.gloss = K(13).x;
        o.glow = K(33).x * K(34).x * Power(K(29).x - at.Facing(K(30).xyz), K(31).x);
    }
}

// ---- Baptiste ----------------------------------------------------------------------

// The screen on his launcher: how many shots are left, what else is loaded, and a cross
// while it heals.
struct BaptisteScreen
{
    float2 frame;
    float shots;
    float cross;
    float round; // Added to what is rounded down: what is whole is seen, or all.

    [ForceInline]
    float Shown(float x)
    {
        return saturate(floor(x) + round);
    }

    [ForceInline]
    float3 Shown(float3 x)
    {
        return saturate(floor(x) + round);
    }

    float3 ShotsColor()
    {
        return Curve<0>(Shown(Live(0) / K(11).x) * shots, 0.625).xyz * Curve<0>(Live(0) / K(12).x, 0.875).xyz;
    }

    float3 Color(float3 screen)
    {
        return lerp(screen, Curve<0>(Live(1), 0.125).xyz, cross);
    }
}

BaptisteScreen ReadBaptisteScreen(OwAt at)
{
    BaptisteScreen s;
    let uv = K(7).xy * at.uv0;
    s.frame = M<3>(float2(Turned(uv.x), uv.y)).xy;
    s.shots = MClamp<2>((at.uv1 - K(8).xy) / K(9).xy + K(10).xy).x;
    let moving = MBorder<1>((at.uv0 - K(4).xy) / K(5).xy + K(3).xy * Live(1) + K(6).xy).x;
    let still = MBorder<1>((at.uv0 - K(0).xy) / K(1).xy + K(2).xy).x;
    s.cross = ceil(pow(moving, 2.2) * pow(still, 2.2));
    s.round = Curve<0>(0.0, 0.125).w;
    return s;
}

// @program 0610c2760c53f920
struct OwBaptisteLauncher : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let s = ReadBaptisteScreen(at);
        let loaded = Curve<0>(Live(1), 0.375).xyz * s.frame.y * s.Shown((K(18).xyz - Live(1)) * K(19).xyz);
        o.color = s.Color(loaded + (s.frame.x - K(3).x) * K(13).xyz + s.ShotsColor() + K(14).xyz);
        o.opacity = saturate(s.cross + s.Shown(Live(0) / K(15).x) * s.shots + s.frame.x +
                             s.frame.y * s.Shown((K(16).x - Live(1)) * K(17).x));
    }
}

// @program 061095f191f10ad8
struct OwBaptisteLauncherPlain : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let s = ReadBaptisteScreen(at);
        let loaded = Curve<0>(Live(1), 0.375).xyz * s.frame.y * s.Shown((K(17).xyz - Live(1)) * K(18).xyz);
        o.color = s.Color(loaded + s.ShotsColor() + s.frame.x * K(16).xyz);
        o.opacity = saturate(s.cross + s.Shown((K(14).x - Live(1)) * K(15).x) * s.frame.y +
                             s.Shown(Live(0) / K(13).x) * s.shots + s.frame.x);
    }
}

// @program 0610c41fe00b801f
struct OwBaptisteFunky : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float2 kDrift = float2(0.072064, 0.281812);
        static const float kBends = 0.61733;
        let uv = at.Sets(K(0).x, K(6).y, K(6).x);
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.16667);
        let drift = Curve<0>(0.0, 0.5);
        let life = Curve<0>(0.0, 0.16667);
        let bend = (life.y + life.z * kBends) * (M<1>(at.Moved(uv, 1, 2)).x - K(5).xy);
        let noise = M<2>((uv + (drift.xy + drift.zw * kDrift) * at.time) * K(7).xy).x *
                    M<3>(bend + at.Moved(uv, 3, 4)).x;
        o.color = Curve<0>(edge.w * noise * K(8).x, 0.83333).xyz;
        o.reflectance = K(0).x;
        o.gloss = K(0).x;
        o.glow = edge.x * K(9).x;
    }
}

// ---- Bastion, Brigitte, Cassidy ------------------------------------------------------

// Slime, on Bastion and on Mercy's staff.
// @program 0610aae8597ff28c
struct OwToxicSlime : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(0).z, K(0).w);
        let bend = (M<1>(at.Moved(uv, 2, 3)).x - K(6).xy) * K(7).xy;
        let noise = M<3>(bend + at.Moved(uv, 4, 5)).x * M<2>(at.Moved(uv, 8, 9)).x;
        let facing = at.Facing(K(1).xyz);
        o.color = Curve<0>(noise * Curve<0>(facing, 0.5).x * K(10).x, 0.5).yzw;
        o.reflectance = K(12).y;
        o.gloss = K(12).x;
        o.glow = ((saturate(facing) - K(0).x) * K(0).y + K(0).z) * K(11).x;
    }
}

// Brigitte's shield: hexagons that flash one after another, a scan line, cracks where it
// is hit, seams where it meets the scene, and a hole that opens in it. The same steps say
// how bright it is and how much there is of it, each from rows of its own.
struct BrigitteShield
{
    float edge;
    float flashEdge;
    float mask;
    float grain;
    float cells;
    float cracks;
    float along; // Where the flashes are,
    float scan;  // and the scan line.
    float opened;

    static float Wave(float x, int row)
    {
        return sin(x * K(row).x - K(row + 1).x) * K(row + 2).x + K(row + 3).x;
    }

    static float Seam(OwAt at, int row)
    {
        return K(row).x - saturate(at.behind - K(row + 1).x);
    }

    float Level(OwAt at, int row)
    {
        let line = Power(Wave(scan, row + 15), K(row + 19).x) * cells * K(row + 20).x;
        let seams = Seam(at, row + 21) * Seam(at, row + 23) * Seam(at, row + 25) * Seam(at, row + 27) *
                    K(row + 29).x;
        let blinks = abs(abs(sin(K(row + 40).x * at.time)) - grain) + K(row + 41).x;
        let hexagons = Wave(along, row + 31) * abs(K(row + 30).x - cells) * Wave(along, row + 35) +
                       K(row + 39).x;
        let hurt = saturate(opened + K(row + 44).x - K(row + 45).x) * K(row + 46).x;
        return edge + mask + cracks + line + seams + blinks * hexagons * flashEdge * K(row + 42).x +
               lerp(K(row + 43).x, hurt, Curve<0>(Live(0), 0.25).x);
    }
}

// @program 0610def953c41f9a
struct OwBrigitteShield : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stretch = float2(Live(4), Live(5));
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.25);
        let still = lerp(at.uv1, at.uv0, K(10).xy) * K(11).xy;
        let stretched = lerp(at.uv1, at.uv0, K(12).xy) * K(13).xy * stretch;
        let cracks = M<1>(lerp(still, stretched, K(14).xy) + K(9).xy).xy;
        let scan = (at.time + K(6).xy) * K(5).xy + abs(lerp(at.uv1, at.uv0, K(7).xy) + K(8).xy);

        // How far the hole has come here.
        let off = length(K(58).xy * at.uv0 - K(17).xy);
        float hole = K(7).x;
        if (K(59).x - off * K(60).x / K(61).x > K(0).x)
            hole = K(48).x / Power(K(49).x, K(53).x * K(57).x * (K(50).x - off * K(51).x / K(52).x) *
                                                (K(54).x - off * K(55).x / K(56).x));
        BrigitteShield s;
        s.opened = hole - Curve<0>(Live(7), 0.25).w;
        s.edge = edge.y;
        s.flashEdge = edge.z;
        s.mask = M<4>(at.uv0).x;
        s.grain = M<3>(stretch * at.uv0 * K(1).xy).x;
        s.cells = MMirror<2>(stretch * at.uv0 * K(3).xy * K(4).xy).x;
        s.cracks = cracks.x * Live(1) * saturate(cracks.y + Live(2));
        s.along = K(2).x * at.time + at.uv1.x;
        s.scan = scan.x + scan.y;
        if (s.opened - K(96).x + 0.001 > 0.0)
            discard;
        o.color = lerp(K(47).xyz, Curve<0>(s.Level(at, 0), 0.75).xyz, Live(6));
        o.opacity = s.Level(at, 47) * K(94).x;
    }
}

// On the guns of Cassidy, Sombra, Roadhog and Reaper: streams in a mask that moves.
// @program 0610c8b38197811f
struct OwGunStreams : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let streams = M<2>(at.Moved(at.uv0, 2, 3) + K(1).xy).x;
        let mask = MClamp<1>(at.Moved(at.uv0, 5, 6) + K(4).xy).x;
        o.color = (streams * K(8).xyz + mask) * mask * Curve<0>(at.Facing(K(0).xyz), 0.5).x * K(7).xyz *
                  K(9).xyz;
    }
}
