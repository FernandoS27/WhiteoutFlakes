// ============================================================================
// WhiteoutFlakes Renderer — Overwatch's light.
//
// What a surface is to the light, and the game's sums over it: a sun that is
// not divided by pi, a GGX highlight, what the surroundings give and reflect,
// light spreading in skin by a lookup, and two highlights along a strand of
// hair. The surroundings are one of the game's own maps, read from the install
// (io/ow/ow_environment.h).
//
// Lit twice from here: by ow_standard.slang where a surface is drawn into the
// scene, and by ow_lights.slang where the G-buffer holds it.
// ============================================================================

import ow_nodes;

// Per-backend binding shifts: see m2_combiners.slang for why these must be
// stated. Left to itself Slang co-locates textures with the CBs in set 0. For every file
// that imports this one.
#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct OwPassData
{
    float4x4 view;
    float4x4 projection;
    float4x4 invViewProj;
    float4 cameraPosWS;
    // The left-handed view's forward axis and offset: linear depth for the
    // G-buffer, as GTAO rebuilds positions in.
    float4 depthAxis;
    float4 keyDir; // .xyz toward the light
    float4 keyColor;
    // .x the cube is bound, .y its mip for a fully rough surface, .z scales the
    // light a hero gathers, .w the scene's clock in seconds
    float4 surroundings;
    float4 irradiance[3]; // OwEnvironment::Irradiance's channels
    // World to the key light's clip space (row vectors, depth 0..1); .x on,
    // .y a texel in UV, .z the normal offset.
    float4x4 shadowMatrix;
    float4 shadowParams;
}

[[vk::binding(0, 0)]] ConstantBuffer<OwPassData> pass : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 14, 1)]] TextureCube texSurroundings : register(t14);
[[vk::binding(WF_PS_BIND_OFFSET + 15, 1)]] DepthTexture2DArray texShadow : register(t15);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState sampWrap : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState sampClamp : register(s1);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 2)]] SamplerComparisonState sampShadow : register(s3);

// OwLightModel (ow_gbuffer.h).
static const int kOwLightOrdinary = 0;
static const int kOwLightSkin = 1;
static const int kOwLightCloth = 2;
static const int kOwLightLeaves = 3;
static const int kOwLightCoat = 4;
static const int kOwLightNone = 5; // It is its own light, its colour times its emission.
static const int kOwLightGlint = 6; // An ordinary surface with crystals in it.

struct OwSurface
{
    int model;
    float3 base;
    float3 normal;
    // The packed map's red: up to a half a dielectric's, a half being 3.5%,
    // and from there to one how metallic the surface is.
    float reflectance;
    float roughness;
    float occlusion;
    // As it leaves the surface, whatever the light.
    float3 emission;
    float bend; // Skin's.
    float3 sheen; // What cloth reflects; the colour of the light that comes through leaves.
    // How much of that leaves hold back; 1 where light wraps around cloth; what is left of
    // the light around among crystals.
    float held;
    float coat;   // The glossiness of a second coat,
    float3 coatNormal; // and its normal.
    float2 glint; // How strongly crystals flash, and at which angle.
}

// What OwSurface::reflectance says. Glass and the layer over an eye bring their own.
struct OwReflectance
{
    float3 f0;
    float strength; // Of the highlight; under a half of the usual reflectance it fades.
    float metal;
}

// Of what has a constant for it.
OwReflectance OwReflectanceOf(float3 f0)
{
    OwReflectance r;
    r.f0 = f0;
    r.strength = 1.0;
    r.metal = 0.0;
    return r;
}

OwReflectance OwReflectanceOf(OwSurface s)
{
    OwReflectance r;
    if (s.model == kOwLightCloth)
        return OwReflectanceOf(s.sheen);
    r.metal = saturate(s.reflectance * 2.0 - 1.0);
    r.metal *= r.metal;
    r.strength = saturate(s.reflectance * 4.0);
    let plain = 0.02 + 0.06 * saturate(s.reflectance - 0.25);
    r.f0 = lerp(float3(plain, plain, plain), s.base, r.metal);
    return r;
}

// Into the left-handed view, and back.
float3 OwViewNormal(float3 normal)
{
    let v = mul(float4(normal, 0.0), pass.view).xyz;
    return normalize(float3(v.xy, dot(normal, pass.depthAxis.xyz)));
}

