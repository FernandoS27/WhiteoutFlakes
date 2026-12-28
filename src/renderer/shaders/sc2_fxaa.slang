// ============================================================================
// WhiteoutFlakes Renderer — StarCraft II's "Fast approXimate AntiAliasing"
// (PSAntiAliasing.fx at FXAA_QUALITY 3): the graded picture with its edges
// smoothed, the last pass of the frame.
//
// The game reads each pixel's luminance off its alpha, where hdr.fx leaves
// (0.299, 0.587, 0.114) of the colour; the same product is taken here.
//
// Binding layout (matches sc2_tonemap.slang):
//   set 0 binding 16/4  — Sc2FxaaCB (pixel-stage uniform).
//   set 1 binding 16/12 — the picture, display-referred.
//   set 2 binding 16/12 — linear clamp sampler.
// ============================================================================

struct Sc2FxaaCB
{
    // .xy one texel, .z 1 when the target encodes sRGB on write.
    float4 frame;
    // .xy p_vAAEdgeThreshold, .zw p_vAASubPixel.
    float4 tune;
}

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET   = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET   = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<Sc2FxaaCB> g_cb      : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4>       g_picture : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState            g_sampler : register(s0);

struct VsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
VsOut vsSc2Fxaa(uint vid : SV_VertexID)
{
    VsOut o;
    o.uv       = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float3 Picture(float2 uv)
{
    return g_picture.SampleLevel(g_sampler, uv, 0.0).rgb;
}

float Luma(float2 uv)
{
    return dot(Picture(uv), float3(0.299, 0.587, 0.114));
}

float LumaAt(float2 uv, float x, float y)
{
    return Luma(uv + float2(x, y) * g_cb.frame.xy);
}

// FXAA_STEP0..7.
static const float kSteps[8] = { 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0 };

// Where the pixel reads the picture: itself, or up to half a texel across the
// edge it lies on.
float2 Fxaa(float2 uv)
{
    let center = Luma(uv);
    let down   = LumaAt(uv, 0.0, 1.0);
    let right  = LumaAt(uv, 1.0, 0.0);
    let up     = LumaAt(uv, 0.0, -1.0);
    let left   = LumaAt(uv, -1.0, 0.0);
    let most  = max(max(max(down, up), max(left, right)), center);
    let least = min(min(min(down, up), min(left, right)), center);
    let range = most - least;
    if (range < max(g_cb.tune.y, most * g_cb.tune.x))
        return uv;

    let upLeft    = LumaAt(uv, -1.0, -1.0);
    let downRight = LumaAt(uv, 1.0, 1.0);
    let upRight   = LumaAt(uv, 1.0, -1.0);
    let downLeft  = LumaAt(uv, -1.0, 1.0);
    let horizontal = abs(up + down - 2.0 * center) * 2.0 + abs(upLeft + downLeft - 2.0 * left)
                   + abs(upRight + downRight - 2.0 * right);
    let vertical   = abs(left + right - 2.0 * center) * 2.0 + abs(upLeft + upRight - 2.0 * up)
                   + abs(downLeft + downRight - 2.0 * down);
    let across = horizontal >= vertical;

    // How far the pixel stands out of the nine, as an S-curve.
    float stray = ((up + down + left + right) * 2.0 + upLeft + upRight + downLeft + downRight) / 12.0 - center;
    stray -= min(stray, 0.0) * g_cb.tune.w;
    let s = saturate(abs(stray) / range);
    let curve = (3.0 - 2.0 * s) * s * s;
    let subpixel = curve * curve * g_cb.tune.z;

    // The side the edge is on.
    let front = across ? up : left;
    let back  = across ? down : right;
    let frontStep = abs(front - center);
    let backStep  = abs(back - center);
    let onFront = frontStep >= backStep;
    let side = (across ? g_cb.frame.y : g_cb.frame.x) * (onFront ? -1.0 : 1.0);
    let edge = 0.5 * ((onFront ? front : back) + center);
    let enough = max(frontStep, backStep) * 0.25;
    let below = center - edge < 0.0;

    // Along it, both ways, to where it ends.
    let along = across ? float2(g_cb.frame.x, 0.0) : float2(0.0, g_cb.frame.y);
    let start = uv + (across ? float2(0.0, side * 0.5) : float2(side * 0.5, 0.0));
    float2 a = start - along;
    float2 b = start + along;
    float lumaA = Luma(a) - edge;
    float lumaB = Luma(b) - edge;
    bool doneA = abs(lumaA) >= enough;
    bool doneB = abs(lumaB) >= enough;
    if (!doneA) a -= along * kSteps[0];
    if (!doneB) b += along * kSteps[0];
    for (uint i = 1u; i < 8u; ++i) {
        if (doneA && doneB)
            break;
        if (!doneA) lumaA = Luma(a) - edge;
        if (!doneB) lumaB = Luma(b) - edge;
        doneA = abs(lumaA) >= enough;
        doneB = abs(lumaB) >= enough;
        // From the fifth step on the game writes .x alone, so an upright edge
        // is not followed further.
        let next = (i < 4u ? along : float2(along.x, 0.0)) * kSteps[i];
        if (!doneA) a -= next;
        if (!doneB) b += next;
    }

    let toA = across ? uv.x - a.x : uv.y - a.y;
    let toB = across ? b.x - uv.x : b.y - uv.y;
    let differs = toA < toB ? (lumaA < 0.0) != below : (lumaB < 0.0) != below;
    let offset = max(differs ? 0.5 - min(toA, toB) / (toA + toB) : 0.0, subpixel);
    return uv + (across ? float2(0.0, offset * side) : float2(offset * side, 0.0));
}

float3 SrgbDecode(float3 c)
{
    let lo = c / 12.92;
    let hi = pow((c + 0.055) / 1.055, float3(2.4, 2.4, 2.4));
    return float3(c.x <= 0.04045 ? lo.x : hi.x, c.y <= 0.04045 ? lo.y : hi.y,
                  c.z <= 0.04045 ? lo.z : hi.z);
}

[shader("fragment")]
float4 psSc2Fxaa(VsOut input) : SV_Target
{
    let c = Picture(Fxaa(input.uv));
    return float4(g_cb.frame.z > 0.5 ? SrgbDecode(c) : c, 1.0);
}
