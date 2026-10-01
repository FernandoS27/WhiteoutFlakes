// ============================================================================
// WhiteoutFlakes Renderer — WMO batches (World of Warcraft `.wmo`).
//
// The shader half of WmoShading: a port of 12.1's `uber` VS/PS, the program
// every legacy MOMT batch draws with (WMO_RE.md B §0), and of `prepassmapobj`.
// One program serves every MOMT shader; the shader index is a constant, as in
// 12.1 (`cb2[4].x`), not a permutation. Reconstructed and validated per
// permutation against retail DXBC in Wc3Shaders/wow_re_shaders/{pixel,vertex}/
// uber and prepassmapobj.
//
// 12.1 works in its view space (+z forward, yards); this works in world space
// in renderer units, as m2_combiners.slang does, and turns into 12.1's view
// only where the math is not rotation-invariant: the sphere map, the
// reflection coordinate, the parallax frame and the emissive fade's depth.
// ============================================================================

import debug_view;
import wow_light;

struct WmoPassData
{
    float4x4 view;
    float4x4 projection;
    float4 cameraPosWS;
    WowFogSet fog;
    WowFogSet interiorFog; // 12.1's record 0 alone: the interior fog
    float4 viewAxis;
    float4 clusterCount;
    float4 clusterPos[kWowClusterLights];
    float4 clusterColor[kWowClusterLights];
    float4 clusterOuter[kWowClusterLights];
    float4 clusterShape[kWowClusterLights];
    float4 clusterAxis[kWowClusterLights];
    float4 clusterCone[kWowClusterLights];
    float4 shadowRows[47];
    float4 aoParams; // .x 12.1's k, the AO's weight on the light buffer (cb8[8].z)
}

struct WmoDrawData
{
    float4x4 world;
    // 12.1's two texture matrices as its cb1[0..3] holds them: u' = dot(row.xyw, (u, v, 1)).
    float4 texRows[4];
    WowLightBlock light; // cb8: the primary lighting mode's colours and the sun
    // cb0[18..21]: the second lighting mode's sky, ground, horizon and direct.
    float4 light2Sky;
    float4 light2Ground;
    float4 light2Horizon;
    float4 light2Direct;
    // .x the MOMT shader (cb2[4].x), .y the vertex light mode (cb2[1].w),
    // .z the alpha mode (cb0[24].x), .w the pixel light mode (cb0[24].y)
    int4 material;
    // .xyz the UV generators (cb2[1].xyz), .w dual lighting (cb0[24].w)
    int4 uvGen;
    // .x the env-UV mode (cb0[5].y), .y the group's exterior flag (cb1[8].z),
    // .zw the emissive fade's scale and bias (cb1[8].xy)
    float4 params;
    float4 extensionColor; // cb2[5], MOMX's colour
    // .x light source: 1 the light buffer, 2 the clusters; .y shadow source:
    // 1 the mask, 2 the cascades; .z fog: 0 none (12.1's "no fog" record 8),
    // 1 the zone's list, 2 the list and the interior record across a
    // transition (cb0[24].z), 3 the interior record; .w the
    // ambient add's scale (cb8[8].w)
    float4 source;
}

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(0, 0)]] ConstantBuffer<WmoPassData> pass : register(b0);
[[vk::binding(1, 0)]] ConstantBuffer<WmoDrawData> draw : register(b1);
[[vk::binding(3, 0)]] ConstantBuffer<DebugViewData> debugView : register(b3);

// ---- Interstage signature --------------------------------------------------

// Every attribute at semantic index 0: the toolchain cannot round-trip a
// non-zero one (m2_combiners.slang's VSInput says why), so the UV pairs bind
// under TEXCOORD and TANGENT and the second and third colours under the two
// blend semantics, which nothing else here uses.
struct WmoVSInput
{
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float4 uv01     : TEXCOORD0;    // MOTV sets 0 and 1
    float4 uv23     : TANGENT;      // MOTV sets 2 and 3
    float4 color0   : COLOR0;       // MOCV set 0, after the load-time fix-ups
    float4 color1   : BLENDWEIGHT;  // MOCV set 1
    float4 color2   : BLENDINDICES; // MOC2
}