float3 OwWorldNormal(float3 viewNormal)
{
    let right = float3(pass.view[0][0], pass.view[1][0], pass.view[2][0]);
    let up = float3(pass.view[0][1], pass.view[1][1], pass.view[2][1]);
    return normalize(viewNormal.x * right + viewNormal.y * up + viewNormal.z * pass.depthAxis.xyz);
}

float3 OwToEye(float3 worldPos)
{
    return normalize(pass.cameraPosWS.xyz - worldPos);
}

// The scene's side targets, as GTAO reads them: the depth along the view, and
// the view normal, which has to face the camera (m3_standard.slang,
// M3SidecarNormal).
float OwLinearDepth(float3 worldPos)
{
    return dot(worldPos, pass.depthAxis.xyz) + pass.depthAxis.w;
}

float4 OwSidecarNormal(float3 normal)
{
    var n = OwViewNormal(normal);
    if (n.z > 0.0)
        n = -n;
    return float4(n * 0.5 + 0.5, 0.0);
}

// GGX with Schlick's shadowing, times N.L: the game's highlight, with the pi of
// its light left out as in the diffuse.
float OwHighlight(float ndotl, float ndotv, float ndoth, float roughness)
{
    let a = max(roughness * roughness, 0.001);
    let a2 = a * a;
    let d = ndoth * ndoth * (a2 - 1.0) + 1.0;
    let k = (roughness + 1.0) * (roughness + 1.0) * 0.125;
    return 0.25 * a2 * ndotl / max(d * d * (ndotv * (1.0 - k) + k) * (ndotl * (1.0 - k) + k), 1e-7);
}

float3 OwFresnel(float3 f0, float ldoth)
{
    return f0 + (1.0 - f0) * pow(1.0 - ldoth, 5.0);
}

// What a surface reflects of even surroundings, `f0 * x + y`: the split sum as
// a fitted polynomial.
float2 OwEnvironmentTerm(float roughness, float ndotv)
{
    let c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    let c1 = float4(1.0, 0.0425, 1.04, -0.04);
    let r = roughness * c0 + c1;
    let a004 = min(r.x * r.x, exp2(-9.28 * ndotv)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + r.zw;
}

// OwEnvironment::Irradiance::Toward.
float3 OwIrradiance(float3 n)
{
    float3 gathered;
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        let c = pass.irradiance[i];
        let len = max(length(c.xyz), 1e-6);
        let r = min(len / max(c.w, 1e-6), 1.0);
        let facing = saturate(dot(n, c.xyz) / len * 0.5 + 0.5);
        let lobe = pow(max(facing, 1e-6), 2.0 * r + 1.0) * (2.0 * r + 2.0);
        gathered[i] = c.w * ((1.0 - lobe) * (1.0 - r) / (1.0 + r) + lobe);
    }
    return gathered;
}

// What comes from a direction, blurred for the roughness. The renderer's space
// into the game's, whose cubes are looked up with Z negated.
float3 OwReflected(float3 dir, float roughness)
{
    float3 from;
    if (pass.surroundings.x == 0.0)
    {
        from = OwIrradiance(dir);
    }
    else
    {
        let mip = saturate((roughness - 0.015) * 1.01523) * pass.surroundings.y;
        from = texSurroundings.SampleLevel(sampClamp, float3(dir.y, dir.z, -dir.x), mip).rgb;
    }
    return from;
}

// How much of what it would mirror reaches a place that is hidden by @p occlusion:
// less the rougher it is, and the straighter it is looked at.
float OwMirrorShare(float occlusion, float ndotv, float roughness)
{
    return (saturate(occlusion - 1.0 + pow(max(abs(ndotv) + occlusion, 1e-5), 1.0 - roughness)) + occlusion) * 0.5;
}

// @p n the face's own normal, not the map's.
float OwKeyShadow(float3 worldPos, float3 n)
{
    if (pass.shadowParams.x == 0.0)
        return 1.0;
    let p = mul(float4(worldPos + n * pass.shadowParams.z, 1.0), pass.shadowMatrix);
    let uv = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    if (any(uv < 0.0) || any(uv > 1.0))
        return 1.0;
    let depth = clamp(p.z, 1e-5, 1.0);
    float sum = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
        [unroll]
        for (int x = -1; x <= 1; ++x)
            sum += texShadow.SampleCmpLevelZero(
                sampShadow, float3(uv + float2(x, y) * (1.5 * pass.shadowParams.y), 0.0), depth);
    return sum / 9.0;
}

