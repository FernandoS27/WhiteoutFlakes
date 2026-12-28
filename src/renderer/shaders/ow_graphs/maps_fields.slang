// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: fields and energy on the maps, drawn over what is
// behind: barriers of flashing cells, streams of noise in a curve's colours.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.gear_light;

// ---- Barriers -------------------------------------------------------------------------------
//
// Hexagons, each as bright in their map as it is late to flash. A line sweeps over them,
// the barrier is brighter toward its edge and has a seam where it meets the scene. The
// colour and the opacity are the same sum with other numbers.

// From 1 to 0 and back, by @p pace, each cell of @p grain at another time.
float Flash(OwAt at, float pace, float grain)
{
    return abs(abs(sin(pace * at.time)) - grain);
}

// Rows: @p which cells the line passes over; from @p from on what they have without it,
// the pace, what a flash has at least, and how much all of it is.
float FieldCells(OwAt at, float grain, float cells, float sweep, float edge, int which, int from)
{
    return (abs(K(which).x - cells) * sweep + K(from).x) *
           (Flash(at, K(from + 1).x, grain) + K(from + 2).x) * edge * K(from + 3).x;
}

// @program 0610fbf8ee7be257
struct OwFieldMachine : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let grain = M<3>(K(2).xy * at.uv0).x;
        let edge = Curve<0>(at.Facing(K(1).xyz), 0.16667);
        let cells = MMirror<1>(K(4).xy * at.uv0 * K(5).xy).x;
        let sweep = MMirror<2>(K(3).xy * at.time + at.uv1).x;
        let stream = M<5>(at.Moved(at.uv1, 7, 8) + K(6).xy).x * cells;
        let still = edge.x + Curve<0>(at.behind - K(0).x, 0.16667).y + M<4>(at.uv0).x;
        let level = FieldCells(at, grain, cells, sweep, edge.z, 10, 11) + stream * K(9).x + still;
        o.color = lerp(Curve<0>(level, 0.83333).xyz, Curve<0>(level, 0.5).xyz, Live(0));
        o.opacity = (FieldCells(at, grain, cells, sweep, edge.z, 16, 17) + stream * K(15).x + still) *
                    K(21).x;
    }
}

// @program 06108ec0302b9830
struct OwFieldSphere : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<0>(at.Facing(K(3).xyz), 0.5);
        let grain = M<4>(K(4).xy * at.uv0).x;
        let cells = MMirror<2>(K(6).xy * at.uv0).x;
        let sweep = MMirror<3>(K(5).xy * at.time + at.uv1).x * K(12).x;
        let stream = MMirror<1>(at.Moved(at.uv1, 8, 9) + K(7).xy).x * cells;
        let seam = Curve<0>(at.behind - K(2).x, 0.5).y;
        let mask = M<5>(K(1).xy * at.uv1 + K(0).xy).x;
        let level = FieldCells(at, grain, cells, sweep, edge.z, 11, 13) + stream * K(10).x + seam;
        o.color = K(18).xyz;
        o.opacity = (edge.x + level * mask) * K(17).x;
    }
}

// It goes up or down behind a front.
// @program 0610c8cc4e0beb92
struct OwFieldRising : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let edge = Curve<0>(at.Facing(K(4).xyz), 0.16667);
        let sweep = MMirror<2>(K(6).xy * at.time + at.uv0).x;
        let cells = MMirror<1>(K(7).xy * at.uv0 * K(8).xy).x;
        let grain = M<3>(K(5).xy * at.uv0).x;
        let stream = M<6>(at.Moved(at.uv0, 10, 11) + K(9).xy).x * cells;
        let light = M<4>(at.uv0).x;
        let both = M<4>(K(2).xy * at.time + at.uv0).x + light;
        let still = edge.x + Curve<0>(at.behind - K(3).x, 0.16667).y;
        let level = FieldCells(at, grain, cells, sweep, edge.z, 13, 14) + stream * K(12).x + still +
                    lerp(light * K(18).x, both, K(19).x);
        let share = FieldCells(at, grain, cells, sweep, edge.z, 21, 22) + stream * K(20).x + still +
                    lerp(light * K(26).x, both, K(27).x);
        let foot = smoothstep(0.0, 1.0, (at.uv0.y - K(1).y) / (K(1).x - K(1).y)) +
                   MMirror<5>(K(0).xy * at.uv0).x;
        let risen = at.uv0.y >= K(29).x - K(30).x * at.time ? foot * K(28).x : 0.0;
        o.color = lerp(Curve<0>(level, 0.83333).xyz, Curve<0>(level, 0.5).xyz, Live(0));
        o.opacity = share * risen;
    }
}

