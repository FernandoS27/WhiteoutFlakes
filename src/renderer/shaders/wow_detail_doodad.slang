// ============================================================================
// WhiteoutFlakes Renderer — WMO detail doodads (World of Warcraft MDDL).
//
// 12.1's `detaildoodad` VS/PS in their WMO permutations (VS 2, PS 2 + 4·shadows
// + 8·mode + 24·ramp): a model drawn once per 32-byte instance, rotated, made
// upright, scaled, swayed and pushed, faded by a dither with distance, and lit
// by a hemisphere, the sun or the instance's colour, and the clusters
// (RE_DETAIL_DOODAD_DRAW §4-5). Reconstructed against retail DXBC in
// Wc3Shaders/wow_re_shaders/{vertex,pixel}/detaildoodad. The pass constants
// are the WMO program's; as there, 12.1's view space is world space here, in
// renderer units, and its yards only where a distance is measured.
// ============================================================================

import wow_light;
import wmo_uber;

struct DetailDrawData
{
    float4x4 world;      // the placement, WMO space → world
    float4 upright[3];   // VS cb3: rows of the upright correction (w 0), identity when off
    // .x 1/placement scale (VS cb1[4].x), .y the draw's mode (0 lit, 1 lit then
    // unlit by texture 2's red, 2 additive), .z the colour ramp on, .w the
    // shadow: 1 the cascades
    float4 params;
    float4 wind;         // VS cb1[6]: (phase, speed, push strength, push radius)
    float4 pusher;       // VS cb1[7]: .xyz the pusher, WMO space
    float4 fade;         // VS cb2: (−k, k·d, 0, 0), yards
    float4 ramp;         // PS cb1: the ramp's log2-distance (scale, bias)
    WowLightBlock light; // PS cb8: diffuse.w 0 lights by the instance colour
    // .x fog: 1 the zone's list, 3 the interior record; .y the clusters on;
    // .z the clouds on
    float4 source;
    float4 cloud[5];     // PS cb0: 12.1's view → the game's XY, then (intensity, 1/scale, offset) per layer
}

[[vk::binding(2, 0)]] ConstantBuffer<DetailDrawData> detail : register(b2);

// Format 19 then the instance (`PBNT2_iD`), every attribute at semantic index 0.
struct DetailVSInput
{
    float3 position : POSITION;
    float4 uvSway   : TEXCOORD;     // uv0, then (sway weight, height factor)
    float2 uv1      : TANGENT;
    float4 normal   : NORMAL;       // the triangle's normal, .w the push weight
    float4 color    : COLOR;        // the instance colour (MOCV)
    float3 offset   : BINORMAL;     // the instance position, WMO space
    float4 rotation : BLENDINDICES; // axis, .w the half angle / π
    float4 scale    : BLENDWEIGHT;  // .x scale / 2, .y the sway phase
}

struct DetailPSInput
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;
    float4 worldPos : TEXCOORD0; // 12.1's view position
    float4 normalWS : TEXCOORD1; // the ground normal
    float4 uv       : TEXCOORD2; // .xy texture 0's, .zw texture 2's
    float2 fade     : TEXCOORD3; // .x the distance fade, .y the occluders' (1)
}

[shader("vertex")]
DetailPSInput vsDetailDoodad(DetailVSInput input)
{
    // The instance rotation as a quaternion: q = axis·sin h, c = cos h.
    float s, c;
    sincos(3.14151001 * input.rotation.w, s, c);
    let q = (input.rotation.xyz * 2.0 - 1.0) * s;
    let v = input.position;
    float3 p = v * (c * c - dot(q, q)) + q * (2.0 * dot(q, v)) + cross(q, v) * (2.0 * c);
    let hp = float4(p, 1.0);
    p = float3(dot(detail.upright[0], hp), dot(detail.upright[1], hp), dot(detail.upright[2], hp));
    p = p * dot(detail.params.xx, input.scale.xx) + input.offset;

    // The push, in the ground plane, and the sway.
    let d = input.offset - detail.pusher.xyz;
    let dn = d.xy * rsqrt(dot(d.xy, d.xy));
    let f = saturate(detail.wind.w - length(d));
    let push = detail.wind.z * (dn * 0.25 * (p.z - detail.pusher.z) * f);
    let sway = float2(cos(input.scale.y * 6.28302002 + detail.wind.x),
                      sin(detail.wind.x * 1.20000005 + 6.28302002 * input.scale.y));
    let amp = max(0.0599999987, 0.0599999987 * (detail.wind.y * (input.uvSway.w * input.uvSway.w)));
    p.xy = push * input.normal.w + ((input.uvSway.z * sway) * amp + p.xy);

    DetailPSInput o;
    let worldPos = mul(float4(p, 1.0), detail.world);
    o.position = mul(mul(worldPos, pass.view), pass.projection);
    o.color = input.color;
    o.worldPos = float4(worldPos.xyz, 1.0);
    let dist = length(worldPos.xyz - pass.cameraPosWS.xyz) * pass.fog.frame.w;
    o.fade = float2(saturate(dist * detail.fade.x + detail.fade.y), 1.0);
    let n = input.normal.xyz * 2.0 - 1.0;
    o.normalWS = float4(normalize(mul(float4(n, 0.0), detail.world).xyz), 0.0);
    o.uv = float4(input.uvSway.xy, input.uv1);
    return o;
}

