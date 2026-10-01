// ============================================================================
// WhiteoutFlakes Renderer — World of Warcraft 12.1's light model.
//
// One lighting body shared by every M2 pixel shader, the particle program, the
// box decal and the projected receivers (M2_FLAGS_RE.md §5.1e): a hemisphere of
// three ambients picked by N·up, wrapped by 0.9 + 0.2·N·L, the sun's diffuse
// clamped to 1 and faded by its optional falloff, and the light buffer's
// squared sum under a square root:
//
//     C = sqrt(((amb + dir)·A)² + lightBuffer·A²)
//
// Evaluated in world space where 12.1 works in view space; the dot products
// and lengths agree.
// ============================================================================

// The most lights a forward cluster sums (`t22`'s count is capped at 32).
static const int kWowClusterLights = 32;

// The pixel shader's light block (b8, `CShaderEffect_SetLocalLighting`).
struct WowLightBlock
{
    float4 sky;         // .rgb ambient 0 plus the model's ambient add
    float4 horizon;     // .rgb ambient 1, at N·up = 0
    float4 ground;      // .rgb ambient 2
    float4 direction;   // .xyz where the sun travels, normalised
    float4 position;    // .xyz the sun's position, for its falloff
    float4 attenuation; // (start, 1/(end − start), on, 0)
    float4 diffuse;     // .rgb the sun's colour, clamped to 1
}

// amb·ao + dir·shadow for a normal @p nRaw as interpolated: the hemisphere and
// wrap renormalise it, the sun's own N·L does not. @p shadow and @p ao are the
// opaque lists' t12, or a sorted list's own cascades with no AO.
float3 WowAmbientDirect(WowLightBlock L, float3 nRaw, float3 worldPos, float shadow = 1.0,
                        float ao = 1.0)
{
    let n = normalize(nRaw);
    let ndl = dot(n, -L.direction.xyz);
    let nu = n.z;
    let hemi = nu >= 0.0 ? lerp(L.horizon.rgb, L.sky.rgb, nu)
                         : lerp(L.horizon.rgb, L.ground.rgb, -nu);
    let amb = hemi * 0.7 + hemi * 0.4 * (0.5 * ndl + 0.5);
    float att = 1.0;
    if (L.attenuation.z > 0.0)
        att = 1.0 - saturate((length(L.position.xyz - worldPos) - L.attenuation.x) *
                             L.attenuation.y);
    let dir = saturate(dot(nRaw, -L.direction.xyz)) * L.diffuse.rgb * att;
    return ao * amb + shadow * dir;
}

// One local light's (att·colour)²·max(N·L, 0) at P (`LightBufferOmni` and
// `LightBufferSpotlight`, and a forward cluster's light): @p posStart =
// (position, attenuation start), @p colorInv = (colour at the light,
// 1/(end − start)), @p outer = (the colour past the blend, 1 to blend),
// @p shape = (the blend's near and far distances, 1 for a spot, its cone
// exponent), @p axis a spot's unit axis, @p cone = (cos(inner/2),
// cos(outer/2), 1/max(cosI − cosO, 0.01)). A spot attenuates along its axis.
float3 WowPointLightTerm(float4 posStart, float4 colorInv, float4 outer, float4 shape, float4 axis,
                         float4 cone, float3 P, float3 N)
{
    let L = posStart.xyz - P;
    let distSq = dot(L, L);
    let inv = rsqrt(distSq);
    let d = distSq * inv;
    float3 col = colorInv.rgb;
    if (outer.w > 0.5)
    {
        // smoothstep(far, near, d), written out: SPIR-V's is undefined with
        // its edges reversed.
        let t = saturate((d - shape.y) / (shape.x - shape.y));
        col = lerp(outer.rgb, colorInv.rgb, t * t * (3.0 - 2.0 * t));
    }
    let spot = shape.z > 0.5;
    let reach = spot ? max(dot(axis.xyz, -L), 0.0) : d;
    let att = 1.0 - saturate((reach - posStart.w) * colorInv.w);
    let c = col * att;
    var term = c * c * max(dot(L, N) * inv, 0.0);
    if (spot)
    {
        let cosA = max(dot(axis.xyz, -L * inv), 0.0);
        term *= cosA < cone.y ? 0.0 : (cone.x >= cosA ? pow(abs((cosA - cone.y) * cone.z), shape.w) : 1.0);
    }
    return term;
}