struct WmoPSInput
{
    float4 position : SV_POSITION;
    float4 color0   : COLOR0;    // .rgb MOCV or 0.5 grey, .a 1
    float4 color1   : COLOR1;    // .rgb 2·MOCV, .a MOCV set 1's alpha
    float4 color2   : COLOR2;    // .x 1, .w the exterior flag
    float4 worldPos : TEXCOORD0; // .xyz world, .w 1 − MOCV.a
    float4 normalWS : TEXCOORD1; // .xyz world normal
    float4 uv01     : TEXCOORD2; // 12.1's TEXCOORD2, TEXCOORD3
    float4 uv23     : TEXCOORD3; // TEXCOORD4, TEXCOORD7
    float4 uv45     : TEXCOORD4; // TEXCOORD8, TEXCOORD9
    float2 fade     : TEXCOORD5; // TEXCOORD6
}

// A point and a direction in 12.1's view space: +z forward where ours looks down −z.
float3 ToClientView(float3 v)
{
    return float3(v.x, v.y, -v.z);
}

float2 SphereMap(float3 P, float3 N)
{
    let V = normalize(P);
    let R = reflect(-V, N);
    let Rs = float3(R.xy, R.z + 1.0);
    return R.xy * rsqrt(dot(Rs, Rs)) * 0.5 + 0.5;
}

float2 TexMtx(uint m, float2 uv)
{
    let u = float3(uv, 1.0);
    return float2(dot(draw.texRows[2 * m].xyw, u), dot(draw.texRows[2 * m + 1].xyw, u));
}

// 12.1's UV generator (vertex/uber GenUV), @p P its view position in yards.
// Mode 5 projects P through texture matrix @p pm's full rows, swapped, at
// 1/4.1667: the world's XY for shader 8, whose matrix is the view's inverse,
// unless MOUV has replaced it.
float2 GenUV(int mode, uint pm, float3 P, float3 N, float2 uv0, float2 uv1, float2 uv2)
{
    if (mode == 0)
        return TexMtx(0, uv0);
    if (mode == 1)
        return TexMtx(1, uv1);
    if (mode == 2)
        return SphereMap(P, N);
    if (mode == 3)
        return reflect(normalize(P), N).xy;
    if (mode == 5)
    {
        let hp = float4(P, 1.0);
        return -0.24 * float2(dot(draw.texRows[2 * pm + 1], hp), dot(draw.texRows[2 * pm], hp));
    }
    if (mode == 6)
        return uv2;
    if (mode == 7)
        return uv0;
    if (mode == 8)
        return TexMtx(0, uv2);
    return float2(0.0, 0.0);
}

[shader("vertex")]
WmoPSInput vsWmo(WmoVSInput input)
{
    WmoPSInput o;
    let worldPos = mul(float4(input.position, 1.0), draw.world);
    let viewPos = mul(worldPos, pass.view);
    o.position = mul(viewPos, pass.projection);
    // Uniform scale only, so the world matrix carries the normal.
    let nrmWS = normalize(mul(float4(input.normal, 0.0), draw.world).xyz);
    let P = ToClientView(viewPos.xyz) * pass.fog.frame.w;
    let N = normalize(ToClientView(mul(float4(nrmWS, 0.0), pass.view).xyz));

    let color1 = input.color1;
    let color2 = input.color2;
    // 0.49999 is 12.1's literal (0x3efffeb0).
    o.color0 = float4(draw.material.y == 1 ? input.color0.rgb : float3(0.5, 0.49999, 0.5), 1.0);
    o.color1 = float4(input.color0.rgb * 2.0, color1.a);
    o.color2 = float4(1.0, 0.0, 0.0, draw.params.y);
    o.worldPos = float4(worldPos.xyz, 1.0 - input.color0.a);
    o.normalWS = float4(nrmWS, 0.0);

    let uv0 = input.uv01.xy;
    let uv1 = input.uv01.zw;
    let uv2 = input.uv23.xy;
    if (draw.material.x == 23)
    {
        // Shader 23 takes its four UV sets and MOC2's weights as they stand.
        o.uv01 = input.uv01;
        o.uv23 = input.uv23;
        o.uv45 = color2;
    }
    else
    {
        o.uv01 = float4(GenUV(draw.uvGen.x, 0, P, N, uv0, uv1, uv2),
                        GenUV(draw.uvGen.y, 1, P, N, uv0, uv1, uv2));
        o.uv23 = float4(GenUV(draw.uvGen.z, 1, P, N, uv0, uv1, uv2),
                        GenUV(draw.uvGen.x, 0, P, N, uv0, uv1, uv2));
        o.uv45 = float4(reflect(normalize(P), N).xy,
                        GenUV(draw.uvGen.z, 1, P, N, uv0, uv1, uv2));
    }
    o.fade = draw.params.zw;
    return o;
}

