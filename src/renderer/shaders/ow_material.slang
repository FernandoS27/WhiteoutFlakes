// ============================================================================
// WhiteoutFlakes Renderer — an Overwatch surface, from its maps.
//
// The vertex half, and what a material's maps and constants say of a point.
// Not the game's programs, which it compiles one per material: the viewer's own
// reading, measured against them (specs/OVERWATCH_MATERIAL_PLAN.md).
//
// OwReadMaterial has two users. ow_gbuffer.slang writes what it says into the
// G-buffer; ow_standard.slang lights it where it is drawn, which is every
// surface that blends, fades, or has a light the G-buffer cannot carry.
//
//   base colour  sRGB; a `basecolor` texture's alpha is occlusion, unless the
//                material has a map of its own for that.
//   normal       OwMapSlope.
//   packed       red is a reflectance (OwSurface), green glossiness.
//   occlusion    one channel.
//   emission     a mask over the base colour, in gamma 2.2, or a colour, times
//                a constant.
//
// An engine shader for the reason every product shading is one: a BLS program
// needs a `.bls` bundle, and producing one needs WDX_BUILD_WC3_SHADERS.
// ============================================================================

import ow_gear;
import ow_inputs;
import ow_light;
import ow_nodes;
import ow_own_light;
import ow_patterns;
import ow_point;
import ow_sky;
import ow_team;

// ---- Vertex side -----------------------------------------------------------
//
// The adapter's record (DescribeOwVertex), already in the renderer's space.
// Weights and indices ride the separate BoneVertex stream at input slot 1.

struct VSInputRigid
{
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float2 uv       : TEXCOORD0;
    float4 tangent  : TANGENT; // .w the bitangent sign
    // The second and third sets. Slang writes a numbered input as TEXCOORD10 in
    // DXBC, which no input layout matches, so the name carries no number.
    float4 moreUvs  : UVMORE;
    float4 color    : COLOR;
}

struct VSInput
{
    float3 position    : POSITION;
    float3 normal      : NORMAL;
    float2 uv          : TEXCOORD0;
    float4 tangent     : TANGENT;
    float4 moreUvs     : UVMORE;
    float4 color       : COLOR;
    float4 boneWeights : BLENDWEIGHT;  // R8G8B8A8_UNORM
    uint4  boneIndices : BLENDINDICES; // R8G8B8A8_UINT
}

// Plain values rather than a VSInput, and OwClipPosition beside it: the mesh
// overlay (ow_overlay.slang) positions through the same two.
void OwSkinBasis(float3 position, float3 normal, float3 tangent, float4 boneWeights, uint4 boneIndices,
                 out float3 pos, out float3 nrm, out float3 tan)
{
    pos = float3(0.0, 0.0, 0.0);
    nrm = float3(0.0, 0.0, 0.0);
    tan = float3(0.0, 0.0, 0.0);
    let p = float4(position, 1.0);
    let n = float4(normal, 0.0);
    let t = float4(tangent, 0.0);
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        let w = boneWeights[i];
        let b = boneIndices[i] * 3;
        let r0 = bones.rows[b + 0];
        let r1 = bones.rows[b + 1];
        let r2 = bones.rows[b + 2];
        pos += w * float3(dot(p, r0), dot(p, r1), dot(p, r2));
        nrm += w * float3(dot(n, r0), dot(n, r1), dot(n, r2));
        tan += w * float3(dot(t, r0), dot(t, r1), dot(t, r2));
    }
}

float4 OwClipPosition(float3 pos, out float4 worldPos)
{
    worldPos = mul(float4(pos, 1.0), draw.world);
    return mul(mul(worldPos, pass.view), pass.projection);
}

PSInput OwVertex(float3 pos, float3 nrm, float3 tan, float tanSign, float2 uv, float4 moreUvs, float4 color)
{
    PSInput o;
    float4 worldPos;
    o.position = OwClipPosition(pos, worldPos);
    o.worldPos = worldPos.xyz;
    // A rotation, a translation and a uniform scale: no inverse transpose.
    o.normalWS = mul(float4(nrm, 0.0), draw.world).xyz;
    o.tangentWS = float4(mul(float4(tan, 0.0), draw.world).xyz, tanSign);
    o.uv = uv;
    o.moreUvs = moreUvs;
    o.color = color;
    return o;
}

// Which of the eyes a vertex is of, as its first row of the draw's: the game's X, in its rest
// pose, says so.
int OwEyeAt(float3 position)
{
    return position.y > 0.0 ? 0 : 2;
}

// An eye looks up nothing by its other UV sets or its colour.
PSInput OwEyeVertex(PSInput o, float3 right, float3 up, int eye)
{
    o.moreUvs = float4(mul(float4(up, 0.0), draw.world).xyz, 0.0);
    o.color = float4(mul(float4(right, 0.0), draw.world).xyz, eye == 0 ? 1.0 : -1.0);
    return o;
}