// The lighting factor an albedo A is multiplied by: sqrt(((amb+dir)A)² + lsum·A²)
// is A·sqrt((amb+dir)² + lsum) for the non-negative A every combiner makes.
float3 WowLightFactor(float3 ambientDirect, float3 lightBuffer)
{
    return sqrt(ambientDirect * ambientDirect + lightBuffer);
}

// ---- Fog (M2_FLAGS_RE.md §5.1e) ----------------------------------------------
//
// One zone record, as 12.1's cb5 holds it, in yards: an exponential by distance
// past a start, a second density over a height curve, a cap toward the end, and
// the coefficient curves when authored. A draw's fog mode picks the colour: the
// zone's (1), or black, white or 0.5 grey (2, 3, 4); 0 leaves it unfogged.

struct WowFog
{
    float4 reg[14]; // the record; reg[2].w is the model's game height less the fog's
    float4 frame;   // .xyz the camera, renderer units; .w yards per renderer unit
}

// The zone's fog list as the model, decal and projected programs sum it
// (records 1-4, `FogLoop`): up to 4 records, strongest first, each weighted by
// its reg[12].w. Record 0 is also the colour record.
static const uint kWowFogRecords = 4;

struct WowFogSet
{
    float4 reg[kWowFogRecords * 14];
    float4 frame;
    float4 count; // .x the records in use, 1-4
}

WowFog WowFogRecord(WowFogSet set, uint i)
{
    WowFog f;
    for (uint r = 0; r < 14; ++r)
        f.reg[r] = set.reg[i * 14 + r];
    f.frame = set.frame;
    return f;
}

struct WowFogTerm
{
    float f;    // visibility: 1 unfogged
    float hp;   // the height curve's weight
    float dist; // yards from the camera
}

// c.x x³ + c.y x² + c.z x + c.w, in the retail shaders' order.
float WowPoly3(float4 c, float x)
{
    let x2 = x * x;
    return c.z * x + (c.x * (x2 * x) + c.y * x2) + c.w;
}

// The visibility at @p worldPos. @p band drops the first reg[8].w yards of height
// off the distance, as the model programs do and the particles' vertex stage
// does not. @p startOffset takes reg[0].w off the distance too, as every list
// entry does and a WMO's lone second fog record does not.
WowFogTerm WowFogAt(WowFog fog, float3 worldPos, bool band, bool startOffset = true)
{
    let rel = (worldPos - fog.frame.xyz) * fog.frame.w;
    let plane = worldPos.z * fog.frame.w + fog.reg[2].w;
    WowFogTerm t;
    t.dist = length(rel);
    float3 p = rel;
    if (band)
    {
        let H = max(fog.reg[8].w, 0.0);
        p.z -= clamp(rel.z, -H, H);
    }
    let d = length(p);
    let dd = max(d - (startOffset ? fog.reg[0].w : 0.0) - fog.reg[0].x, 0.0);
    let hf = 1.0 - saturate(plane * fog.reg[3].w);
    t.hp = 1.0 - saturate(WowPoly3(fog.reg[9], hf));
    float F = lerp(exp(-dd * fog.reg[0].z), exp(-dd * fog.reg[4].x), t.hp);
    F = min(F, saturate((1.0 - d / fog.reg[0].y) * 1.428571));
    let near = fog.reg[12].y;
    let far = fog.reg[12].x;
    let t2 = saturate((d - near) / (far - near));
    let t1 = saturate(d / far);
    let g = lerp(1.0 - saturate(WowPoly3(fog.reg[10], t2)),
                 1.0 - saturate(WowPoly3(fog.reg[11], t2)), t.hp);
    let q = saturate(fog.reg[0].y / far) - 0.3;
    let s = saturate((t1 - q) * 3.333333);
    let g2 = saturate(1.0 - lerp(lerp(saturate(WowPoly3(fog.reg[10], q)),
                                      saturate(WowPoly3(fog.reg[11], q)), t.hp),
                                 1.0, s));
    let G = min(lerp(g, g2, s), g);
    t.f = lerp(G, F, fog.reg[12].z);
    return t;
}