struct OwLit
{
    float3 diffuse;
    float3 specular;
}

OwLit OwUnlit()
{
    OwLit o;
    o.diffuse = float3(0.0, 0.0, 0.0);
    o.specular = float3(0.0, 0.0, 0.0);
    return o;
}

// What a light of @p through and @p spread gives @p s: how much of it arrives,
// by colour, and how it falls off with the angle. From behind nothing of it is
// mirrored away.
void OwLightSurface(OwSurface s, OwReflectance r, float3 l, float3 v, float3 light, float3 through, float3 spread,
                    inout OwLit o)
{
    let h = normalize(l + v);
    let f = OwFresnel(r.f0, saturate(dot(l, h)));
    let highlight = r.strength * OwHighlight(saturate(dot(s.normal, l)), abs(dot(s.normal, v)),
                                             saturate(dot(s.normal, h)), s.roughness);
    // Skin loses in every colour what it mirrors in red.
    let lost = s.model == kOwLightSkin ? f.rrr : f;
    let kept = dot(s.normal, l) > 0.0 ? 1.0 - lost : float3(1.0, 1.0, 1.0);
    o.diffuse += kept * s.base * (1.0 - r.metal) * light * through * spread;
    o.specular += f * light * through * highlight;
}

// Cloth this rough has a highlight of its own, brightest toward its edges; smoother
// cloth has the usual one. Either way the roughness is spread over what is left.
static const float kOwRoughCloth = 0.85;

float OwClothRoughness(float roughness)
{
    return roughness < kOwRoughCloth ? saturate(roughness - 0.7) * 2.66667 + 0.2
                                     : saturate(roughness - kOwRoughCloth) * 3.33333 + 0.5;
}

// Charlie's distribution with Neubelt's shadowing, times N.L.
float OwClothHighlight(float ndotl, float ndotv, float ndoth, float roughness)
{
    let a = max(roughness * roughness, 0.001);
    let p = 1.0 / (a * a);
    return 0.125 * ndotl * (p + 2.0) * pow(max(1.0 - ndoth * ndoth, 1.0 / 128.0), 0.5 * p) /
           max(ndotv + ndotl - ndotv * ndotl, 1e-5);
}

// What that reflects of even surroundings: its integral, fitted to within a hundredth.
float OwClothTerm(float roughness, float ndotv)
{
    let r = float3(1.0, roughness, roughness * roughness);
    return exp2(dot(r, float3(5.245, -11.09, 5.333)) + dot(r, float3(-12.191, 22.663, -12.096)) * sqrt(ndotv) +
                dot(r, float3(-18.227, 32.686, -15.172)) * ndotv * ndotv);
}

void OwLightRoughCloth(OwSurface s, OwReflectance r, float3 l, float3 v, float3 light, inout OwLit o)
{
    let h = normalize(l + v);
    let nl = dot(s.normal, l);
    let f = OwFresnel(r.f0, saturate(dot(l, h)));
    let spread = s.held > 0.5 ? saturate((nl + 0.5) / 2.25) : saturate(nl);
    o.diffuse += (1.0 - 0.5 * saturate(f)) * s.base * s.occlusion * light * spread;
    o.specular += r.f0 * light *
                  OwClothHighlight(saturate(nl), abs(dot(s.normal, v)), saturate(dot(s.normal, h)),
                                   OwClothRoughness(s.roughness));
}

// Of the light on their other side, how much comes through leaves: what falls on it,
// or what shines toward the eye.
float OwThroughLeaves(float held, float nl, float ldoth)
{
    let toward = pow(saturate(1.0 - 2.0 * ldoth * ldoth), 4.0);
    return lerp(toward, saturate(-nl), held) * (1.0 - held) * (1.0 - smoothstep(0.0, 0.15, nl));
}

