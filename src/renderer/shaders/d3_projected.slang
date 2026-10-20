// ============================================================================
// WhiteoutFlakes Renderer — Diablo III's projected layer, onto the ground
//
// Render phase 15 draws into a top-down layer (D3ProjectedLayer), and the
// engine composites that layer onto every receiver with `projected_layer_pma`
// (CoreAssets 145; D3_RENDER_AUDIT/re_items.md §1). A viewer's ground is the
// grid, so the vertex stage lays the projector's box on it, and the
// receiver's own inputs are what a floor with nothing authored gives: an
// OpaqueWhite diffuse at vertex alpha 1, the neutral fog (factor 1, so the
// fog colour cancels) and the default mask. The pixel stage is
// `ps_projected_layer_pma` under those inputs, op for op.
//
// Blend ONE / SRCALPHA with the alpha masked off: dst = rgb + dst * a, where
// the layer carries premultiplied colour and its alpha is transmittance.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct D3ProjectedCB
{
    float4x4 viewProj;      // the view's
    float4x4 layerViewProj; // the projector's
    float4 centre;          // the box on the ground: its centre,
    float4 halfRight;       // and its half extents along the projector's
    float4 halfUp;          // right and up
}

[[vk::binding(1, 0)]] ConstantBuffer<D3ProjectedCB> gProjected : register(b1);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gLayer : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> gMask : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState gLayerSampler : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState gMaskSampler : register(s1);

struct D3ProjectedVSOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
    float2 maskUv   : TEXCOORD1;
}

static const float2 kBoxCorner[6] = {
    float2(-1.0, -1.0), float2(1.0, -1.0), float2(1.0, 1.0),
    float2(-1.0, -1.0), float2(1.0, 1.0), float2(-1.0, 1.0),
};

[shader("vertex")]
D3ProjectedVSOut vsD3ProjectedLayer(uint vid : SV_VertexID)
{
    let c = kBoxCorner[vid];
    let p = float4(gProjected.centre.xyz + c.x * gProjected.halfRight.xyz +
                       c.y * gProjected.halfUp.xyz,
                   1.0);
    D3ProjectedVSOut o;
    o.position = mul(p, gProjected.viewProj);
    // matTex0 = inverse(view) * projector view * projector ortho * the bias
    // (u = 0.5 + 0.5 x, v = 0.5 - 0.5 y); from the world, the first two cancel.
    let l = mul(p, gProjected.layerViewProj);
    o.uv = float2(0.5 + 0.5 * l.x, 0.5 - 0.5 * l.y);
    // A floor's own UVs would sample the mask, through an identity matrix; the
    // default mask reads the same anywhere.
    o.maskUv = o.uv;
    return o;
}

[shader("fragment")]
float4 psD3ProjectedLayer(D3ProjectedVSOut input) : SV_Target
{
    // Outside the box: nothing. Inside, a smoothstep over its outer tenth.
    var e = float2(0.5, 0.5) - abs(input.uv - float2(0.5, 0.5));
    if (e.x < 0.0 || e.y < 0.0)
        discard;
    e = saturate(e * 10.0);
    let s = (e * e) * (e * -2.0 + 3.0);
    let gate = min(min(s.y, s.x), gMask.Sample(gMaskSampler, input.maskUv).x);
    let layer = gLayer.Sample(gLayerSampler, input.uv) + float4(-0.0, -0.0, -0.0, -1.0);
    let lit = gate * layer + float4(0.0, 0.0, 0.0, 1.0);
    // The receiver's coverage: its diffuse alpha times its vertex alpha.
    let coverage = 1.0;
    return float4(lit.xyz * coverage, coverage * (gate * layer.w) + 1.0);
}
