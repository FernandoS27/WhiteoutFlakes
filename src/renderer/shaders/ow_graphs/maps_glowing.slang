// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: things on the maps that are a picture and glow:
// tanks, tubes, frames, rings.
// ============================================================================

import ow_graphs.ow_graph;

// ---- A picture that slides ----------------------------------------------------------------

// @program 06108ef4be3c5568
struct OwSlideLit : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(K(0).xy * at.time + at.uv0).xyz;
        o.glow = M<1>(at.uv1).x * K(1).x;
    }
}

// @program 06108d330733a486
struct OwSlideGlowing : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(K(0).xy * at.time + K(1).xy * at.uv0).xyz;
        o.glow = K(2).x;
    }
}

// The front of an arcade machine, which the game turns on.
// @program 0610a3e17d9931ca
struct OwArcadeFront : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = M<0>(at.uv0).xyz;
        o.glow = M<1>(at.uv0).x * Live(0) * K(0).x;
    }
}

// How full it is moves its picture.
// @program 061081e68fd1f088
struct OwFillLevel : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let full = M<1>(K(1).xy + at.uv0 + (Live(0) - K(0).x) * K(0).yz).x;
        o.color = full * M<0>(at.uv0).xyz;
        o.glow = K(0).w;
    }
}

// ---- Which come and go ----------------------------------------------------------------------
//
// In the game each begins at a time of its own, by where it stands. Ours begin together.

// @program 0610a60a04443f6e
struct OwPulsingTank : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<1>(at.uv0).xyz;
        o.color = picture * K(3).xyz;
        o.glow = Curve<0>(frac(at.time * K(1).x), 0.5).x * picture.x * K(2).x;
    }
}

// Laid over what is behind it.
// @program 0610f4566aace17e
struct OwPulsingPipe : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = M<1>(at.uv0).xyz;
        if (picture.x < 0.001)
            discard;
        o.color = picture * Curve<0>((fmod(frac(at.time * K(1).x), K(2).x) - K(2).y) * K(2).z, 0.5).x *
                  K(3).xyz;
    }
}

// ---- A frame a light runs along ----------------------------------------------------------------

float3 FrameLight(OwAt at)
{
    let picture = M<0>(at.Moved(at.uv0, 4, 5) + K(3).xy).xyz;
    let band = MClampV<1>(at.uv1).x;
    let noise = M<2>(at.Moved(at.uv0, 1, 2) + K(0).xy).x;
    return picture * (band * noise + band) * Live(0) * K(6).xyz * K(7).xyz;
}

// @program 0610c12868d468c6
struct OwFrameRail : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = FrameLight(at);
        o.glow = K(5).y;
    }
}

// @program 0610c66b8258c9e8
struct OwFrameStrip : IOwGraph
{
    static const bool kLit = false;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        o.color = FrameLight(at);
    }
}

// ---- Noise ---------------------------------------------------------------------------------

// @program 06109f80d26ec150
struct OwWavyRing : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    // What the game's dice come to.
    static const float kMore = 0.54216;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let now = Curve<0>(fmod(at.time / K(0).x, K(1).x), 0.5);
        let stir = Bump(M<2>(at.Moved(at.uv0, 2, 1))).xy * (now.x + kMore * now.y);
        let noise = M<1>(at.Moved(at.uv0, 4, 3) + stir).x;
        if (noise < 0.001)
            discard;
        o.color = noise * K(5).xyz;
        o.glow = K(0).y;
    }
}

// Rings that hang in the air: what two noises leave of a band, in a colour the game sets.
// @program 0610da1d9a845dfd
struct OwHangingRings : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static const float kMore = 0.012199;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let turn = fmod(at.time / K(0).x, K(0).x);
        let stirred = Curve<0>(turn, 0.25).w + kMore * Curve<0>(turn, 0.75).x;
        let stir = Bump(M<2>(at.Moved(at.uv0, 5, 4))).xy * stirred;
        let noise = M<4>(at.Moved(at.uv0, 3, 2) + stir).x * M<3>(at.Moved(at.uv0, 7, 6) + stir).x;
        let band = MClampU<1>(at.Moved(at.uv0, 1, 0)).x;
        if (band * noise <= K(2).y || Live(1) == 0.0)
            discard;
        o.color = Curve<0>(Live(0), 0.25).xyz * noise;
        o.glow = K(8).x;
    }
}

// @program 0610d5927f0abb71
struct OwCanisterNoise : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let uv = at.Sets(K(0).x, K(2).y, K(7).x);
        let edge = Curve<0>(at.Facing(K(0).xyz), 0.25);
        let bend = M<1>(at.Moved(uv, 1, 2)).x;
        let noise = M<3>(at.Moved(uv, 3, 4) + (bend - K(5).xy) * K(6).xy).x * M<2>(at.Moved(uv, 8, 9)).x;
        o.color = Curve<0>(noise * edge.y * K(10).x, 0.75).xyz;
        o.reflectance = K(7).z;
        o.gloss = K(7).y;
        o.glow = edge.x * K(11).x;
    }
}

