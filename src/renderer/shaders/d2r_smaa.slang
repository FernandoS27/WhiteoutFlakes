// ============================================================================
// WhiteoutFlakes Renderer — Diablo II Resurrected's anti-aliasing.
//
// The game's SMAA (its Anti Aliasing setting, 2 and 3), on the linear scene
// after the transparent pass and before bloom and the display transform:
//
//   psD2rSmaaEdges    `ps_smaa_edge_detection_p`: edges from colour, the
//                     square root of each channel (the PQ curve on an HDR
//                     display) against a 5x5 neighbourhood; target 1 keeps the
//                     neighbour the pixel will blend with and which one it is.
//   psD2rSmaaBlend    `ps_smaa_morphological_antialiasing_p`: the blending
//                     weight searches over the edges and the game's packed
//                     area/search table; blended onto the scene by its alpha.
//   psD2rSmaaResolve  `ps_smaa_resolve_p` (SMAA_UPSAMPLE_MODE 0), setting 3
//                     alone: half this frame, half the last one reprojected,
//                     the two rendered a quarter pixel apart either way, with
//                     the history clamped where they differ and a luma history
//                     four frames deep.
//
// Those three are the game's programs transliterated instruction by
// instruction from its bytecode: registers hold raw bits, as the game's mask
// and bit tricks need (`(asint(x) >> 1) + 0x1fbd1df5` is its square root), and
// every literal is its exact value. The quirks stay, among them the resolve
// reading the last frame's depth and velocity at floor(uv), which is texel 0
// on screen. Each is followed by what it computes.
//
// Two programs are the viewer's own. psD2rSmaaVelocity stands in for the
// game's velocity pass: it reprojects through the camera alone, from the
// linear depth, so a pixel that moves under skinning reads as still (the
// resolve's clamp is what then keeps it). The game clears the buffer to the
// jitter, which is what this gives a still camera. psD2rSmaaCopy returns the
// resolve's output to the scene. Two departures from the game's draws:
// the game's targets are t10-t18 and s1 and here t0-t8 and s0, and the blend
// pass discards a pixel the edge pass did not write, which the game leaves to
// the stencil the edge pass marks.
// ============================================================================

struct D2rSmaaCB
{
    float4 metrics;   // cb4[0]: 1/w, 1/h, w, h
    float4 scale;     // cb4[1]: the frame's render scale over this and three frames back (1 here)
    float4 invScale;  // cb4[2]: its reciprocal
    float4 view51;    // cb10[51]: .w 1 on an HDR display
    float4 view53;    // cb10[53]: the depth's range, .x far - near, .z near
    // The velocity pass (the viewer's).
    float4x4 invViewProj;  // this frame's, jittered as drawn
    float4x4 prevViewProj; // the last frame's, without its jitter
    float4 depthAxis;      // the linear depth's view axis, DepthCopyViewAxis
}

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET   = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET   = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