// ---- Pixel side ------------------------------------------------------------

// 12.1's t0..t4 and t17..t20.
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D tex0 : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D tex1 : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D tex2 : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D tex3 : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D tex4 : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D tex17 : register(t5);
[[vk::binding(WF_PS_BIND_OFFSET + 6, 1)]] Texture2D tex18 : register(t6);
[[vk::binding(WF_PS_BIND_OFFSET + 7, 1)]] Texture2D tex19 : register(t7);
[[vk::binding(WF_PS_BIND_OFFSET + 8, 1)]] Texture2D tex20 : register(t8);
// 12.1's light buffer (t11), shadow mask (t12) and cascades (t6).
[[vk::binding(WF_PS_BIND_OFFSET + 9, 1)]] Texture2D lightBuffer : register(t9);
[[vk::binding(WF_PS_BIND_OFFSET + 10, 1)]] Texture2D shadowMask : register(t10);
[[vk::binding(WF_PS_BIND_OFFSET + 11, 1)]] DepthTexture2DArray shadowCascades : register(t11);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState samp0 : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState samp1 : register(s1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 2)]] SamplerState samp2 : register(s2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 2)]] SamplerState samp3 : register(s3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 2)]] SamplerState samp4 : register(s4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 2)]] SamplerComparisonState shadowCompare : register(s5);

static const float kWmoAlphaKey = 0.501960814;
static const int kWmoSentinel = 0x8717;

// What a material hands the lighting (pixel/uber EvalMaterial).
struct WmoMat
{
    float3 base;
    float3 emis;
    float envFade; // 1: the emissive fades with the view depth
    float alpha;
    float3 amb;    // the light-mode-2 ambient add's source
}

// The pixel's position and normal in 12.1's view space.
float3 ClientViewPos(WmoPSInput i)
{
    return ToClientView(mul(float4(i.worldPos.xyz, 1.0), pass.view).xyz);
}
float3 ClientViewNormal(WmoPSInput i)
{
    return ToClientView(mul(float4(i.normalWS.xyz, 0.0), pass.view).xyz);
}