// The detail shadow: one tap of the sun's cascade, faded out at the last one's
// edge (§5.4); the WMO batches' own take five.
float DetailCascadeShadow(float3 worldPos)
{
    let v = mul(float4(worldPos, 1.0), pass.view).xyz * pass.fog.frame.w;
    let p = float3(v.x, v.y, -v.z);
    let nc = asint(pass.shadowRows[46].x);
    uint last = asuint(pass.shadowRows[46].y) != 0 ? uint(nc - 2) : uint(nc - 1);
    last = min(last, 3u);
    uint found = 0;
    [loop]
    for (uint k = 0; k <= last; ++k)
    {
        if (pass.shadowRows[k * 6 + 5].x >= p.z)
            break;
        ++found;
    }
    let cascade = min(last, found);
    let row = cascade * 6;
    let farBlend = asuint(pass.shadowRows[46].y) != 0 && uint(nc - 1) == cascade;
    let hp = float4(p, 1.0);
    let sz = dot(pass.shadowRows[row + 2], hp) +
             kWmoCascadeBias[farBlend ? 4 : cascade] / (pass.shadowRows[row + 5].y + pass.shadowRows[row + 5].y);
    let proj = float3(dot(pass.shadowRows[row + 0], hp), dot(pass.shadowRows[row + 1], hp), sz) /
               dot(pass.shadowRows[row + 3], hp);
    let uv = proj.xy * 0.5 + 0.5;
    let sh = shadowCascades.SampleCmpLevelZero(shadowCompare, float3(uv, float(cascade)),
                                               min(max(0.0, proj.z), 0.999999881));
    float edge = 1.0;
    if (!((last != cascade) && !farBlend))
    {
        let a = saturate(uv - pass.shadowRows[row + 4].xy);
        let b = saturate(pass.shadowRows[row + 4].zw - uv);
        edge = min(min(1.0, 10.0 * min(min(a.x, a.y), min(b.x, b.y))), saturate(10.0 * (1.0 - proj.z)));
    }
    return edge * (sh - 1.0) + 1.0;
}

// The three cloud layers' shade at the pixel (§5.4): 12.1's view position to
// the game's XY, each layer scrolled and scaled.
float DetailClouds(float3 worldPos)
{
    let v = mul(float4(worldPos, 1.0), pass.view).xyz * pass.fog.frame.w;
    let p = float4(v.x, v.y, -v.z, 1.0);
    let w = float2(dot(p, detail.cloud[0]), dot(p, detail.cloud[1]));
    return saturate(detail.cloud[2].x * tex17.Sample(samp1, (w + detail.cloud[2].zw) * detail.cloud[2].y).x) +
           saturate(detail.cloud[3].x * tex18.Sample(samp1, (w + detail.cloud[3].zw) * detail.cloud[3].y).x) +
           saturate(detail.cloud[4].x * tex19.Sample(samp1, (w + detail.cloud[4].zw) * detail.cloud[4].y).x);
}

float3 DetailClusters(float3 worldPos, float3 n)
{
    float3 sum = float3(0.0, 0.0, 0.0);
    let count = detail.source.y > 0.5 ? int(pass.clusterCount.x + 0.5) : 0;
    [loop]
    for (int L = 0; L < count; ++L)
        sum += WowPointLightTerm(pass.clusterPos[L], pass.clusterColor[L], pass.clusterOuter[L],
                                 pass.clusterShape[L], pass.clusterAxis[L], pass.clusterCone[L], worldPos, n);
    return sum;
}

