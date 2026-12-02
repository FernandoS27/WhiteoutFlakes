// ============================================================================
// WhiteoutFlakes Renderer — Diablo II Resurrected's display transform.
//
// The game's SDR path, read from its programs: `ps_tonemap_p` indexes a 3D
// table by PQ(scene / 125), the table that `cs_lut_combine_c` (final combine)
// fills from `cs_generate_sdr_lut_c`'s. Evaluated here directly, in order:
//
//   Rec.709 -> AP1; toward a wider-gamut matrix where a colour is bright and
//   saturated; [a piecewise power curve on the brightest channel, whose
//   constants the game's CPU sets: not read, so left out]; AP1 -> Rec.2020;
//   then the SDR table: LMS, PQ, ICtCp, the intensity rolled off by a Hermite
//   shoulder (knee 0.403838 PQ, ceiling 0.602558 PQ, as BT.2390's EETF),
//   chroma scaled by min(I/I', I'/I)^5, back to Rec.709 and sRGB.
//
// So a grey below 0.42 comes out as itself, and white is reached near 1.17.
// tonemap_math.h holds the same function for the host's colours.
// ============================================================================

struct D2rTonemapCB
{
    // .x exposure (the host's)
    float4 curve;
    // .x 1 when the target encodes sRGB on write.
    float4 output;
}

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET   = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET   = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<D2rTonemapCB> g_cb      : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4>          g_scene   : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState               g_sampler : register(s0);

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
VsOut vsD2rTonemap(uint vid : SV_VertexID)
{
    VsOut o;
    o.uv       = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float3 PqEncode(float3 y)
{
    let p = pow(abs(y), float3(0.159302, 0.159302, 0.159302));
    return pow((p * 18.851562 + 0.835938) / (p * 18.6875 + 1.0), float3(78.84375, 78.84375, 78.84375));
}

float3 PqDecode(float3 e)
{
    let p = pow(abs(e), float3(0.012683, 0.012683, 0.012683));
    return pow(max(p - 0.835938, 0.0) / (18.851562 - p * 18.6875), float3(6.277395, 6.277395, 6.277395));
}

float D2rShoulder(float i)
{
    let t = (i - 0.403838) * 1.677395;
    let t2 = t * t;
    let t3 = t2 * t;
    float e = (2.0 * t3 - 3.0 * t2 + 1.0) * 0.403838 + (t3 - 2.0 * t2 + t) * 0.596162 +
              (3.0 * t2 - 2.0 * t3) * 0.602558;
    e = min(i, 1.0) >= 0.403838 ? e : min(i, 1.0);
    let k = (1.0 - e) * (1.0 - e);
    e += k * k * 0.000001;
    if (i >= 1.0)
        e = 0.602558;
    if (i <= 0.0)
        e = 0.000001;
    return e;
}

float3 D2rDisplay(float3 c709)
{
    // cs_lut_combine_c: Rec.709 -> AP1, and the gamut step.
    let ap1 = float3(dot(float3(0.613191, 0.339512, 0.047366), c709),
                     dot(float3(0.070207, 0.916336, 0.013450), c709),
                     dot(float3(0.020619, 0.109567, 0.869607), c709));
    let y = dot(ap1, float3(0.272229, 0.674082, 0.053690));
    let d = ap1 / max(y, 0.00001) - 1.0;
    let w = (1.0 - exp2(-4.0 * y * y)) * (1.0 - exp2(-4.0 * dot(d, d)));
    let wide = float3(dot(float3(1.370413, -0.329291, -0.063683), ap1),
                      dot(float3(-0.083434, 1.097091, -0.010862), ap1),
                      dot(float3(-0.025793, -0.098626, 1.203694), ap1));
    let c = ap1 + w * (wide - ap1);
    let c2020 = float3(dot(float3(1.025799, -0.020053, -0.005771), c),
                       dot(float3(-0.002235, 1.004583, -0.002352), c),
                       dot(float3(-0.005014, -0.025293, 1.030440), c));

    // cs_generate_sdr_lut_c.
    let lms = float3(dot(float3(0.412109, 0.523926, 0.063965), c2020),
                     dot(float3(0.166748, 0.720459, 0.112793), c2020),
                     dot(float3(0.024170, 0.075439, 0.900391), c2020));
    let p = PqEncode(lms * 0.008);
    let i = 0.5 * (p.x + p.y);
    let e = D2rShoulder(i);
    let r = min(i / e, e / i);
    let r2 = r * r;
    let s = r2 * r2 * abs(r);
    let ct = s * (1.613770 * p.x - 3.323486 * p.y + 1.709717 * p.z);
    let cp = s * (4.378174 * p.x - 4.245605 * p.y - 0.132568 * p.z);
    let q = float3(e + 0.008609 * ct + 0.111030 * cp, e - 0.008609 * ct - 0.111030 * cp,
                   e + 0.560031 * ct - 0.320627 * cp);
    let l = PqDecode(q) * 125.0;
    let back2020 = float3(dot(float3(3.436610, -2.506450, 0.069845), l),
                          dot(float3(-0.791330, 1.983600, -0.192271), l),
                          dot(float3(-0.025950, -0.098914, 1.124860), l));
    let out709 = float3(dot(float3(1.660532, -0.587643, -0.072840), back2020),
                        dot(float3(-0.124554, 1.132903, -0.008348), back2020),
                        dot(float3(-0.018151, -0.100579, 1.118581), back2020));
    return saturate(out709);
}

float3 SrgbEncode(float3 c)
{
    let lo = c * 12.92;
    let hi = 1.055 * pow(c, float3(0.416667, 0.416667, 0.416667)) - 0.055;
    return float3(c.x < 0.003131 ? lo.x : hi.x, c.y < 0.003131 ? lo.y : hi.y,
                  c.z < 0.003131 ? lo.z : hi.z);
}

[shader("fragment")]
float4 psD2rTonemap(VsOut input) : SV_Target
{
    let scene = max(g_scene.Sample(g_sampler, input.uv).rgb * g_cb.curve.x, float3(0.0, 0.0, 0.0));
    float3 c = D2rDisplay(scene);
    if (g_cb.output.x < 0.5)
        c = SrgbEncode(c);
    return float4(c, 1.0);
}