WmoMat EvalMaterial(int id, float2 uvA, float2 uvB, float2 uv2, float2 uv3, float2 uvR, float4 w,
                    float4 vcol1, float3 vpos, float3 vnrm)
{
    WmoMat m;
    let c1a = vcol1.w;
    m.base = float3(0.0, 0.0, 0.0);
    m.emis = float3(0.0, 0.0, 0.0);
    m.envFade = 0.0;
    m.alpha = 1.0;
    m.amb = vcol1.rgb * draw.source.w;
    switch (id)
    {
    case kWmoSentinel:
    case 10:
    case 14:
        m.amb = vcol1.rgb;
        break;
    case 0:
    case 16:
    {
        let A = tex0.Sample(samp0, uvA);
        m.base = A.rgb;
        m.alpha = A.a;
        break;
    }
    case 3:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB).rgb;
        m.base = A.rgb;
        m.emis = A.a * B;
        m.envFade = 1.0;
        break;
    }
    case 5:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB).rgb;
        m.base = A.rgb;
        m.emis = B * (A.a * A.rgb);
        m.envFade = 1.0;
        break;
    }
    case 6:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB);
        let l = lerp(A.rgb, B.rgb, B.a);
        m.base = lerp(l, A.rgb, c1a);
        m.alpha = A.a;
        break;
    }
    case 7:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB);
        let C = tex2.Sample(samp2, uv2).rgb;
        let l = lerp(B, A, c1a);
        m.base = l.rgb;
        m.emis = C * (l.a * l.rgb);
        m.envFade = 1.0;
        break;
    }
    case 8:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB).rgb;
        m.base = lerp(B, A.rgb, c1a);
        m.alpha = A.a;
        break;
    }
    case 9:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB);
        m.base = A.rgb;
        m.emis = (B.a * B.rgb) * c1a;
        m.alpha = A.a;
        break;
    }
    case 11:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB).rgb;
        let C = tex2.Sample(samp2, uv2);
        let ab = A.rgb * B;
        let k = saturate(C.a * c1a);
        let l = lerp(ab + ab, C.rgb, k);
        m.base = lerp(l, A.rgb, A.a);
        break;
    }
    case 12:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB).rgb;
        let C = tex2.Sample(samp2, uv2);
        m.base = A.rgb;
        m.emis = (A.a * A.rgb) * B + (C.a * C.rgb) * c1a;
        break;
    }
    case 13:
    {
        let A = tex0.Sample(samp0, uvA).rgb;
        let B = tex1.Sample(samp1, uvB).rgb;
        m.base = lerp(B, A, c1a);
        break;
    }
    case 15:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB);
        m.base = lerp((1.0 - B.a) * B.rgb, A.rgb, c1a);
        m.alpha = A.a;
        m.emis = (B.a * B.rgb) * (1.0 - c1a);
        break;
    }
    case 17:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB).rgb;
        let C = tex2.Sample(samp2, uv2);
        let ab = A.rgb * B;
        let l = C.rgb * saturate(C.a * c1a) + (ab + ab);
        m.base = lerp(l, A.rgb, A.a);
        break;
    }
    case 18:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB);
        let C = tex2.Sample(samp2, uv2).rgb;
        let t = C * lerp(lerp(A.rgb, B.rgb, B.a), A.rgb, c1a);
        m.base = t + t;
        m.alpha = A.a;
        break;
    }
    case 19:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB).rgb;
        m.base = lerp(A.rgb, (B * A.rgb) * 2.0, c1a);
        m.alpha = A.a;
        break;
    }
    case 20:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB);
        let C = tex2.Sample(samp2, uv2);
        let t = C.rgb * lerp(lerp(A.rgb, B.rgb, B.a), A.rgb, C.a);
        m.base = t + t;
        m.alpha = A.a;
        break;
    }
    case 21:
    {
        // Lod: all three layers on the first coordinate, the second a
        // lighting texture in place of the vertex colour.
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvA).rgb;
        m.base = A.rgb;
        m.alpha = A.a;
        m.amb = B + B;
        m.emis = tex2.Sample(samp2, uvA).rgb;
        break;
    }
    case 22:
    {
        // Parallax, every sample through s3.
        let hp = tex17.Sample(samp3, uvB).rgb;
        let dpx = ddx(vpos);
        let dpy = ddy(vpos);
        let dux = ddx(uvB);
        let duy = ddy(uvB);
        let p1 = cross(dpy, vnrm);
        let p0 = cross(vnrm, dpx);
        var T = p0 * duy.x + p1 * dux.x;
        var Bt = p0 * duy.y + p1 * dux.y;
        let im = rsqrt(max(dot(T, T), dot(Bt, Bt)));
        T *= im;
        Bt *= im;
        let V = normalize(vpos);
        let tv = float2(dot(T, V), dot(Bt, V)).xyxy / dot(vnrm, V);
        let off = hp.x * float4(0.25, 0.25, 0.5, 0.5);
        let D = tex3.Sample(samp3, uvB - tv.xy * off.xy);
        let E = tex4.Sample(samp3, uv2 - tv.zw * off.zw);
        let F = tex2.Sample(samp3, uvB);
        let l = D.rgb * D.a + E.rgb;
        m.base = lerp(l, F.rgb, hp.y);
        var e = F.rgb * hp.z + (E.a * E.rgb) * (1.0 - hp.y);
        e = c1a * -e + e;
        let G = tex1.Sample(samp3, uvR).rgb;
        var Fa = F.a * F.rgb;
        if (0.0 < c1a)
        {
            let A = tex0.Sample(samp3, uvA);
            m.base = lerp(m.base, A.rgb, c1a);
            Fa = lerp(Fa, A.rgb * A.a, c1a);
        }
        m.emis = G * Fa + e;
        m.envFade = 1.0;
        m.amb = vcol1.rgb;
        break;
    }
    case 23:
    {
        // Four layers blended by MOC2's weights and their height masks, the
        // base leaning to MOMX's colour by MOC2's alpha.
        let env = tex0.Sample(samp0, SphereMap(vpos, vnrm)).rgb;
        let wt = float4(w.xyz, 1.0 - saturate(dot(w.xyz, float3(1.0, 1.0, 1.0))));
        let L0 = tex1.Sample(samp1, uvA);
        let L1 = tex2.Sample(samp2, uvB);
        let L2 = tex3.Sample(samp3, uv2);
        let L3 = tex4.Sample(samp4, uv3);
        let h = max(float4(tex17.Sample(samp1, uvA).w, tex18.Sample(samp2, uvB).w,
                           tex19.Sample(samp3, uv2).w, tex20.Sample(samp4, uv3).w),
                    float4(0.004, 0.004, 0.004, 0.004));
        let wh = wt * h;
        let mx = max(max(max(wh.y, wh.x), wh.z), wh.w);
        var b = (1.0 - saturate(mx - wt * h)) * wh;
        b *= rcp(dot(float4(1.0, 1.0, 1.0, 1.0), b));
        let col = L3 * b.w + (L2 * b.z + (L0 * b.x + L1 * b.y));
        m.emis = env * (col.a * col.rgb);
        m.envFade = 1.0;
        m.base = lerp(col.rgb, draw.extensionColor.xyz, w.w);
        m.amb = vcol1.rgb;
        break;
    }
    case 24:
    {
        let A = tex0.Sample(samp0, uvA);
        let B = tex1.Sample(samp1, uvB).rgb;
        m.alpha = tex2.Sample(samp1, uvA).w;
        m.base = A.rgb;
        m.emis = B * (A.a * A.rgb);
        m.envFade = 1.0;
        m.amb = vcol1.rgb;
        break;
    }
    default:
        // 1 Specular, 2 Metal, 4 Opaque: 12.1 gave the first two no specular.
        m.base = tex0.Sample(samp0, uvA).rgb;
        break;
    }
    return m;
}