[shader("vertex")]
PSInput vsOwStandard(VSInputRigid input)
{
    let o = OwVertex(input.position, input.normal, input.tangent.xyz, input.tangent.w, input.uv, input.moreUvs,
                     input.color);
    if (draw.how.w == 0.0)
        return o;
    let eye = OwEyeAt(input.position);
    return OwEyeVertex(o, draw.eyes[eye].xyz, draw.eyes[eye + 1].xyz, eye);
}

[shader("vertex")]
PSInput vsOwStandardSkinned(VSInput input)
{
    float3 pos, nrm, tan;
    OwSkinBasis(input.position, input.normal, input.tangent.xyz, input.boneWeights, input.boneIndices, pos,
                nrm, tan);
    let o = OwVertex(pos, nrm, tan, input.tangent.w, input.uv, input.moreUvs, input.color);
    if (draw.how.w == 0.0)
        return o;
    // They turn with it.
    let eye = OwEyeAt(input.position);
    OwSkinBasis(input.position, draw.eyes[eye].xyz, draw.eyes[eye + 1].xyz, input.boneWeights, input.boneIndices,
                pos, nrm, tan);
    return OwEyeVertex(o, nrm, tan, eye);
}

// ---- The material -------------------------------------------------------------

float OwOpacity(PSInput input)
{
    float a = 1.0;
    if (material.head.y == 1.0 && OwBound(kMapOpacity))
        a = texOpacity.Sample(sampWrap, OwUv(input, kMapOpacity)).r;
    else if (material.head.y == 2.0 && OwBound(kMapBase))
        a = texBase.Sample(sampWrap, OwUv(input, kMapOpacity)).a;
    return a;
}

float3 OwDyeRamp(int dye, float grey)
{
    let over = grey > material.values[5][dye] ? 3 : 0;
    let offset = material.values[6 + over + dye];
    let slope = material.values[12 + over + dye];
    return saturate(grey * slope.w + offset.w) * slope.xyz + offset.xyz;
}

void OwDye(PSInput input, inout OwPoint p)
{
    let grey = p.surface.base.g;
    if (material.options.z == 1.0)
    {
        p.surface.base = OwDyeRamp(0, grey);
        return;
    }
    // By a mask that has not landed, no dye yet.
    if (!OwBound(kMapDyeMask))
        return;
    let mask = texExtra2.Sample(sampWrap, OwUv(input, kMapDyeMask)).rgb;
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        let w = material.values[27 + i] * mask[i];
        p.surface.base = lerp(p.surface.base, OwDyeRamp(i, grey), mask[i]);
        p.strands.highlight0 = lerp(p.strands.highlight0, material.values[18 + i].rgb, w.x);
        p.strands.highlight1 = lerp(p.strands.highlight1, material.values[21 + i].rgb, w.y);
        p.strands.scatter = lerp(p.strands.scatter, material.values[24 + i], w.zzzw);
    }
}

static const int kHairOccluded = 1; // By its map's green, between the strands.
static const int kHairOverlay = 2;  // Its roots are painted,
static const int kHairDarken = 4;   // or only darkened.
static const int kHairFur = 8;

// Finer strands than the maps have: .x how much darker it is there, 0 or less, and .y how far
// aside the strands are.
float2 OwFineStrands(PSInput input)
{
    if (!OwBound(kMapStrandDetail) || !OwBound(kMapStrandTile))
        return float2(0.0, 0.0);
    let how = texExtra5.Sample(sampWrap, OwUv(input, kMapStrandDetail));
    let from = OwUv(input, kMapStrandTile) - 0.5;
    float2 seen[2];
    [unroll]
    for (int i = 0; i < 2; ++i)
    {
        let turn = how[i] * 6.28319;
        let at = float2(cos(turn) * from.x - sin(turn) * from.y, sin(turn) * from.x + cos(turn) * from.y) + 0.5;
        seen[i] = saturate(texExtra6.SampleLevel(sampWrap, at * material.values[30].x, 0.0).rg);
    }
    let range = material.values[31].xy;
    let there = how.b * (1.0 - smoothstep(range.x, range.y, OwLinearDepth(input.worldPos)));
    let here = lerp(seen[1], seen[0], how.a);
    return float2(here.x - 1.0, abs(here.y - 0.5)) * there;
}

// Fur trims: dark at their roots by the vertices' colour, and of another at the edge.
float3 OwPaintRoots(PSInput input, float3 base, float3 n, int how)
{
    let paint = pow(max(input.color.rgb, 1e-5), float3(0.455, 0.455, 0.455));
    var c = 2.0 * base * paint;
    if (paint.r > 0.5)
        c = (how & kHairDarken) != 0 ? base : 1.0 - 2.0 * (1.0 - base) * (1.0 - paint);
    let rim = material.values[32];
    let facing = pow(max(saturate(dot(n, OwToEye(input.worldPos))), 1e-5), rim.w);
    return max(lerp(rim.rgb, c, facing), float3(0.0, 0.0, 0.0));
}

