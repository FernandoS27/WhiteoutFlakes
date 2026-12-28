// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: the sea and the rivers around a map.
// ============================================================================

import ow_graphs.ow_graph;
import ow_light;

// A map of slopes laid on a surface that leans by @p base itself.
float3 LeanBy(float3 base, float3 detail)
{
    let between = base + float3(0.0, 0.0, 1.0);
    let turned = detail * float3(-1.0, -1.0, 1.0);
    return normalize(between * dot(between, turned) / max(between.z, 1e-4) - turned);
}

// Waves and foam drift where a map of currents says, in two takes that fade into each
// other before either is torn too far. Swells run toward the shore and bring foam; far
// away all is smooth, and here and there it glitters.
// The game lights it in its own program, with a picture of the sky and a shadow for each
// map. Ours takes the light all other surfaces do.
// @program 06108a930fce5bfa
struct OwFarWater : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static float2 Uv(OwAt at, float which)
    {
        return which == 1.0 ? at.uv0 : which == 2.0 ? at.uv1 : which == 3.0 ? at.uv2 : float2(0.0, 0.0);
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let current = 2.0 * M<3>(Uv(at, K(1).x)).xy - 1.0;
        let drift = K(0).x * at.time + 0.5 * M<5>(Uv(at, K(0).w) * K(0).y).x;
        let first = 0.5 * frac(drift) * current;
        let second = (0.5 * frac(drift - 0.5) - 0.25) * current;
        let wave = 1.0 - abs(2.0 * frac(drift + 0.5) - 1.0);

        let shore = M<8>(Uv(at, K(3).z));
        let swell = M<9>(float2(shore.x * K(1).z - shore.w - K(0).x * at.time, 0.0));
        let leans = normalize(float3(current * (shore.y * swell.y * K(1).z * K(1).y), 1.0));

        let far = smoothstep(K(1).w, K(2).x, length(at.pos));
        let uv = K(0).z * at.uv0;
        let slopes = lerp(M<6>(uv + first - 0.25 * current), M<6>(uv + second), wave).xyz;
        let normal = LeanBy(leans, Bump(float4(lerp(slopes, float3(0.0, 0.0, 1.0), far), 1.0)));

        let flows = uv + 0.15 * OwGameWorld(at.Bend(leans)).xz;
        let foam = lerp(M<4>(flows + first), M<4>(flows + second), wave);
        let foams = saturate(shore.z * swell.z) * foam.w;

        let glint = M<11>(Uv(at, K(4).x) * K(2).w).x * M<11>(Uv(at, K(4).x) * K(2).w + K(2).yz * at.time).x;
        let glitters = saturate(glint * K(3).x);
        let facing = at.Bend(normal);
        let halfway = normalize(OwGameView(pass.keyDir.xyz) + at.v);
        let across = normalize(cross(at.v, facing) + float3(1e-5, 0.0, 0.0));
        let nearness = 0.25 + 0.75 * far;
        o.normal = normalize(lerp(facing, halfway - nearness * dot(halfway, across) * across, glitters));

        let calm = M<7>(at.uv0).x * (1.0 - foams) * (1.0 - far);
        o.color = lerp(M<2>(at.uv0).xyz, foam.xyz, foams);
        o.gloss = lerp(calm, 1.0 - K(3).y, nearness * glitters);
        o.occlusion = M<0>(Uv(at, K(3).w)).x;
    }
}