// A crystal flashes where @p mirrored , the cosine between the light and the way the eye
// is mirrored, is just its own.
float OwGlint(float2 glint, float mirrored)
{
    let off = abs(mirrored + 1.0 - 2.0 * frac(glint.y));
    return glint.x * pow(1.0 - smoothstep(0.0, 0.1, off), 5.0);
}

// A clear coat over all of it, which takes from below what it mirrors.
void OwLightCoat(OwSurface s, float3 l, float3 v, float3 light, inout OwLit o)
{
    let h = normalize(l + v);
    let ldoth = max(saturate(dot(l, h)), 1e-3);
    let ndoth = saturate(dot(s.coatNormal, h));
    let roughness = OwRoughness(s.coat);
    let a = max(roughness * roughness, 0.001);
    let d = ndoth * ndoth * (a * a - 1.0) + 1.0;
    let f = 0.96 * pow(1.0 - ldoth, 5.0);
    o.diffuse *= 0.96 - f;
    o.specular *= 0.96 - f;
    o.specular += light * (a * a / (d * d) * saturate(dot(s.coatNormal, l)) * 0.25 / (ldoth * ldoth) * (f + 0.04));
}

// Any surface but skin, an eye or hair.
void OwLightPlain(OwSurface s, OwReflectance r, float3 l, float3 v, float3 light, float shadow, inout OwLit o)
{
    let arriving = light * shadow;
    if (s.model == kOwLightCloth && s.roughness >= kOwRoughCloth)
    {
        OwLightRoughCloth(s, r, l, v, arriving, o);
        return;
    }
    if (s.model == kOwLightCloth)
        s.roughness = OwClothRoughness(s.roughness);
    let nl = dot(s.normal, l);
    let spread = saturate(nl);
    OwLit lit = OwUnlit();
    OwLightSurface(s, r, l, v, arriving, float3(1.0, 1.0, 1.0), float3(spread, spread, spread), lit);
    if (s.model == kOwLightGlint)
    {
        let mirrored = dot(reflect(-v, s.normal), l);
        lit.specular += arriving * (20.0 * smoothstep(-0.5, -0.25, mirrored) * OwGlint(s.glint, mirrored));
    }
    if (s.model == kOwLightCoat)
        OwLightCoat(s, l, v, arriving, lit);
    // Only leaves are not shaded by what they hide of each other.
    let share = s.model == kOwLightLeaves ? 1.0 : s.occlusion;
    o.diffuse += lit.diffuse * share;
    o.specular += lit.specular * share;
    if (s.model == kOwLightLeaves)
        o.diffuse += s.sheen * arriving * OwThroughLeaves(s.held, nl, saturate(dot(l, normalize(l + v))));
}

// The lookup's upper half is light by its angle, the lower a shadow's edge by
// its depth; the rows go by the bend and by the angle.
void OwLightSkin(OwSurface s, OwReflectance r, Texture2D table, float3 l, float3 v, float3 light, float shadow,
                 inout OwLit o)
{
    let nl = dot(s.normal, l);
    let spread = table.SampleLevel(sampClamp, float2(nl * 0.5 + 0.5, s.bend * 0.484375), 0.0).rgb;
    let edge = table.SampleLevel(sampClamp, float2(shadow, (1.0 - saturate(nl)) * 0.40625 + 0.515625), 0.0).rgb;
    let through = lerp(float3(shadow, shadow, shadow), edge, saturate(s.bend * 10.0));
    OwLightSurface(s, r, l, v, light * s.occlusion, through, spread, o);
}

// Beside OwSurface, whose normal is the cornea's.
struct OwEyeball
{
    float3 iris; // The normal of what lies behind it.
    float share; // How much is iris and not white.
    float2 wrap; // How far light wraps on the white, and how sharply it ends.
    float highlight;
}

void OwLightEye(OwSurface s, OwReflectance r, OwEyeball e, float3 l, float3 v, float3 light, inout OwLit o)
{
    let h = normalize(l + v);
    let ldoth = saturate(dot(l, h));
    let nl = dot(s.normal, l);
    let wrapped = pow(max(saturate((nl + e.wrap.x) / (1.0 + e.wrap.x)), 1e-5), e.wrap.y) * (e.wrap.y + 1.0) /
                  (2.0 * (1.0 + e.wrap.x));
    let spread = lerp(wrapped, saturate(dot(e.iris, l)), e.share);
    o.diffuse += (1.0 - OwFresnel(r.f0, ldoth)) * s.base * (1.0 - r.metal) * light * spread;
    o.specular += OwFresnel(e.highlight.xxx, ldoth) * light * r.strength *
                  OwHighlight(saturate(nl), abs(dot(s.normal, v)), saturate(dot(s.normal, h)), s.roughness);
}