// The prepass's alpha key: t0's, or t2's for shader 24. Shaders 8 and 21 key
// in the forward pass only.
float PrepassKeyAlpha(int id, float2 uv)
{
    switch (id)
    {
    case 0: case 6: case 9: case 15: case 16: case 18: case 19: case 20:
        return tex0.Sample(samp0, uv).w;
    case 24:
        return tex2.Sample(samp1, uv).w;
    default:
        return 1.0;
    }
}

static const float kWmoCascadeBias[5] = { -0.05, -0.3, -0.4, -1.0, -0.05 };

// A transparent batch's own sun shadow (pixel/uber CascadeShadow), 12.1's 5-tap
// filter of its cascade at the pixel's view position in yards.
float CascadeShadow(float3 worldPos)
{
    let v = mul(float4(worldPos, 1.0), pass.view).xyz * pass.fog.frame.w;
    let p = float3(v.x, v.y, -v.z);
    let nc = asint(pass.shadowRows[46].x);
    uint last = asuint(pass.shadowRows[46].y) != 0 ? uint(nc - 2) : uint(nc - 1);
    last = min(last, 3u);
    uint found = 0;
    [loop]
    for (uint c = 0; c <= last; ++c)
    {
        if (pass.shadowRows[c * 6 + 5].x >= p.z)
            break;
        ++found;
    }
    let cascade = min(last, found);
    let row = cascade * 6;
    let farBlend = asuint(pass.shadowRows[46].y) != 0 && uint(nc - 1) == cascade;
    let bias = 1.0 / (pass.shadowRows[row + 5].y + pass.shadowRows[row + 5].y);
    let hp = float4(p, 1.0);
    let sz = kWmoCascadeBias[farBlend ? 4 : cascade] * bias + dot(pass.shadowRows[row + 2], hp);
    let proj = float3(dot(pass.shadowRows[row + 0], hp), dot(pass.shadowRows[row + 1], hp), sz) /
               dot(pass.shadowRows[row + 3], hp);
    let uv = proj.xy * 0.5 + 0.5;
    let layer = float(cascade);
    let ref = min(max(proj.z, 0.0), 0.999999881);
    float pcf = shadowCascades.SampleCmpLevelZero(shadowCompare, float3(uv, layer), ref);
    pcf += shadowCascades.SampleCmpLevelZero(shadowCompare, float3(uv + pass.shadowRows[30].xy, layer), ref);
    pcf += shadowCascades.SampleCmpLevelZero(shadowCompare, float3(uv + pass.shadowRows[30].zw, layer), ref);
    pcf += shadowCascades.SampleCmpLevelZero(shadowCompare, float3(uv + pass.shadowRows[31].xy, layer), ref);
    pcf = shadowCascades.SampleCmpLevelZero(shadowCompare, float3(uv + pass.shadowRows[31].zw, layer), ref) + pcf;
    float fade = 1.0;
    if (!(last != cascade && !farBlend))
    {
        let a = saturate(uv - pass.shadowRows[row + 4].xy);
        let b = saturate(pass.shadowRows[row + 4].zw - uv);
        fade = min(min(min(min(a.y, a.x), b.x), b.y) * 10.0, 1.0);
        fade = min(saturate((1.0 - proj.z) * 10.0), fade);
    }
    return fade * (pcf * 0.2 - 1.0) + 1.0;
}

