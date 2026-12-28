// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: water, foam and spray on the maps, fish in it, and
// skies.
// ============================================================================

import ow_graphs.ow_graph;

// The game throws dice for each thing it draws. Ours always fall the same.
static const float3 kSprayDice = float3(0.75376, 0.27506, 0.59054);
static const float kYachtDice = 0.54216;
static const float kFishDice = 0.38741;

// ---- Foam and spray ------------------------------------------------------------------

// @program 0610c723b0c6c8cb
struct OwJetWash : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.uv0).xyz * K(2).xyz * K(3).xyz;
        o.opacity = MClamp<2>(at.uv0).x * M<1>(K(0).xy * at.time + at.uv0).x * K(1).x;
    }
}

// @program 0610e8c9a719286f
struct OwYachtWash : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let much = Curve<0>(0.0, 0.5);
        o.color = M<1>(at.uv0).xyz * K(1).xyz * K(2).xyz;
        o.opacity = M<2>(K(0).xy * at.time + at.uv0).x * MClamp<3>(at.uv0).x * (much.x + much.y * kYachtDice);
    }
}

// Before falls and at the foot of ice, a little different in colour each time.
// @program 0610ddd0ce7416ae
struct OwFallSpray : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let tint = Curve<0>(0.0, 0.25).xyz + Curve<0>(0.0, 0.75).xyz * kSprayDice;
        o.color = tint * M<1>(at.uv0).xyz * K(3).xyz;
        o.opacity = at.Soft(K(1).x) * M<2>(K(0).xy * at.time + at.uv0).x * M<3>(at.uv0).x * K(2).x;
    }
}

// Two pictures that the curves push along a strip.
// @program 0610f9a083bb361f
struct OwRoadStream : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let push = Curve<0>(K(1).x != 0.0 ? fmod(at.time * K(0).x, K(1).x) : 0.0, 0.5).xy;
        let uv = (push + at.time) * K(2).xy + at.uv0;
        // The game dims it, less the nearer the Y of row 2 is to 1, by a number of the frame's that
        // we do not have.
        o.color = M<2>(uv).xyz * K(3).xyz + M<3>(uv).xyz * K(4).xyz;
        o.opacity = MBorderV<1>(uv).x;
    }
}

// ---- Fish ----------------------------------------------------------------------------

// Light through waves on a school of fish: two maps that a bump stirs, lit by what is around
// and by a third that runs along the second UV set.
struct FishLight
{
    float waves;
    float share;
    float3 picture;
}

FishLight FishLightAt(OwAt at)
{
    let bump = Bump(M<5>(at.Moved(at.uv0, 7, 6))).xy;
    FishLight s;
    s.waves = M<1>(at.Moved(at.uv1, 2, 1)).x;
    s.share = M<4>(at.Moved(at.uv0, 4, 3) + bump * K(5).xy).x;
    s.picture = M<3>(at.Moved(at.uv0, 9, 8) + bump * K(10).xy).xyz;
    return s;
}

float FishOpacity(OwAt at, float waves)
{
    return waves * K(11).x + Curve<0>(at.Facing(K(0).xyz), 0.5).x * M<2>(at.uv0).x;
}

// @program 0610a7ecbc40f02d
// @over
struct OwFishSchool : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let s = FishLightAt(at);
        let much = Curve<0>(0.0, 0.5);
        o.color = s.share * s.picture * K(13).xyz;
        o.glow = s.waves * (much.y + much.z * kFishDice) * K(12).x;
        o.sun = 0.0;
        o.mirrors = 0.0;
        o.opacity = FishOpacity(at, s.waves);
    }
}

// @program 0610c2a2cb844dd5
// @over
struct OwFishSchoolEven : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let s = FishLightAt(at);
        o.color = s.share * s.picture * K(14).xyz;
        o.glow = s.waves * K(12).x * K(13).x;
        o.sun = 0.0;
        o.mirrors = 0.0;
        o.opacity = FishOpacity(at, s.waves);
    }
}

// ---- Skies ---------------------------------------------------------------------------

// Lights on a dome that a noise lets through.
// @program 06108aa00ae1c572 0610957ce684d829
struct OwDomeShimmer : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let light = M<1>(at.uv0);
        o.color = light.x * light.y * M<0>(at.Moved(at.uv0, 0, 1)).x * K(2).xyz;
    }
}

// A ring of haze that grows from below, and thicker the farther the scene is behind it.
// @program 0610f177b2f1fc72
struct OwDomeBand : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = true;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let up = saturate((at.uv0.y - K(11).xyz) / max(K(12).xyz - K(13).xyz, K(14).xyz));
        let tint = lerp(K(10).xyz, up * (K(15).xyz - K(16).xyz) + K(17).xyz, K(18).xyz);
        let deep = saturate(Power(at.behind - K(3).x, K(4).x)) * K(2).x;
        o.color = M<0>(K(1).xy * at.uv0 + K(0).xy).xyz * K(9).xyz * tint;
        o.opacity = K(6).x >= abs(K(7).x - K(8).x) ? K(5).x : deep;
    }
}

// A picture dragged along a map of where it flows to, and back again at every turn.
float2 DomeFlow(OwAt at, float2 toward, float2 by, int row)
{
    return (toward - at.uv0) * K(row).xy * by + at.uv0;
}

// Two such pictures, each turning back while the other is seen, and a bolt that flashes. The
// game turns through a row of bolts, of which this is the first.
// @program 0610ae73e864bc16 0610936233f325e9
struct OwDomeFlow : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let toward = MClamp<4>(at.uv0).xy;
        let time = at.time;
        let dragOne = K(8).xy * time + K(9).xy + K(12).xy - floor(K(10).xy * time + K(11).xy);
        let dragTwo = K(4).xy * time + K(6).xy - floor(K(5).xy * time);
        let first = M<1>(DomeFlow(at, toward, dragOne, 13)).xyz;
        let second = M<3>(DomeFlow(at, toward, dragTwo, 7)).xyz;
        let share = K(14).xyz - abs((K(15).xyz * time - floor(K(16).xyz * time)) * K(17).xyz - K(18).xyz);
        let flash = Curve<0>(K(3).y != 0.0 ? fmod(K(0).x * time, K(3).y) : 0.0, 0.5).x;
        let bolt = MBorder<2>(K(1).xy * at.uv0 + K(2).xy).x;
        o.color = lerp(first, second, share) * K(19).xyz + flash * Curve<0>(bolt, 0.5).yzw;
    }
}