// A panel the game puts where it wants of its picture, Live(2) to Live(5), and which has
// lived for Live(6): it opens from its middle, and its cells flash two ways.
// @program 0610fb97ecdda4c5
struct OwFieldPanel : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;

    // What a sum is made of: the cells, two maps they flash by, a noise, how much of the
    // second flash is seen, and what is there without them.
    struct Parts
    {
        float cells;
        float first;
        float second;
        float noise;
        float edge;
        float still;

        float Sum(int row)
        {
            let age = Live(6);
            let up = abs(first - abs(sin(K(row + 1).x * age))) * K(row + 2).x + K(row + 3).x;
            let down = abs(second - abs(sin(K(row + 4).x * age))) * edge * K(row + 5).x;
            return noise * K(row + 6).x + still + (up - down) * abs(K(row).x - cells);
        }
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let age = Live(6);
        let uv = float2(Live(2), Live(3)) * at.uv0 + float2(Live(4), Live(5));
        let grown = clamp(age, K(8).x, K(0).y) - K(8).x;
        let size = Curve<0>(grown * K(0).z, 0.83333).xy;
        let shape = MClamp<1>(K(14).xy * age + (uv - K(12).xy) / size + K(11).xy + K(13).xy).x;

        Parts parts;
        parts.cells = MMirror<3>((uv + K(27).xy * age) * K(28).xy + K(26).xy).x;
        parts.first = M<4>((uv + K(24).xy * age) * K(25).xy + K(23).xy).x;
        parts.second = M<5>((uv + K(21).xy * age) * K(22).xy + K(20).xy).x;
        parts.noise = M<6>((uv + K(17).xy * age) * K(18).xy + K(16).xy).x;
        parts.edge = Curve<0>(at.Facing(K(19).xyz), 0.83333).w;
        parts.still = Curve<0>(grown * K(0).w, 0.5).w * shape + Curve<0>(at.behind - K(15).x, 0.83333).z;

        let mask = M<2>((uv + K(9).xy * age) * K(10).xy + K(8).xy).x;
        if (shape * mask * parts.Sum(40) < 0.001)
            discard;
        let level = parts.Sum(1);
        let pulse = lerp(saturate(abs(sin(K(36).x * age)) + K(37).x), K(38).x, K(0).x <= Live(0) ? 1.0 : 0.0);
        o.color = lerp(Curve<0>(level, 0.5).xyz, Curve<0>(level, 0.16667).yzw, Live(1));
        o.opacity = parts.Sum(29) * mask * Curve<0>(Live(0), 0.16667).x * pulse;
    }
}