// Named after the game's registers; each program's are listed with it.
[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<D2rSmaaCB> g_cb : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> g_t10 : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> g_t11 : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D<float4> g_t12 : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D<float4> g_t13 : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D<float4> g_t14 : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D<float4> g_t15 : register(t5);
[[vk::binding(WF_PS_BIND_OFFSET + 6, 1)]] Texture2D<float4> g_t16 : register(t6);
[[vk::binding(WF_PS_BIND_OFFSET + 7, 1)]] Texture2D<float4> g_t17 : register(t7);
[[vk::binding(WF_PS_BIND_OFFSET + 8, 1)]] Texture2D<float4> g_t18 : register(t8);
// The game's s1: linear, clamped.
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState g_linear : register(s0);

struct D2rSmaaVsOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
D2rSmaaVsOut vsD2rSmaa(uint vid : SV_VertexID)
{
    D2rSmaaVsOut o;
    o.uv       = float2((vid << 1) & 2, vid & 2);
    o.position = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

// round_ne: to the nearest, a half to the even one.
float D2rRoundEven(float x)
{
    let r = round(x);
    return abs(x - trunc(x)) == 0.5 ? 2.0 * round(x * 0.5) : r;
}
float2 D2rRoundEven(float2 x)
{
    return float2(D2rRoundEven(x.x), D2rRoundEven(x.y));
}

// ---- Velocity (the viewer's) -----------------------------------------------
// t10 the linear depth (1e5 where nothing opaque drew). Target 0 the uv this
// pixel's surface moved by since the last frame, as the game's velocity reads:
// from where the last frame put it without its jitter to where this one drew
// it; target 1 the depth, kept for the next frame.

struct D2rSmaaVelocityOut
{
    float2 velocity : SV_Target0;
    float  depth    : SV_Target1;
}

[shader("fragment")]
D2rSmaaVelocityOut psD2rSmaaVelocity(D2rSmaaVsOut input)
{
    let depth = g_t10.Load(int3(int2(input.position.xy), 0)).x;
    let ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    let nearH = mul(float4(ndc, 0.0, 1.0), g_cb.invViewProj);
    let farH = mul(float4(ndc, 1.0, 1.0), g_cb.invViewProj);
    let nearP = nearH.xyz / nearH.w;
    let farP = farH.xyz / farH.w;
    // Along the pixel's ray to where its depth puts it; the far plane where
    // nothing opaque drew.
    var world = farP;
    let along = dot(farP - nearP, g_cb.depthAxis.xyz);
    if (depth < 1.0e4 && abs(along) > 1.0e-6)
    {
        let t = (depth - (dot(nearP, g_cb.depthAxis.xyz) + g_cb.depthAxis.w)) / along;
        world = nearP + (farP - nearP) * t;
    }
    let prev = mul(float4(world, 1.0), g_cb.prevViewProj);
    let prevUv = float2(prev.x / prev.w * 0.5 + 0.5, 0.5 - prev.y / prev.w * 0.5);
    D2rSmaaVelocityOut o;
    o.velocity = prev.w > 0.0 ? input.uv - prevUv : float2(0.0, 0.0);
    o.depth = depth;
    return o;
}

// ---- Edges: ps_smaa_edge_detection_p ----------------------------------------
// t10 the scene. Target 0 the left and top edges; target 1 the neighbour
// across the strongest of the pixel's four gradients, .a its code over 255: 1,
// 2, 4 or 8 that side (bottom, top, right, left), plus 16 or 32 as the bottom
// or the top differs more. Never 0 where written. A pixel with no edge is
// discarded.

struct D2rSmaaEdgesOut
{
    float2 edges     : SV_Target0;
    float4 neighbour : SV_Target1;
}

[shader("fragment")]
D2rSmaaEdgesOut psD2rSmaaEdges(D2rSmaaVsOut input)
{
    uint4 v0 = asuint(float4(input.position.xy, 0.0, 0.0));
    uint4 o0 = uint4(0, 0, 0, 0);
    uint4 o1 = uint4(0, 0, 0, 0);
    uint4 r0 = uint4(0, 0, 0, 0);
    uint4 r1 = uint4(0, 0, 0, 0);
    uint4 r2 = uint4(0, 0, 0, 0);
    uint4 r3 = uint4(0, 0, 0, 0);
    uint4 r4 = uint4(0, 0, 0, 0);
    uint4 r5 = uint4(0, 0, 0, 0);
    uint4 r6 = uint4(0, 0, 0, 0);
    uint4 r7 = uint4(0, 0, 0, 0);
    uint4 r8 = uint4(0, 0, 0, 0);
    uint4 r9 = uint4(0, 0, 0, 0);
    uint4 r10 = uint4(0, 0, 0, 0);
    uint4 r11 = uint4(0, 0, 0, 0);
    uint4 r12 = uint4(0, 0, 0, 0);
    uint4 r13 = uint4(0, 0, 0, 0);
    uint4 r14 = uint4(0, 0, 0, 0);
    uint4 r15 = uint4(0, 0, 0, 0);
    uint4 r16 = uint4(0, 0, 0, 0);
    uint4 r17 = uint4(0, 0, 0, 0);
    uint4 r18 = uint4(0, 0, 0, 0);
    uint4 r19 = uint4(0, 0, 0, 0);
    uint4 r20 = uint4(0, 0, 0, 0);
    uint4 r21 = uint4(0, 0, 0, 0);
    uint4 r22 = uint4(0, 0, 0, 0);
    uint4 r23 = uint4(0, 0, 0, 0);
    uint4 r24 = uint4(0, 0, 0, 0);
    r0.xy = asuint(int2(asfloat(v0.xy)));
    r0.zw = uint2(0x00000000u, 0x00000000u);
    r1.xyz = asuint(g_t10.Load(asint(r0.xyw)).xyz);
    r2.xyz = asuint((asfloat(r1.xyz) * 0.00800000038));
    r2.xyz = asuint(log2(abs(asfloat(r2.xyz))));
    r2.xyz = asuint((asfloat(r2.xyz) * 0.159301758));
    r2.xyz = asuint(exp2(asfloat(r2.xyz)));
    r3.xyz = asuint((asfloat(r2.xyz) * 18.8515625 + 0.8359375));
    r2.xyz = asuint((asfloat(r2.xyz) * 18.6875 + 1.0));
    r2.xyz = asuint((asfloat(r3.xyz) / asfloat(r2.xyz)));
    r2.xyz = asuint(log2(asfloat(r2.xyz)));
    r2.xyz = asuint((asfloat(r2.xyz) * 78.84375));
    r2.xyz = asuint(exp2(asfloat(r2.xyz)));
    r1.xyz = asuint(asint(r1.xyz) >> 1);
    r1.xyz = asuint(asint(r1.xyz) + 0x1fbd1df5);
    r1.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r2.xyz, r1.xyz);
    r2.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(0, -1), asint(r0.w))).xyz);
    r3.xyz = asuint((asfloat(r2.xyz) * 0.00800000038));
    r3.xyz = asuint(log2(abs(asfloat(r3.xyz))));
    r3.xyz = asuint((asfloat(r3.xyz) * 0.159301758));
    r3.xyz = asuint(exp2(asfloat(r3.xyz)));
    r4.xyz = asuint((asfloat(r3.xyz) * 18.8515625 + 0.8359375));
    r3.xyz = asuint((asfloat(r3.xyz) * 18.6875 + 1.0));
    r3.xyz = asuint((asfloat(r4.xyz) / asfloat(r3.xyz)));
    r3.xyz = asuint(log2(asfloat(r3.xyz)));
    r3.xyz = asuint((asfloat(r3.xyz) * 78.84375));
    r3.xyz = asuint(exp2(asfloat(r3.xyz)));
    r2.xyz = asuint(asint(r2.xyz) >> 1);
    r2.xyz = asuint(asint(r2.xyz) + 0x1fbd1df5);
    r2.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r3.xyz, r2.xyz);
    r3.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(-1, 0), asint(r0.w))).xyz);
    r4.xyz = asuint((asfloat(r3.xyz) * 0.00800000038));
    r4.xyz = asuint(log2(abs(asfloat(r4.xyz))));
    r4.xyz = asuint((asfloat(r4.xyz) * 0.159301758));
    r4.xyz = asuint(exp2(asfloat(r4.xyz)));
    r5.xyz = asuint((asfloat(r4.xyz) * 18.8515625 + 0.8359375));
    r4.xyz = asuint((asfloat(r4.xyz) * 18.6875 + 1.0));
    r4.xyz = asuint((asfloat(r5.xyz) / asfloat(r4.xyz)));
    r4.xyz = asuint(log2(asfloat(r4.xyz)));
    r4.xyz = asuint((asfloat(r4.xyz) * 78.84375));
    r4.xyz = asuint(exp2(asfloat(r4.xyz)));
    r3.xyz = asuint(asint(r3.xyz) >> 1);
    r3.xyz = asuint(asint(r3.xyz) + 0x1fbd1df5);
    r3.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r4.xyz, r3.xyz);
    r4.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(0, 1), asint(r0.w))).xyz);
    r5.xyz = asuint((asfloat(r4.xyz) * 0.00800000038));
    r5.xyz = asuint(log2(abs(asfloat(r5.xyz))));
    r5.xyz = asuint((asfloat(r5.xyz) * 0.159301758));
    r5.xyz = asuint(exp2(asfloat(r5.xyz)));
    r6.xyz = asuint((asfloat(r5.xyz) * 18.8515625 + 0.8359375));
    r5.xyz = asuint((asfloat(r5.xyz) * 18.6875 + 1.0));
    r5.xyz = asuint((asfloat(r6.xyz) / asfloat(r5.xyz)));
    r5.xyz = asuint(log2(asfloat(r5.xyz)));
    r5.xyz = asuint((asfloat(r5.xyz) * 78.84375));
    r5.xyz = asuint(exp2(asfloat(r5.xyz)));
    r4.xyz = asuint(asint(r4.xyz) >> 1);
    r4.xyz = asuint(asint(r4.xyz) + 0x1fbd1df5);
    r4.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r5.xyz, r4.xyz);
    r5.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(1, 0), asint(r0.w))).xyz);
    r6.xyz = asuint((asfloat(r5.xyz) * 0.00800000038));
    r6.xyz = asuint(log2(abs(asfloat(r6.xyz))));
    r6.xyz = asuint((asfloat(r6.xyz) * 0.159301758));
    r6.xyz = asuint(exp2(asfloat(r6.xyz)));
    r7.xyz = asuint((asfloat(r6.xyz) * 18.8515625 + 0.8359375));
    r6.xyz = asuint((asfloat(r6.xyz) * 18.6875 + 1.0));
    r6.xyz = asuint((asfloat(r7.xyz) / asfloat(r6.xyz)));
    r6.xyz = asuint(log2(asfloat(r6.xyz)));
    r6.xyz = asuint((asfloat(r6.xyz) * 78.84375));
    r6.xyz = asuint(exp2(asfloat(r6.xyz)));
    r5.xyz = asuint(asint(r5.xyz) >> 1);
    r5.xyz = asuint(asint(r5.xyz) + 0x1fbd1df5);
    r5.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r6.xyz, r5.xyz);
    r6.xyz = asuint((asfloat(r3.xyz) * float3(0.387463123, 1.0, 0.087463133)));
    r7.xyz = asuint((asfloat(r1.xyz) * float3(0.387463123, 1.0, 0.087463133) + -asfloat(r6.xyz)));
    r1.w = asuint(max(abs(asfloat(r7.y)), abs(asfloat(r7.x))));
    r7.x = asuint(max(abs(asfloat(r7.z)), asfloat(r1.w)));
    r8.xyz = asuint((asfloat(r2.xyz) * float3(0.387463123, 1.0, 0.087463133)));
    r9.xyz = asuint((asfloat(r1.xyz) * float3(0.387463123, 1.0, 0.087463133) + -asfloat(r8.xyz)));
    r1.w = asuint(max(abs(asfloat(r9.y)), abs(asfloat(r9.x))));
    r7.y = asuint(max(abs(asfloat(r9.z)), asfloat(r1.w)));
    r9.xyz = asuint((asfloat(r5.xyz) * float3(0.387463123, 1.0, 0.087463133)));
    r9.xyz = asuint((asfloat(r1.xyz) * float3(0.387463123, 1.0, 0.087463133) + -asfloat(r9.xyz)));
    r1.w = asuint(max(abs(asfloat(r9.y)), abs(asfloat(r9.x))));
    r9.x = asuint(max(abs(asfloat(r9.z)), asfloat(r1.w)));
    r10.xyz = asuint((asfloat(r4.xyz) * float3(0.387463123, 1.0, 0.087463133)));
    r10.xyz = asuint((asfloat(r1.xyz) * float3(0.387463123, 1.0, 0.087463133) + -asfloat(r10.xyz)));
    r1.w = asuint(max(abs(asfloat(r10.y)), abs(asfloat(r10.x))));
    r9.y = asuint(max(abs(asfloat(r10.z)), asfloat(r1.w)));
    r1.w = select(asuint(g_cb.view51.w) != 0u, 0xbcc3e31bu, 0xbd40c0c1u);
    r7.zw = asuint((asfloat(r1.ww) + asfloat(r7.xy)));
    r7.zw = select(asfloat(r7.zw) >= float2(0.0, 0.0), uint2(0xffffffffu, 0xffffffffu), uint2(0u, 0u));
    r7.zw = r7.zw & uint2(0x3f800000u, 0x3f800000u);
    r9.zw = asuint((asfloat(r1.ww) + asfloat(r9.xy)));
    r9.zw = select(asfloat(r9.zw) >= float2(0.0, 0.0), uint2(0xffffffffu, 0xffffffffu), uint2(0u, 0u));
    r9.zw = r9.zw & uint2(0x3f800000u, 0x3f800000u);
    r1.w = asuint(max(asfloat(r7.w), asfloat(r9.z)));
    r1.w = asuint(max(asfloat(r9.w), asfloat(r1.w)));
    r1.w = asuint(max(asfloat(r1.w), asfloat(r7.z)));
    r1.w = select(0.0 != asfloat(r1.w), 0xffffffffu, 0u);
    if (r1.w == 0u) discard;
    r9.zw = select(int2(0, 0) < asint(r0.xy), uint2(0xffffffffu, 0xffffffffu), uint2(0u, 0u));
    r7.zw = r7.zw & r9.zw;
    r10.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(-1, -1), asint(r0.w))).xyz);
    r11.xyz = asuint((asfloat(r10.xyz) * 0.00800000038));
    r11.xyz = asuint(log2(abs(asfloat(r11.xyz))));
    r11.xyz = asuint((asfloat(r11.xyz) * 0.159301758));
    r11.xyz = asuint(exp2(asfloat(r11.xyz)));
    r12.xyz = asuint((asfloat(r11.xyz) * 18.8515625 + 0.8359375));
    r11.xyz = asuint((asfloat(r11.xyz) * 18.6875 + 1.0));
    r11.xyz = asuint((asfloat(r12.xyz) / asfloat(r11.xyz)));
    r11.xyz = asuint(log2(asfloat(r11.xyz)));
    r11.xyz = asuint((asfloat(r11.xyz) * 78.84375));
    r11.xyz = asuint(exp2(asfloat(r11.xyz)));
    r10.xyz = asuint(asint(r10.xyz) >> 1);
    r10.xyz = asuint(asint(r10.xyz) + 0x1fbd1df5);
    r10.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r11.xyz, r10.xyz);
    r11.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(-1, 1), asint(r0.w))).xyz);
    r12.xyz = asuint((asfloat(r11.xyz) * 0.00800000038));
    r12.xyz = asuint(log2(abs(asfloat(r12.xyz))));
    r12.xyz = asuint((asfloat(r12.xyz) * 0.159301758));
    r12.xyz = asuint(exp2(asfloat(r12.xyz)));
    r13.xyz = asuint((asfloat(r12.xyz) * 18.8515625 + 0.8359375));
    r12.xyz = asuint((asfloat(r12.xyz) * 18.6875 + 1.0));
    r12.xyz = asuint((asfloat(r13.xyz) / asfloat(r12.xyz)));
    r12.xyz = asuint(log2(asfloat(r12.xyz)));
    r12.xyz = asuint((asfloat(r12.xyz) * 78.84375));
    r12.xyz = asuint(exp2(asfloat(r12.xyz)));
    r11.xyz = asuint(asint(r11.xyz) >> 1);
    r11.xyz = asuint(asint(r11.xyz) + 0x1fbd1df5);
    r11.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r12.xyz, r11.xyz);
    r12.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(1, 1), asint(r0.w))).xyz);
    r13.xyz = asuint((asfloat(r12.xyz) * 0.00800000038));
    r13.xyz = asuint(log2(abs(asfloat(r13.xyz))));
    r13.xyz = asuint((asfloat(r13.xyz) * 0.159301758));
    r13.xyz = asuint(exp2(asfloat(r13.xyz)));
    r14.xyz = asuint((asfloat(r13.xyz) * 18.8515625 + 0.8359375));
    r13.xyz = asuint((asfloat(r13.xyz) * 18.6875 + 1.0));
    r13.xyz = asuint((asfloat(r14.xyz) / asfloat(r13.xyz)));
    r13.xyz = asuint(log2(asfloat(r13.xyz)));
    r13.xyz = asuint((asfloat(r13.xyz) * 78.84375));
    r13.xyz = asuint(exp2(asfloat(r13.xyz)));
    r12.xyz = asuint(asint(r12.xyz) >> 1);
    r12.xyz = asuint(asint(r12.xyz) + 0x1fbd1df5);
    r12.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r13.xyz, r12.xyz);
    r13.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(1, -1), asint(r0.w))).xyz);
    r14.xyz = asuint((asfloat(r13.xyz) * 0.00800000038));
    r14.xyz = asuint(log2(abs(asfloat(r14.xyz))));
    r14.xyz = asuint((asfloat(r14.xyz) * 0.159301758));
    r14.xyz = asuint(exp2(asfloat(r14.xyz)));
    r15.xyz = asuint((asfloat(r14.xyz) * 18.8515625 + 0.8359375));
    r14.xyz = asuint((asfloat(r14.xyz) * 18.6875 + 1.0));
    r14.xyz = asuint((asfloat(r15.xyz) / asfloat(r14.xyz)));
    r14.xyz = asuint(log2(asfloat(r14.xyz)));
    r14.xyz = asuint((asfloat(r14.xyz) * 78.84375));
    r14.xyz = asuint(exp2(asfloat(r14.xyz)));
    r13.xyz = asuint(asint(r13.xyz) >> 1);
    r13.xyz = asuint(asint(r13.xyz) + 0x1fbd1df5);
    r13.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r14.xyz, r13.xyz);
    r14.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(0, -2), asint(r0.w))).xyz);
    r15.xyz = asuint((asfloat(r14.xyz) * 0.00800000038));
    r15.xyz = asuint(log2(abs(asfloat(r15.xyz))));
    r15.xyz = asuint((asfloat(r15.xyz) * 0.159301758));
    r15.xyz = asuint(exp2(asfloat(r15.xyz)));
    r16.xyz = asuint((asfloat(r15.xyz) * 18.8515625 + 0.8359375));
    r15.xyz = asuint((asfloat(r15.xyz) * 18.6875 + 1.0));
    r15.xyz = asuint((asfloat(r16.xyz) / asfloat(r15.xyz)));
    r15.xyz = asuint(log2(asfloat(r15.xyz)));
    r15.xyz = asuint((asfloat(r15.xyz) * 78.84375));
    r15.xyz = asuint(exp2(asfloat(r15.xyz)));
    r14.xyz = asuint(asint(r14.xyz) >> 1);
    r14.xyz = asuint(asint(r14.xyz) + 0x1fbd1df5);
    r14.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r15.xyz, r14.xyz);
    r15.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(-2, 0), asint(r0.w))).xyz);
    r16.xyz = asuint((asfloat(r15.xyz) * 0.00800000038));
    r16.xyz = asuint(log2(abs(asfloat(r16.xyz))));
    r16.xyz = asuint((asfloat(r16.xyz) * 0.159301758));
    r16.xyz = asuint(exp2(asfloat(r16.xyz)));
    r17.xyz = asuint((asfloat(r16.xyz) * 18.8515625 + 0.8359375));
    r16.xyz = asuint((asfloat(r16.xyz) * 18.6875 + 1.0));
    r16.xyz = asuint((asfloat(r17.xyz) / asfloat(r16.xyz)));
    r16.xyz = asuint(log2(asfloat(r16.xyz)));
    r16.xyz = asuint((asfloat(r16.xyz) * 78.84375));
    r16.xyz = asuint(exp2(asfloat(r16.xyz)));
    r15.xyz = asuint(asint(r15.xyz) >> 1);
    r15.xyz = asuint(asint(r15.xyz) + 0x1fbd1df5);
    r15.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r16.xyz, r15.xyz);
    r16.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(-1, -2), asint(r0.w))).xyz);
    r17.xyz = asuint((asfloat(r16.xyz) * 0.00800000038));
    r17.xyz = asuint(log2(abs(asfloat(r17.xyz))));
    r17.xyz = asuint((asfloat(r17.xyz) * 0.159301758));
    r17.xyz = asuint(exp2(asfloat(r17.xyz)));
    r18.xyz = asuint((asfloat(r17.xyz) * 18.8515625 + 0.8359375));
    r17.xyz = asuint((asfloat(r17.xyz) * 18.6875 + 1.0));
    r17.xyz = asuint((asfloat(r18.xyz) / asfloat(r17.xyz)));
    r17.xyz = asuint(log2(asfloat(r17.xyz)));
    r17.xyz = asuint((asfloat(r17.xyz) * 78.84375));
    r17.xyz = asuint(exp2(asfloat(r17.xyz)));
    r16.xyz = asuint(asint(r16.xyz) >> 1);
    r16.xyz = asuint(asint(r16.xyz) + 0x1fbd1df5);
    r16.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r17.xyz, r16.xyz);
    r17.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(1, -2), asint(r0.w))).xyz);
    r18.xyz = asuint((asfloat(r17.xyz) * 0.00800000038));
    r18.xyz = asuint(log2(abs(asfloat(r18.xyz))));
    r18.xyz = asuint((asfloat(r18.xyz) * 0.159301758));
    r18.xyz = asuint(exp2(asfloat(r18.xyz)));
    r19.xyz = asuint((asfloat(r18.xyz) * 18.8515625 + 0.8359375));
    r18.xyz = asuint((asfloat(r18.xyz) * 18.6875 + 1.0));
    r18.xyz = asuint((asfloat(r19.xyz) / asfloat(r18.xyz)));
    r18.xyz = asuint(log2(asfloat(r18.xyz)));
    r18.xyz = asuint((asfloat(r18.xyz) * 78.84375));
    r18.xyz = asuint(exp2(asfloat(r18.xyz)));
    r17.xyz = asuint(asint(r17.xyz) >> 1);
    r17.xyz = asuint(asint(r17.xyz) + 0x1fbd1df5);
    r17.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r18.xyz, r17.xyz);
    r18.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(-2, -1), asint(r0.w))).xyz);
    r19.xyz = asuint((asfloat(r18.xyz) * 0.00800000038));
    r19.xyz = asuint(log2(abs(asfloat(r19.xyz))));
    r19.xyz = asuint((asfloat(r19.xyz) * 0.159301758));
    r19.xyz = asuint(exp2(asfloat(r19.xyz)));
    r20.xyz = asuint((asfloat(r19.xyz) * 18.8515625 + 0.8359375));
    r19.xyz = asuint((asfloat(r19.xyz) * 18.6875 + 1.0));
    r19.xyz = asuint((asfloat(r20.xyz) / asfloat(r19.xyz)));
    r19.xyz = asuint(log2(asfloat(r19.xyz)));
    r19.xyz = asuint((asfloat(r19.xyz) * 78.84375));
    r19.xyz = asuint(exp2(asfloat(r19.xyz)));
    r18.xyz = asuint(asint(r18.xyz) >> 1);
    r18.xyz = asuint(asint(r18.xyz) + 0x1fbd1df5);
    r18.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r19.xyz, r18.xyz);
    r19.xyz = asuint(g_t10.Load(int3(asint(r0.xy) + int2(-2, 1), asint(r0.w))).xyz);
    r20.xyz = asuint((asfloat(r19.xyz) * 0.00800000038));
    r20.xyz = asuint(log2(abs(asfloat(r20.xyz))));
    r20.xyz = asuint((asfloat(r20.xyz) * 0.159301758));
    r20.xyz = asuint(exp2(asfloat(r20.xyz)));
    r21.xyz = asuint((asfloat(r20.xyz) * 18.8515625 + 0.8359375));
    r20.xyz = asuint((asfloat(r20.xyz) * 18.6875 + 1.0));
    r20.xyz = asuint((asfloat(r21.xyz) / asfloat(r20.xyz)));
    r20.xyz = asuint(log2(asfloat(r20.xyz)));
    r20.xyz = asuint((asfloat(r20.xyz) * 78.84375));
    r20.xyz = asuint(exp2(asfloat(r20.xyz)));
    r19.xyz = asuint(asint(r19.xyz) >> 1);
    r19.xyz = asuint(asint(r19.xyz) + 0x1fbd1df5);
    r19.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r20.xyz, r19.xyz);
    r20.xyz = asuint((asfloat(r10.xyz) * float3(0.387463123, 1.0, 0.087463133)));
    r21.xyz = asuint((asfloat(r3.xyz) * float3(0.387463123, 1.0, 0.087463133) + -asfloat(r20.xyz)));
    r0.z = asuint(max(abs(asfloat(r21.y)), abs(asfloat(r21.x))));
    r0.z = asuint(max(abs(asfloat(r21.z)), asfloat(r0.z)));
    r21.xyz = asuint((asfloat(r13.xyz) * float3(0.387463123, 1.0, 0.087463133)));
    r22.xyz = asuint((asfloat(r5.xyz) * float3(0.387463123, 1.0, 0.087463133) + -asfloat(r21.xyz)));
    r0.w = asuint(max(abs(asfloat(r22.y)), abs(asfloat(r22.x))));
    r0.w = asuint(max(abs(asfloat(r22.z)), asfloat(r0.w)));
    r22.xyz = asuint((asfloat(r11.xyz) * float3(0.387463123, 1.0, 0.087463133)));
    r23.xyz = asuint((asfloat(r3.xyz) * float3(0.387463123, 1.0, 0.087463133) + -asfloat(r22.xyz)));
    r1.w = asuint(max(abs(asfloat(r23.y)), abs(asfloat(r23.x))));
    r1.w = asuint(max(abs(asfloat(r23.z)), asfloat(r1.w)));
    r23.xyz = asuint((asfloat(r12.xyz) * float3(0.387463123, 1.0, 0.087463133)));
    r24.xyz = asuint((asfloat(r5.xyz) * float3(0.387463123, 1.0, 0.087463133) + -asfloat(r23.xyz)));
    r2.w = asuint(max(abs(asfloat(r24.y)), abs(asfloat(r24.x))));
    r2.w = asuint(max(abs(asfloat(r24.z)), asfloat(r2.w)));
    r16.xyz = asuint((-asfloat(r16.xyz) * float3(0.387463123, 1.0, 0.087463133) + asfloat(r20.xyz)));
    r3.w = asuint(max(abs(asfloat(r16.y)), abs(asfloat(r16.x))));
    r3.w = asuint(max(abs(asfloat(r16.z)), asfloat(r3.w)));
    r8.xyz = asuint((-asfloat(r14.xyz) * float3(0.387463123, 1.0, 0.087463133) + asfloat(r8.xyz)));
    r4.w = asuint(max(abs(asfloat(r8.y)), abs(asfloat(r8.x))));
    r4.w = asuint(max(abs(asfloat(r8.z)), asfloat(r4.w)));
    r8.xyz = asuint((-asfloat(r17.xyz) * float3(0.387463123, 1.0, 0.087463133) + asfloat(r21.xyz)));
    r5.w = asuint(max(abs(asfloat(r8.y)), abs(asfloat(r8.x))));
    r5.w = asuint(max(abs(asfloat(r8.z)), asfloat(r5.w)));
    r8.xyz = asuint((asfloat(r2.xyz) * float3(0.387463123, 1.0, 0.087463133) + -asfloat(r20.xyz)));
    r6.w = asuint(max(abs(asfloat(r8.y)), abs(asfloat(r8.x))));
    r6.w = asuint(max(abs(asfloat(r8.z)), asfloat(r6.w)));
    r8.xyz = asuint((asfloat(r4.xyz) * float3(0.387463123, 1.0, 0.087463133) + -asfloat(r22.xyz)));
    r8.x = asuint(max(abs(asfloat(r8.y)), abs(asfloat(r8.x))));
    r8.x = asuint(max(abs(asfloat(r8.z)), asfloat(r8.x)));
    r8.yzw = asuint((asfloat(r2.xyz) * float3(0.387463123, 1.0, 0.087463133) + -asfloat(r21.xyz)));
    r8.y = asuint(max(abs(asfloat(r8.z)), abs(asfloat(r8.y))));
    r8.y = asuint(max(abs(asfloat(r8.w)), asfloat(r8.y)));
    r14.xyz = asuint((asfloat(r4.xyz) * float3(0.387463123, 1.0, 0.087463133) + -asfloat(r23.xyz)));
    r8.z = asuint(max(abs(asfloat(r14.y)), abs(asfloat(r14.x))));
    r8.z = asuint(max(abs(asfloat(r14.z)), asfloat(r8.z)));
    r14.xyz = asuint((-asfloat(r18.xyz) * float3(0.387463123, 1.0, 0.087463133) + asfloat(r20.xyz)));
    r8.w = asuint(max(abs(asfloat(r14.y)), abs(asfloat(r14.x))));
    r8.w = asuint(max(abs(asfloat(r14.z)), asfloat(r8.w)));
    r6.xyz = asuint((-asfloat(r15.xyz) * float3(0.387463123, 1.0, 0.087463133) + asfloat(r6.xyz)));
    r6.x = asuint(max(abs(asfloat(r6.y)), abs(asfloat(r6.x))));
    r6.x = asuint(max(abs(asfloat(r6.z)), asfloat(r6.x)));
    r14.xyz = asuint((-asfloat(r19.xyz) * float3(0.387463123, 1.0, 0.087463133) + asfloat(r22.xyz)));
    r6.y = asuint(max(abs(asfloat(r14.y)), abs(asfloat(r14.x))));
    r6.y = asuint(max(abs(asfloat(r14.z)), asfloat(r6.y)));
    r6.z = asuint((-asfloat(r0.z) + asfloat(r6.w)));
    r6.z = asuint((-asfloat(r7.y) + asfloat(r6.z)));
    r9.z = asuint((-asfloat(r1.w) + asfloat(r8.x)));
    r9.z = asuint((-asfloat(r9.y) + asfloat(r9.z)));
    r9.w = asuint((-asfloat(r7.y) + asfloat(r0.z)));
    r10.w = asuint((-asfloat(r9.y) + asfloat(r1.w)));
    r11.w = asuint((-asfloat(r7.x) + asfloat(r6.w)));
    r12.w = asuint((-asfloat(r7.x) + asfloat(r8.x)));
    r13.w = asuint((asfloat(r6.z) + asfloat(r6.w)));
    r14.x = asuint((asfloat(r8.x) + asfloat(r9.z)));
    r8.x = asuint((asfloat(r8.x) + asfloat(r11.w)));
    r14.y = asuint((asfloat(r6.z) + asfloat(r9.z)));
    r14.y = asuint((asfloat(r7.x) + asfloat(r14.y)));
    r14.z = asuint((asfloat(r9.w) + asfloat(r10.w)));
    r14.w = asuint((asfloat(r9.w) + asfloat(r14.x)));
    r14.w = asuint((-asfloat(r6.x) + asfloat(r14.w)));
    r15.x = asuint((asfloat(r10.w) + asfloat(r13.w)));
    r15.x = asuint((-asfloat(r6.x) + asfloat(r15.x)));
    r14.w = asuint(max(asfloat(r14.w), asfloat(r15.x)));
    r13.w = asuint((-asfloat(r10.w) + asfloat(r13.w)));
    r14.x = asuint((-asfloat(r9.w) + asfloat(r14.x)));
    r13.w = asuint(max(asfloat(r13.w), asfloat(r14.x)));
    r14.x = asuint((asfloat(r9.w) + -asfloat(r10.w)));
    r14.x = asuint((-asfloat(r6.x) + abs(asfloat(r14.x))));
    r13.w = asuint(max(asfloat(r13.w), asfloat(r14.x)));
    r13.w = asuint((-asfloat(r9.x) + asfloat(r13.w)));
    r13.w = asuint(max(asfloat(r13.w), asfloat(r14.w)));
    r13.w = asuint(max(asfloat(r13.w), abs(asfloat(r14.z))));
    r8.x = asuint((-asfloat(r8.x) + asfloat(r13.w)));
    r8.x = asuint(max(asfloat(r8.x), asfloat(r14.y)));
    r6.z = asuint(max(-asfloat(r6.z), -asfloat(r9.z)));
    r6.z = asuint((-asfloat(r7.x) + asfloat(r6.z)));
    r9.z = asuint((asfloat(r9.w) + asfloat(r11.w)));
    r8.w = asuint((-asfloat(r8.w) + asfloat(r9.z)));
    r6.z = asuint(max(asfloat(r6.z), asfloat(r8.w)));
    r8.w = asuint((-asfloat(r9.w) + asfloat(r11.w)));
    r8.w = asuint((-asfloat(r8.y) + asfloat(r8.w)));
    r13.w = asuint((asfloat(r10.w) + asfloat(r12.w)));
    r6.y = asuint((-asfloat(r6.y) + asfloat(r13.w)));
    r6.y = asuint(max(asfloat(r6.y), asfloat(r8.w)));
    r8.w = asuint((-asfloat(r10.w) + asfloat(r12.w)));
    r8.z = asuint((-asfloat(r8.z) + asfloat(r8.w)));
    r6.y = asuint(max(asfloat(r6.y), asfloat(r8.z)));
    r6.y = asuint(max(asfloat(r6.y), asfloat(r6.z)));
    r14.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), uint3(0x3cc3e31bu, 0x3d43e31bu, 0x3dc3e31bu), uint3(0x3d40c0c1u, 0x3dc0c0c1u, 0x3e40c0c1u));
    r6.y = asuint(max(asfloat(r6.y), asfloat(r14.y)));
    r6.y = select(asfloat(r6.y) < asfloat(r8.x), 0xffffffffu, 0u);
    r6.x = asuint(min(asfloat(r0.z), asfloat(r6.x)));
    r6.x = asuint(min(asfloat(r1.w), asfloat(r6.x)));
    r8.xz = asuint(min(asfloat(r7.yx), asfloat(r9.xy)));
    r8.xz = asuint(min(asfloat(r9.yx), asfloat(r8.xz)));
    r6.x = asuint(max(asfloat(r6.x), asfloat(r8.x)));
    r6.xz = select(asfloat(r6.xx) < asfloat(r14.xy), uint2(0xffffffffu, 0xffffffffu), uint2(0u, 0u));
    r15.xyzw = select(asfloat(r14.yzyz) < asfloat(r7.xxyy), uint4(0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu), uint4(0u, 0u, 0u, 0u));
    r6.xz = r6.xz | r15.xy;
    r6.x = r6.z & r6.x;
    r6.x = r6.x & r6.y;
    o0.x = r7.z & r6.x;
    r6.x = asuint((asfloat(r0.z) + -asfloat(r6.w)));
    r6.x = asuint((-asfloat(r7.x) + asfloat(r6.x)));
    r6.y = asuint((asfloat(r0.w) + -asfloat(r8.y)));
    r6.y = asuint((-asfloat(r9.x) + asfloat(r6.y)));
    r6.z = asuint((-asfloat(r9.x) + asfloat(r8.y)));
    r7.x = asuint((-asfloat(r7.y) + asfloat(r0.w)));
    r0.z = asuint((asfloat(r0.z) + asfloat(r6.x)));
    r7.z = asuint((asfloat(r0.w) + asfloat(r6.y)));
    r0.w = asuint((asfloat(r0.w) + asfloat(r9.w)));
    r8.x = asuint((asfloat(r6.y) + asfloat(r6.x)));
    r8.x = asuint((asfloat(r7.y) + asfloat(r8.x)));
    r8.w = asuint((asfloat(r6.z) + asfloat(r11.w)));
    r9.x = asuint((asfloat(r7.z) + asfloat(r11.w)));
    r9.x = asuint((-asfloat(r4.w) + asfloat(r9.x)));
    r10.w = asuint((asfloat(r0.z) + asfloat(r6.z)));
    r10.w = asuint((-asfloat(r4.w) + asfloat(r10.w)));
    r9.x = asuint(max(asfloat(r9.x), asfloat(r10.w)));
    r0.z = asuint((asfloat(r0.z) + -asfloat(r6.z)));
    r7.z = asuint((asfloat(r7.z) + -asfloat(r11.w)));
    r0.z = asuint(max(asfloat(r0.z), asfloat(r7.z)));
    r7.z = asuint((-asfloat(r6.z) + asfloat(r11.w)));
    r7.z = asuint((-asfloat(r4.w) + abs(asfloat(r7.z))));
    r0.z = asuint(max(asfloat(r0.z), asfloat(r7.z)));
    r0.z = asuint((-asfloat(r9.y) + asfloat(r0.z)));
    r0.z = asuint(max(asfloat(r0.z), asfloat(r9.x)));
    r0.z = asuint(max(asfloat(r0.z), abs(asfloat(r8.w))));
    r0.z = asuint((-asfloat(r0.w) + asfloat(r0.z)));
    r0.z = asuint(max(asfloat(r0.z), asfloat(r8.x)));
    r0.w = asuint(max(-asfloat(r6.y), -asfloat(r6.x)));
    r0.w = asuint((-asfloat(r7.y) + asfloat(r0.w)));
    r3.w = asuint((-asfloat(r3.w) + asfloat(r9.z)));
    r0.w = asuint(max(asfloat(r0.w), asfloat(r3.w)));
    r3.w = asuint((asfloat(r9.w) + -asfloat(r11.w)));
    r1.w = asuint((-asfloat(r1.w) + asfloat(r3.w)));
    r3.w = asuint((asfloat(r6.z) + asfloat(r7.x)));
    r3.w = asuint((-asfloat(r5.w) + asfloat(r3.w)));
    r1.w = asuint(max(asfloat(r1.w), asfloat(r3.w)));
    r3.w = asuint((-asfloat(r6.z) + asfloat(r7.x)));
    r2.w = asuint((-asfloat(r2.w) + asfloat(r3.w)));
    r1.w = asuint(max(asfloat(r1.w), asfloat(r2.w)));
    r0.w = asuint(max(asfloat(r0.w), asfloat(r1.w)));
    r0.w = asuint(max(asfloat(r0.w), asfloat(r14.y)));
    r0.z = select(asfloat(r0.w) < asfloat(r0.z), 0xffffffffu, 0u);
    r0.w = asuint(min(asfloat(r4.w), asfloat(r6.w)));
    r0.w = asuint(min(asfloat(r8.y), asfloat(r0.w)));
    r0.w = asuint(max(asfloat(r8.z), asfloat(r0.w)));
    r6.xy = select(asfloat(r0.ww) < asfloat(r14.xy), uint2(0xffffffffu, 0xffffffffu), uint2(0u, 0u));
    r6.xy = r15.zw | r6.xy;
    r0.w = r6.y & r6.x;
    r0.z = r0.w & r0.z;
    o0.y = r7.w & r0.z;
    r2.xyz = asuint((asfloat(r2.xyz) * 2.0 + asfloat(r10.xyz)));
    r2.xyz = asuint((asfloat(r13.xyz) + asfloat(r2.xyz)));
    r1.xyz = asuint((asfloat(r1.xyz) * float3(1.54985249, 4.0, 0.349852532)));
    r2.xyz = asuint((-asfloat(r2.xyz) * float3(0.387463123, 1.0, 0.087463133) + asfloat(r1.xyz)));
    r0.z = asuint(max(abs(asfloat(r2.y)), abs(asfloat(r2.x))));
    r0.z = asuint(max(abs(asfloat(r2.z)), asfloat(r0.z)));
    r2.xyz = asuint((asfloat(r3.xyz) * 2.0 + asfloat(r10.xyz)));
    r2.xyz = asuint((asfloat(r11.xyz) + asfloat(r2.xyz)));
    r2.xyz = asuint((-asfloat(r2.xyz) * float3(0.387463123, 1.0, 0.087463133) + asfloat(r1.xyz)));
    r0.w = asuint(max(abs(asfloat(r2.y)), abs(asfloat(r2.x))));
    r0.w = asuint(max(abs(asfloat(r2.z)), asfloat(r0.w)));
    r2.xyz = asuint((asfloat(r4.xyz) * 2.0 + asfloat(r11.xyz)));
    r2.xyz = asuint((asfloat(r12.xyz) + asfloat(r2.xyz)));
    r2.xyz = asuint((-asfloat(r2.xyz) * float3(0.387463123, 1.0, 0.087463133) + asfloat(r1.xyz)));
    r1.w = asuint(max(abs(asfloat(r2.y)), abs(asfloat(r2.x))));
    r1.w = asuint(max(abs(asfloat(r2.z)), asfloat(r1.w)));
    r2.xyz = asuint((asfloat(r5.xyz) * 2.0 + asfloat(r13.xyz)));
    r2.xyz = asuint((asfloat(r12.xyz) + asfloat(r2.xyz)));
    r1.xyz = asuint((-asfloat(r2.xyz) * float3(0.387463123, 1.0, 0.087463133) + asfloat(r1.xyz)));
    r1.x = asuint(max(abs(asfloat(r1.y)), abs(asfloat(r1.x))));
    r1.x = asuint(max(abs(asfloat(r1.z)), asfloat(r1.x)));
    r1.y = asuint(max(asfloat(r0.z), asfloat(r1.w)));
    r1.z = asuint(max(asfloat(r0.w), asfloat(r1.y)));
    r1.z = asuint(max(asfloat(r1.x), asfloat(r1.z)));
    r2.x = select(asfloat(r0.z) == asfloat(r1.z), 0xffffffffu, 0u);
    r2.x = r2.x & 0x00000002u;
    r2.y = select(asfloat(r1.w) == asfloat(r1.z), 0xffffffffu, 0u);
    r2.x = select(r2.y != 0u, 0x00000001u, r2.x);
    r0.zw = select(asfloat(r0.zw) == asfloat(r1.yz), uint2(0xffffffffu, 0xffffffffu), uint2(0u, 0u));
    r0.w = select(r0.w != 0u, 0x00000008u, r2.x);
    r1.x = select(asfloat(r1.x) == asfloat(r1.z), 0xffffffffu, 0u);
    r0.w = select(r1.x != 0u, 0x00000004u, r0.w);
    r0.z = r0.z & 0x00000020u;
    r1.x = select(asfloat(r1.w) == asfloat(r1.y), 0xffffffffu, 0u);
    r0.z = select(r1.x != 0u, 0x00000010u, r0.z);
    r1.xy = (r0.ww >> uint2(0x00000001u, 0x00000002u)) & ((1u << uint2(0x00000001u, 0x00000001u)) - 1u);
    r1.z = asuint(asint(r0.w) >> 3);
    r1.w = r0.w & 0x00000001u;
    r2.xy = asuint(asint(r1.yw) + -asint(r1.zx));
    r0.z = asuint(asint(r0.z) + asint(r0.w));
    r1.xy = asuint(asint(r0.xy) + asint(r2.xy));
    r1.zw = uint2(0x00000000u, 0x00000000u);
    r0.xyw = asuint(g_t10.Load(asint(r1.xyw)).xyz);
    r0.z = asuint(float(r0.z));
    o1.w = asuint((asfloat(r0.z) * 0.00392156886));
    o1.xyz = r0.xyw;
    D2rSmaaEdgesOut o;
    o.edges = asfloat(o0.xy);
    o.neighbour = asfloat(o1);
    return o;
}