// A dot of light, whose colours change as it lives. Its normal is that of its bump map in
// the view: it is lit the same from every side.
// @program 0610a4eae0775ecd
struct OwGlowDot : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static const float3 kMore = float3(0.19356, 0.82541, 0.75336);
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<2>(at.Moved(at.uv0, 4, 3)));
        let spot = M<1>(at.uv0).x * M<4>(at.Moved(at.uv0, 6, 5) + bump.xy * K(7).xy).x;
        let light = M<3>(bump.xy * K(2).xy + at.Moved(at.uv0, 1, 0)).xyz;
        if (spot <= K(1).x)
            discard;
        o.normal = bump * K(9).xyz;
        o.color = (spot + light) * (Curve<0>(at.time, 0.25).xyz + kMore * Curve<0>(at.time, 0.75).xyz);
        o.reflectance = K(1).x;
        o.gloss = K(0).x;
        o.occlusion = K(0).x;
        o.glow = K(8).x;
    }
}

// ---- A burst drawn flat ---------------------------------------------------------------------

// Shapes cut out of noises that move as the burst goes on, Live(1), and are bent by
// another, Live(2). The game has the cut's edge soft and then takes what is over a half
// of it: that is the cut itself.
// @program 0610e44d5b698f48
struct OwBurst : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // @p row on: an offset, a speed, what that is times, and a scale.
    static float2 Gone(OwAt at, int row)
    {
        return (K(row + 1).xy * Live(1) * K(row + 2).xy + at.uv0) * K(row + 3).xy + K(row).xy;
    }

    static float Cut(float noise)
    {
        return noise > K(1).y ? 1.0 : 0.0;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let wave = Curve<0>(fmod(at.time, K(2).x), 0.5).z * Curve<0>(Live(2), 0.5).w;
        let bend = (M<6>(Gone(at, 14)).x - K(21).xy) * wave;
        let core = Cut(MMirror<5>((K(19).xy * Live(1) + at.uv0) * K(20).xy + K(18).xy + bend).x);
        let sparks = Cut(MMirror<4>(Gone(at, 22)).x);
        let firstBend = (M<3>(Gone(at, 26)).x - K(33).xy) * K(34).xy;
        let first = Cut(MMirror<2>(at.Moved(at.uv0, 31, 32) + K(30).xy + firstBend).x);
        let secondBend = (M<1>(Gone(at, 35)).x - K(42).xy) * K(43).xy;
        let second = Cut(MMirror<9>(at.Moved(at.uv0, 40, 41) + K(39).xy + secondBend).x);
        let grown = Curve<0>((clamp(Live(1), K(0).x, K(4).w) - K(0).x) * K(5).w, 0.5).xy;
        let shape = MClamp<8>(K(13).xy * Live(1) + K(10).xy + K(12).xy + (at.uv0 - K(11).xy) / grown).x;
        let level = saturate(M<7>(Gone(at, 0)).x * core) - K(0).x;
        if ((sparks * (first + second) + core) * shape < 0.001)
            discard;
        o.color = lerp(lerp(K(8).xyz, level * K(6).xyz + K(7).xyz, core),
                       lerp(K(9).xyz, level * K(4).xyz + K(5).xyz, core), Live(0));
        o.glow = K(41).y;
    }
}

// ---- A hologram -------------------------------------------------------------------------------

// A ring drawn by light, which jumps to the side as three noises say. The game has the
// noises stand still on the screen, at a place and a size it sets and we do not have: each
// is one value over the whole ring. Lamps light it and what is all around, the sun does not.
// @program 0610a192260ca433
// @over
struct OwHologramRing : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static const float3 kMore = float3(0.54216, 0.062395, 0.97288);

    static float2 Scrolled(OwAt at, int speed)
    {
        return K(speed).xy * at.time * K(speed + 1).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let now = frac(at.time);
        let jump = MMirror<3>(Scrolled(at, 35)).x * MMirror<5>(Scrolled(at, 39)).x *
                   Curve<0>(now * K(41).x, 0.1).z;
        let moved = float2(jump, K(20).x);
        let uv = moved + at.uv0;
        let bent = at.Bend(Bump(M<1>(uv)));
        let faced = saturate(Power(abs(dot(K(22).xyz + at.v, bent)), K(23).x));

        // Bands that go out, by two looks at a noise.
        let bands = MMirror<5>(moved * K(8).xy + Scrolled(at, 11)).x *
                    MMirror<5>(moved * K(19).xy + Scrolled(at, 17)).x;
        let gone = Curve<0>(now * K(6).x * K(7).x, 0.1).w * Curve<0>(bands, 0.3).x;

        let level = dot(K(24).xyz, M<4>(uv).xyz);
        let own = Curve<0>(level, 0.5).xyz + kMore * Curve<0>(level, 0.7).xyz;
        let flicker = saturate(lerp(M<2>(Scrolled(at, 31)).xxx, M<3>(Scrolled(at, 27)).xxx, K(58).xyz) *
                               K(59).xyz);
        let ring = flicker * lerp(own, Curve<0>(faced, 0.3).yzw, K(60).xyz);
        let color = lerp(Curve<0>(0.5 + 0.5 * bent.x, 0.9).xyz, ring, saturate(K(61).xyz - gone));

        let light = saturate((dot(K(4).xyz, color) - K(45).x) / max(K(46).x - K(47).x, K(48).x));
        let edge = saturate(K(44).x - Curve<0>(faced, 0.1).x * Curve<0>(K(5).x - gone, 0.1).y);
        o.normal = bent;
        o.color = color;
        o.glow = K(57).x;
        o.sun = 0.0;
        o.opacity = ((K(49).x - K(50).x) * light + K(51).x) * saturate(K(52).x - gone) * edge *
                    lerp(K(42).x, at.color.w, K(43).x);
    }
}