// (shadow, AO): the mask for an opaque list while the prepass runs, a
// transparent list's own cascades with no AO, else neither.
float2 ShadowAo(WmoPSInput i)
{
    if (draw.source.y > 1.5)
        return float2(CascadeShadow(i.worldPos.xyz), 1.0);
    if (draw.source.y > 0.5)
        return shadowMask.Load(int3(int2(i.position.xy), 0)).xy;
    return float2(1.0, 1.0);
}

// The local lights' sum at this pixel: the light buffer for an opaque list,
// the forward clusters for a transparent one.
float3 LocalLights(WmoPSInput i)
{
    float3 sum = float3(0.0, 0.0, 0.0);
    if (draw.source.x > 1.5)
    {
        let n = normalize(i.normalWS.xyz);
        let count = int(pass.clusterCount.x + 0.5);
        [loop]
        for (int L = 0; L < count; ++L)
            sum += WowPointLightTerm(pass.clusterPos[L], pass.clusterColor[L], pass.clusterOuter[L],
                                     pass.clusterShape[L], pass.clusterAxis[L], pass.clusterCone[L],
                                     i.worldPos.xyz, n);
    }
    else if (draw.source.x > 0.5)
    {
        sum = lightBuffer.Load(int3(int2(i.position.xy), 0)).rgb;
    }
    return sum;
}

// A WMO's lone second fog record (`FogSingle`), the interior one: its own
// colours, no start offset.
float4 FogSingle(float4 color, float3 worldPos, bool premultiplied)
{
    let fog = WowFogRecord(pass.interiorFog, 0);
    let t = WowFogAt(fog, worldPos, true, false);
    if (premultiplied)
        return color * t.f;
    let rel = (worldPos - pass.fog.frame.xyz) * pass.fog.frame.w;
    return float4(lerp(WowFogColor(fog, fog, 1.0, t, rel, true), color.rgb, t.f), color.a);
}

// cb0[5].y swaps a layer to the per-pixel sphere map: 1 the first, 2 the
// second, any other positive value both.
WmoMat WmoMaterialAt(WmoPSInput i, float3 vpos, float3 vnrm)
{
    float2 uvA = i.uv01.xy;
    float2 uvB = i.uv01.zw;
    let env = draw.params.x;
    if (0.0 < env)
    {
        let s = SphereMap(vpos, vnrm);
        if (env == 1.0)
            uvA = s;
        else if (env == 2.0)
            uvB = s;
        else
        {
            uvA = s;
            uvB = s;
        }
    }
    return EvalMaterial(draw.material.x, uvA, uvB, i.uv23.xy, i.uv23.zw, i.uv45.xy,
                        float4(i.uv45.xy, i.uv45.zw), i.color1, vpos, vnrm);
}

// What lights a pixel besides its material: the light mode, the sun's shadow
// and the AO, the local lights' sum and the light-mode-2 ambient add.
struct WmoLightInputs
{
    uint lm;
    float shadow;
    float ao;
    float3 lb;
    float3 c1;
}

WmoLightInputs WmoLightInputsAt(WmoPSInput i, WmoMat mat)
{
    WmoLightInputs li;
    li.lm = uint(draw.material.w);
    li.lm = (2u < li.lm) ? 0u : li.lm;
    let so = ShadowAo(i);
    li.shadow = so.x;
    li.ao = so.y;
    li.lb = float3(0.0, 0.0, 0.0);
    if (li.lm != 0u)
    {
        let k = pass.aoParams.x;
        li.lb = (li.ao * k - min(k, 1.0) + 1.0) * LocalLights(i);
    }
    let w = i.worldPos.w; // 1 − MOCV.a, the interior weight
    li.c1 = ((li.lm == 2u) ? mat.amb : float3(0.0, 0.0, 0.0)) * saturate(i.color2.w + w) *
            (li.shadow * 0.5 + 0.5);
    return li;
}