// The colour a fog mode fogs toward: @p colors' for mode 1; for 2, 3 and 4 a
// colour record of black, white or 0.5 grey, whose EndFogHeight stays black.
// The colour distance and the sun's in-scatter come from @p fog, the density
// record. @p zoneDistance takes the distance from it whatever the mode, as the
// model, decal and projected programs do; the particles take the colour
// record's (M2_FLAGS_RE.md §5.1f). So a model's white fog is c·(1 − hp·tc),
// and a particle's plain c.
float3 WowFogColor(WowFog fog, WowFog colors, float mode, WowFogTerm t, float3 rel, bool zoneDistance)
{
    float3 c3 = colors.reg[3].xyz;
    float3 c4 = colors.reg[4].yzw;
    float3 c5 = colors.reg[5].yzw;
    float3 c6 = colors.reg[6].xyz;
    float3 c13 = colors.reg[13].xyz;
    float start = fog.reg[13].w;
    float span = fog.reg[6].w;
    if (mode > 1.5)
    {
        let c = mode < 2.5 ? 0.0 : (mode < 3.5 ? 1.0 : 0.5);
        c3 = float3(c, c, c);
        c4 = c3;
        c5 = c3;
        c6 = c3;
        c13 = float3(0.0, 0.0, 0.0);
        if (!zoneDistance)
        {
            start = 0.0;
            span = 1.0e7;
        }
    }
    let tc = saturate((t.dist - start) / span);
    float3 col = lerp(lerp(c3, c4, tc * tc * tc), lerp(c6, c13, tc), t.hp);
    // The sun's in-scatter, by the sun sprite's visibility (reg[7].x).
    let s = saturate(dot(normalize(rel), fog.reg[8].xyz)) - fog.reg[5].x;
    if (s > 0.0)
    {
        let r = s / (1.0 - fog.reg[5].x);
        col += r * r * r * (c5 - col) * fog.reg[7].x;
    }
    return col;
}

// Fog on a finished colour, summed over the list: per record, toward the
// mode's colour by its visibility, or for blend 7 (premultiplied) colour and
// alpha both scaled by it, weighted by its share. The shares are not
// renormalised, so a list cut to 4 thins colour and alpha alike. @p strength
// thins each visibility, 1 − (1 − f)·strength: 12.1's cb0[23].z, 1 but for a
// model with an AFRA chunk.
float4 WowApplyFog(WowFogSet set, float4 color, float3 worldPos, float mode, bool premultiplied,
                   bool band, float strength)
{
    if (mode < 0.5)
        return color;
    let colors = WowFogRecord(set, 0);
    let rel = (worldPos - set.frame.xyz) * set.frame.w;
    let n = min(uint(set.count.x), kWowFogRecords);
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    [unroll]
    for (uint i = 0; i < kWowFogRecords; ++i)
    {
        if (i < n)
        {
            let fog = WowFogRecord(set, i);
            WowFogTerm t = WowFogAt(fog, worldPos, band);
            t.f = 1.0 - (1.0 - t.f) * strength;
            let r = premultiplied
                        ? color * t.f
                        : float4(lerp(WowFogColor(fog, colors, mode, t, rel, true), color.rgb, t.f), color.a);
            sum += r * fog.reg[12].w;
        }
    }
    return sum;
}