// A ball of cells in the light around it. Waves run up and down it, a stream goes around
// it, and bands lie across it. The game knows where it is and which way it is turned: ours
// stands where its model does.
// @program 0610addad7a8c877
struct OwFieldBall : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;

    // Bands across it, on the stream around it.
    static float Bands(float up, float2 stream, int row)
    {
        return (K(row).x -
                (sin(up * K(row + 1).x * K(row + 2).x - K(row + 3).x) * K(row + 4).x + K(row + 5).x)) *
               saturate(stream.y + Live(3)) * stream.x * Live(2);
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = M<4>(at.uv0).xy;
        let place = at.place;
        let turn = atan2(place.x, place.z);
        let up = place.y;
        let stretch = float2(Live(0), Live(1)) * at.uv0;
        let stream = M<1>(float2(turn * K(17).x + K(18).x, up) * K(19).xy).xy;
        let cells = MMirror<2>(stretch * K(7).xy * K(8).xy).x;
        let grain = M<3>(stretch * K(3).xy).x;
        let edge = Curve<0>(at.Facing(K(2).xyz), 0.125);
        let seam = Curve<0>(at.behind - K(1).x, 0.125).y;

        // Along these two the waves run.
        let along = abs(up) * K(5).y * K(6).y + K(4).y * at.time;
        let around = K(15).x * at.time + Wave(turn * K(9).x + K(10).x, 11) * K(16).x + abs(up) * K(16).y +
                     K(15).y * at.time;

        let waves = abs(K(32).x - cells) * K(49).x * Wave(along, 33) * Wave(along, 37) * Wave(along, 41) *
                    Wave(along, 45);
        let flash = (waves + K(50).x) * (Flash(at, K(51).x, grain) + K(52).x) * edge.z;
        let level = (cells * K(31).x * Power(Wave(around, 26), K(30).x) + flash) * Power(mask.x, K(53).x) +
                    mask.y * K(54).x + Power(K(55).x - mask.x, K(56).x) * K(57).x + Bands(up, stream, 20) +
                    seam;
        o.color = lerp(Curve<0>(level, 0.625).xyz, Curve<0>(level, 0.375).xyz, Live(6)) +
                  Curve<0>(Live(5), 0.875).xyz * at.Around() * K(58).xyz;

        // The same with numbers of its own for how much there is, or its rim alone, which
        // is the wider the farther it is.
        let wavesToo = abs(K(71).x - cells) * K(88).x * Wave(along, 72) * Wave(along, 76) * Wave(along, 80) *
                       Wave(along, 84);
        let flashToo = (wavesToo + K(89).x) * (Flash(at, K(90).x, grain) + K(91).x) * edge.z;
        let share = (cells * K(70).x * Power(Wave(around, 65), K(69).x) + flashToo) * Power(mask.x, K(92).x) +
                    mask.y * K(93).x + Power(K(94).x - mask.x, K(95).x) * K(96).x + Bands(up, stream, 59) +
                    seam + edge.x;
        let far = smoothstep(0.0, 1.0, (length(at.pos) - K(0).y) / (K(0).x - K(0).y));
        let rim = Power(K(97).x - mask.x, K(98).x) * K(99).x +
                  (far * K(107).x + K(108).x) * mask.y *
                  lerp(K(100).x, K(101).x, Power(Wave(around, 102), K(106).x));
        o.opacity = max(share, rim);
    }
}

// ---- Noise in a curve's colours ----------------------------------------------------------------

// A gyroscope's rings.
// @program 0610a1f97ff0865d
struct OwGyroscope : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    // What the game's dice come to.
    static const float3 kMore = float3(0.28894, 0.077442, 0.83009);
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<4>(at.Moved(at.uv0, 5, 4))).xy;
        let level = M<2>(stir * K(3).xy + at.Moved(at.uv0, 2, 1)).x *
                    M<1>(stir * K(8).xy + at.Moved(at.uv0, 7, 6)).x * M<3>(K(0).xy * at.uv0).x * K(9).x;
        o.color = kMore * Curve<0>(level, 0.75).xyz + Curve<0>(level, 0.25).xyz;
    }
}

// Brighter, or darker, toward the edge, and gone where it meets the scene.
// @program 0610c0403b3333d7
struct OwGyroscopeSoft : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static const float3 kMore = float3(0.59773, 0.80624, 0.19632);
    static void Read(OwAt at, inout OwDrawn o)
    {
        let stir = Bump(M<1>(at.Moved(at.uv0, 5, 4))).xy;
        let noise = M<2>(at.Moved(at.uv0, 7, 6) + stir * K(8).xy).x *
                    M<3>(stir * K(3).xy + at.Moved(at.uv0, 2, 1)).x * M<4>(K(0).xy * at.uv0).x;
        let faced = Power(saturate(at.Facing(K(10).xyz)) + K(9).x, K(11).x);
        let level = faced * noise * at.Soft(K(0).x) * K(12).x;
        o.color = Curve<0>(level, 0.25).xyz + kMore * Curve<0>(level, 0.75).xyz;
    }
}

// A sheet of pictures in steps: from one to the next along, and at a pace of its own down.
// @program 0610c392b2faecb4
struct OwSteppedSheet : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static const float3 kMore = float3(0.28894, 0.077442, 0.83009);
    static void Read(OwAt at, inout OwDrawn o)
    {
        let across = ceil(at.time * K(6).x * K(7).x * K(8).x) / K(9).x + K(5).x;
        let down = ceil(at.time * K(1).x * K(2).x * K(3).x) / K(4).x;
        let picture = pow(max(M<2>(K(10).xy * at.uv0 + float2(across, down)).x, 0.0), 2.2);
        let level = picture * pow(max(M<1>(at.uv0).x, 0.0), 2.2);
        o.color = Curve<0>(level, 0.25).xyz + kMore * Curve<0>(level, 0.75).xyz;
        o.opacity = smoothstep(0.0, 1.0, (picture - K(0).y) / (K(0).x - K(0).y)) * K(11).x;
    }
}