// Albedo @p alb lit: the hemisphere and the sun (or the unlit mode's shadowed
// grey) and the local lights, sqrt(lit² + lb·alb²).
float3 WmoLight(WmoPSInput i, WmoLightInputs li, float3 alb)
{
    let w = i.worldPos.w;
    let dual = draw.uvGen.w != 0;
    float3 amb;
    float3 dir;
    if (li.lm == 0u)
    {
        amb = float3(li.shadow * 0.3 + 0.7, li.shadow * 0.3 + 0.7, li.shadow * 0.3 + 0.7);
        dir = float3(0.0, 0.0, 0.0);
    }
    else
    {
        let L = draw.light;
        let n = normalize(i.normalWS.xyz);
        let ndl = dot(n, -L.direction.xyz);
        let ndu = n.z;
        var sky = dual ? lerp(L.sky.rgb, draw.light2Sky.rgb, w) : L.sky.rgb;
        let dirC = dual ? lerp(L.diffuse.rgb, draw.light2Direct.rgb, w) : L.diffuse.rgb;
        var eq = dual ? lerp(L.horizon.rgb, draw.light2Horizon.rgb, w) : L.horizon.rgb;
        var gnd = dual ? lerp(L.ground.rgb, draw.light2Ground.rgb, w) : L.ground.rgb;
        float sa = 1.0;
        if (0.0 < L.attenuation.z)
            sa = 1.0 - saturate((length(L.position.xyz - i.worldPos.xyz) - L.attenuation.x) *
                                L.attenuation.y);
        if (li.lm == 2u)
        {
            sky += li.c1;
            eq += li.c1;
            gnd += li.c1;
        }
        let hemi = (ndu >= 0.0) ? lerp(eq, sky, ndu) : lerp(eq, gnd, -ndu);
        let hl = ndl * 0.5 + 0.5;
        let a = hemi * 0.7 + (hl * hemi) * 0.400000036;
        amb = li.ao * a;
        dir = sa * (li.shadow * (saturate(dot(i.normalWS.xyz, -L.direction.xyz)) * dirC));
    }
    let lit = (amb + dir) * alb;
    let lb2 = (li.lm >= 1u) ? li.lb * (alb * alb) : float3(0.0, 0.0, 0.0);
    return sqrt(lit * lit + lb2);
}

[shader("fragment")]
float4 psWmo(WmoPSInput i) : SV_Target
{
    let bm = draw.material.z;
    let atMode = (bm == 3) ? 2u : ((bm == 2 || bm == 5) ? 1u : 0u);
    let bm4 = bm == 4;

    let vpos = ClientViewPos(i);
    let vnrm = ClientViewNormal(i);
    let mat = WmoMaterialAt(i, vpos, vnrm);
    // Alpha to coverage (3) is MSAA's; without MSAA 12.1 sends the key as 2.
    if (atMode != 0u && mat.alpha - kWmoAlphaKey < 0.0)
        discard;
    let a1 = (bm == 1) ? 1.0 : mat.alpha;
    let alpha = (atMode != 0u) ? 1.0 : a1;
    let li = WmoLightInputsAt(i, mat);

    let w = i.worldPos.w;
    let transp = i.color2.x;
    let fogf = (1.0 - w) * (1.0 - w);
    // The back-light term's alpha with no lightning flash (cb7 zero).
    let aBase = alpha * i.color0.w;
    let aPrime = lerp(aBase, fogf * aBase, fogf);

    // The emissive fades between 0.85 and 0.99 of the group's fade distance,
    // by 12.1's view depth in yards.
    let depth = vpos.z * pass.fog.frame.w;
    let fade = mat.envFade * (saturate(depth * i.fade.x + i.fade.y) - 1.0) + 1.0;
    let color = mat.emis * fade + WmoLight(i, li, mat.base * i.color0.rgb * 2.0);

    float4 res = float4(color, transp * aPrime);
    if (bm4)
        res.rgb *= transp;

    // Fog toward the zone's colour whatever the blend — only BlendAdd, which
    // premultiplies, fades toward black — and for a transition batch both
    // sides lerped by the interior weight.
    if (draw.source.z < 0.5)
        return res;
    if (draw.source.z > 2.5)
        return WowApplyFog(pass.interiorFog, res, i.worldPos.xyz, 1.0, bm4, true, 1.0);
    let fogged = WowApplyFog(pass.fog, res, i.worldPos.xyz, 1.0, bm4, true, 1.0);
    if (draw.source.z > 1.5)
        return lerp(fogged, FogSingle(res, i.worldPos.xyz, bm4), w);
    return fogged;
}