// The surroundings: what they give and what of them is mirrored, @p share of which
// reaches the place.
void OwLightAround(OwSurface s, OwReflectance r, float3 v, float share, inout OwLit o)
{
    let nv = saturate(dot(s.normal, v));
    let env = OwEnvironmentTerm(s.roughness, nv);
    var reflectance = r.f0 * env.x + env.y;
    if (s.model == kOwLightCloth && s.roughness >= kOwRoughCloth)
        reflectance = r.f0 * OwClothTerm(OwClothRoughness(s.roughness), nv);
    var gathered = OwIrradiance(s.normal) * (s.occlusion * pass.surroundings.z);
    if (s.model == kOwLightGlint)
    {
        // They flash in it too, as if it all came from where the sun is.
        o.specular += gathered * OwGlint(s.glint, dot(reflect(-v, s.normal), pass.keyDir.xyz));
        gathered *= s.held;
    }
    o.diffuse += s.base * (1.0 - r.metal) * gathered * (1.0 - saturate(reflectance));
    var mirrored = OwReflected(reflect(-v, s.normal), s.roughness) * reflectance;
    if (s.model == kOwLightCoat)
    {
        let roughness = OwRoughness(s.coat);
        let over = OwEnvironmentTerm(roughness, saturate(dot(s.coatNormal, v)));
        // The game lays it under the surface's own reflectance too, less how much that is in red.
        mirrored += OwReflected(reflect(-v, s.coatNormal), roughness) * (0.04 * over.x + over.y) * reflectance /
                    max(reflectance.r, 1e-4);
    }
    o.specular += mirrored * (r.strength * share);
}

// ---- Hair --------------------------------------------------------------------

// Beside OwSurface, whose normal is off the strand, not the card it is drawn on.
struct OwStrands
{
    float3 along;
    float shift;
    // The first highlight's width and the second's, then how far each leans.
    float4 widths;
    float3 highlight0;
    float3 highlight1;
    float4 scatter;     // Its colour, and how far light wraps.
    float3 surroundings; // How much of them it mirrors, how sharply that narrows, and their glossiness.
}

// Along the strand where the first highlight sees it.
float3 OwLeaned(OwSurface s, OwStrands t)
{
    return normalize(t.along + (t.widths.z + t.shift) * s.normal);
}

// How much of the surroundings a strand along @p axis mirrors toward the eye.
float OwNarrowed(float3 axis, float3 v, float falloff)
{
    return pow(max(abs(dot(axis, v)), 1e-4), falloff) * 0.876 + 0.124;
}

// One of a strand's two highlights: a ring around it, @p width wide, leaning
// along it by @p shift.
float OwStrandHighlight(OwSurface s, float3 strand, float3 h, float width, float shift)
{
    let leaned = normalize(strand + shift * s.normal);
    let across = dot(cross(strand, s.normal), h);
    let away = saturate(dot(s.normal, h));
    let along = dot(leaned, h) / max(width, 0.01);
    let q = across * across + away * away + along * along;
    return 0.25 / (max(width, 0.01) * max(q * q, 1e-4));
}

void OwLightHair(OwSurface s, OwStrands t, float3 l, float3 v, float3 light, inout OwLit o)
{
    let nl = dot(s.normal, l);
    let h = normalize(l + v);
    let wrap = t.scatter.w;
    o.diffuse += s.base * light * saturate(nl + t.scatter.rgb) * (saturate(nl + wrap) / ((1.0 + wrap) * (1.0 + wrap)));
    o.specular += (OwStrandHighlight(s, t.along, h, t.widths.x, t.widths.z + t.shift) * t.highlight0 +
                   OwStrandHighlight(s, t.along, h, t.widths.y, t.widths.w + t.shift) * t.highlight1) *
                  light * (saturate(nl * 0.5) * saturate(dot(s.normal, v) * 100.0));
}