// @program 0610b8066e5987dd
struct OwCurvedStream : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let faced = Curve<0>(Curve<0>(at.Facing(K(0).xyz), 0.25).x, 0.25).y;
        let level = MClampV<2>(at.time * K(2).xy + K(1).xy * at.uv0).x *
                    M<1>(at.time * K(4).xy + K(3).xy * at.uv0).x * faced;
        o.color = Curve<0>(level, 0.75).xyz;
        o.opacity = level;
    }
}

// A ring in space, and a desk: a light that jumps around and one that streams, seen in a
// stream of noise that jumps as well. @p every is the pace all of it flickers at.
float3 OrbitLight(OwAt at, float every)
{
    // What the game's dice come to.
    static const float2 kMore = float2(0.64457, 0.36385);
    let jump = K(5).xy * (fmod(K(4).x * at.time, K(0).x) - K(1).x) + K(5).zw;
    let light = M<2>(K(6).xy * at.uv0 + jump).x + M<3>(at.Moved(at.uv0, 3, 2)).x;
    let turn = fmod(at.time / every, K(0).x);
    let stir = Bump(M<1>(at.Moved(at.uv0, 9, 8))).xy * Curve<0>(turn, 0.5).x;
    let shaken = Curve<0>(fmod(K(7).x * at.time, K(0).x), 0.16667);
    let noise = M<5>(at.Moved(at.uv0, 11, 10) + stir + (kMore * shaken.zw + shaken.xy) * K(12).xy).x;
    return light * Curve<0>(noise, 0.5).yzw * Curve<0>(turn, 0.83333).x *
           M<4>(at.Moved(at.uv0, 1, 0) + stir).x;
}

// @program 06108c9b816d728b 0610cf696f853723
struct OwOrbitRing : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = OrbitLight(at, K(6).y);
    }
}

// @program 06109eb8af2ce4a4
struct OwOrbitDesk : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = OrbitLight(at, K(13).x);
    }
}

// Light in a glass: two noises, each of a size by the dice.
// @program 0610ce51387ceba6
struct OwGlassLight : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let size = Curve<0>(0.0, 0.125);
        let sizeToo = Curve<0>(0.0, 0.375);
        let bend = M<2>((K(1).xy * at.time * K(2).xy + at.uv0) * K(3).xy + K(0).xy).x - K(4).xy;
        let bendToo = M<5>((K(10).xy * at.time * K(11).xy + at.uv0) * K(12).xy + K(9).xy).x - K(13).xy;
        let first = M<3>(bend * K(5).xy + K(6).xy +
                         (K(7).xy * at.time * K(8).xy + at.uv0) *
                         (size.xy + size.zw * float2(0.64457, 0.36385))).x;
        let second = M<1>(bendToo * K(14).xy + K(15).xy +
                          (K(16).xy * at.time * K(17).xy + at.uv0) *
                          (sizeToo.xy + sizeToo.zw * float2(0.79663, 0.009302))).x;
        let tint = Curve<0>(0.0, 0.625).xyz + Curve<0>(0.0, 0.875).xyz * float3(0.75376, 0.27506, 0.59054);
        o.color = (first + second) * tint * MClamp<4>(at.uv0).x;
    }
}

// A tube of plasma: noise bends noise, cut by a mask.
// @program 0610c36c627d2602
struct OwPlasmaTube : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let life = Curve<0>(0.0, 0.5).xy;
        let mask = MBorder<5>(Curve<0>(0.0, 0.16667).xy + K(0).xy * at.uv0).x;
        let size = Curve<0>(at.time, 0.16667).zw;
        let bend = (M<1>(at.Moved(at.uv0, 4, 5) + K(3).xy).x - K(6).xy) * K(7).xy;
        let bent = bend + K(8).xy + size * (K(9).xy * at.time + at.uv0);
        let wide = M<4>(size * (K(2).xy * at.time + at.uv0) + K(1).xy).x;
        let noise = wide * MBorderV<3>(bent).x + MBorderV<2>(bent).x * K(10).x;
        let level = life.x * (mask * noise - life.y);
        o.color = Curve<0>(level, 0.83333).xyz;
        o.opacity = level;
    }
}