// @p noise is .x how far aside its strands are and .y how much light comes through.
void OwReadFur(PSInput input, float2 noise, float2 dim, float gloss, inout OwPoint p)
{
    let v = OwToEye(input.worldPos);
    let along = p.strands.along;
    let up = p.surface.normal;
    let lean = saturate(dot(v, up)) * (noise.x * material.values[1].z + material.values[2].x);
    let n = normalize(up + lean * along);
    let away = pow(max(1.0 - saturate(dot(v, n)), 1e-5), 5.0);
    p.surface.normal = n;
    p.surface.occlusion = dim.x;
    p.surface.base =
        lerp(p.surface.base, material.values[4].rgb, saturate(material.values[2].y * dim.x * away));

    let sharp = sqrt(saturate(gloss)) * 0.985 + 0.015;
    p.furGloss = saturate(gloss);
    p.fur.side = normalize(cross(up, along));
    p.fur.along = normalize(along + lean * n);
    p.fur.widths = float2(saturate(1.0 - sharp + sharp * sharp * sharp), 1.0 - sharp);
    p.fur.highlight = material.values[0];
    p.fur.scatter = material.values[4];
    p.fur.through = material.values[2].z * noise.y;
    p.fur.mirrors = lerp(OwNarrowed(p.fur.side, v, material.values[1].y) * dim.y * material.values[1].x, 1.0,
                         saturate(p.surface.reflectance * 2.0 - 1.0));
}

// @p n the map's normal, in the frame of @p t and @p b.
void OwReadHair(PSInput input, float3 n, float3 t, float3 b, float gloss, inout OwPoint p)
{
    let how = int(material.values[2].w);
    let fine = OwFineStrands(input);
    float2 noise = float2(0.0, 0.0);
    if (OwBound(kMapStrandNoise))
    {
        noise = texExtra1.Sample(sampWrap, OwUv(input, kMapStrandNoise)).rg;
        noise.x += material.values[30].w * fine.y - 0.5;
    }
    if (OwBound(kMapStrandDirection))
    {
        let flow = texExtra0.Sample(sampWrap, OwUv(input, kMapStrandDirection)).rg * 2.0 - 1.0;
        p.strands.along = normalize(flow.x * t + flow.y * b + 1e-5 * b);
    }
    // Off the strand itself, not the card it is drawn on.
    p.surface.normal = normalize(n - dot(n, p.strands.along) * p.strands.along);
    // What of light reaches it, and of what it mirrors.
    float2 dim = 1.0 + material.values[30].yz * fine.x;
    dim.x *= p.surface.occlusion;
    if ((how & kHairFur) != 0)
    {
        dim.y *= p.surface.occlusion;
        OwReadFur(input, noise, dim, gloss, p);
        return;
    }
    if ((how & kHairOccluded) != 0 && OwBound(kMapOcclusion))
        dim.y *= texOcclusion.Sample(sampWrap, OwUv(input, kMapOcclusion)).g;

    p.strands.shift = material.values[1].z * noise.x;
    p.strands.widths = material.values[0];
    p.strands.surroundings = material.values[1].xyw;
    p.strands.surroundings.x *= dim.x * dim.y;
    p.strands.highlight0 = material.values[2].rgb;
    p.strands.highlight1 = material.values[3].rgb;
    p.strands.scatter = material.values[4];
    if (material.options.z != 0.0)
        OwDye(input, p);
    if ((how & (kHairOverlay | kHairDarken)) != 0)
        p.surface.base = OwPaintRoots(input, p.surface.base, p.surface.normal, how);
    if (OwBound(kMapHighlightMask))
        dim.y *= texExtra4.Sample(sampWrap, OwUv(input, kMapHighlightMask)).r;
    p.strands.highlight0 *= dim.y;
    p.strands.highlight1 *= dim.y;
    p.surface.base *= dim.x;
    p.surface.occlusion = 1.0;
    if (material.values[3].w > 0.0 && OwBound(kMapGlowNoise))
    {
        let at = OwUv(input, kMapGlowNoise) + pass.surroundings.w * material.values[31].zw;
        p.surface.emission *= lerp(1.0, texExtra3.Sample(sampWrap, at).r, material.values[3].w);
    }
}