// ---- Blend: ps_smaa_morphological_antialiasing_p ----------------------------
// t10 the area/search table (`smaa/smaa_texture.dds`), t11 the edges, t12 the
// edge pass's neighbour. Returns that neighbour and its weight, which the
// pipeline blends over the scene as source alpha.

[shader("fragment")]
float4 psD2rSmaaBlend(D2rSmaaVsOut input) : SV_Target0
{
    uint4 v0 = asuint(float4(input.position.xy, 0.0, 0.0));
    uint4 v1 = asuint(float4(input.uv, 0.0, 0.0));
    uint4 o0 = uint4(0, 0, 0, 0);
    // The game's stencil: only what the edge pass wrote.
    if (g_t12.Load(int3(int2(input.position.xy), 0)).w == 0.0)
        discard;
    uint4 r0 = uint4(0, 0, 0, 0);
    uint4 r1 = uint4(0, 0, 0, 0);
    uint4 r2 = uint4(0, 0, 0, 0);
    uint4 r3 = uint4(0, 0, 0, 0);
    uint4 r4 = uint4(0, 0, 0, 0);
    uint4 r5 = uint4(0, 0, 0, 0);
    uint4 r6 = uint4(0, 0, 0, 0);
    uint4 r7 = uint4(0, 0, 0, 0);
    r0.xy = asuint(int2(asfloat(v0.xy)));
    r0.zw = uint2(0x00000000u, 0x00000000u);
    r0.xyzw = asuint(g_t12.Load(asint(r0.xyw)).wxyz);
    r1.x = asuint((asfloat(r0.x) * 255.0 + 0.5));
    r1.x = asuint(int(asfloat(r1.x)));
    r1.xyzw = r1.xxxx & uint4(0x000000f0u, 0x0000000fu, 0x0000000fu, 0x0000000fu);
    r2.xyzw = select(asint(r1.xyzw) == int4(16, 4, 1, 2), uint4(0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu), uint4(0u, 0u, 0u, 0u));
    r3.xyz = asuint((asfloat(v1.yxy) + g_cb.metrics.yxy));
    r3.xyz = select(r2.xyz != uint3(0u, 0u, 0u), r3.xyz, v1.yxy);
    r3.w = v1.x;
    r1.yz = asuint(g_t11.SampleLevel(g_linear, asfloat(r3.wx), 0.0).xy);
    r4.xyzw = asuint((g_cb.metrics.xyxy * float4(-1.0, 0.0, 1.0, 0.0) + asfloat(r3.wxwx)));
    r2.x = asuint(g_t11.SampleLevel(g_linear, asfloat(r4.xy), 0.0).y);
    r4.xy = asuint(g_t11.SampleLevel(g_linear, asfloat(r4.zw), 0.0).xy);
    r2.x = asuint(min(asfloat(r1.z), asfloat(r2.x)));
    r2.x = asuint(min(asfloat(r4.y), asfloat(r2.x)));
    r1.z = select(0.5 < asfloat(r1.z), 0xffffffffu, 0u);
    r2.x = select(0.5 >= asfloat(r2.x), 0xffffffffu, 0u);
    r1.z = r1.z & r2.x;
    if (r1.z != 0u) {
        r2.xy = r3.wx;
        r1.z = 0x00000000u;
        r4.yzw = uint3(0x3f800000u, 0x3f800000u, 0x00000000u);
        [loop] for (;;) {
            r5.x = select(asint(r4.w) >= 8, 0xffffffffu, 0u);
            if (r5.x != 0u) break;
            r2.xy = asuint((g_cb.metrics.xy * float2(1.0, -1.0) + asfloat(r2.xy)));
            r5.x = asuint((asfloat(r1.z) + 1.0));
            r5.yz = asuint(g_t11.SampleLevel(g_linear, asfloat(r2.xy), 0.0).xy);
            r5.w = asuint(min(asfloat(r5.z), asfloat(r5.y)));
            r5.w = select(0.5 >= asfloat(r5.w), 0xffffffffu, 0u);
            if (r5.w != 0u) {
                r4.yz = r5.yz;
                r1.z = r5.x;
                break;
            }
            r4.w = asuint(asint(r4.w) + 1);
            r4.yz = r5.yz;
            r1.z = r5.x;
        }
        r2.y = asuint((asfloat(r1.z) + -1.0));
        r1.z = asuint(min(asfloat(r4.z), asfloat(r4.y)));
        r1.z = select(0.5 >= asfloat(r1.z), 0xffffffffu, 0u);
        r1.y = select(0.5 < asfloat(r1.y), 0xffffffffu, 0u);
        if (r1.y != 0u) {
            r4.zw = r3.wx;
            r1.y = 0x00000000u;
            r5.xyz = uint3(0x3f800000u, 0x3f800000u, 0x00000000u);
            [loop] for (;;) {
                r5.w = select(asint(r5.z) >= 8, 0xffffffffu, 0u);
                if (r5.w != 0u) break;
                r4.zw = asuint((g_cb.metrics.xy * float2(-1.0, 1.0) + asfloat(r4.zw)));
                r5.w = asuint((asfloat(r1.y) + 1.0));
                r6.xy = asuint(g_t11.SampleLevel(g_linear, asfloat(r4.zw), 0.0).xy);
                r6.z = asuint(min(asfloat(r6.y), asfloat(r6.x)));
                r6.z = select(0.5 >= asfloat(r6.z), 0xffffffffu, 0u);
                if (r6.z != 0u) {
                    r1.y = r5.w;
                    r5.xy = r6.xy;
                    break;
                }
                r5.z = asuint(asint(r5.z) + 1);
                r1.y = r5.w;
                r5.xy = r6.xy;
            }
            r4.z = select(0.5 < asfloat(r5.y), 0xffffffffu, 0u);
            r4.w = asuint((asfloat(r1.y) + 1.0));
            r1.y = select(r4.z != 0u, r4.w, r1.y);
            r2.x = asuint((asfloat(r1.y) + -1.0));
            r1.y = asuint(min(asfloat(r5.y), asfloat(r5.x)));
            r1.y = select(0.5 >= asfloat(r1.y), 0xffffffffu, 0u);
        } else {
            r2.x = 0x00000000u;
            r4.z = 0xffffffffu;
            r1.y = 0xffffffffu;
        }
        r4.w = asuint((asfloat(r2.y) + asfloat(r2.x)));
        r4.w = select(0.0 < asfloat(r4.w), 0xffffffffu, 0u);
        if (r4.w != 0u) {
            r5.xyzw = asuint((asfloat(r2.yyyy) * float4(1.0, -1.0, 1.0, -1.0) + float4(1.0, -2.0, 1.0, 0.0)));
            r5.xyzw = asuint((g_cb.metrics.xyxy * asfloat(r5.xyzw) + asfloat(r3.wxwx)));
            r4.w = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.xy), 0.0).x);
            r5.y = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.zw), 0.0).y);
            if (r4.z == 0u) {
                r5.zw = asuint((asfloat(r2.xx) * float2(-1.0, 1.0) + float2(0.0, 1.0)));
                r5.zw = asuint((g_cb.metrics.xy * asfloat(r5.zw) + asfloat(r3.wx)));
                r5.z = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.zw), 0.0).x);
                r5.x = 0x00000000u;
            } else {
                r6.xy = asuint((asfloat(r2.xx) * float2(-1.0, 1.0) + float2(-1.0, 0.0)));
                r6.xy = asuint((g_cb.metrics.xy * asfloat(r6.xy) + asfloat(r3.wx)));
                r5.x = asuint(g_t11.SampleLevel(g_linear, asfloat(r6.xy), 0.0).y);
                r5.z = 0x00000000u;
            }
            r5.w = asuint((asfloat(r4.y) * asfloat(r4.w)));
            r4.yz = asuint((asfloat(r5.xy) * 2.0 + asfloat(r5.zw)));
            r5.xy = r1.yz & r4.yz;
            r1.yz = asuint(min(asfloat(r2.xy), float2(19.0, 19.0)));
            r1.yz = asuint((asfloat(r5.xy) * 20.0 + asfloat(r1.yz)));
            r1.yz = asuint((asfloat(r1.yz) * float2(0.0125000002, 0.00510204071) + float2(0.00625000009, 0.59438777)));
            r1.yz = asuint(g_t10.SampleLevel(g_linear, asfloat(r1.yz), 0.0).xy);
        } else {
            r1.yz = uint2(0x00000000u, 0x00000000u);
        }
        r4.yz = r3.wx;
        r2.xy = uint2(0x3f800000u, 0x3f800000u);
        r5.xy = uint2(0x00000000u, 0x00000000u);
        [loop] for (;;) {
            r5.z = select(asint(r5.y) >= 8, 0xffffffffu, 0u);
            if (r5.z != 0u) break;
            r4.yz = asuint((asfloat(r4.yz) + -g_cb.metrics.xy));
            r5.z = asuint((asfloat(r5.x) + 1.0));
            r4.w = asuint((g_cb.metrics.x * 0.25 + asfloat(r4.y)));
            r6.xy = asuint(g_t11.SampleLevel(g_linear, asfloat(r4.wz), 0.0).xy);
            r4.w = asuint((asfloat(r6.x) * 5.0 + -3.75));
            r4.w = asuint((abs(asfloat(r4.w)) * asfloat(r6.x)));
            r7.x = asuint(D2rRoundEven(asfloat(r4.w)));
            r7.y = asuint(D2rRoundEven(asfloat(r6.y)));
            r4.w = asuint(min(asfloat(r7.y), asfloat(r7.x)));
            r4.w = select(0.5 >= asfloat(r4.w), 0xffffffffu, 0u);
            if (r4.w != 0u) {
                r2.xy = r7.xy;
                r5.x = r5.z;
                break;
            }
            r5.y = asuint(asint(r5.y) + 1);
            r2.xy = r7.xy;
            r5.xy = r5.zy;
        }
        r5.x = asuint((asfloat(r5.x) + -1.0));
        r2.y = asuint(min(asfloat(r2.y), asfloat(r2.x)));
        r2.y = select(0.5 >= asfloat(r2.y), 0xffffffffu, 0u);
        r4.x = select(0.5 < asfloat(r4.x), 0xffffffffu, 0u);
        if (r4.x != 0u) {
            r4.xy = r3.wx;
            r4.w = 0x00000000u;
            r5.zw = uint2(0x3f800000u, 0x3f800000u);
            r6.x = 0x00000000u;
            [loop] for (;;) {
                r6.y = select(asint(r6.x) >= 8, 0xffffffffu, 0u);
                if (r6.y != 0u) break;
                r4.xy = asuint((asfloat(r4.xy) + g_cb.metrics.xy));
                r6.y = asuint((asfloat(r4.w) + 1.0));
                r4.z = asuint((g_cb.metrics.x * 0.25 + asfloat(r4.x)));
                r6.zw = asuint(g_t11.SampleLevel(g_linear, asfloat(r4.zy), 0.0).xy);
                r4.z = asuint((asfloat(r6.z) * 5.0 + -3.75));
                r4.z = asuint((abs(asfloat(r4.z)) * asfloat(r6.z)));
                r4.z = asuint(D2rRoundEven(asfloat(r4.z)));
                r6.z = asuint(D2rRoundEven(asfloat(r6.w)));
                r6.w = asuint(min(asfloat(r4.z), asfloat(r6.z)));
                r6.w = select(0.5 >= asfloat(r6.w), 0xffffffffu, 0u);
                if (r6.w != 0u) {
                    r4.w = r6.y;
                    r5.z = r4.z;
                    r5.w = r6.z;
                    break;
                }
                r6.x = asuint(asint(r6.x) + 1);
                r4.w = r6.y;
                r5.z = r4.z;
                r5.w = r6.z;
            }
            r4.x = select(0.5 < asfloat(r5.w), 0xffffffffu, 0u);
            r4.y = asuint((asfloat(r4.w) + 1.0));
            r4.y = select(r4.x != 0u, r4.y, r4.w);
            r5.y = asuint((asfloat(r4.y) + -1.0));
            r4.y = asuint(min(asfloat(r5.w), asfloat(r5.z)));
            r4.y = select(0.5 >= asfloat(r4.y), 0xffffffffu, 0u);
        } else {
            r5.y = 0x00000000u;
            r4.xy = uint2(0xffffffffu, 0xffffffffu);
        }
        r4.z = asuint((asfloat(r5.x) + asfloat(r5.y)));
        r4.z = select(0.0 < asfloat(r4.z), 0xffffffffu, 0u);
        if (r4.z != 0u) {
            r6.xyzw = asuint((-asfloat(r5.xxxx) + float4(0.0, -2.0, -1.0, 0.0)));
            r6.xyzw = asuint((g_cb.metrics.xyxy * asfloat(r6.xyzw) + asfloat(r3.wxwx)));
            r4.z = asuint(g_t11.SampleLevel(g_linear, asfloat(r6.xy), 0.0).x);
            r5.w = asuint(g_t11.SampleLevel(g_linear, asfloat(r6.zw), 0.0).y);
            if (r4.x == 0u) {
                r4.x = asuint((asfloat(r5.y) + 1.0));
                r4.xw = asuint((g_cb.metrics.xy * asfloat(r4.xx) + asfloat(r3.wx)));
                r4.x = asuint(g_t11.SampleLevel(g_linear, asfloat(r4.xw), 0.0).x);
                r5.z = 0x00000000u;
            } else {
                r6.xy = asuint((asfloat(r5.yy) + float2(1.0, 0.0)));
                r3.xw = asuint((g_cb.metrics.xy * asfloat(r6.xy) + asfloat(r3.wx)));
                r5.z = asuint(g_t11.SampleLevel(g_linear, asfloat(r3.xw), 0.0).y);
                r4.x = 0x00000000u;
            }
            r4.w = asuint((asfloat(r2.x) * asfloat(r4.z)));
            r3.xw = asuint((asfloat(r5.zw) * 2.0 + asfloat(r4.xw)));
            r4.y = r3.x & r4.y;
            r4.x = r2.y & r3.w;
            r2.xy = asuint(min(asfloat(r5.xy), float2(19.0, 19.0)));
            r2.xy = asuint((asfloat(r4.xy) * 20.0 + asfloat(r2.xy)));
            r2.xy = asuint((asfloat(r2.xy) * float2(0.0125000002, 0.00510204071) + float2(0.00625000009, 0.59438777)));
            r2.xy = asuint(g_t10.SampleLevel(g_linear, asfloat(r2.xy), 0.0).yx);
        } else {
            r2.xy = uint2(0x00000000u, 0x00000000u);
        }
        r3.x = asuint((asfloat(r1.z) + asfloat(r1.y)));
        r3.w = asuint((asfloat(r2.y) + asfloat(r2.x)));
        r3.x = select(asfloat(r3.w) < asfloat(r3.x), 0xffffffffu, 0u);
        r1.yz = select(r3.xx != uint2(0u, 0u), r1.yz, r2.xy);
        r1.x = select(asint(r1.x) == 32, 0xffffffffu, 0u);
        r1.xy = select(r1.xx != uint2(0u, 0u), r1.yz, r1.zy);
        r1.y = asuint(max(asfloat(r1.y), asfloat(r1.x)));
        r1.y = select(0.0 < asfloat(r1.y), 0xffffffffu, 0u);
        r0.x = r1.x;
    } else {
        r0.x = 0x00000000u;
        r1.y = 0x00000000u;
    }
    r1.x = r2.w | r2.z;
    r1.z = select(asint(r1.w) >= 4, 0xffffffffu, 0u);
    r1.y = ~r1.y;
    r1.x = r1.x & r1.y;
    if (r1.x != 0u) {
        r2.xy = asuint((g_cb.metrics.xy * float2(-0.25, -0.125) + asfloat(r3.yz)));
        r3.xw = uint2(0x00000000u, 0x3f800000u);
        r4.xy = r2.xy;
        r1.x = 0xc0200000u;
        r2.z = 0x00000000u;
        [loop] for (;;) {
            r4.z = select(asint(r2.z) >= 32, 0xffffffffu, 0u);
            if (r4.z != 0u) break;
            r4.zw = asuint(g_t11.SampleLevel(g_linear, asfloat(r4.xy), 0.0).xy);
            r4.xy = asuint((g_cb.metrics.xy * float2(-2.0, -0.0) + asfloat(r4.xy)));
            r5.x = asuint((asfloat(r1.x) + 2.0));
            r5.y = asuint((asfloat(r4.z) * -64.0 + asfloat(r4.w)));
            r5.y = select(0.828125 >= asfloat(r5.y), 0xffffffffu, 0u);
            if (r5.y != 0u) {
                r3.xw = r4.zw;
                r1.x = r5.x;
                break;
            }
            r2.z = asuint(asint(r2.z) + 1);
            r3.xw = r4.zw;
            r1.x = r5.x;
        }
        r2.xy = asuint((asfloat(r3.xw) * 32.0 + 0.5));
        r4.xy = asuint(int2(asfloat(r2.xy)));
        r4.zw = uint2(0x00000000u, 0x00000000u);
        r2.xy = asuint(g_t10.Load(asint(r4.xyw)).xy);
        r2.y = asuint((asfloat(r2.y) * 3.0));
        r1.x = asuint((asfloat(r2.x) * 2.00787401 + asfloat(r1.x)));
        r1.x = asuint(floor(asfloat(r1.x)));
        r1.x = asuint(max(asfloat(r1.x), 0.0));
        r2.x = asuint(D2rRoundEven(asfloat(r2.y)));
        r3.xw = asuint((g_cb.metrics.xy * float2(1.75, -0.125) + asfloat(r3.yz)));
        r4.xy = uint2(0x00000000u, 0x3f800000u);
        r4.zw = r3.xw;
        r2.z = 0xbfc00000u;
        r5.x = 0x00000000u;
        [loop] for (;;) {
            r5.y = select(asint(r5.x) >= 32, 0xffffffffu, 0u);
            if (r5.y != 0u) break;
            r5.yz = asuint(g_t11.SampleLevel(g_linear, asfloat(r4.zw), 0.0).xy);
            r4.zw = asuint((g_cb.metrics.xy * float2(2.0, 0.0) + asfloat(r4.zw)));
            r5.w = asuint((asfloat(r2.z) + 2.0));
            r6.x = asuint((asfloat(r5.y) * -64.0 + asfloat(r5.z)));
            r6.x = select(0.828125 >= asfloat(r6.x), 0xffffffffu, 0u);
            if (r6.x != 0u) {
                r4.xy = r5.yz;
                r2.z = r5.w;
                break;
            }
            r5.x = asuint(asint(r5.x) + 1);
            r4.xy = r5.yz;
            r2.z = r5.w;
        }
        r3.xw = asuint((asfloat(r4.xy) * 32.0 + float2(33.5, 0.5)));
        r4.xy = asuint(int2(asfloat(r3.xw)));
        r4.zw = uint2(0x00000000u, 0x00000000u);
        r3.xw = asuint(g_t10.Load(asint(r4.xyw)).xy);
        r3.w = asuint((asfloat(r3.w) * 3.0));
        r2.z = asuint((asfloat(r3.x) * 2.00787401 + asfloat(r2.z)));
        r2.z = asuint(floor(asfloat(r2.z)));
        r2.z = asuint(max(asfloat(r2.z), 0.0));
        r2.y = asuint(D2rRoundEven(asfloat(r3.w)));
        r3.x = asuint(max(asfloat(r2.y), asfloat(r2.x)));
        r3.x = select(0.0 < asfloat(r3.x), 0xffffffffu, 0u);
        if (r3.x != 0u) {
            r3.x = asuint((asfloat(r1.x) + asfloat(r2.z)));
            r3.x = select(asfloat(r3.x) != 0.0, 0xffffffffu, 0u);
            if (r3.x != 0u) {
                r4.y = asuint((-g_cb.metrics.x * asfloat(r1.x) + asfloat(r3.y)));
                r4.x = asuint((g_cb.metrics.x * asfloat(r2.z) + asfloat(r3.y)));
                r4.z = asuint((g_cb.metrics.x * 0.25 + asfloat(r4.y)));
                r4.w = r3.z;
                r3.xw = asuint((g_cb.metrics.xy * float2(-1.0, 1.0) + asfloat(r4.zw)));
                r3.xw = asuint(g_t11.SampleLevel(g_linear, asfloat(r3.xw), 0.0).xy);
                r4.z = asuint((asfloat(r3.x) * 5.0 + -3.75));
                r3.x = asuint((asfloat(r3.x) * abs(asfloat(r4.z))));
                r3.xw = asuint(D2rRoundEven(asfloat(r3.xw)));
                r5.xy = asuint((g_cb.metrics.xy * float2(0.0, -2.0) + asfloat(r4.yw)));
                r4.z = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.xy), 0.0).x);
                r5.xy = asuint((asfloat(r4.yw) + -g_cb.metrics.xy));
                r5.x = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.xy), 0.0).y);
                r5.yz = asuint((asfloat(r4.xw) + g_cb.metrics.xy));
                r5.yz = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.yz), 0.0).xy);
                r6.y = asuint((g_cb.metrics.y * 0.25 + asfloat(r3.z)));
                r6.x = r4.x;
                r6.xy = asuint((g_cb.metrics.xy * float2(1.0, -2.0) + asfloat(r6.xy)));
                r6.xy = asuint(g_t11.SampleLevel(g_linear, asfloat(r6.xy), 0.0).xy);
                r5.w = asuint((asfloat(r6.y) * 5.0 + -3.75));
                r5.w = asuint((abs(asfloat(r5.w)) * asfloat(r6.y)));
                r6.x = asuint(D2rRoundEven(asfloat(r6.x)));
                r5.w = asuint(D2rRoundEven(asfloat(r5.w)));
                r3.x = asuint((-asfloat(r3.w) + asfloat(r3.x)));
                r3.x = select(0.5 < asfloat(r3.x), 0xffffffffu, 0u);
                r3.w = select(1.5 < asfloat(r2.x), 0xffffffffu, 0u);
                r6.y = asuint((asfloat(r2.x) + -2.0));
                r3.w = select(r3.w != 0u, r6.y, r2.x);
                r3.x = select(r3.x != 0u, r3.w, r2.x);
                r3.w = asuint((asfloat(r4.z) + -asfloat(r5.x)));
                r3.w = select(0.5 < asfloat(r3.w), 0xffffffffu, 0u);
                r4.z = select(1.5 < asfloat(r3.x), 0xffffffffu, 0u);
                r4.z = r4.z & 0x40000000u;
                r3.x = select(r3.w != 0u, r4.z, r3.x);
                r3.w = asuint((-asfloat(r5.z) + asfloat(r5.y)));
                r3.w = select(0.5 < asfloat(r3.w), 0xffffffffu, 0u);
                r4.z = select(1.5 < asfloat(r2.y), 0xffffffffu, 0u);
                r5.x = asuint((asfloat(r2.y) + -2.0));
                r4.z = select(r4.z != 0u, r5.x, r2.y);
                r3.w = select(r3.w != 0u, r4.z, r2.y);
                r4.z = asuint((-asfloat(r5.w) + asfloat(r6.x)));
                r4.z = select(0.5 < asfloat(r4.z), 0xffffffffu, 0u);
                r5.x = select(1.5 < asfloat(r3.w), 0xffffffffu, 0u);
                r5.x = r5.x & 0x40000000u;
                r3.w = select(r4.z != 0u, r5.x, r3.w);
                r5.xyzw = asuint((g_cb.metrics.xyxy * float4(-0.75, 1.0, -0.75, -1.0) + asfloat(r4.ywyw)));
                r4.z = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.xy), 0.0).y);
                r5.x = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.zw), 0.0).y);
                r6.xyzw = asuint((g_cb.metrics.xyxy * float4(0.75, 1.0, 0.75, -1.0) + asfloat(r4.xwxw)));
                r5.y = asuint(g_t11.SampleLevel(g_linear, asfloat(r6.xy), 0.0).y);
                r5.z = asuint(g_t11.SampleLevel(g_linear, asfloat(r6.zw), 0.0).y);
                r5.w = select(asfloat(r4.z) < 0.125, 0xffffffffu, 0u);
                r6.x = select(1.5 < asfloat(r3.x), 0xffffffffu, 0u);
                r6.y = asuint((asfloat(r3.x) + -2.0));
                r6.x = select(r6.x != 0u, r6.y, r3.x);
                r3.x = select(r5.w != 0u, r6.x, r3.x);
                r5.w = select(asfloat(r5.x) < 0.125, 0xffffffffu, 0u);
                r6.x = select(1.5 < asfloat(r3.x), 0xffffffffu, 0u);
                r6.x = r6.x & 0x40000000u;
                r3.x = select(r5.w != 0u, r6.x, r3.x);
                r5.w = select(asfloat(r5.y) < 0.125, 0xffffffffu, 0u);
                r6.x = select(1.5 < asfloat(r3.w), 0xffffffffu, 0u);
                r6.y = asuint((asfloat(r3.w) + -2.0));
                r6.x = select(r6.x != 0u, r6.y, r3.w);
                r3.w = select(r5.w != 0u, r6.x, r3.w);
                r5.w = select(asfloat(r5.z) < 0.125, 0xffffffffu, 0u);
                r6.x = select(1.5 < asfloat(r3.w), 0xffffffffu, 0u);
                r6.x = r6.x & 0x40000000u;
                r3.w = select(r5.w != 0u, r6.x, r3.w);
                r6.xyzw = asuint((g_cb.metrics.xyxy * float4(-1.0, 1.5, -1.0, -2.5) + asfloat(r4.ywyw)));
                r4.y = asuint(g_t11.SampleLevel(g_linear, asfloat(r6.xy), 0.0).x);
                r5.w = asuint(g_t11.SampleLevel(g_linear, asfloat(r6.zw), 0.0).x);
                r6.xyzw = asuint((g_cb.metrics.xyxy * float4(2.0, 1.5, 2.0, -2.5) + asfloat(r4.xwxw)));
                r4.x = asuint(g_t11.SampleLevel(g_linear, asfloat(r6.xy), 0.0).x);
                r4.w = asuint(g_t11.SampleLevel(g_linear, asfloat(r6.zw), 0.0).x);
                r4.yz = select(float2(0.75, 0.5) < asfloat(r4.yz), uint2(0xffffffffu, 0xffffffffu), uint2(0u, 0u));
                r4.y = r4.z & r4.y;
                r4.z = select(1.5 < asfloat(r3.x), 0xffffffffu, 0u);
                r6.x = asuint((asfloat(r3.x) + -2.0));
                r4.z = select(r4.z != 0u, r6.x, r3.x);
                r3.x = select(r4.y != 0u, r4.z, r3.x);
                r4.yz = select(float2(0.75, 0.5) < asfloat(r5.wx), uint2(0xffffffffu, 0xffffffffu), uint2(0u, 0u));
                r4.y = r4.z & r4.y;
                r4.z = select(1.5 < asfloat(r3.x), 0xffffffffu, 0u);
                r4.z = r4.z & 0x40000000u;
                r2.x = select(r4.y != 0u, r4.z, r3.x);
                r3.x = select(0.75 < asfloat(r4.x), 0xffffffffu, 0u);
                r4.x = select(0.5 < asfloat(r5.y), 0xffffffffu, 0u);
                r3.x = r3.x & r4.x;
                r4.x = select(1.5 < asfloat(r3.w), 0xffffffffu, 0u);
                r4.y = asuint((asfloat(r3.w) + -2.0));
                r4.x = select(r4.x != 0u, r4.y, r3.w);
                r3.x = select(r3.x != 0u, r4.x, r3.w);
                r3.w = select(0.75 < asfloat(r4.w), 0xffffffffu, 0u);
                r4.x = select(0.5 < asfloat(r5.z), 0xffffffffu, 0u);
                r3.w = r3.w & r4.x;
                r4.x = select(1.5 < asfloat(r3.x), 0xffffffffu, 0u);
                r4.x = r4.x & 0x40000000u;
                r2.y = select(r3.w != 0u, r4.x, r3.x);
            }
            r1.x = asuint(asint(r1.x) >> 1);
            r4.x = asuint(asint(r1.x) + 0x1fbd1df5);
            r1.x = asuint(asint(r2.z) >> 1);
            r4.y = asuint(asint(r1.x) + 0x1fbd1df5);
            r3.xw = asuint(min(asfloat(r4.xy), float2(19.0, 19.0)));
            r2.xy = asuint((asfloat(r2.xy) * 20.0 + asfloat(r3.xw)));
            r2.xy = asuint((asfloat(r2.xy) * float2(0.0125000002, 0.00510204071) + float2(0.00625000009, 0.18622449)));
            r2.xy = asuint(g_t10.SampleLevel(g_linear, asfloat(r2.xy), 0.0).xy);
        } else {
            r2.xy = uint2(0x00000000u, 0x00000000u);
        }
        r0.x = select(r2.w != 0u, r2.x, r2.y);
    }
    r1.x = r1.z & r1.y;
    if (r1.x != 0u) {
        r1.xy = asuint((g_cb.metrics.xy * float2(-0.125, -0.25) + asfloat(r3.yz)));
        r2.xy = uint2(0x00000000u, 0x3f800000u);
        r2.zw = r1.xy;
        r1.z = 0xc0200000u;
        r3.x = 0x00000000u;
        [loop] for (;;) {
            r3.w = select(asint(r3.x) >= 32, 0xffffffffu, 0u);
            if (r3.w != 0u) break;
            r4.xy = asuint(g_t11.SampleLevel(g_linear, asfloat(r2.zw), 0.0).xy);
            r2.zw = asuint((g_cb.metrics.xy * float2(-0.0, -2.0) + asfloat(r2.zw)));
            r3.w = asuint((asfloat(r1.z) + 2.0));
            r4.z = asuint((asfloat(r4.y) * -64.0 + asfloat(r4.x)));
            r4.z = select(0.828125 >= asfloat(r4.z), 0xffffffffu, 0u);
            if (r4.z != 0u) {
                r2.xy = r4.yx;
                r1.z = r3.w;
                break;
            }
            r3.x = asuint(asint(r3.x) + 1);
            r2.xy = r4.yx;
            r1.z = r3.w;
        }
        r1.xy = asuint((asfloat(r2.xy) * 32.0 + 0.5));
        r2.xy = asuint(int2(asfloat(r1.xy)));
        r2.zw = uint2(0x00000000u, 0x00000000u);
        r1.xy = asuint(g_t10.Load(asint(r2.xyw)).xy);
        r1.y = asuint((asfloat(r1.y) * 3.0));
        r1.x = asuint((asfloat(r1.x) * 2.00787401 + asfloat(r1.z)));
        r1.x = asuint(floor(asfloat(r1.x)));
        r1.x = asuint(max(asfloat(r1.x), 0.0));
        r2.x = asuint(D2rRoundEven(asfloat(r1.y)));
        r1.yz = asuint((g_cb.metrics.xy * float2(-0.125, 1.75) + asfloat(r3.yz)));
        r2.zw = uint2(0x00000000u, 0x3f800000u);
        r3.xw = r1.yz;
        r4.xy = uint2(0xbfc00000u, 0x00000000u);
        [loop] for (;;) {
            r4.z = select(asint(r4.y) >= 32, 0xffffffffu, 0u);
            if (r4.z != 0u) break;
            r4.zw = asuint(g_t11.SampleLevel(g_linear, asfloat(r3.xw), 0.0).xy);
            r3.xw = asuint((g_cb.metrics.xy * float2(0.0, 2.0) + asfloat(r3.xw)));
            r5.x = asuint((asfloat(r4.x) + 2.0));
            r5.y = asuint((asfloat(r4.w) * -64.0 + asfloat(r4.z)));
            r5.y = select(0.828125 >= asfloat(r5.y), 0xffffffffu, 0u);
            if (r5.y != 0u) {
                r2.zw = r4.wz;
                r4.x = r5.x;
                break;
            }
            r4.y = asuint(asint(r4.y) + 1);
            r2.zw = r4.wz;
            r4.x = r5.x;
        }
        r1.yz = asuint((asfloat(r2.zw) * 32.0 + float2(33.5, 0.5)));
        r5.xy = asuint(int2(asfloat(r1.yz)));
        r5.zw = uint2(0x00000000u, 0x00000000u);
        r1.yz = asuint(g_t10.Load(asint(r5.xyw)).xy);
        r1.z = asuint((asfloat(r1.z) * 3.0));
        r1.y = asuint((asfloat(r1.y) * 2.00787401 + asfloat(r4.x)));
        r1.y = asuint(floor(asfloat(r1.y)));
        r1.y = asuint(max(asfloat(r1.y), 0.0));
        r2.y = asuint(D2rRoundEven(asfloat(r1.z)));
        r1.z = asuint(max(asfloat(r2.y), asfloat(r2.x)));
        r1.z = select(0.0 < asfloat(r1.z), 0xffffffffu, 0u);
        if (r1.z != 0u) {
            r1.z = asuint((asfloat(r1.y) + asfloat(r1.x)));
            r1.z = select(asfloat(r1.z) != 0.0, 0xffffffffu, 0u);
            if (r1.z != 0u) {
                r4.w = asuint((-g_cb.metrics.y * asfloat(r1.x) + asfloat(r3.z)));
                r4.y = asuint((g_cb.metrics.y * asfloat(r1.y) + asfloat(r3.z)));
                r4.x = asuint((g_cb.metrics.y * 0.25 + asfloat(r4.w)));
                r4.z = r3.y;
                r2.zw = asuint((g_cb.metrics.xy * float2(1.0, -1.0) + asfloat(r4.zx)));
                r2.zw = asuint(g_t11.SampleLevel(g_linear, asfloat(r2.zw), 0.0).xy);
                r1.z = asuint((asfloat(r2.w) * 5.0 + -3.75));
                r1.z = asuint((abs(asfloat(r1.z)) * asfloat(r2.w)));
                r1.z = asuint(D2rRoundEven(asfloat(r1.z)));
                r2.z = asuint(D2rRoundEven(asfloat(r2.z)));
                r3.xz = asuint((g_cb.metrics.xy * float2(-2.0, 0.0) + asfloat(r4.zw)));
                r2.w = asuint(g_t11.SampleLevel(g_linear, asfloat(r3.xz), 0.0).y);
                r3.xz = asuint((asfloat(r4.zw) + -g_cb.metrics.xy));
                r3.x = asuint(g_t11.SampleLevel(g_linear, asfloat(r3.xz), 0.0).x);
                r3.zw = asuint((asfloat(r4.zy) + g_cb.metrics.xy));
                r3.zw = asuint(g_t11.SampleLevel(g_linear, asfloat(r3.zw), 0.0).xy);
                r4.x = asuint((g_cb.metrics.x * 0.25 + asfloat(r3.y)));
                r5.xy = asuint((g_cb.metrics.xy * float2(-2.0, 1.0) + asfloat(r4.xy)));
                r5.xy = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.xy), 0.0).xy);
                r3.y = asuint((asfloat(r5.x) * 5.0 + -3.75));
                r3.y = asuint((abs(asfloat(r3.y)) * asfloat(r5.x)));
                r4.x = asuint(D2rRoundEven(asfloat(r5.y)));
                r3.y = asuint(D2rRoundEven(asfloat(r3.y)));
                r1.z = asuint((asfloat(r1.z) + -asfloat(r2.z)));
                r1.z = select(0.5 < asfloat(r1.z), 0xffffffffu, 0u);
                r2.z = select(1.5 < asfloat(r2.x), 0xffffffffu, 0u);
                r5.x = asuint((asfloat(r2.x) + -2.0));
                r2.z = select(r2.z != 0u, r5.x, r2.x);
                r1.z = select(r1.z != 0u, r2.z, r2.x);
                r2.z = asuint((asfloat(r2.w) + -asfloat(r3.x)));
                r2.z = select(0.5 < asfloat(r2.z), 0xffffffffu, 0u);
                r2.w = select(1.5 < asfloat(r1.z), 0xffffffffu, 0u);
                r2.w = r2.w & 0x40000000u;
                r1.z = select(r2.z != 0u, r2.w, r1.z);
                r2.z = asuint((-asfloat(r3.z) + asfloat(r3.w)));
                r2.z = select(0.5 < asfloat(r2.z), 0xffffffffu, 0u);
                r2.w = select(1.5 < asfloat(r2.y), 0xffffffffu, 0u);
                r3.x = asuint((asfloat(r2.y) + -2.0));
                r2.w = select(r2.w != 0u, r3.x, r2.y);
                r2.z = select(r2.z != 0u, r2.w, r2.y);
                r2.w = asuint((-asfloat(r3.y) + asfloat(r4.x)));
                r2.w = select(0.5 < asfloat(r2.w), 0xffffffffu, 0u);
                r3.x = select(1.5 < asfloat(r2.z), 0xffffffffu, 0u);
                r3.x = r3.x & 0x40000000u;
                r2.z = select(r2.w != 0u, r3.x, r2.z);
                r3.xyzw = asuint((g_cb.metrics.xyxy * float4(1.0, -0.75, -1.0, -0.75) + asfloat(r4.zwzw)));
                r2.w = asuint(g_t11.SampleLevel(g_linear, asfloat(r3.xy), 0.0).x);
                r3.x = asuint(g_t11.SampleLevel(g_linear, asfloat(r3.zw), 0.0).x);
                r5.xyzw = asuint((g_cb.metrics.xyxy * float4(1.0, 0.75, -1.0, 0.75) + asfloat(r4.zyzy)));
                r3.y = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.xy), 0.0).x);
                r3.z = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.zw), 0.0).x);
                r3.w = select(asfloat(r2.w) < 0.125, 0xffffffffu, 0u);
                r4.x = select(1.5 < asfloat(r1.z), 0xffffffffu, 0u);
                r5.x = asuint((asfloat(r1.z) + -2.0));
                r4.x = select(r4.x != 0u, r5.x, r1.z);
                r1.z = select(r3.w != 0u, r4.x, r1.z);
                r3.w = select(asfloat(r3.x) < 0.125, 0xffffffffu, 0u);
                r4.x = select(1.5 < asfloat(r1.z), 0xffffffffu, 0u);
                r4.x = r4.x & 0x40000000u;
                r1.z = select(r3.w != 0u, r4.x, r1.z);
                r3.w = select(asfloat(r3.y) < 0.125, 0xffffffffu, 0u);
                r4.x = select(1.5 < asfloat(r2.z), 0xffffffffu, 0u);
                r5.x = asuint((asfloat(r2.z) + -2.0));
                r4.x = select(r4.x != 0u, r5.x, r2.z);
                r2.z = select(r3.w != 0u, r4.x, r2.z);
                r3.w = select(asfloat(r3.z) < 0.125, 0xffffffffu, 0u);
                r4.x = select(1.5 < asfloat(r2.z), 0xffffffffu, 0u);
                r4.x = r4.x & 0x40000000u;
                r2.z = select(r3.w != 0u, r4.x, r2.z);
                r5.xyzw = asuint((g_cb.metrics.xyxy * float4(1.5, -1.0, -2.5, -1.0) + asfloat(r4.zwzw)));
                r3.w = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.xy), 0.0).y);
                r4.x = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.zw), 0.0).y);
                r5.xyzw = asuint((g_cb.metrics.xyxy * float4(1.5, 2.0, -2.5, 2.0) + asfloat(r4.zyzy)));
                r4.y = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.xy), 0.0).y);
                r4.z = asuint(g_t11.SampleLevel(g_linear, asfloat(r5.zw), 0.0).y);
                r3.xw = select(float2(0.5, 0.75) < asfloat(r3.xw), uint2(0xffffffffu, 0xffffffffu), uint2(0u, 0u));
                r2.w = select(0.5 < asfloat(r2.w), 0xffffffffu, 0u);
                r2.w = r2.w & r3.w;
                r3.w = select(1.5 < asfloat(r1.z), 0xffffffffu, 0u);
                r4.w = asuint((asfloat(r1.z) + -2.0));
                r3.w = select(r3.w != 0u, r4.w, r1.z);
                r1.z = select(r2.w != 0u, r3.w, r1.z);
                r2.w = select(0.75 < asfloat(r4.x), 0xffffffffu, 0u);
                r2.w = r3.x & r2.w;
                r3.x = select(1.5 < asfloat(r1.z), 0xffffffffu, 0u);
                r3.x = r3.x & 0x40000000u;
                r2.x = select(r2.w != 0u, r3.x, r1.z);
                r1.z = select(0.75 < asfloat(r4.y), 0xffffffffu, 0u);
                r2.w = select(0.5 < asfloat(r3.y), 0xffffffffu, 0u);
                r1.z = r1.z & r2.w;
                r2.w = select(1.5 < asfloat(r2.z), 0xffffffffu, 0u);
                r3.x = asuint((asfloat(r2.z) + -2.0));
                r2.w = select(r2.w != 0u, r3.x, r2.z);
                r1.z = select(r1.z != 0u, r2.w, r2.z);
                r2.z = select(0.75 < asfloat(r4.z), 0xffffffffu, 0u);
                r2.w = select(0.5 < asfloat(r3.z), 0xffffffffu, 0u);
                r2.z = r2.w & r2.z;
                r2.w = select(1.5 < asfloat(r1.z), 0xffffffffu, 0u);
                r2.w = r2.w & 0x40000000u;
                r2.y = select(r2.z != 0u, r2.w, r1.z);
            }
            r1.x = asuint(asint(r1.x) >> 1);
            r3.x = asuint(asint(r1.x) + 0x1fbd1df5);
            r1.x = asuint(asint(r1.y) >> 1);
            r3.y = asuint(asint(r1.x) + 0x1fbd1df5);
            r1.xy = asuint(min(asfloat(r3.xy), float2(19.0, 19.0)));
            r1.xy = asuint((asfloat(r2.xy) * 20.0 + asfloat(r1.xy)));
            r1.xy = asuint((asfloat(r1.xy) * float2(0.0125000002, 0.00510204071) + float2(0.00625000009, 0.18622449)));
            r1.xy = asuint(g_t10.SampleLevel(g_linear, asfloat(r1.xy), 0.0).xy);
        } else {
            r1.xy = uint2(0x00000000u, 0x00000000u);
        }
        r1.z = select(asint(r1.w) == 8, 0xffffffffu, 0u);
        r0.x = select(r1.z != 0u, r1.x, r1.y);
    }
    o0.xyzw = r0.yzwx;
    return asfloat(o0);
}