// @program 0610cc3c816a7a0a
struct OwPlasmaTubeDiced : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    // Dice that fall toward their ends: 1 - 2 a a of one that fell high, 2 a a of the other.
    static const float2 kMore = float2(0.82402, 0.48157);
    static void Read(OwAt at, inout OwDrawn o)
    {
        let pace = Curve<0>(at.time, 0.5);
        let streamed = (pace.xy + pace.zw * kMore) * at.time + at.uv0;
        let bend = (M<6>(at.Moved(at.uv0, 4, 5) + K(3).xy).x - K(6).xy) * K(7).xy;
        let bent = bend + K(8).xy + streamed * K(9).xy;
        let noise = MBorderV<4>(bent).x;
        let life = Curve<0>(0.0, 0.16667).xyz;
        let mask = MBorder<2>(life.xy + K(0).xy * at.uv0).x * M<1>(streamed * K(2).xy + K(1).xy).x *
                   M<3>(at.uv0).x;
        o.color = Curve<0>(noise * noise * K(10).x + MBorderV<5>(bent).x * K(11).x, 0.83333).xyz;
        o.opacity = life.z * mask * noise * K(12).x;
    }
}

// Four shards of light, each a shape with a noise in it, that a bump map sways as much as
// the game says.
// @program 0610bffd0856fd1f
struct OwLightShards : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static const float3 kMore = float3(0.28569, 0.11201, 0.19938);

    // Where a shard is: rows @p row on how it sways, where it lies, its middle, its size
    // and where that is in its map.
    static float2 Shard(OwAt at, float2 sway, int row)
    {
        return (K(row + 1).xy + at.uv0 + sway * K(row).xy - K(row + 2).xy) / K(row + 3).xy + K(row + 4).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let sway = Bump(M<4>(at.time * K(56).xy + K(55).xy * at.uv0)).xy * Live(3);
        let first = MBorder<3>(Shard(at, sway, 0)).x *
                    MBorderV<2>(at.time * K(11).xy + Shard(at, sway, 5) * K(10).xy).x;
        let second = MBorder<3>(Shard(at, sway, 12)).x *
                     MBorderV<2>(at.time * K(23).xy + Shard(at, sway, 17) * K(22).xy).x;
        let third = MBorder<3>(Shard(at, sway, 24)).x *
                    MBorderV<2>(at.time * K(35).xy + Shard(at, sway, 29) * K(34).xy).x;
        let fourth = MBorder<3>(Shard(at, sway, 36)).x *
                     (MBorderV<1>(at.time * K(47).xy + Shard(at, sway, 41) * K(46).xy).x +
                      MBorderV<2>(at.time * K(54).xy + Shard(at, sway, 48) * K(53).xy).x);
        let ground = M<6>(sway * K(57).xy + at.uv0).x * M<5>(K(58).xy * at.uv0 + at.time * K(59).xy).x;
        let level = at.Facing(K(61).xyz) * saturate((first + second + third) * K(60).x + fourth + ground);
        let still = lerp(Curve<0>(level, 0.875).xyz, Curve<0>(level, 0.625).xyz,
                         K(62).xyz - Power(K(63).xyz - Live(0), K(64).xyz));
        o.color = lerp(still, kMore * Curve<0>(level, 0.375).xyz + Curve<0>(level, 0.125).xyz, Live(1)) *
                  Live(5);
    }
}

// ---- Beams ------------------------------------------------------------------------------------

// Dust in a beam, which is gone near the eye and far from it.
// @program 0610ce654e5712cf
struct OwDustBeam : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let dust = M<2>(at.time * K(2).xy + K(1).xy * at.uv0).x *
                   M<1>(at.time * K(4).xy + K(3).xy * at.uv0).x;
        let near = saturate(K(6).x * at.pos.z);
        let far = saturate(K(7).x - K(8).x - K(9).x * at.pos.z);
        o.color = K(10).xyz;
        o.opacity = Curve<0>(at.Facing(K(0).xyz), 0.5).x * dust * at.color.w * near * far;
    }
}

// What is behind it goes through a tint, which the game turns on by a number we do not
// have. Where that is 0 it leaves all as it is.
// @program 061084c9d7d56488
struct OwTintedColumn : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = float3(1.0, 1.0, 1.0);
        o.opacity = 0.0;
    }
}

// ---- A wall of panels ------------------------------------------------------------------------