// The overlay, the upper layer and the small patterns over @p s, whose map's normal
// is @p slope. Returns how much there is of the upper layer.
float OwAddLayers(PSInput input, float2 slope, inout OwLayer s)
{
    let on = int(material.values[2].x);
    float3 tint = float3(1.0, 1.0, 1.0);
    if (OwBound(kMapOverlayColor))
        tint = 2.0 * texExtra0.Sample(sampWrap, OwUv(input, kMapOverlayColor)).rgb;
    let bumps = OwBound(kMapOverlayNormal);
    float2 bump = float2(0.0, 0.0);
    if (bumps)
        bump = OwMapSlope(texExtra1.Sample(sampWrap, OwUv(input, kMapOverlayNormal)).rgb) * material.values[2].y;
    if (on != kOverlayOnSecond)
        s.base *= tint;

    float upper = 0.0;
    if (material.options.z == 2.0)
    {
        float height = 0.0;
        if (OwBound(kMapLayerHeight))
            height = texOpacity.Sample(sampWrap, OwUv(input, kMapLayerHeight)).r;
        let lies = material.values[4].xy;
        if (lies.x != 0.0)
        {
            let there = saturate(abs(lies.x) * dot(normalize(input.normalWS), material.values[3].xyz) + lies.y);
            height += lies.x > 0.0 ? there : -there;
        }
        if (OwBound(kMapLayerColor))
        {
            upper = saturate(input.color.a + (height + input.color.a - 1.0) / clamp(input.color.g, 0.01, 1.0));
            var over = texExtra2.Sample(sampWrap, OwUv(input, kMapLayerColor)).rgb * material.values[2].z;
            if (on != kOverlayOnFirst)
                over *= tint;
            s.base = lerp(s.base, over, upper);
        }
        if (OwBound(kMapLayerPacked))
        {
            let packed = texExtra4.Sample(sampWrap, OwUv(input, kMapLayerPacked)).rgb;
            s.reflectance = lerp(s.reflectance, packed.r, upper);
            s.gloss = lerp(s.gloss, OwGloss(packed), upper);
        }
        float2 slopeOver = float2(0.0, 0.0);
        if (OwBound(kMapLayerNormal))
            slopeOver = OwMapSlope(texExtra3.Sample(sampWrap, OwUv(input, kMapLayerNormal)).rgb);
        // Over one layer alone the overlay makes that one twice as steep, which looks
        // like a slip of the game's but is how it looks there.
        if (bumps && on == kOverlayOnFirst)
            slope = 2.0 * OwNormalSlope(OwNormalOver(OwSlopeNormal(slope), bump));
        else if (bumps && on == kOverlayOnSecond)
            slopeOver = 2.0 * OwNormalSlope(OwNormalOver(OwSlopeNormal(slopeOver), bump));
        slope = lerp(slope, slopeOver, upper);
    }
    s.normal = OwSlopeNormal(slope);
    if (bumps && on != kOverlayOnFirst && on != kOverlayOnSecond)
        s.normal = OwNormalOver(s.normal, bump);

    // Two layers have a pattern each.
    OwAddPatterns(input, material.options.z == 2.0 ? float3(upper, 1.0 - upper, 0.0) : float3(1.0, 1.0, 1.0), s);
    if (OwBound(kMapGlossFactor))
    {
        let factor = texExtra5.Sample(sampWrap, OwUv(input, kMapGlossFactor)).r;
        s.gloss = saturate(s.gloss * material.values[2].w *
                           (material.values[3].w != 0.0 ? pow(max(factor, 1e-5), 2.2) : factor));
    }
    return upper;
}

// The room behind a window's pane in the place of @p base, whose alpha is how much is
// frame. @p b the bitangent, @p bend how far the normal leans; returns the light's share.
float OwAddRoom(PSInput input, float3 n, float3 t, float3 b, float2 bend, inout float3 base, float frame)
{
    let v = OwToEye(input.worldPos);
    let way = -float2(dot(t, v), dot(b, v));
    let how = material.values[5];
    let moved = float4(way, bend);
    float4 room = float4(0.0, 0.0, 0.0, 1.0);
    if (OwBound(kMapRoom))
        room = texExtra0.Sample(sampWrap, OwUv(input, kMapRoom) + moved.xy * material.values[0].xy +
                                              moved.zw * material.values[0].zw);
    float4 curtain = float4(0.0, 0.0, 0.0, 0.0);
    if (OwBound(kMapCurtain))
        curtain = texExtra1.Sample(sampWrap, OwUv(input, kMapCurtain) + moved.xy * material.values[1].xy +
                                                 moved.zw * material.values[1].zw);
    float light = 0.0;
    if (OwBound(kMapEmission))
        light = texEmission.Sample(sampWrap, OwUv(input, kMapEmission) + moved.xy * material.values[2].xy +
                                                 moved.zw * material.values[2].zw).r;
    if (how.z != 0.0)
        light *= (1.0 - frame) * lerp(how.x * room.r, how.y * curtain.a, curtain.a);
    let facing = max(saturate(dot(n, v)), 1e-5);
    let seen = lerp(room.rgb * material.values[3].rgb, curtain.rgb * material.values[4].rgb, curtain.a);
    base = lerp(base, seen, (1.0 - frame) * pow(facing, material.values[3].w));
    return light * pow(facing, material.values[4].w);
}

