// ============================================================================
// WhiteoutFlakes Renderer — Overwatch's Echo and what else is light in a shell: two
// colours, what is behind darkened by one and the light of the other on top. The sun
// does not reach it.
// ============================================================================

import ow_graphs.ow_graph;

// The light Echo is made of. Live(0) lets her come together from her feet up.
// @program 0610f372dc1df46c
// @over
struct OwEchoBody : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let paint = M<7>(at.uv0);
        let bent = at.Bend(Bump(M<5>(at.uv0)));
        let thick = M<6>(at.uv1).x;
        let threads = MClamp<1>(at.uv2).x;
        let whole = lerp(K(26).x, saturate((K(27).x - at.uv2.x - Live(0)) / K(28).x), threads);
        if (whole < 0.001)
            discard;

        // By the angle: a colour of its own at the edge, and how bright.
        let facing = dot(K(0).xyz + at.v, bent);
        let edge = Curve<0>(facing, 0.25).xyz;
        let bright = Curve<0>(facing, 0.75).x;
        // What is bright around her makes her brighter.
        let around = at.Around().x;
        let pulse = M<4>(K(3).xy * at.uv1).x * Curve<0>(frac(at.time * K(1).x + K(2).x * at.uv2.x), 0.25).w;
        var glow = pulse * K(15).x * lerp(K(16).x, K(17).x, around) * Power(K(13).x - thick, K(14).x);
        glow += lerp(K(18).x, K(19).x, around) + bright;
        glow += M<2>(at.uv0).x * K(7).x * lerp(K(8).x, K(9).x, around);
        glow += lerp(K(11).x, K(12).x, around) * M<3>(at.uv1).x * K(10).x;
        glow = paint.w * glow +
               lerp(K(20).x, K(21).x, saturate((K(22).x - at.uv2.x - Live(0)) / K(23).x)) * threads;

        let color = edge * (K(5).xyz - thick + K(6).xyz) + paint.xyz;
        o.color = color * saturate(thick) * paint.w;
        o.light = color * glow;
        o.through = float3(1.0, 1.0, 1.0) * (1.0 - saturate(thick));
        o.normal = bent;
        o.gloss = K(4).x;
        o.headOn = 0.04;
        o.mirrors = paint.w;
        o.sun = 0.0;
    }
}
