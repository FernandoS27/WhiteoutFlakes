// ============================================================================
// WhiteoutFlakes Renderer — what an Overwatch sky computes: its air, and the noise
// its stars twinkle by.
//
// Plain functions of the numbers a sky's material brings
// (models::ow::constants::kAir). The maps are ow_material.slang's.
// ============================================================================

// Light scattered once in a shell of air around a ground, metres from its middle.
struct OwAir
{
    float4 disc;          // The sun's, by the angle's cosine: `* .x + .y`; .w scales the haze's phase
    float4 molecules;     // Their share of the scattering; the phase is `(.w * cosine + haze.w) ^ -1.5`
    float4 haze;          // Its share
    float4 shell;         // .x the ground's radius, .y the air's squared, .w that less the ground's
    float4 horizon;       // Its colour; .w how bright the rest is
    float4 extinction;    // A metre, under 0; .w the molecules' phase
    float4 moleculesTint; // .w its strength
    float4 hazeTint;
    // The horizon gives way from .x up to .y; .z the steps, of which 0 is all the way
    // at once, without an end: a haze that hides what is behind it.
    float4 look;

    // What is seen along @p dir under a sun toward @p toSun. Up is Z.
    float3 Seen(float3 dir, float3 toSun, float3 sun)
    {
        let cosine = dot(dir, toSun);
        let steps = clamp(int(look.z), -1, 16);
        let climb = shell.x * dir.z;
        let stride = steps > 0 ? (sqrt(climb * climb + shell.w) - climb) * 0.99999 / float(steps) : 1e12;
        let through = exp(stride * extinction.xyz);
        let byMolecules = extinction.w * (cosine * cosine + 1.0) * (1.0 - through) * molecules.xyz *
                          moleculesTint.xyz * moleculesTint.w;
        let phase = disc.w * pow(max(molecules.w * cosine + haze.w, 1e-6), -1.5);
        let byHaze = phase * (1.0 - through) * haze.xyz * hazeTint.xyz * hazeTint.w;
        let edge = saturate(disc.x * cosine + disc.y);
        let each = byMolecules + byHaze + edge * edge;
        var place = float3(0.0, 0.0, shell.x);
        var left = float3(1.0, 1.0, 1.0);
        var light = float3(0.0, 0.0, 0.0);
        for (int i = 0; i <= steps; ++i)
        {
            let along = dot(place, toSun);
            let out = sqrt(max(shell.y - dot(place, place) + along * along, 0.0)) - along;
            light += each * left * exp(out * extinction.xyz);
            left *= through;
            place += stride * dir;
        }
        let t = saturate((dir.z - look.x) / max(look.y - look.x, 1e-6));
        return lerp(horizon.xyz, light * sun * horizon.w, t * t * (3.0 - 2.0 * t));
    }
}

float3 OwWrap289(float3 x)
{
    return x - floor(x / 289.0) * 289.0;
}

float3 OwShuffle(float3 x)
{
    return OwWrap289((34.0 * x + 1.0) * x);
}

// Simplex noise, about -1 to 1.
float OwSimplex(float2 p)
{
    let cell = floor(p + dot(p, float2(0.3660254, 0.3660254)));
    let a = p - cell + dot(cell, float2(0.21132487, 0.21132487));
    let next = a.y >= a.x ? float2(0.0, 1.0) : float2(1.0, 0.0);
    let b = a + 0.21132487 - next;
    let c = a - 0.57735027;
    let i = OwWrap289(float3(cell, 0.0));
    let hash = OwShuffle(OwShuffle(i.y + float3(0.0, next.y, 1.0)) + i.x + float3(0.0, next.x, 1.0));
    // Forty-one slopes along the edge of a square.
    let x = 2.0 * frac(hash / 41.0) - 1.0;
    let h = abs(x) - 0.5;
    let g = x - floor(x + 0.5);
    var m = max(0.5 - float3(dot(a, a), dot(b, b), dot(c, c)), 0.0);
    m *= m;
    m *= m * (1.7928429 - 0.85373473 * (g * g + h * h));
    return 130.0 * dot(m, g * float3(a.x, b.x, c.x) + h * float3(a.y, b.y, c.y));
}