// What comes through a glass, what it mirrors, and the paint on it.
void OwReadGlass(PSInput input, inout OwPoint p)
{
    let v = material.values;
    let facing = saturate(dot(p.surface.normal, OwToEye(input.worldPos)));
    float3 ramp = float3(1.0, 1.0, 1.0);
    if (OwBound(kMapGlassRamp))
        ramp = saturate(texExtra0.Sample(sampClamp, float2(facing, 0.0)).rgb);
    float4 paint = float4(0.0, 0.0, 0.0, 0.0);
    var color = p.surface.base;
    if (OwBound(kMapGlassPaint))
    {
        paint = texExtra1.Sample(sampWrap, OwUv(input, kMapGlassPaint));
        if (v[11].w != 0.0)
        {
            let over = paint.r > v[10].w ? 2 : 0;
            color = saturate(paint.r * v[7 + over].w + v[6 + over].w) * v[7 + over].rgb + v[6 + over].rgb;
            paint = float4(v[10].rgb, v[11].w == 1.0 ? paint.g : (paint.g + paint.b) * 0.5);
        }
        paint = lerp(v[4], paint, ramp.b);
    }
    if (v[12].x != 0.0)
        p.surface.emission = v[11].rgb * p.surface.emission.r;
    // The more of it there is to look through the darker, past the tint without its colour.
    let tint = lerp(v[2].rgb, color, ramp.r);
    let deep = min(v[0].w / max(facing, 1e-5), v[0].w * 10.0);
    p.through = saturate((1.0 - paint.a) * (deep > 1.0 ? tint / deep : lerp(float3(1.0, 1.0, 1.0), tint, deep)));
    p.surface.base = paint.rgb * paint.a;
    p.surface.emission += v[3].rgb * (1.0 - ramp.g);
    let range = v[1].y - v[1].x;
    let at = saturate((facing - v[1].x) / (abs(range) < 1e-5 ? 1e-5 : range));
    p.mirrors = float2(1.0 - paint.a, at * at * (3.0 - 2.0 * at)) * v[1].z;
}

// The iris behind the cornea, and the white around it. The base colour is the picture as it
// is seen without a cornea, whose alpha is @p share: where the iris is.
void OwReadEye(PSInput input, float share, inout OwPoint p)
{
    let v = material.values;
    let right = normalize(input.color.xyz);
    let up = normalize(input.moreUvs.xyz);
    let forward = cross(right, up);
    let side = input.color.w > 0.0;
    let n = p.vertexNormal;
    let view = OwToEye(input.worldPos);

    // Where the bent view meets the iris, which lies flat under the dome of the eye.
    let size = v[0].x;
    let bend = 1.0 / v[0].z;
    let k = dot(n, view) * bend;
    let ray = (k - sqrt(max(k * k - bend * bend + 1.0, 0.0))) * n - bend * view;
    let at = (input.uv - 0.5) * size;
    let around = dot(at, at);
    let dome = around >= 0.25 ? 0.0 : 1.0 - saturate(1.0 - 2.0 * sqrt(0.25 - around));
    let deep = saturate(size * v[0].y - 1.0 + dome) / size;
    let moved = ray * (deep / (saturate(dot(forward, -ray)) + 1e-4));
    p.eye.share = OwBound(kMapBase) ? smoothstep(0.0, 1.0, share) : 0.0;
    var q = saturate(float2(side ? input.uv.x : 1.0 - input.uv.x, input.uv.y)) - 0.5;
    q = (q + p.eye.share * float2(dot(moved, right), -dot(moved, up))) * size;
    q *= min(1.0, v[0].w / max(length(q), 1e-5));

    let pupil = v[2].x * (OwBound(kMapPupilMask) ? texExtra1.Sample(sampClamp, q + 0.5).r : 0.0);
    let seen = (pupil * v[1].xy * (v[1].w - v[1].z) + v[1].z) * q + 0.5;
    let iris = OwBound(kMapBase) ? texBase.Sample(sampClamp, seen) : float4(0.0, 0.0, 0.0, 0.0);
    float2 slope = float2(0.0, 0.0);
    if (OwBound(kMapIrisNormal))
        slope = OwMapSlope(texExtra0.Sample(sampClamp, seen).rgb);
    let m = OwSlopeNormal(slope);
    p.eye.iris = normalize(m.x * right + m.y * up + m.z * forward);
    p.eye.wrap = v[3].xy;
    p.eye.highlight = v[3].z;

    let there = min(p.eye.share, iris.a);
    p.surface.base = p.surface.base * (1.0 - p.eye.share) + iris.rgb * there;
    p.surface.emission *= 1.0 - p.eye.share;
    if (material.head.z != 0.0 && OwBound(kMapEmission))
        p.surface.emission += texEmission.Sample(sampClamp, seen).rgb * (v[3].w * there);
    p.surface.roughness = 1.0 - saturate(lerp(v[2].y, v[2].z, p.eye.share));
    p.surface.reflectance = v[2].w;
    // Of what is to its outer side it mirrors less.
    let toSide = dot(reflect(-view, n), right) * (side ? -1.0 : 1.0);
    p.mirrors.y = 1.0 - smoothstep(0.0, 1.0, saturate(-2.0 * (toSide + 0.5)));
}

