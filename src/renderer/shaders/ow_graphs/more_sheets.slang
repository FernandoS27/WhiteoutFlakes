// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: more sheets of light and haze on the maps, on planes,
// cables, pipes and strips.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.maps_light_barriers;
import ow_graphs.more_pictures;

// ---- Haze --------------------------------------------------------------------------

// A tint for each thing drawn, by dice within what two curves say.
float3 HazeTint(float3 dice)
{
    return Curve<0>(0.0, 0.25).xyz + Curve<0>(0.0, 0.75).xyz * dice;
}

static const float3 kHazeDice = float3(0.75376, 0.27506, 0.59054);

// It goes near the eye, near the scene behind it, and where it is seen from the side.
void DrawHaze(OwAt at, float mask, inout OwDrawn o)
{
    let noise = M<3>(K(0).xy * at.time + K(1).xy * at.uv0).x;
    let far = smoothstep(K(3).x, K(2).x, length(at.pos));
    o.color = M<2>(at.uv0).xyz * HazeTint(kHazeDice) * K(7).xyz;
    o.opacity = noise * mask * far * at.Soft(K(2).y) * K(4).x *
                saturate(Power(at.Facing(K(5).xyz), K(6).x));
}

// @program 0610ef22518ff158
struct OwHazeOnce : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawHaze(at, MBorder<1>(at.uv0).x, o);
    }
}

// @program 06108b2f9d493d22
struct OwHaze : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawHaze(at, M<1>(at.uv0).x, o);
    }
}

// Its noise is shoved by a bump map, and it is thicker the further away it is.
// @program 0610b1fc8dc7953b
struct OwHazeShoved : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let shove = Bump(M<3>(K(0).xy * at.uv0)).xy * K(3).xy;
        let noise = M<1>(shove + K(1).xy * at.time + at.uv0 + K(2).xy * at.uv0).x;
        let far = min(max(at.pos.z / K(8).x, K(7).x), K(9).x);
        o.color = M<4>(at.uv0).xyz * HazeTint(kHazeDice) * K(11).xyz;
        o.opacity = far * noise * at.Soft(K(4).x) * M<2>(at.uv0).x * K(10).x *
                    saturate(Power(at.Facing(K(5).xyz), K(6).x));
    }
}

// @program 0610c445bdc1ffdc
struct OwHazePlain : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<1>(at.uv0).xyz * HazeTint(float3(0.33226, 0.28826, 0.38272)) * K(2).xyz;
        o.opacity = M<2>(K(0).xy * at.time + at.uv0).x * M<3>(at.uv0).x * K(1).x;
    }
}

// How much there is of it is thrown by a die.
// @program 06109d8d6c45b3ec
struct OwHazeThinned : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float kDice = 0.21279;
        let life = Curve<0>(0.0, 0.5);
        o.color = M<1>(at.uv0).xyz * K(2).xyz * K(3).xyz;
        o.opacity = (life.x + life.y * kDice) * at.Soft(K(1).x) * M<2>(K(0).xy * at.time + at.uv0).x *
                    M<3>(at.uv0).x;
    }
}

// Smoke that moves toward where a map says, in two takes that fade into each other before
// either is torn too far.
// @program 0610e10d8610aab4
struct OwHazeInTakes : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let time = at.time;
        let toward = MClamp<0>(at.uv0).xy - at.uv0;
        let firstStep = K(4).xy * time + K(5).xy + K(8).xy - floor(K(6).xy * time + K(7).xy);
        let secondStep = K(0).xy * time + K(2).xy - floor(K(1).xy * time);
        let first = MClamp<1>(toward * K(9).xy * firstStep + at.uv0);
        let second = MClamp<2>(toward * K(3).xy * secondStep + at.uv0);
        let share = K(10) - abs((K(11) * time - floor(K(12) * time)) * K(13) - K(14));
        let smoke = lerp(first, second, share);
        o.color = smoke.xyz * K(17).xyz * K(18).xyz;
        o.opacity = smoke.w * at.Soft(K(15).x) * at.color.x * K(16).x;
    }
}

// ---- A picture and a noise that scrolls over it --------------------------------------------

float SheetStreams(OwAt at)
{
    return M<2>(at.uv0).x * M<1>(at.Moved(at.uv0, 0, 1)).x;
}

// @program 0610ef325f19da1a
struct OwStreamedPicture : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.uv0).xyz * K(3).xyz * K(4).xyz;
        o.opacity = SheetStreams(at) * K(2).x;
    }
}

// @program 0610f03c0ea8efcd
struct OwStreamedPictureSoft : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.uv0).xyz * K(4).xyz * K(5).xyz;
        o.opacity = SheetStreams(at) * at.Soft(K(2).x) * K(3).x;
    }
}

// @program 0610c78656517c18
struct OwRoundPicture : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<0>(at.uv0);
        o.color = picture.xyz;
        o.opacity = picture.w;
    }
}

// @program 0610a4dd53752695
struct OwPipeStream : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.time * K(1).xy + K(0).xy * at.uv0).xyz * K(2).xyz;
        o.opacity = at.color.w;
    }
}