void OwLightHairAround(OwSurface s, OwStrands t, float3 v, inout OwLit o)
{
    let roughness = 1.0 - saturate(t.surroundings.z);
    let env = OwEnvironmentTerm(roughness, saturate(dot(s.normal, v)));
    let mirrored = 0.124 * env.x + env.y;
    o.diffuse += s.base * OwIrradiance(s.normal) * (s.occlusion * pass.surroundings.z * (1.0 - saturate(mirrored)));
    o.specular += OwReflected(reflect(-v, s.normal), roughness) *
                  (mirrored * OwNarrowed(OwLeaned(s, t), v, t.surroundings.y) * t.surroundings.x);
}

// ---- Fur ---------------------------------------------------------------------

// Beside OwSurface, whose normal leans along the strands.
struct OwFur
{
    float3 side;      // Across them,
    float3 along;     // and along them.
    float2 widths;    // Of its highlight that way.
    float4 highlight; // Its colour where it faces the eye, and the power it goes to white by.
    float4 scatter;   // OwStrands'.
    float through;    // How much light comes through its edge.
    float mirrors;    // How much of the surroundings it mirrors.
}

// The greater of two colours, eased where they are close.
float3 OwSoftMax(float3 a, float3 b)
{
    let apart = a - b;
    return 0.5 * (a + b - 0.35 + sqrt(apart * apart + 0.1225));
}

void OwLightFur(OwSurface s, OwReflectance r, OwFur f, float3 l, float3 v, float3 light, inout OwLit o)
{
    let h = normalize(l + v);
    let nl = dot(s.normal, l);
    let nv = saturate(dot(s.normal, v));
    let away = pow(max(1.0 - nv, 1e-5), 5.0);
    let base = s.base * (1.0 - r.metal) * s.occlusion;
    let passed = saturate((1.0 - r.f0) * (1.0 - pow(1.0 - saturate(dot(l, h)), 5.0)));
    let fresnel = saturate(1.0 - passed * passed * passed);

    let wrap = f.scatter.w;
    o.diffuse += base * (1.0 - fresnel) * light * saturate(nl + f.scatter.rgb) *
                 (saturate(nl + wrap) / ((1.0 + wrap) * (1.0 + wrap)));
    // From behind it.
    o.diffuse += OwSoftMax(base, f.scatter.rgb) * light *
                 (f.through * away * saturate(dot(l, pass.depthAxis.xyz)));
    if (nl <= 0.0001 || nv <= 0.0001)
        return;
    let tint = OwSoftMax(s.base, f.highlight.rgb);
    let across = dot(f.side, h);
    let along = dot(f.along, h);
    let facing = saturate(dot(s.normal, h));
    let w = f.widths;
    let q = across * across / max(w.x * w.x, 1e-4) + facing * facing + along * along / max(w.y * w.y, 1e-4);
    let shape = pow(nv * saturate(nl), (w.x + w.y) * 0.21875 + 0.4375) * 0.31831 / max(q * q * w.x * w.y, 1e-4);
    o.specular += fresnel * lerp(tint, float3(1.0, 1.0, 1.0), pow(max(1.0 - nv, 1e-5), f.highlight.w)) * light *
                  (0.25 * r.strength * s.occlusion * shape / nv);
}

void OwLightFurAround(OwSurface s, OwReflectance r, OwFur f, float gloss, float3 v, inout OwLit o)
{
    let nv = saturate(dot(s.normal, v));
    let env = OwEnvironmentTerm(1.0 - gloss, nv);
    let mirrored = r.f0 * env.x + env.y;
    let base = s.base * (1.0 - r.metal);
    let gathered = OwIrradiance(s.normal) * base * (1.0 - saturate(mirrored)) * pass.surroundings.z;
    let e = exp2(-8.80044 * nv);
    let edge = exp2(-4.40022 * nv) * (1.0 - e) * 0.901639 + e;
    o.diffuse += gathered * s.occlusion;
    o.diffuse += gathered * OwSoftMax(base * s.occlusion, f.scatter.rgb) * (3.14159 * f.through * edge);
    o.specular += OwReflected(reflect(-v, s.normal), 1.0 - gloss) * mirrored *
                  (r.strength * s.occlusion * f.mirrors);
}