// How much of a decal there is, and what it is as a sheet over a surface that is lit
// already.
void OwReadDecal(PSInput input, inout OwPoint p)
{
    let there = OwBound(kMapOpacity) ? texOpacity.Sample(sampWrap, OwUv(input, kMapOpacity)).rg : float2(1.0, 1.0);
    let share = OwDecalHas(kDecalVertexAlpha) ? input.color.a : 1.0;
    p.opacity = saturate(there.r * share);
    p.bumps = saturate((OwDecalHas(kDecalNormalByRed) ? there.r : there.g) * share);
    p.through = lerp(1.0, p.surface.occlusion, OwDecalHas(kDecalBlendsOcclusion) ? p.bumps : 1.0).xxx;
    if (OwDecalHas(kDecalMultiplies))
        p.through *= 2.0 * lerp(float3(0.5, 0.5, 0.5), p.surface.base, p.opacity);
}

// Light mixed between two places of a flow, half a turn apart, as one starts again.
float4 OwFlowed(Texture2D map, float2 uv, float2 flow, float2 steps, float mix)
{
    return lerp(map.Sample(sampWrap, uv - steps.x * flow), map.Sample(sampWrap, uv - steps.y * flow), mix);
}

// The clouds' light, their opacity in .w.
float4 OwClouds(PSInput input)
{
    let time = pass.surroundings.w;
    let by = material.values[1];
    let how = material.values[2];
    let uv = OwUv(input, kMapEmission) + time * by.xy + by.zw * cos(time * how.xy);
    float2 flow = float2(0.0, 0.0);
    if (OwBound(kMapCloudFlow))
        flow = texExtra1.Sample(sampWrap, uv).rg * 2.0 - 1.0;
    let turn = frac(time * how.w);
    let steps = (float2(turn, frac(turn + 0.5)) - 0.5) * how.z;
    let mix = abs(1.0 - 2.0 * turn);
    var cloud = OwFlowed(texEmission, uv, flow, steps, mix);
    if ((int(material.options.z) & kSkyGreyClouds) != 0)
    {
        let grey = pow(max(cloud.r, 1e-5), 2.2);
        cloud = float4(grey, grey, grey, cloud.g);
    }
    if (OwBound(kMapCloudGlow))
    {
        let toward = saturate(-dot(OwToEye(input.worldPos), pass.keyDir.xyz)) + 0.001;
        cloud.rgb *= 1.0 + material.values[3].x * pow(toward, material.values[3].y) *
                               OwFlowed(texExtra0, uv, flow, steps, mix).r;
    }
    return cloud;
}

// A sky's map, whose texels are seen large: from one to the next in a curve. Half a
// texel on, as the game has it: it adds a random share of one, to hide the steps.
float3 OwSmoothed(Texture2D map, float2 uv)
{
    uint w, h;
    map.GetDimensions(w, h);
    let size = float2(w, h);
    let at = uv * size + 0.5;
    let t = frac(at);
    let smoothed = (floor(at) + t * t * (3.0 - 2.0 * t)) / size;
    return map.SampleGrad(sampWrap, smoothed, ddx(uv), ddy(uv)).rgb;
}

float3 OwStars(PSInput input)
{
    let uv = OwUv(input, kMapStars);
    let noise = texExtra0.SampleLevel(sampWrap, uv * material.values[3].z, 0.0).rg;
    let mask = texExtra1.Sample(sampClamp, uv).rg;
    let which = mask.r + noise.g;
    let color = texExtra2.SampleLevel(sampClamp, float2(which, 0.25), 0.0).rgb;
    let twinkle = texExtra2.SampleLevel(sampClamp, float2(which, 0.75), 0.0).rgb;
    let dark = saturate(OwSimplex(float2(twinkle.b * 100.0, pass.surroundings.w * material.values[3].w * twinkle.g)) +
                        0.01);
    return color * (mask.g * noise.r * (1.0 - dark * dark * dark * twinkle.r));
}

// All that an unlit surface shows of itself.
void OwReadUnlit(PSInput input, inout OwPoint p)
{
    let how = int(material.options.z);
    var light = p.surface.emission;
    if (material.head.y == 3.0 && OwBound(kMapEmission))
    {
        let cloud = OwClouds(input);
        light = cloud.rgb * material.head.w;
        p.opacity = cloud.w;
    }
    else if ((how & kSkySmoothed) != 0 && OwBound(kMapEmission))
        light = OwSmoothed(texEmission, OwUv(input, kMapEmission)) * material.head.w;
    let tint = material.values[0];
    light *= tint.rgb;
    if (tint.w > 0.0)
        light *= pow(saturate(dot(p.surface.normal, OwToEye(input.worldPos))) + 1e-5, tint.w);
    if (OwBound(kMapStars) && OwBound(kMapStarMask) && OwBound(kMapStarColors))
        light += OwStars(input);
    if ((how & kSkyAir) != 0)
    {
        let v = material.values;
        let air = OwAir(v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11], v[12]);
        light += air.Seen(-OwToEye(input.worldPos), pass.keyDir.xyz, pass.keyColor.rgb);
    }
    p.surface.emission = light;
}