// One panel of a wall nine wide and three high. The game says where in it this one is,
// Live(11) and Live(12); which of its sides, Live(4) to Live(7), and corners, Live(0) to
// Live(3), have another beside them; that it is picked, Live(14); and how far it has come,
// Live(16). The program has rows past the last a graph can ask for: they say what it has
// already said two times more, and then the numbers kept here.
// @program 0610f97e96175c37
struct OwJoinedPanel : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static const float3 kTint = float3(0.783145, 1.104023, 2.0);
    static const float3 kOtherTint = float3(2.0, 1.220991, 1.220991);
    static const float kBright = 3.0;
    static const float kBrightPicked = 50.0;
    static const float kFrameOpacity = 0.025;
    static const float kOpacity = 0.375;

    static void Read(OwAt at, inout OwDrawn o)
    {
        let shown = smoothstep(K(1).x, K(0).x, Power(Live(16), K(29).x));
        let hot = Live(15) * Live(16);

        // Its frame, by side: above, below, to the left, to the right. Alone it is rounded.
        let packed = M<1>(at.uv0);
        let past = at.uv0 > K(1).x;
        let sides = select(bool4(!past.y, past.y, !past.x, past.x), float4(1.0, 1.0, 1.0, 1.0),
                           float4(0.0, 0.0, 0.0, 0.0));
        let joined = float4(Live(7), Live(6), Live(5), Live(4));
        let open = any(sides > joined);
        let twoOpen = Ge(dot(sides, 1.0 - joined).xxxx, K(100)).x;
        let corners = float4(sides.w * sides.x, sides.w * sides.y, sides.z * sides.y, sides.z * sides.x);
        let corner = any(corners > float4(Live(0), Live(1), Live(2), Live(3))) ? 1.0 : 0.0;
        let lines = M<4>(at.uv0) * joined;
        let line = max(max(lines.x, lines.y), max(lines.z, lines.w)) *
                   saturate(saturate(packed.y - corner + K(99).x) + twoOpen);
        let away = pow(1.9 * abs(at.uv0 - 0.5), 5.0777);
        let rounded = smoothstep(K(1).x, K(0).x, pow(away.x + away.y, 0.19694));
        let frame = shown * lerp(open ? line : Power(rounded, K(98).x), packed.z, Live(14));

        // The wall's own picture, its waves, and a grid that lights up in turn.
        let wall = (at.uv0 - float2(Live(11), Live(12)) + K(30).xy) / K(31).xy;
        let noise = M<5>(wall * K(32).xy).x;
        let breath = lerp(K(55).x, K(56).x, Wave(noise + at.time * K(57).x, 58));
        let along = wall.x + K(26).x * at.time;
        let grown = Wave((K(34).x + Live(16)) / K(35).x, 36) * K(40).x;
        let glow = MBorder<2>((K(33).xy + at.uv0) / grown + K(41).xy);
        let turn = abs(abs(sin(K(93).x * at.time)) - frac((Live(11) + Live(12)) / K(25).x) * glow.x) +
                   K(94).x;
        let waves = abs(K(76).x - breath * glow.y * shown) * Wave(along, 84) * Wave(along, 88) + K(92).x;
        let grid = turn * glow.x * K(95).x * waves;
        let sweep = Power(Wave(at.time * K(42).x + abs(wall.x * K(45).x), 50), K(54).x);
        let lit = glow.y * K(70).x * shown * breath * (K(69).x + sweep);
        let sign = M<3>(wall * K(47).xy + K(46).xy);
        let picture = sign.x * Live(8) * saturate(sign.y + Live(9));
        let edge = Curve<0>(at.Facing(K(24).xyz), 0.25).w;
        let touch = saturate(saturate(at.behind - K(72).x) * K(73).x * K(75).x *
                             saturate(at.behind - K(74).x));
        let level = frame + grid + lit + picture + edge + K(71).x - touch;

        let calm = lerp(Curve<0>(level, 0.75).xyz, Curve<0>(level, 0.25).xyz, Live(13));
        let bright = lerp(kBright, kBrightPicked, Live(14)) * lerp(kTint, kOtherTint, Live(13));
        o.color = lerp(calm, bright * (1.0 - hot * hot) * level, 1.0 - hot * hot);
        let within = open || 1.0 - rounded >= 0.012 ? 1.0 : 0.0;
        let cut = lerp(within, saturate(twoOpen * packed.z * 10.0) * corner, Live(14));
        o.opacity = cut *
                    saturate(lerp(6.0, 1.0, Live(16) * Live(16)) * kOpacity * level + frame * kFrameOpacity) *
                    ((1.0 - hot) * 19.0 + 1.0);
    }
}
