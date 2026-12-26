// ============================================================================
// WhiteoutFlakes Renderer — World of Warcraft 12.1's ribbon trail
//
// The retail `gpuribbon` program (M2_RIBBON_MDX_DESIGN.md §1): one texture, or
// three multiplied together at four times the gain, times the vertex colour,
// all four channels faded where the strip comes near the scene behind it. No
// light, no fog.
//
// Vertex inputs use digit-free semantics and the two constant buffers are
// pinned to b0 and b1, for the reasons particle_multitex.slang gives.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct WowRibbonVSCB {
    float4x4 view;
    float4x4 projection;
    float4 viewAxis;  // the depth copy's axis: depth is dot(worldPos, xyz) + w
    float4 layer[3];  // .xy the texture transform's scale, .zw its offset
    float4 colour;    // .x 1 to take the colour times its alpha, .y 1 to then drop the alpha
}

struct WowRibbonPSCB {
    float4 params;    // .x 1 for three textures, .y 1 to fade, .z yards per unit
}

[[vk::binding(0, 0)]] ConstantBuffer<WowRibbonVSCB> gVsCb : register(b0);
[[vk::binding(WF_PS_CB_OFFSET + 1, 0)]] ConstantBuffer<WowRibbonPSCB> gPsCb : register(b1);

[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gTex0 : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> gTex1 : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D<float4> gTex2 : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D<float> gDepthCopy : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState gSamp0 : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState gSamp1 : register(s1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 2)]] SamplerState gSamp2 : register(s2);

struct WowRibbonVSIn {
    float3 position : POSITION;
    float4 color    : COLOR;
    float2 uv       : TEXCOORD; // .x 0 at the head and 1 at the tail, by length
}

struct WowRibbonVSOut {
    float4 position : SV_POSITION;
    float4 color    : COLOR;
    float4 uv01     : TEXCOORD0;
    float2 uv2      : TEXCOORD1;
    float  depth    : TEXCOORD2;
}

[shader("vertex")]
WowRibbonVSOut vsWowRibbon(WowRibbonVSIn input) {
    WowRibbonVSOut o;
    // Row vectors against transposed matrices, as in particle_multitex.slang.
    o.position = mul(mul(float4(input.position, 1.0), gVsCb.view), gVsCb.projection);
    float3 rgb = input.color.rgb;
    if (gVsCb.colour.x > 0.5)
        rgb *= input.color.a;
    o.color = float4(rgb, gVsCb.colour.y > 0.5 ? 1.0 : input.color.a);
    o.uv01 = float4(input.uv * gVsCb.layer[0].xy - gVsCb.layer[0].zw,
                    input.uv * gVsCb.layer[1].xy - gVsCb.layer[1].zw);
    o.uv2 = input.uv * gVsCb.layer[2].xy - gVsCb.layer[2].zw;
    o.depth = dot(input.position, gVsCb.viewAxis.xyz) + gVsCb.viewAxis.w;
    return o;
}

[shader("fragment")]
float4 psWowRibbon(WowRibbonVSOut input) : SV_Target {
    float4 c = gTex0.Sample(gSamp0, input.uv01.xy);
    let second = gTex1.Sample(gSamp1, input.uv01.zw);
    let third = gTex2.Sample(gSamp2, input.uv2);
    if (gPsCb.params.x > 0.5)
        c *= second * third * 4.0;
    c *= input.color;
    if (gPsCb.params.y > 0.5) {
        let scene = gDepthCopy.Load(int3(int2(input.position.xy), 0));
        c *= pow(saturate((scene - input.depth) * gPsCb.params.z), 0.7);
    }
    // A float target does not clamp the blend's source alpha, which the gain
    // takes past 1.
    c.a = saturate(c.a);
    return c;
}