OwPoint OwReadMaterial(PSInput input)
{
    let kind = OwKind();
    OwPoint p = {};
    p.mirrors = float2(1.0, 1.0);
    p.furGloss = -1.0;
    // The same on both sides, as the game has it: its meshes have a triangle for
    // each side that is meant to be seen, and hair's normals are those of the head.
    float3 n = normalize(input.normalWS);
    p.vertexNormal = n;
    let t = normalize(input.tangentWS.xyz);
    let b = input.tangentWS.w * cross(n, t);
    // What the eye sees of a relief is not where it looks at the surface.
    let gear = OwIsGear();
    var at = input;
    float height = 0.0;
    if (gear && OwGearHas(kGearRelief) && OwBound(kMapGearExtra))
    {
        let relief = OwLookInto(input, n, t, b);
        at.uv = relief.uv;
        height = relief.height;
    }
    // Sampled ahead of any branch on a sampled value: Dawn wants derivatives
    // under uniform control flow.
    float4 base = float4(0.5, 0.5, 0.5, 1.0);
    if (OwBound(kMapBase))
        base = texBase.Sample(sampWrap, OwUv(at, kMapBase));
    else if (kind == kKindGlass)
        base = float4(1.0, 1.0, 1.0, 1.0); // Clear.
    else if (material.head.z == 2.0 && OwBound(kMapEmission))
        base = float4(0.0, 0.0, 0.0, 1.0); // Nothing but light.
    float4 packed = float4(0.5, 0.3, 0.3, 0.0);
    if (OwBound(kMapPacked))
        packed = texPacked.Sample(sampWrap, OwUv(at, kMapPacked));
    float gloss = OwGloss(packed.rgb);
    float reflectance = packed.r;
    float occlusion = 1.0;
    if (material.options.w == 2.0)
    {
        gloss = OwBound(kMapPacked) ? packed.r : 0.3;
        reflectance = 0.25; // Which is 2%.
    }
    if (material.options.w == 1.0)
    {
        // Glossiness, occlusion; the reflectance is with the colour.
        gloss = OwBound(kMapPacked) ? packed.r : 0.3;
        occlusion = OwBound(kMapPacked) ? (packed.g + packed.b) * 0.5 : 1.0;
        reflectance = OwBound(kMapBase) ? base.a : 0.5;
    }
    else if (!gear && OwBound(kMapOcclusion))
        occlusion = texOcclusion.Sample(sampWrap, OwUv(at, kMapOcclusion)).r;
    else if (material.options.x == 2.0)
        occlusion = input.color.r;
    else if (material.options.x == 1.0 && OwBound(kMapBase))
        occlusion = texBase.Sample(sampWrap, OwUv(at, kMapOcclusion)).a;
    float3 emission = float3(0.0, 0.0, 0.0);
    if (material.head.z != 0.0 && OwBound(kMapEmission))
        emission = texEmission.Sample(sampWrap, OwUv(at, kMapEmission)).rgb;
    p.opacity = OwOpacity(input);

    float2 slope = float2(0.0, 0.0);
    if (OwBound(kMapNormal))
    {
        let smooth = gear && OwGearHas(kGearReliefSmooth);
        var texel = texNormal.Sample(sampWrap, smooth ? OwUv(input, kMapNormal) : OwUv(at, kMapNormal)).rgb;
        if (kind == kKindGlass && OwBound(kMapGlassBump))
        {
            let drift = pass.surroundings.w * material.values[5].xy;
            let bump = texExtra2.Sample(sampWrap, OwUv(input, kMapGlassBump) + drift).r;
            texel = float3((texel.xy - 0.5) * bump + 0.5, texel.z * bump);
        }
        slope = OwMapSlope(texel);
    }
    if (kind == kKindDecal)
    {
        // Every other occlusion counts as it is.
        occlusion = pow(max(occlusion, 1e-5), 2.2);
        if (OwDecalHas(kDecalReflectsByGloss))
            reflectance = gloss;
    }
    let more = kind == kKindStandard ? material.options.z : 0.0;
    let layered = more == 1.0 || more == 2.0;
    var m = OwSlopeNormal(slope);
    float upper = 0.0;
    if (layered)
    {
        OwLayer layer = { base.rgb, reflectance, gloss, occlusion, m };
        upper = OwAddLayers(input, slope, layer);
        base.rgb = layer.base;
        reflectance = layer.reflectance;
        gloss = layer.gloss;
        occlusion = layer.occlusion;
        m = layer.normal;
    }
    // The emission as a share of the base colour.
    let masked = material.head.z == 1.0 || material.head.z == 3.0;
    if (masked)
        p.glow = (material.head.z == 1.0 ? pow(max(emission.r, 1e-5), 2.2) : emission.r) * material.head.w;
    OwGear g = {};
    if (gear)
    {
        g.layer = { base.rgb, reflectance, gloss, occlusion, m };
        g.glow = p.glow;
        OwDress(input, n, t, b, height, g);
        base.rgb = g.layer.base;
        reflectance = g.layer.reflectance;
        gloss = g.layer.gloss;
        occlusion = g.layer.occlusion;
        m = g.layer.normal;
        p.glow = g.glow;
    }
    let patterned = (kind == kKindDecal || kind == kKindSkin) && OwBound(kMapDetailMask);
    if (patterned)
    {
        OwLayer layer = { base.rgb, reflectance, gloss, occlusion, m };
        OwAddPatterns(input, float3(1.0, 1.0, 1.0), layer);
        gloss = layer.gloss;
        occlusion = layer.occlusion;
        m = layer.normal;
    }
    if (gear || layered || patterned || OwBound(kMapNormal))
        n = normalize(m.x * t + m.y * b + m.z * n);
    if (more == 3.0)
        emission.r = OwAddRoom(input, n, t, b, m.xy, base.rgb, base.a);

    OwSurface s;
    s.model = kind == kKindSkin && OwBound(kMapSkinTable) ? kOwLightSkin : kOwLightOrdinary;
    s.base = base.rgb;
    s.normal = n;
    s.reflectance = reflectance;
    s.roughness = kind == kKindShell ? 1.0 - material.values[0].x : OwRoughness(gloss);
    s.occlusion = occlusion;
    s.emission = emission * material.head.w;
    s.bend = 0.0;
    s.sheen = g.sheen;
    s.held = g.wraps ? 1.0 : 0.0;
    s.coat = g.coat;
    s.coatNormal = n;
    s.glint = float2(0.0, 0.0);
    if (g.coat > 0.0)
    {
        s.model = kOwLightCoat;
        s.coatNormal = normalize(g.coatNormal.x * t + g.coatNormal.y * b + g.coatNormal.z * p.vertexNormal);
    }
    else if (g.cloth)
    {
        s.model = kOwLightCloth;
        s.roughness = OwRoughness(saturate(gloss) * 0.3);
    }
    p.shine = OwReadOwnLight(input, base.a, gloss, upper, s);
    p.surface = s;
    p.strands.along = b;
    if (kind == kKindHair)
    {
        OwReadHair(input, n, t, b, gloss, p);
    }
    else if (kind == kKindSkin)
    {
        float3 more = float3(0.0, 0.0, 0.0);
        if (OwBound(kMapSkinColor))
            more = texExtra0.Sample(sampWrap, OwUv(input, kMapSkinColor)).rgb;
        let how = int(material.options.z);
        if ((how & kSkinTeam) != 0)
        {
            let c = OwTeamColor(input, float4(p.surface.base, p.surface.reflectance));
            p.surface.base = c.rgb;
            p.surface.reflectance = c.w;
        }
        p.surface.base += more;
        if ((how & kSkinGlowColors) != 0 && material.head.w > 0.0)
        {
            let c = lerp(p.surface.base, material.values[0].rgb, saturate(p.glow / material.head.w));
            p.surface.base = lerp(c, material.values[0].rgb, saturate(p.glow));
        }
        if ((how & kSkinBendByColor) != 0)
            p.surface.bend = saturate(more.r * 3.0);
        else if (OwBound(kMapSkinCurvature))
            p.surface.bend = texExtra1.Sample(sampWrap, OwUv(input, kMapSkinCurvature)).r;
    }
    else if (kind == kKindStandard && more == 0.0 && OwBound(kMapRimMask))
    {
        let mask = texExtra0.Sample(sampWrap, OwUv(input, kMapRimMask)).rg;
        let facing = saturate(dot(n, OwToEye(input.worldPos)));
        [unroll]
        for (int i = 0; i < 2; ++i)
        {
            let rim = material.values[i];
            if (rim.w > 0.0)
                p.surface.base = lerp(p.surface.base, rim.rgb, saturate(1.0 - pow(facing, rim.w * gloss)) * mask[i]);
        }
    }
    else if (kind == kKindEye)
        OwReadEye(input, base.a, p);
    else if (kind == kKindUnlit)
        OwReadUnlit(input, p);
    else if (kind == kKindDecal)
        OwReadDecal(input, p);
    else if (kind == kKindGlass)
        OwReadGlass(input, p);
    else if (kind == kKindShell)
    {
        p.mirrors.y = material.values[0].y;
        p.opacity *= material.values[0].z;
        p.opacity *= p.opacity;
    }
    if (masked || gear)
        p.surface.emission = p.surface.base * p.glow;
    if (gear && OwGearHas(kGearSeenThrough))
        p.opacity = OwSeenThrough(p.opacity, saturate(dot(p.surface.normal, OwToEye(input.worldPos))));
    return p;
}

struct OwFamilies : IOwMaterial
{
    static int Kind()
    {
        return OwKind();
    }
    static int OwnLight()
    {
        return OwOwnLight();
    }
    static bool Through()
    {
        return OwKind() == kKindGlass;
    }
    static float2 Uv(PSInput input)
    {
        return OwUv(input, kMapBase);
    }
    static float Opacity(PSInput input)
    {
        return OwOpacity(input);
    }
    static OwPoint Read(PSInput input)
    {
        return OwReadMaterial(input);
    }
}