// The additive mode fogs toward black.
float4 DetailFog(float4 color, float3 worldPos)
{
    let additive = detail.params.y > 1.5;
    if (detail.source.x > 2.5)
        return WowApplyFog(pass.interiorFog, color, worldPos, 1.0, additive, true, 1.0);
    return WowApplyFog(pass.fog, color, worldPos, 1.0, additive, true, 1.0);
}

[shader("fragment")]
float4 psDetailDoodad(DetailPSInput i) : SV_Target
{
    // The dithered distance fade: a hash of the UV against one of the pixel.
    let hUv = frac(i.uv.y * (i.uv.x * 1.5707159 + 1.65926206) + 1.95707655);
    let hScr = frac(sin(dot(i.position.xy, float2(12.9898005, 78.2330017))) * 43758.5469);
    if ((hScr - hUv) * 0.5 + hUv - (1.0 - i.fade.y * i.fade.x) < 0.0)
        discard;

    let tex = tex0.Sample(samp0, i.uv.xy);
    float3 alb = tex.rgb;
    let mode = detail.params.y;
    if (detail.params.z > 0.5)
    {
        // The colour ramp: a 32³ LUT laid out 1024×32, weighted by the distance
        // ramp and texture 2's green.
        let P = (i.worldPos.xyz - pass.cameraPosWS.xyz) * pass.fog.frame.w;
        let w = tex4.SampleLevel(samp3, float2(log2(dot(P, P) + 2.32830644e-10) * detail.ramp.x * 0.5 +
                                                   detail.ramp.y, 0.0), 0.0).x;
        let cc = saturate(tex.rgb) * float3(0.96875, 0.96875, 31.0);
        let uvA = float2(cc.x * 0.03125 + 0.00048828125 + floor(cc.z) * 0.03125, cc.y + 0.015625);
        let uvB = float2(cc.x * 0.03125 + 0.00048828125 + ceil(cc.z) * 0.03125, cc.y + 0.015625);
        let lut = lerp(tex3.SampleLevel(samp3, uvA, 0.0).rgb, tex3.SampleLevel(samp3, uvB, 0.0).rgb, frac(cc.z));
        alb = lerp(tex.rgb, lut, w * tex2.Sample(samp2, i.uv.zw).y);
    }

    float3 C = alb;
    float A = tex.a;
    if (mode < 1.5)
    {
        let n = i.normalWS.xyz;
        let Lc = DetailClusters(i.worldPos.xyz, n);
        if (tex.a - 0.501960814 < 0.0)
            discard;
        let L = detail.light;
        float3 dirCol = L.diffuse.rgb;
        if (L.diffuse.w == 0.0)
        {
            let m = max(i.color.z, max(i.color.x, i.color.y));
            dirCol = m > 1.0 ? i.color.rgb / m : i.color.rgb;
        }
        float fall = 1.0;
        if (L.attenuation.z > 0.0)
            fall = 1.0 - saturate(L.attenuation.y * (length(L.position.xyz - i.worldPos.xyz) - L.attenuation.x));
        let u = n.z;
        let ndl = dot(-L.direction.xyz, n);
        let H = (u >= 0.0) ? (L.horizon.rgb + u * (L.sky.rgb - L.horizon.rgb))
                           : (L.horizon.rgb - u * (L.ground.rgb - L.horizon.rgb));
        let amb = H * 0.699999988 + 0.400000036 * (H * (ndl * 0.5 + 0.5));
        float sh = 1.0;
        if (detail.params.w > 0.5)
        {
            let clouds = detail.source.z > 0.5 ? DetailClouds(i.worldPos.xyz) : 0.0;
            sh = DetailCascadeShadow(i.worldPos.xyz) * (1.0 - min(1.0, clouds));
        }
        let lit = ((dirCol * max(0.0, ndl)) * sh * fall + amb) * alb;
        C = sqrt(lit * lit + (alb * alb) * Lc);
        if (mode > 0.5)
        {
            // Unlit where texture 2's red says: the graded albedo, or the raw texel.
            let target = detail.params.z > 0.5 ? float4(alb, tex.a) : tex;
            let CA = lerp(float4(C, A), target, tex2.Sample(samp2, i.uv.zw).x);
            C = CA.rgb;
            A = CA.a;
        }
    }
    return DetailFog(float4(C, A), i.worldPos.xyz);
}