// The debug views (DEBUG_VIEW_DESIGN.md): the material psWmo evaluates, and
// its light for the lighting views.
[shader("fragment")]
float4 psWmoDebug(WmoPSInput i) : SV_Target
{
    let d = debugView;
    uint w, h;
    tex0.GetDimensions(w, h);
    DebugSurface s = DebugSurfaceInit();
    s.mipLevel = DebugMipLevel(i.uv01.xy, float2(w, h));

    let vpos = ClientViewPos(i);
    let vnrm = ClientViewNormal(i);
    let mat = WmoMaterialAt(i, vpos, vnrm);
    let bm = draw.material.z;
    if ((bm == 2 || bm == 3 || bm == 5) && mat.alpha - kWmoAlphaKey < 0.0)
        discard;

    float3 n = normalize(i.normalWS.xyz);
    n = (dot(n, pass.cameraPosWS.xyz - i.worldPos.xyz) < 0.0) ? -n : n;
    s.albedo = mat.base * i.color0.rgb * 2.0;
    s.emissive = mat.emis;
    s.normalWS = n;
    s.vertexNormalWS = n;
    s.vertexColor = i.color1.rgb * 0.5; // MOCV, which color1 carries doubled
    s.opacity = mat.alpha;
    let li = WmoLightInputsAt(i, mat);
    s.lightCount = li.lm != 0u ? 1.0 : 0.0;
    let lighting = DebugLightingOverride(d);
    s.lit = (lighting == 3u) ? float3(0.0, 0.0, 0.0)
                             : WmoLight(i, li, DebugOverrideAlbedo(d, float3(1.0, 1.0, 1.0)));
    s.present = kDbgHasMip | kDbgHasAlbedo | kDbgHasEmissive | kDbgHasNormal |
                kDbgHasVertexNormal | kDbgHasVertexColor | kDbgHasLightCount | kDbgHasLit;
    return DebugLegacy(s, d, i.position.xy);
}

// 12.1's prepass normal target, as the `.m2` prepass writes it: our view's
// normal, and the vertex's MOCV alpha, the shadow mask's exterior weight.
float4 PrepassNormal(WmoPSInput i)
{
    let n = normalize(mul(float4(normalize(i.normalWS.xyz), 0.0), pass.view).xyz);
    return float4(n * 0.5 + 0.5, 1.0 - i.worldPos.w);
}

// An alpha-keyed batch's prepass: uber's PREPASS permutation.
[shader("fragment")]
float4 psWmoPrepass(WmoPSInput i) : SV_Target
{
    if (PrepassKeyAlpha(draw.material.x, i.uv01.xy) - kWmoAlphaKey < 0.0)
        discard;
    return PrepassNormal(i);
}

// An opaque batch's prepass: `prepassmapobj`, no texture.
[shader("fragment")]
float4 psWmoPrepassOpaque(WmoPSInput i) : SV_Target
{
    return PrepassNormal(i);
}

// ---- 12.1's shadow map (WMO_RENDER_RE.md part 2 §2) -------------------------------

struct WmoShadowOut
{
    float4 position : SV_POSITION;
    float4 lightPos : TEXCOORD0; // the light-view position · (1, 1, 0.00025)
    float2 uv       : TEXCOORD1; // MOTV set 0, untransformed
}

// `vertex/shadowmap` without bones: the placement, the cascade's look
// (pass.view, in yards) and its snapped ortho (pass.projection).
[shader("vertex")]
WmoShadowOut vsWmoShadow(WmoVSInput input)
{
    WmoShadowOut o;
    let viewPos = mul(mul(float4(input.position, 1.0), draw.world), pass.view);
    o.position = mul(viewPos, pass.projection);
    o.lightPos = float4(viewPos.xyz * float3(1.0, 1.0, 0.00025), 1.0);
    o.uv = input.uv01.xy;
    return o;
}

// `shadowmapsl`, as psM2Shadow: here draw.params .x is the placement's fade,
// .y the alpha test and .z the dither.
[shader("fragment")]
void psWmoShadow(WmoShadowOut i)
{
    if (draw.params.y > 0.5 && tex0.Sample(samp0, i.uv).a - 0.501960814 < 0.0)
        discard;
    if (draw.params.z > 0.5)
    {
#if defined(WGSL_TARGET) || defined(METAL_TARGET)
        let n = cross(ddx(i.lightPos.xyz), ddy(i.lightPos.xyz));
#else
        let n = cross(ddx_coarse(i.lightPos.xyz), ddy_coarse(i.lightPos.xyz));
#endif
        let f = n.xy * rsqrt(dot(n, n));
        let h = frac(f.y * (f.x * 1.5707159 + 1.65926206) + 1.95707655);
        let noise = frac(sin(dot(i.position.xy, float2(12.9898005, 78.2330017))) * 43758.5469);
        if ((noise - h) * 0.5 + h - (1.0 - draw.params.x) < 0.0)
            discard;
    }
}