// A picture that is let in from a band along its ends.
// @program 06108d8075826fa2
struct OwSquareFrame : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let noise = M<0>(at.Moved(at.uv0, 1, 2) + K(0).xy).x;
        let band = MClampV<3>(at.Moved(at.uv0, 4, 5) + K(3).xy).x;
        o.color = MClamp<2>(at.Moved(at.uv0, 7, 8) + K(6).xy).xyz * K(9).xyz;
        o.opacity = MClamp<1>(at.uv1).x * at.Soft(K(10).x) * Live(0) * K(12).x *
                    (band + band * noise * K(11).x);
    }
}

// Something of a stack of maps that the game turns through, in one colour, by its number.
// Ours is the first.
// @p speed is the row of how fast it scrolls; before it is where it is, after it how large
// and in which colour.
void DrawStackedMark(OwAt at, int speed, inout OwDrawn o)
{
    let mark = M<1>(at.Moved(at.uv0, speed, speed + 1) + K(speed - 1).xy).x;
    o.color = mark * K(speed + 2).xyz;
    o.opacity = Curve<0>(0.0, 0.5).x * mark * Live(0);
}

// @program 0610a1c333b2283a 0610c4ad70694573 0610c56cf66eecf0
struct OwStackedMark : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawStackedMark(at, 1, o);
    }
}

// @program 0610ed70ed45e837
struct OwStackedMarkInTurn : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawStackedMark(at, 2, o);
    }
}

// ---- Light alone ------------------------------------------------------------------------

// Two noises run along the cables, each bent by one more.
// @program 0610d45529b99f42
struct OwCableLoops : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let firstBend = (M<4>(RampUv(at, 11) + K(10).xy).x - K(14).xy) * K(15).xy;
        let secondBend = (M<1>(RampUv(at, 1) + K(0).xy).x - K(4).xy) * K(5).xy;
        let first = M<0>(RampUv(at, 17) + firstBend + K(16).xy).x;
        let second = M<2>(RampUv(at, 7) + secondBend + K(6).xy).x;
        o.color = (first + second) * MClamp<3>(at.uv0).x * K(20).xyz;
    }
}

// A light jumps along the cables of a bridge, where a curve says.
// @program 0610d2daa5f1bf2c
struct OwBridgeCables : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let place = Curve<0>(fmod(K(0).x * at.time, K(1).x), 0.125).xy;
        let mask = MClamp<1>(at.uv0).x;
        let light = M<2>(place + at.uv1).x;
        o.color = mask * Curve<0>(light, 0.375).xyz + Curve<0>(mask, 0.625).xyz * Curve<0>(light, 0.875).xyz;
    }
}

// @program 0610f08c36df116b
struct OwCrossedPanels : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<1>(at.uv0).x * M<0>(at.Moved(at.uv0, 1, 0)).x * at.Soft(K(4).x) * K(2).xyz * K(3).xyz;
    }
}

// @program 061080376f9fe6cd
struct OwNoiseMasked : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.Moved(at.uv0, 0, 1)).x * M<1>(at.uv0).x * K(2).xyz * K(3).xyz * K(4).xyz;
    }
}

// A lamp that flickers, each from another time on. That is by where it stands, which we do
// not have.
// @program 0610928e945c19fe
struct OwLampFlicker : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float kDice = 0.75376;
        let picture = M<1>(at.uv0).xyz;
        if (picture.x < 0.001)
            discard;
        let beat = Curve<0>((fmod(frac(at.time * K(1).x), K(2).x) - K(2).y) * K(2).z, 0.5);
        o.color = picture * K(3).xyz * (beat.x + beat.y * kDice);
    }
}

// Its noise starts where the dice say.
// @program 061090cc4189469b
struct OwDicedSheet : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let from = Curve<0>(0.0, 0.5);
        let noise = M<2>(at.Moved(at.uv0, 0, 1) + from.xy + from.zw * BallFall(float2(0.45083, 0.68916))).x;
        o.color = M<1>(at.uv0).x * noise * K(2).xyz * K(3).xyz;
    }
}

// @program 0610a2ca7e989b5f
struct OwStripTrough : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = MClamp<1>(at.Moved(at.uv0, 4, 5) + K(3).xy).x;
        let streams = M<2>(at.Moved(at.uv0, 1, 2) + K(0).xy).x;
        o.color = (mask + streams * K(7).xyz) * mask * Curve<0>(0.0, 0.5).x * at.Soft(K(9).x) * K(6).xyz *
                  K(8).xyz;
    }
}

// Light between blades of grass: a picture that runs over it, laid over a mask.
// @program 0610b6035d6c548a
struct OwGrassLight : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let mask = float3(1.0, 1.0, 1.0) * M<0>(at.uv1).x;
        let picture = M<1>(K(0).xy * at.time + K(1).xy * at.uv0).xyz;
        o.color = saturate(lerp(mask, Overlay(mask, picture), K(3).xyz)) * K(2).xyz * K(4).xyz;
    }
}

// Part of a hatch that is not to be seen: it leaves all that is behind it.
// @program 0610d632e834d121
struct OwHatchUnseen : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.through = float3(1.0, 1.0, 1.0);
    }
}