// ---- Resolve: ps_smaa_resolve_p, SMAA_UPSAMPLE_MODE 0 ------------------------
// t10 the scene after the blend, t11 the last frame's, t12 the velocity, t13
// the depth, t14 and t15 the last frame's depth and velocity, t16-t18 the luma
// of one, two and three frames back. Target 0 the frame; target 1 this
// frame's luma for the history. Target 2 is the viewer's: the scene as it came
// in, the next frame's t11 (the game copies it after the draw).

struct D2rSmaaResolveOut
{
    float4 color   : SV_Target0;
    float  luma    : SV_Target1;
    float4 history : SV_Target2;
}

[shader("fragment")]
D2rSmaaResolveOut psD2rSmaaResolve(D2rSmaaVsOut input)
{
    uint4 v0 = asuint(float4(input.position.xy, 0.0, 0.0));
    uint4 v1 = asuint(float4(input.uv, 0.0, 0.0));
    uint4 o0 = uint4(0, 0, 0, 0);
    uint4 o1 = uint4(0, 0, 0, 0);
    uint4 r0 = uint4(0, 0, 0, 0);
    uint4 r1 = uint4(0, 0, 0, 0);
    uint4 r2 = uint4(0, 0, 0, 0);
    uint4 r3 = uint4(0, 0, 0, 0);
    uint4 r4 = uint4(0, 0, 0, 0);
    uint4 r5 = uint4(0, 0, 0, 0);
    uint4 r6 = uint4(0, 0, 0, 0);
    uint4 r7 = uint4(0, 0, 0, 0);
    uint4 r8 = uint4(0, 0, 0, 0);
    uint4 r9 = uint4(0, 0, 0, 0);
    uint4 r10 = uint4(0, 0, 0, 0);
    uint4 r11 = uint4(0, 0, 0, 0);
    uint4 r12 = uint4(0, 0, 0, 0);
    uint4 r13 = uint4(0, 0, 0, 0);
    uint4 r14 = uint4(0, 0, 0, 0);
    uint4 r15 = uint4(0, 0, 0, 0);
    r0.xy = asuint((asfloat(v1.xy) * g_cb.scale.xx));
    r0.zw = asuint(floor(asfloat(r0.xy)));
    r0.zw = asuint((asfloat(r0.zw) * g_cb.metrics.zw));
    r0.zw = asuint(floor(asfloat(r0.zw)));
    r0.zw = asuint((asfloat(r0.zw) + 0.5));
    r0.zw = asuint((asfloat(r0.zw) * g_cb.metrics.xy));
    r1.xy = asuint(g_t12.SampleLevel(g_linear, asfloat(r0.zw), 0.0).xy);
    r1.zw = asuint((asfloat(v1.xy) * g_cb.scale.yy + -asfloat(r1.xy)));
    r1.zw = asuint((asfloat(r1.zw) * g_cb.metrics.zw));
    r1.zw = asuint(floor(asfloat(r1.zw)));
    r1.zw = asuint((asfloat(r1.zw) + 0.5));
    r2.xy = asuint((asfloat(r1.zw) * g_cb.metrics.xy));
    r3.xyz = asuint(g_t10.SampleLevel(g_linear, asfloat(r0.xy), 0.0).xyz);
    r4.xyz = asuint(g_t11.SampleLevel(g_linear, asfloat(r2.xy), 0.0).xyz);
    r0.x = select(asuint(g_cb.view51.w) != 0u, 0x3b43e31bu, 0x3bc0c0c1u);
    r5.xyz = asuint((asfloat(r3.xyz) * 0.00800000038));
    r5.xyz = asuint(log2(abs(asfloat(r5.xyz))));
    r5.xyz = asuint((asfloat(r5.xyz) * 0.159301758));
    r5.xyz = asuint(exp2(asfloat(r5.xyz)));
    r6.xyz = asuint((asfloat(r5.xyz) * 18.8515625 + 0.8359375));
    r5.xyz = asuint((asfloat(r5.xyz) * 18.6875 + 1.0));
    r5.xyz = asuint((asfloat(r6.xyz) / asfloat(r5.xyz)));
    r5.xyz = asuint(log2(asfloat(r5.xyz)));
    r5.xyz = asuint((asfloat(r5.xyz) * 78.84375));
    r5.xyz = asuint(exp2(asfloat(r5.xyz)));
    r6.xyz = asuint(asint(r3.xyz) >> 1);
    r6.xyz = asuint(asint(r6.xyz) + 0x1fbd1df5);
    r5.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r5.xyz, r6.xyz);
    r6.xyz = asuint((asfloat(r4.xyz) * 0.00800000038));
    r6.xyz = asuint(log2(abs(asfloat(r6.xyz))));
    r6.xyz = asuint((asfloat(r6.xyz) * 0.159301758));
    r6.xyz = asuint(exp2(asfloat(r6.xyz)));
    r7.xyz = asuint((asfloat(r6.xyz) * 18.8515625 + 0.8359375));
    r6.xyz = asuint((asfloat(r6.xyz) * 18.6875 + 1.0));
    r6.xyz = asuint((asfloat(r7.xyz) / asfloat(r6.xyz)));
    r6.xyz = asuint(log2(asfloat(r6.xyz)));
    r6.xyz = asuint((asfloat(r6.xyz) * 78.84375));
    r6.xyz = asuint(exp2(asfloat(r6.xyz)));
    r7.xyz = asuint(asint(r4.xyz) >> 1);
    r7.xyz = asuint(asint(r7.xyz) + 0x1fbd1df5);
    r6.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r6.xyz, r7.xyz);
    r6.xyz = asuint((asfloat(r5.xyz) + -asfloat(r6.xyz)));
    r0.y = asuint(dot(abs(asfloat(r6.xyz)), float3(0.262699991, 0.677999973, 0.0593000017)));
    r0.x = select(asfloat(r0.x) < asfloat(r0.y), 0xffffffffu, 0u);
    if (r0.x != 0u) {
        r0.x = asuint(g_t13.SampleLevel(g_linear, asfloat(r0.zw), 0.0).x);
        r0.x = asuint((asfloat(r0.x) * g_cb.view53.x + g_cb.view53.z));
        r0.y = asuint(min(asfloat(r0.x), asfloat(r0.x)));
        r0.y = asuint(min(asfloat(r0.x), asfloat(r0.y)));
        r0.y = asuint(min(asfloat(r0.x), asfloat(r0.y)));
        r0.x = asuint(min(asfloat(r0.x), asfloat(r0.y)));
        r0.yz = asuint((asfloat(r1.xy) * g_cb.invScale.xx));
        r1.xy = asuint(floor(asfloat(r2.xy)));
        r1.xy = asuint((asfloat(r1.xy) * g_cb.metrics.zw));
        r1.xy = asuint(floor(asfloat(r1.xy)));
        r1.xy = asuint((asfloat(r1.xy) + 0.5));
        r1.xy = asuint((asfloat(r1.xy) * g_cb.metrics.xy));
        r0.w = asuint(g_t14.SampleLevel(g_linear, asfloat(r1.xy), 0.0).x);
        r0.w = asuint((asfloat(r0.w) * g_cb.view53.x + g_cb.view53.z));
        r2.z = asuint(min(asfloat(r0.w), asfloat(r0.w)));
        r2.z = asuint(min(asfloat(r0.w), asfloat(r2.z)));
        r2.z = asuint(min(asfloat(r0.w), asfloat(r2.z)));
        r0.w = asuint(min(asfloat(r0.w), asfloat(r2.z)));
        r1.xy = asuint(g_t15.SampleLevel(g_linear, asfloat(r1.xy), 0.0).xy);
        r6.xyzw = asuint((asfloat(r1.xyxy) * g_cb.invScale.yyyy));
        r1.xy = asuint((asfloat(r0.yz) * float2(1920.0, 1080.0)));
        r2.z = asuint(max(abs(asfloat(r1.y)), abs(asfloat(r1.x))));
        r2.w = asuint(saturate((-asfloat(r2.z) + 77.5)));
        r1.xy = asuint((-asfloat(r6.zw) * float2(1920.0, 1080.0) + asfloat(r1.xy)));
        r1.x = asuint(max(abs(asfloat(r1.y)), abs(asfloat(r1.x))));
        r1.x = asuint(saturate((asfloat(r1.x) * -1.33333337 + 2.0)));
        r1.yz = asuint((g_cb.metrics.xy * asfloat(r1.zw) + -0.5));
        r1.yz = asuint((abs(asfloat(r1.yz)) + -0.5));
        r1.y = asuint(max(asfloat(r1.z), asfloat(r1.y)));
        r1.y = select(asfloat(r1.y) < 0.0, 0xffffffffu, 0u);
        r0.w = asuint((asfloat(r0.x) * 0.0149999997 + asfloat(r0.w)));
        r0.x = select(asfloat(r0.x) < asfloat(r0.w), 0xffffffffu, 0u);
        r0.w = r2.w & r1.y;
        r1.x = asuint((asfloat(r1.x) * asfloat(r0.w)));
        r0.x = select(r0.x != 0u, r0.w, r1.x);
        r1.xyzw = asuint((g_cb.metrics.xyxy * float4(-1.0, 0.0, 1.0, 0.0)));
        r7.xyzw = asuint((asfloat(v1.xyxy) * g_cb.scale.xxxx + asfloat(r1.xyzw)));
        r8.xyz = asuint(g_t10.SampleLevel(g_linear, asfloat(r7.xy), 0.0).xyz);
        r7.xyz = asuint(g_t10.SampleLevel(g_linear, asfloat(r7.zw), 0.0).xyz);
        r9.xyzw = asuint((g_cb.metrics.xyxy * float4(0.0, -1.0, 0.0, 1.0)));
        r10.xyzw = asuint((asfloat(v1.xyxy) * g_cb.scale.xxxx + asfloat(r9.xyzw)));
        r11.xyz = asuint(g_t10.SampleLevel(g_linear, asfloat(r10.xy), 0.0).xyz);
        r10.xyz = asuint(g_t10.SampleLevel(g_linear, asfloat(r10.zw), 0.0).xyz);
        r12.xyz = asuint((asfloat(r7.xyz) + asfloat(r8.xyz)));
        r13.xyz = asuint((asfloat(r7.xyz) * asfloat(r7.xyz)));
        r13.xyz = asuint((asfloat(r8.xyz) * asfloat(r8.xyz) + asfloat(r13.xyz)));
        r12.xyz = asuint((asfloat(r11.xyz) + asfloat(r12.xyz)));
        r13.xyz = asuint((asfloat(r11.xyz) * asfloat(r11.xyz) + asfloat(r13.xyz)));
        r12.xyz = asuint((asfloat(r10.xyz) + asfloat(r12.xyz)));
        r13.xyz = asuint((asfloat(r10.xyz) * asfloat(r10.xyz) + asfloat(r13.xyz)));
        r14.xyz = asuint((asfloat(r3.xyz) * 4.0));
        r12.xyz = asuint((asfloat(r3.xyz) * 4.0 + asfloat(r12.xyz)));
        r13.xyz = asuint((asfloat(r14.xyz) * asfloat(r3.xyz) + asfloat(r13.xyz)));
        r14.xyz = asuint((asfloat(r12.xyz) * 0.125));
        r14.xyz = asuint((asfloat(r14.xyz) * asfloat(r14.xyz)));
        r13.xyz = asuint((asfloat(r13.xyz) * 0.125 + -asfloat(r14.xyz)));
        r13.xyz = asuint(max(asfloat(r13.xyz), float3(0.0, 0.0, 0.0)));
        r13.xyz = asuint(asint(r13.xyz) >> 1);
        r13.xyz = asuint(asint(r13.xyz) + 0x1fbd1df5);
        r0.yz = asuint((asfloat(r6.zw) * 2.0 + -asfloat(r0.yz)));
        r6.xyzw = asuint((asfloat(r2.xyxy) * g_cb.invScale.yyyy + -asfloat(r6.xyzw)));
        r0.yz = asuint((-asfloat(r0.yz) + asfloat(r6.zw)));
        r6.xyzw = asuint((asfloat(r6.xyzw) * g_cb.scale.zzzz));
        r0.yz = asuint((asfloat(r0.yz) * g_cb.scale.ww));
        r6.xyzw = asuint((asfloat(r6.xyzw) * g_cb.metrics.zwzw));
        r6.xyzw = asuint(floor(asfloat(r6.xyzw)));
        r6.xyzw = asuint((asfloat(r6.xyzw) + 0.5));
        r14.xy = asuint((asfloat(r6.zw) * g_cb.metrics.xy));
        r0.w = asuint(dot(asfloat(r5.xyz), float3(0.262699991, 0.677999973, 0.0593000017)));
        r5.xyz = asuint((asfloat(r11.xyz) * 0.00800000038));
        r5.xyz = asuint(log2(abs(asfloat(r5.xyz))));
        r5.xyz = asuint((asfloat(r5.xyz) * 0.159301758));
        r5.xyz = asuint(exp2(asfloat(r5.xyz)));
        r15.xyz = asuint((asfloat(r5.xyz) * 18.8515625 + 0.8359375));
        r5.xyz = asuint((asfloat(r5.xyz) * 18.6875 + 1.0));
        r5.xyz = asuint((asfloat(r15.xyz) / asfloat(r5.xyz)));
        r5.xyz = asuint(log2(asfloat(r5.xyz)));
        r5.xyz = asuint((asfloat(r5.xyz) * 78.84375));
        r5.xyz = asuint(exp2(asfloat(r5.xyz)));
        r11.xyz = asuint(asint(r11.xyz) >> 1);
        r11.xyz = asuint(asint(r11.xyz) + 0x1fbd1df5);
        r5.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r5.xyz, r11.xyz);
        r2.w = asuint(dot(asfloat(r5.xyz), float3(0.262699991, 0.677999973, 0.0593000017)));
        r5.xyz = asuint((asfloat(r10.xyz) * 0.00800000038));
        r5.xyz = asuint(log2(abs(asfloat(r5.xyz))));
        r5.xyz = asuint((asfloat(r5.xyz) * 0.159301758));
        r5.xyz = asuint(exp2(asfloat(r5.xyz)));
        r11.xyz = asuint((asfloat(r5.xyz) * 18.8515625 + 0.8359375));
        r5.xyz = asuint((asfloat(r5.xyz) * 18.6875 + 1.0));
        r5.xyz = asuint((asfloat(r11.xyz) / asfloat(r5.xyz)));
        r5.xyz = asuint(log2(asfloat(r5.xyz)));
        r5.xyz = asuint((asfloat(r5.xyz) * 78.84375));
        r5.xyz = asuint(exp2(asfloat(r5.xyz)));
        r10.xyz = asuint(asint(r10.xyz) >> 1);
        r10.xyz = asuint(asint(r10.xyz) + 0x1fbd1df5);
        r5.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r5.xyz, r10.xyz);
        r3.w = asuint(dot(asfloat(r5.xyz), float3(0.262699991, 0.677999973, 0.0593000017)));
        r5.xyz = asuint((asfloat(r8.xyz) * 0.00800000038));
        r5.xyz = asuint(log2(abs(asfloat(r5.xyz))));
        r5.xyz = asuint((asfloat(r5.xyz) * 0.159301758));
        r5.xyz = asuint(exp2(asfloat(r5.xyz)));
        r10.xyz = asuint((asfloat(r5.xyz) * 18.8515625 + 0.8359375));
        r5.xyz = asuint((asfloat(r5.xyz) * 18.6875 + 1.0));
        r5.xyz = asuint((asfloat(r10.xyz) / asfloat(r5.xyz)));
        r5.xyz = asuint(log2(asfloat(r5.xyz)));
        r5.xyz = asuint((asfloat(r5.xyz) * 78.84375));
        r5.xyz = asuint(exp2(asfloat(r5.xyz)));
        r8.xyz = asuint(asint(r8.xyz) >> 1);
        r8.xyz = asuint(asint(r8.xyz) + 0x1fbd1df5);
        r5.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r5.xyz, r8.xyz);
        r4.w = asuint(dot(asfloat(r5.xyz), float3(0.262699991, 0.677999973, 0.0593000017)));
        r5.xyz = asuint((asfloat(r7.xyz) * 0.00800000038));
        r5.xyz = asuint(log2(abs(asfloat(r5.xyz))));
        r5.xyz = asuint((asfloat(r5.xyz) * 0.159301758));
        r5.xyz = asuint(exp2(asfloat(r5.xyz)));
        r8.xyz = asuint((asfloat(r5.xyz) * 18.8515625 + 0.8359375));
        r5.xyz = asuint((asfloat(r5.xyz) * 18.6875 + 1.0));
        r5.xyz = asuint((asfloat(r8.xyz) / asfloat(r5.xyz)));
        r5.xyz = asuint(log2(asfloat(r5.xyz)));
        r5.xyz = asuint((asfloat(r5.xyz) * 78.84375));
        r5.xyz = asuint(exp2(asfloat(r5.xyz)));
        r7.xyz = asuint(asint(r7.xyz) >> 1);
        r7.xyz = asuint(asint(r7.xyz) + 0x1fbd1df5);
        r5.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r5.xyz, r7.xyz);
        r5.x = asuint(dot(asfloat(r5.xyz), float3(0.262699991, 0.677999973, 0.0593000017)));
        r5.y = asuint(g_t17.SampleLevel(g_linear, asfloat(r14.xy), 0.0).x);
        r0.w = asuint((asfloat(r0.w) + -asfloat(r5.y)));
        r7.xyzw = asuint((g_cb.metrics.xyxy * asfloat(r6.zwzw) + asfloat(r9.xyzw)));
        r5.y = asuint(g_t17.SampleLevel(g_linear, asfloat(r7.xy), 0.0).x);
        r2.w = asuint((asfloat(r2.w) + -asfloat(r5.y)));
        r0.w = asuint((abs(asfloat(r0.w)) + abs(asfloat(r2.w))));
        r2.w = asuint(g_t17.SampleLevel(g_linear, asfloat(r7.zw), 0.0).x);
        r2.w = asuint((-asfloat(r2.w) + asfloat(r3.w)));
        r0.w = asuint((asfloat(r0.w) + abs(asfloat(r2.w))));
        r1.xyzw = asuint((g_cb.metrics.xyxy * asfloat(r6.xyzw) + asfloat(r1.xyzw)));
        r1.x = asuint(g_t17.SampleLevel(g_linear, asfloat(r1.xy), 0.0).x);
        r1.x = asuint((-asfloat(r1.x) + asfloat(r4.w)));
        r0.w = asuint((asfloat(r0.w) + abs(asfloat(r1.x))));
        r1.x = asuint(g_t17.SampleLevel(g_linear, asfloat(r1.zw), 0.0).x);
        r1.x = asuint((-asfloat(r1.x) + asfloat(r5.x)));
        r0.w = asuint((asfloat(r0.w) + abs(asfloat(r1.x))));
        r1.xyzw = asuint(g_t16.GatherRed(g_linear, asfloat(r2.xy)).xyzw);
        r5.xyzw = asuint(g_t18.GatherRed(g_linear, asfloat(r0.yz)).xyzw);
        r6.xyzw = asuint((asfloat(r1.xyzw) + -asfloat(r5.xyzw)));
        r7.xyzw = asuint((asfloat(r1.xyzw) + -asfloat(r5.yzwx)));
        r8.xyzw = asuint((asfloat(r1.xyzw) + -asfloat(r5.zwxy)));
        r7.xyzw = asuint(min(abs(asfloat(r7.xyzw)), abs(asfloat(r8.xyzw))));
        r1.xyzw = asuint((asfloat(r1.xyzw) + -asfloat(r5.wxyz)));
        r1.xyzw = asuint(min(abs(asfloat(r1.xyzw)), asfloat(r7.xyzw)));
        r1.xyzw = asuint(min(asfloat(r1.xyzw), abs(asfloat(r6.xyzw))));
        r0.y = asuint(dot(asfloat(r1.xyzw), float4(1.0, 1.0, 1.0, 1.0)));
        r0.y = asuint((asfloat(r0.y) + asfloat(r0.w)));
        r0.zw = select(asuint(g_cb.view51.ww) != uint2(0u, 0u), uint2(0xbc43e31bu, 0xc2df0a3du), uint2(0xbcc0c0c1u, 0xc262aaaau));
        r0.z = asuint((asfloat(r0.w) * asfloat(r0.z)));
        r0.y = asuint(saturate((asfloat(r0.y) * asfloat(r0.w) + asfloat(r0.z))));
        r0.z = asuint(saturate((asfloat(r2.z) * 0.0645161271 + -0.0322580636)));
        r0.z = asuint((asfloat(r0.z) * -2.0 + 3.0));
        r0.z = asuint((asfloat(r0.x) * asfloat(r0.z)));
        r0.z = asuint((asfloat(r0.z) * 0.5));
        r1.xyz = asuint((asfloat(r13.xyz) * asfloat(r0.zzz)));
        r2.xyz = asuint((asfloat(r12.xyz) * 0.125 + -asfloat(r1.xyz)));
        r1.xyz = asuint((asfloat(r12.xyz) * 0.125 + asfloat(r1.xyz)));
        r2.xyz = asuint(max(asfloat(r2.xyz), asfloat(r4.xyz)));
        r1.xyz = asuint(min(asfloat(r1.xyz), asfloat(r2.xyz)));
        r0.x = asuint((asfloat(r0.y) * asfloat(r0.x)));
        r0.yzw = asuint((-asfloat(r1.xyz) + asfloat(r4.xyz)));
        r4.xyz = asuint((asfloat(r0.xxx) * asfloat(r0.yzw) + asfloat(r1.xyz)));
    }
    r0.xyz = asuint((-asfloat(r3.xyz) + asfloat(r4.xyz)));
    o0.xyz = asuint((asfloat(r0.xyz) * 0.5 + asfloat(r3.xyz)));
    r0.xy = asuint(int2(asfloat(v0.xy)));
    r0.zw = uint2(0x00000000u, 0x00000000u);
    r0.xyz = asuint(g_t10.Load(asint(r0.xyw)).xyz);
    r1.xyz = asuint((asfloat(r0.xyz) * 0.00800000038));
    r1.xyz = asuint(log2(abs(asfloat(r1.xyz))));
    r1.xyz = asuint((asfloat(r1.xyz) * 0.159301758));
    r1.xyz = asuint(exp2(asfloat(r1.xyz)));
    r2.xyz = asuint((asfloat(r1.xyz) * 18.8515625 + 0.8359375));
    r1.xyz = asuint((asfloat(r1.xyz) * 18.6875 + 1.0));
    r1.xyz = asuint((asfloat(r2.xyz) / asfloat(r1.xyz)));
    r1.xyz = asuint(log2(asfloat(r1.xyz)));
    r1.xyz = asuint((asfloat(r1.xyz) * 78.84375));
    r1.xyz = asuint(exp2(asfloat(r1.xyz)));
    r0.xyz = asuint(asint(r0.xyz) >> 1);
    r0.xyz = asuint(asint(r0.xyz) + 0x1fbd1df5);
    r0.xyz = select(asuint(g_cb.view51.www) != uint3(0u, 0u, 0u), r1.xyz, r0.xyz);
    o1.xyzw = uint4(asuint(dot(asfloat(r0.xyz), float3(0.262699991, 0.677999973, 0.0593000017))));
    o0.w = 0x3f800000u;
    D2rSmaaResolveOut o;
    o.color = asfloat(o0);
    o.luma = asfloat(o1.x);
    o.history = g_t10.Load(int3(int2(input.position.xy), 0));
    return o;
}

// ---- Copy (the viewer's) -----------------------------------------------------

[shader("fragment")]
float4 psD2rSmaaCopy(D2rSmaaVsOut input) : SV_Target0
{
    return g_t10.Load(int3(int2(input.position.xy), 0));
}
