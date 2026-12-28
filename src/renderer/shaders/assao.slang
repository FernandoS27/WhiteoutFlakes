// ============================================================================
// WhiteoutFlakes Renderer — ASSAO, World of Warcraft 12.1's and Warcraft III's
//
// Intel's Adaptive SSAO as 12.1 ships it (`SSAO_Render` 0x14355CA90,
// `ASSAO_Draw` 0x143564700, M2_FLAGS_RE.md §5.1i): one entry per retail
// `pixel/assao_*` program 12.1 reaches, plus `ssao_normals` (the "magic
// normals") and the full-screen VS. Each is written from the retail program and
// checked against it by the E0 oracle (`--case assao`). The registers are
// retail's, so the oracle binds both alike, save the load counter (t5).
//
// Warcraft III embeds the library's own programs in its executable
// (0x14286B2A8 to 0x1428A79F8). They are the same but for the depth mips, which
// have an entry of their own, and the normals, which the game turns to view
// space here and our scene pass writes there.
//
// ASSAO works in view space, +z forward, in the game's units (WoW's yards): the
// prepare passes scale the depth copy, and the magic normals turn our prepass
// normals (−z forward) on read. The magic normals need no scale: their
// positions scale as one and their edges are relative.
//
// Unreached by 12.1 and not ported: generateq2 (no `ssao` value maps to
// quality 2), smartblurwide (the blur count is fixed at 2) and the
// preparedepthsandnormals pair (magic normals always on).
//
// 12.1 masks every pass with the stencil bit M2 class 3 marks; the viewer marks
// no class 3, so that mask excludes nothing and is not built.
// postprocessimportancemapb adds its load into a buffer through a pixel-shader
// UAV; here it writes the same integer to a second target, and
// psAssaoLoadCounter sums them into one texel generateq3 reads.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_CB_OFFSET = 4;
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_CB_OFFSET = 16;
static const int WF_PS_BIND_OFFSET = 16;
#endif

// 12.1's cb0, 240 bytes (`ASSAO_UpdateConstants` 0x143566510).
struct AssaoConstants
{
    float2 viewportPixelSize;          // [0]
    float2 halfViewportPixelSize;
    float2 depthUnpackConsts;          // [1], unread
    float2 cameraTanHalfFov;           //      unread
    float2 ndcToViewMul;               // [2]
    float2 ndcToViewAdd;
    int2 perPassFullResCoordOffset;    // [3]
    float2 perPassFullResUVOffset;
    float2 viewport2xPixelSize;        // [4]
    float2 viewport2xPixelSize_x_025;
    float effectRadius;                // [5]
    float effectShadowStrength;
    float effectShadowPow;
    float effectShadowClamp;
    float effectFadeOutMul;            // [6]
    float effectFadeOutAdd;
    float effectHorizonAngleThreshold;
    float effectSamplingRadiusNearLimitRec;
    float depthPrecisionOffsetMod;     // [7]
    float negRecEffectRadius;
    float loadCounterAvgDiv;
    float adaptiveSampleCountLimit;
    float invSharpness;                // [8]
    int passIndex;
    float2 quarterResPixelSize;
    float4 patternRotScaleMatrices[5]; // [9..13]
    float normalsUnpackMul;            // [14]
    float normalsUnpackAdd;
    float detailAoStrength;
    float depthScale;                  // the games' Dummy0: the copy is in renderer units
}

// The magic-normals pass's cb1.
struct SsaoNormalsConstants
{
    float4 viewRay; // pixel → view xy at unit depth: xy · p + zw
    float4 blend;   // .xy the 25°–50° ramp: 1/(cos25° − cos50°), −cos50°/(cos25° − cos50°)
}

[[vk::binding(WF_PS_CB_OFFSET + 0, 0)]] ConstantBuffer<AssaoConstants> assao : register(b0);
[[vk::binding(WF_PS_CB_OFFSET + 1, 0)]] ConstantBuffer<SsaoNormalsConstants> magic : register(b1);

// t0: the linear depth (the prepare passes, the magic normals), this pass's
// half-res depths (the generators), or depth 0's previous mip (the mip pass).
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D gT0 : register(t0);
// t1: the normals (the generators) or depths 1's previous mip.
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D gT1 : register(t1);
// t2: the blur's source, or depth 2's previous mip.
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D gT2 : register(t2);
// t3: the importance map, or depth 3's previous mip.
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D gT3 : register(t3);
// t4: the four passes' results.
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2DArray gT4 : register(t4);
// 12.1's t2 in generateq3: the adaptive passes' summed load, one texel.
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D<uint> gLoadCounter : register(t5);
// The loads postprocessimportancemapb wrote, which psAssaoLoadCounter sums.
[[vk::binding(WF_PS_BIND_OFFSET + 6, 1)]] Texture2D<uint> gLoads : register(t6);

[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState gPointClamp : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState gLinearClamp : register(s1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 2)]] SamplerState gPointMirror : register(s2);

// The taps: xy the offset, z the weight, w the mip offset.
static const float4 kAssaoSamplePattern[32] = {
    float4(0.78488064, 0.56661671, 1.500000, -0.126083),
    float4(0.26022232, -0.29575172, 1.500000, -1.064030),
    float4(0.10459357, 0.08372527, 1.110000, -2.730563),
    float4(-0.68286800, 0.04963045, 1.090000, -0.498827),
    float4(-0.13570161, -0.64190155, 1.250000, -0.532765),
    float4(-0.26193795, -0.08205118, 0.670000, -1.783245),
    float4(-0.61177456, 0.66664219, 0.710000, -0.044234),
    float4(0.43675563, 0.25119025, 0.610000, -1.167283),
    float4(0.07884444, 0.86618668, 0.640000, -0.459002),
    float4(-0.12790935, -0.29869005, 0.600000, -1.729424),
    float4(-0.04031125, 0.02413622, 0.600000, -4.792042),
    float4(0.16201244, -0.52851415, 0.790000, -1.067055),
    float4(-0.70991218, 0.47301072, 0.640000, -0.335236),
    float4(0.03277707, -0.22349690, 0.600000, -1.982384),
    float4(0.68921727, 0.36800742, 0.630000, -0.266718),
    float4(0.29251814, 0.37775412, 0.610000, -1.422520),
    float4(-0.12224089, 0.96582592, 0.600000, -0.426142),
    float4(0.11071457, -0.16131058, 0.600000, -2.165947),
    float4(0.46562141, -0.59747696, 0.600000, -0.189760),
    float4(-0.51548797, 0.11804193, 0.600000, -1.246800),
    float4(0.89141309, -0.42090443, 0.600000, 0.028192),
    float4(-0.32402530, -0.01591529, 0.600000, -1.543018),
    float4(0.60771245, 0.41635221, 0.600000, -0.605411),
    float4(0.02379565, -0.08239821, 0.600000, -3.809046),
    float4(0.48951152, -0.23657045, 0.600000, -1.189011),
    float4(-0.17611565, -0.81696892, 0.600000, -0.513724),
    float4(-0.33930185, -0.20732205, 0.600000, -1.698047),
    float4(-0.91974425, 0.05403209, 0.600000, 0.062246),
    float4(-0.15064627, -0.14949332, 0.600000, -1.896062),
    float4(0.53180975, -0.35210400, 0.600000, -0.758838),
    float4(0.41487166, 0.81442589, 0.600000, -0.505648),
    float4(-0.24106961, -0.32721516, 0.600000, -1.665244),
};

// Fixed taps per quality; quality 3 takes its taps adaptively instead.
static const int kAssaoTapCounts[4] = {3, 5, 12, 0};

struct AssaoVSOut
{
    float4 position : SV_POSITION;
    float2 uv       : TEXCOORD0;
}

[shader("vertex")]
AssaoVSOut vsAssao(uint vid : SV_VertexID)
{
    AssaoVSOut o;
    let uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.uv = uv;
    return o;
}

// ---- helpers ----

// The four neighbours' edge weights, 1 on a smooth surface: left, right, top,
// bottom.
float4 AssaoEdges(float centerZ, float leftZ, float rightZ, float topZ, float bottomZ)
{
    float4 edgesLRTB = float4(leftZ, rightZ, topZ, bottomZ) - centerZ;
    let slopeAdjusted = edgesLRTB + edgesLRTB.yxwz;
    edgesLRTB = min(abs(edgesLRTB), abs(slopeAdjusted));
    return saturate(1.3 - edgesLRTB / (centerZ * 0.04));
}

float AssaoPackEdges(float4 edgesLRTB)
{
    return dot(round(edgesLRTB * 3.05), float4(64.0 / 255.0, 16.0 / 255.0, 4.0 / 255.0, 1.0 / 255.0));
}

float4 AssaoUnpackEdges(float packedEdges)
{
    let p = uint(packedEdges * 255.5);
    let edges = float4(float((p >> 6) & 3), float((p >> 4) & 3), float((p >> 2) & 3), float(p & 3));
    return saturate(edges * (1.0 / 3.0) + assao.invSharpness);
}

float3 AssaoLoadNormal(int2 fullResCoord)
{
    return gT1.Load(int3(fullResCoord, 0)).xyz * assao.normalsUnpackMul + assao.normalsUnpackAdd;
}

// How much a point at @hitDelta from the pixel hides it.
float AssaoObscurance(float3 pixelNormal, float3 hitDelta, float falloffCalcMulSq)
{
    let lengthSq = dot(hitDelta, hitDelta);
    let nDotD = dot(pixelNormal, hitDelta) / sqrt(lengthSq);
    let falloffMult = max(0.0, lengthSq * falloffCalcMulSq + 1.0);
    return max(0.0, nDotD - assao.effectHorizonAngleThreshold) * falloffMult;
}

void AssaoTapInner<let quality : int>(inout float obscuranceSum, inout float weightSum, float2 samplingUV,
                   float mipLevel, float3 pixCenterPos, float3 pixelNormal, float falloffCalcMulSq, float weightMod)
{
    let z = gT0.SampleLevel(gPointClamp, samplingUV, mipLevel).x;
    let hitPos = float3((assao.ndcToViewMul * samplingUV + assao.ndcToViewAdd) * z, z);
    let hitDelta = hitPos - pixCenterPos;
    let obscurance = AssaoObscurance(pixelNormal, hitDelta, falloffCalcMulSq);
    float weight = 1.0;
    if (quality >= 1)
    {
        // Less weight for a tap nearer the camera than the pixel: halos.
        let reduct = saturate(max(0.0, -hitDelta.z) * assao.negRecEffectRadius + 2.0);
        weight = 0.6 * reduct + 0.4;
    }
    weight *= weightMod;
    obscuranceSum += obscurance * weight;
    weightSum += weight;
}

// Tap @tapIndex and its mirror.
void AssaoTap<let quality : int>(inout float obscuranceSum, inout float weightSum, int tapIndex,
              float4 rotScale, float3 pixCenterPos, float3 pixelNormal, float2 normalizedScreenPos,
              float mipOffset, float falloffCalcMulSq, float weightMod)
{
    let tap = kAssaoSamplePattern[tapIndex];
    let offset = round(float2(dot(rotScale.xy, tap.xy), dot(rotScale.zw, tap.xy)));
    let mipLevel = quality < 2 ? 0.0 : mipOffset + tap.w;
    let weight = weightMod * tap.z;
    AssaoTapInner<quality>(obscuranceSum, weightSum, offset * assao.viewport2xPixelSize + normalizedScreenPos,
                  mipLevel, pixCenterPos, pixelNormal, falloffCalcMulSq, weight);
    AssaoTapInner<quality>(obscuranceSum, weightSum, -offset * assao.viewport2xPixelSize + normalizedScreenPos,
                  mipLevel, pixCenterPos, pixelNormal, falloffCalcMulSq, weight);
}

// One half-res pixel of one pass: (occlusion, packed edges), or for the
// adaptive base (obscurance, weight / 20).
float2 AssaoGenerate<let quality : int, let adaptiveBase : bool>(float2 svPos)
{
    let spos = trunc(svPos);
    let sposu = uint2(spos);

    let depthUV = spos * assao.halfViewportPixelSize;
    let valuesUL = gT0.GatherRed(gPointMirror, depthUV);
    let valuesBR = gT0.GatherRed(gPointMirror, depthUV, int2(1, 1));
    let pixZ = valuesUL.y;

    let normalizedScreenPos = spos * assao.viewport2xPixelSize + assao.viewport2xPixelSize_x_025;
    let pixPos = float3((assao.ndcToViewMul * normalizedScreenPos + assao.ndcToViewAdd) * pixZ, pixZ);
    let fullResCoord = int2(sposu << 1) + assao.perPassFullResCoordOffset;
    let pixelNormal = AssaoLoadNormal(fullResCoord);
    let viewspaceSizeAtCenterZ = pixZ * assao.ndcToViewMul * assao.viewport2xPixelSize;

    // The radius, eased in near the camera.
    let effectRadius =
        (saturate(length(pixPos) * assao.effectSamplingRadiusNearLimitRec) * 0.8 + 0.2) * assao.effectRadius;
    let pixLookupRadiusMod = (0.85 * effectRadius) / viewspaceSizeAtCenterZ.x;
    let falloffCalcMulSq = -1.0 / (effectRadius * effectRadius);

    // One of five rotations, by the pixel.
    let rotScale = assao.patternRotScaleMatrices[uint(spos.y * 2.0 + spos.x) % 5] * pixLookupRadiusMod;
    let pixCenterPos = pixPos * assao.depthPrecisionOffsetMod;

    float obscuranceSum = 0.0;
    float weightSum = 0.0;
    float4 edgesLRTB = float4(1.0, 1.0, 1.0, 1.0);
    if (quality >= 1 && !adaptiveBase)
    {
        let pixLZ = valuesUL.x;
        let pixTZ = valuesUL.z;
        let pixRZ = valuesBR.z;
        let pixBZ = valuesBR.x;
        edgesLRTB = AssaoEdges(pixZ, pixLZ, pixRZ, pixTZ, pixBZ);

        // The detail AO: the neighbours themselves, with 4 times the falloff.
        let dirZ = float3(pixCenterPos.xy / pixCenterPos.z, 1.0);
        let deltaL = float3(-viewspaceSizeAtCenterZ.x, 0.0, 0.0) + dirZ * (pixLZ - pixCenterPos.z);
        let deltaR = float3(viewspaceSizeAtCenterZ.x, 0.0, 0.0) + dirZ * (pixRZ - pixCenterPos.z);
        let deltaT = float3(0.0, -viewspaceSizeAtCenterZ.y, 0.0) + dirZ * (pixTZ - pixCenterPos.z);
        let deltaB = float3(0.0, viewspaceSizeAtCenterZ.y, 0.0) + dirZ * (pixBZ - pixCenterPos.z);
        let detailFalloff = 4.0 * falloffCalcMulSq;
        let detail = float4(AssaoObscurance(pixelNormal, deltaL, detailFalloff),
                            AssaoObscurance(pixelNormal, deltaR, detailFalloff),
                            AssaoObscurance(pixelNormal, deltaT, detailFalloff),
                            AssaoObscurance(pixelNormal, deltaB, detailFalloff));
        obscuranceSum = dot(detail, edgesLRTB) * assao.detailAoStrength;

        if (quality >= 2)
        {
            // Normals 2 texels away that turn more than 120° cut the edge.
            edgesLRTB *= float4(saturate(dot(pixelNormal, AssaoLoadNormal(fullResCoord + int2(-2, 0))) + 0.5),
                                saturate(dot(pixelNormal, AssaoLoadNormal(fullResCoord + int2(2, 0))) + 0.5),
                                saturate(dot(pixelNormal, AssaoLoadNormal(fullResCoord + int2(0, -2))) + 0.5),
                                saturate(dot(pixelNormal, AssaoLoadNormal(fullResCoord + int2(0, 2))) + 0.5));
        }
    }

    let mipOffset = quality < 2 ? 0.0 : log2(pixLookupRadiusMod) - 4.3;
    let tapCount = adaptiveBase ? 5 : kAssaoTapCounts[quality];
    [unroll]
    for (int i = 0; i < tapCount; ++i)
    {
        AssaoTap<quality>(obscuranceSum, weightSum, i, rotScale, pixCenterPos, pixelNormal, normalizedScreenPos,
                 mipOffset, falloffCalcMulSq, 1.0);
    }

    if (adaptiveBase)
        return float2(obscuranceSum / weightSum, weightSum * 0.05);

    if (quality == 3)
    {
        // The base passes' 5 taps, then up to 27 more where the importance map
        // asks, held to the frame's average load.
        let importance =
            gT3.SampleLevel(gLinearClamp, normalizedScreenPos + assao.perPassFullResUVOffset, 0.0).x;
        let base = gT4.Load(int4(int2(sposu), assao.passIndex, 0)).xy;
        weightSum = base.y * 20.0;
        obscuranceSum = obscuranceSum * (importance * 0.84375 + 0.15625) + base.x * weightSum;

        let avgTotalImportance = float(gLoadCounter.Load(int3(0, 0, 0))) * assao.loadCounterAvgDiv;
        let importanceLimiter = saturate(assao.adaptiveSampleCountLimit / avgTotalImportance);
        float additionalSampleCount = importanceLimiter * importance * 27.0 + 0.5;
        let samplesTo = min(32u, uint(additionalSampleCount) + 5u);
        [loop]
        for (uint i = 5; i < samplesTo; ++i)
        {
            additionalSampleCount -= 1.0;
            let weightMod = saturate(additionalSampleCount * (1.0 / 3.0));
            AssaoTap<quality>(obscuranceSum, weightSum, int(i), rotScale, pixCenterPos, pixelNormal,
                     normalizedScreenPos, mipOffset, falloffCalcMulSq, weightMod);
        }
    }

    float obscurance = obscuranceSum / weightSum;
    float fadeOut = saturate(pixCenterPos.z * assao.effectFadeOutMul + assao.effectFadeOutAdd);
    if (quality >= 1)
    {
        // Two or more opposite edges fade it out: aliasing.
        let edgeFadeout = max(0.0, (1.0 - edgesLRTB.x - edgesLRTB.y) * 0.35) +
                          max(0.0, (1.0 - edgesLRTB.z - edgesLRTB.w) * 0.35);
        fadeOut *= 1.0 - edgeFadeout;
    }
    obscurance = min(obscurance * assao.effectShadowStrength, assao.effectShadowClamp);
    let occlusion = pow(saturate(1.0 - obscurance * fadeOut), assao.effectShadowPow);
    return float2(occlusion, quality >= 1 ? AssaoPackEdges(edgesLRTB) : 1.0);
}

// ---- the prepare passes ----

struct AssaoFourDepths
{
    float d0 : SV_Target0;
    float d1 : SV_Target1;
    float d2 : SV_Target2;
    float d3 : SV_Target3;
}

// What an R16F half depth can hold. Where nothing drew, Warcraft III's depth is
// past it, and an infinity there turns the weighted mips to NaN.
static const float kAssaoFarthest = 65504.0;

float4 AssaoBlockDepths(float2 svPos)
{
    return min(gT0.GatherRed(gPointClamp, svPos * assao.viewport2xPixelSize) * assao.depthScale, kAssaoFarthest);
}

// The 2×2 block's depths, one per deinterleaved texture. Both games' depth is
// linear already, so no unprojection.
[shader("fragment")]
AssaoFourDepths psAssaoPrepareDepths(float4 svPos : SV_POSITION)
{
    let d = AssaoBlockDepths(svPos.xy);
    AssaoFourDepths o;
    o.d0 = d.w;
    o.d1 = d.z;
    o.d2 = d.x;
    o.d3 = d.y;
    return o;
}

struct AssaoTwoDepths
{
    float d0 : SV_Target0;
    float d3 : SV_Target1;
}

// Quality −1: passes 0 and 3 alone.
[shader("fragment")]
AssaoTwoDepths psAssaoPrepareDepthsHalf(float4 svPos : SV_POSITION)
{
    let d = AssaoBlockDepths(svPos.xy);
    AssaoTwoDepths o;
    o.d0 = d.w;
    o.d3 = d.y;
    return o;
}

// The next mip of each: 12.1 box-averages the 2×2, where Intel weights it.
[shader("fragment")]
AssaoFourDepths psAssaoPrepareDepthMip(float4 svPos : SV_POSITION, float2 uv : TEXCOORD0)
{
    AssaoFourDepths o;
    o.d0 = dot(gT0.GatherRed(gPointClamp, uv).wzxy, float4(0.25, 0.25, 0.25, 0.25));
    o.d1 = dot(gT1.GatherRed(gPointClamp, uv).wzxy, float4(0.25, 0.25, 0.25, 0.25));
    o.d2 = dot(gT2.GatherRed(gPointClamp, uv).wzxy, float4(0.25, 0.25, 0.25, 0.25));
    o.d3 = dot(gT3.GatherRed(gPointClamp, uv).wzxy, float4(0.25, 0.25, 0.25, 0.25));
    return o;
}

// Warcraft III's, and Intel's: the 2×2's mean by how near each is to the
// nearest, over the radius the generators would take there.
float AssaoWeightedDepth(float4 depths)
{
    let nearest = min(min(depths.x, depths.y), min(depths.z, depths.w));
    let radius = (saturate(abs(nearest) * assao.effectSamplingRadiusNearLimitRec) * 0.8 + 0.2) * assao.effectRadius;
    let falloff = -1.0 / (radius * radius);
    let away = depths - nearest;
    let weights = max(away * away * falloff + 1.0, 0.0);
    return dot(weights, depths) / dot(weights, float4(1.0, 1.0, 1.0, 1.0));
}

float4 AssaoLoadBlock(Texture2D depths, int2 corner)
{
    return float4(depths.Load(int3(corner, 0)).x, depths.Load(int3(corner + int2(1, 0), 0)).x,
                  depths.Load(int3(corner + int2(0, 1), 0)).x, depths.Load(int3(corner + int2(1, 1), 0)).x);
}

[shader("fragment")]
AssaoFourDepths psAssaoPrepareDepthMipWeighted(float4 svPos : SV_POSITION)
{
    let corner = int2(svPos.xy) * 2;
    AssaoFourDepths o;
    o.d0 = AssaoWeightedDepth(AssaoLoadBlock(gT0, corner));
    o.d1 = AssaoWeightedDepth(AssaoLoadBlock(gT1, corner));
    o.d2 = AssaoWeightedDepth(AssaoLoadBlock(gT2, corner));
    o.d3 = AssaoWeightedDepth(AssaoLoadBlock(gT3, corner));
    return o;
}

// ---- the generators ----

[shader("fragment")]
float2 psAssaoGenerateQ0(float4 svPos : SV_POSITION) : SV_Target0
{
    return AssaoGenerate<0, false>(svPos.xy);
}

[shader("fragment")]
float2 psAssaoGenerateQ1(float4 svPos : SV_POSITION) : SV_Target0
{
    return AssaoGenerate<1, false>(svPos.xy);
}

[shader("fragment")]
float2 psAssaoGenerateQ3Base(float4 svPos : SV_POSITION) : SV_Target0
{
    return AssaoGenerate<3, true>(svPos.xy);
}

[shader("fragment")]
float2 psAssaoGenerateQ3(float4 svPos : SV_POSITION) : SV_Target0
{
    return AssaoGenerate<3, false>(svPos.xy);
}

// ---- the blurs ----

// Quality 1 and 3: the four neighbours, each by its edge.
[shader("fragment")]
float2 psAssaoSmartBlur(float4 svPos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target0
{
    let packedEdges = gT2.Load(int3(int2(svPos.xy), 0)).y;
    let edgesLRTB = AssaoUnpackEdges(packedEdges);
    let valuesUL = gT2.GatherRed(gPointMirror, uv - assao.halfViewportPixelSize * 0.5);
    let valuesBR = gT2.GatherRed(gPointMirror, uv + assao.halfViewportPixelSize * 0.5);
    float sum = edgesLRTB.x * valuesUL.x;
    sum = valuesUL.y * 0.5 + sum;
    sum = edgesLRTB.y * valuesBR.z + sum;
    sum = edgesLRTB.z * valuesUL.z + sum;
    sum = edgesLRTB.w * valuesBR.x + sum;
    let sumWeight = edgesLRTB.x + edgesLRTB.y + edgesLRTB.z + edgesLRTB.w + 0.5;
    return float2(sum / sumWeight, packedEdges);
}

// Quality −1 and 0: a plain 5-tap blur, bilinear.
[shader("fragment")]
float2 psAssaoNonSmartBlur(float4 svPos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target0
{
    let px = assao.halfViewportPixelSize;
    float4 vals;
    vals.x = gT2.SampleLevel(gLinearClamp, uv + px * float2(-1.5, -0.5), 0.0).x;
    vals.y = gT2.SampleLevel(gLinearClamp, uv + px * float2(0.5, -1.5), 0.0).x;
    vals.z = gT2.SampleLevel(gLinearClamp, uv + px * float2(-0.5, 1.5), 0.0).x;
    vals.w = gT2.SampleLevel(gLinearClamp, uv + px * float2(1.5, 0.5), 0.0).x;
    let centre = gT2.SampleLevel(gLinearClamp, uv, 0.0).xy;
    return float2(centre.x * 0.2 + dot(vals, float4(0.2, 0.2, 0.2, 0.2)), centre.y);
}

// ---- the applies, into the full-res AO ----

// Quality 1 and 3: this pixel's pass, and the three neighbouring passes pushed
// away from its edges.
[shader("fragment")]
float4 psAssaoApply(float4 svPos : SV_POSITION) : SV_Target0
{
    let pixPos = uint2(svPos.xy);
    let mx = int(pixPos.x & 1);
    let my = int(pixPos.y & 1);
    let ic = mx + my * 2;
    let ih = (1 - mx) + my * 2;
    let iv = mx + (1 - my) * 2;
    let id = (1 - mx) + (1 - my) * 2;

    let centerVal = gT4.Load(int4(int2(pixPos >> 1), ic, 0)).xy;
    let edgesLRTB = AssaoUnpackEdges(centerVal.y);
    let fmx = float(mx);
    let fmy = float(my);
    let fmxe = edgesLRTB.y - edgesLRTB.x;
    let fmye = edgesLRTB.w - edgesLRTB.z;
    let uvH = (svPos.xy + float2(fmx + fmxe - 0.5, 0.5 - fmy)) * 0.5 * assao.halfViewportPixelSize;
    let uvV = (svPos.xy + float2(0.5 - fmx, fmy - 0.5 + fmye)) * 0.5 * assao.halfViewportPixelSize;
    let uvD = (svPos.xy + float2(fmx - 0.5 + fmxe, fmy - 0.5 + fmye)) * 0.5 * assao.halfViewportPixelSize;
    let aoH = gT4.SampleLevel(gLinearClamp, float3(uvH, float(ih)), 0.0).x;
    let aoV = gT4.SampleLevel(gLinearClamp, float3(uvV, float(iv)), 0.0).x;
    let aoD = gT4.SampleLevel(gLinearClamp, float3(uvD, float(id)), 0.0).x;

    float4 blendWeights;
    blendWeights.x = 1.0;
    blendWeights.y = (edgesLRTB.x + edgesLRTB.y) * 0.5;
    blendWeights.z = (edgesLRTB.z + edgesLRTB.w) * 0.5;
    blendWeights.w = (blendWeights.y + blendWeights.z) * 0.5;
    let ao = dot(float4(centerVal.x, aoH, aoV, aoD), blendWeights) /
             dot(float4(1.0, 1.0, 1.0, 1.0), blendWeights);
    return float4(ao, ao, ao, 0.0);
}

// Quality 0: the four passes' mean.
[shader("fragment")]
float4 psAssaoNonSmartApply(float4 svPos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target0
{
    let a = gT4.SampleLevel(gLinearClamp, float3(uv, 0.0), 0.0).x + gT4.SampleLevel(gLinearClamp, float3(uv, 1.0), 0.0).x +
            gT4.SampleLevel(gLinearClamp, float3(uv, 2.0), 0.0).x + gT4.SampleLevel(gLinearClamp, float3(uv, 3.0), 0.0).x;
    let ao = a * 0.25;
    return float4(ao, ao, ao, 1.0);
}

// Quality −1: passes 0 and 3.
[shader("fragment")]
float4 psAssaoNonSmartHalfApply(float4 svPos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target0
{
    let a = gT4.SampleLevel(gLinearClamp, float3(uv, 0.0), 0.0).x + gT4.SampleLevel(gLinearClamp, float3(uv, 3.0), 0.0).x;
    let ao = a * 0.5;
    return float4(ao, ao, ao, 1.0);
}

// ---- quality 3's importance map, quarter res ----

// How far the base AO varies over this texel's 2×2 half-res block.
[shader("fragment")]
float4 psAssaoGenerateImportanceMap(float4 svPos : SV_POSITION) : SV_Target0
{
    let gatherUV = (float2(uint2(svPos.xy) * 2) + 1.0) * assao.halfViewportPixelSize;
    float minV = 1.0;
    float maxV = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        let raw = gT4.GatherRed(gPointClamp, float3(gatherUV, float(i)));
        let vals = pow(saturate(1.0 - assao.effectShadowStrength * raw), float4(assao.effectShadowPow));
        maxV = max(max(max(vals.w, vals.z), max(vals.y, vals.x)), maxV);
        minV = min(min(min(vals.w, vals.z), min(vals.y, vals.x)), minV);
    }
    let importance = pow(saturate((maxV - minV) * 2.0), 0.8);
    return float4(importance, importance, importance, importance);
}

float AssaoImportanceAverage(float2 uv, float2 o0, float2 o1, float2 o2, float2 o3)
{
    let px = assao.quarterResPixelSize;
    float4 vals;
    vals.x = gT3.SampleLevel(gLinearClamp, uv + px * o0, 0.0).x;
    vals.y = gT3.SampleLevel(gLinearClamp, uv + px * o1, 0.0).x;
    vals.z = gT3.SampleLevel(gLinearClamp, uv + px * o2, 0.0).x;
    vals.w = gT3.SampleLevel(gLinearClamp, uv + px * o3, 0.0).x;
    return dot(vals, float4(0.25, 0.25, 0.25, 0.25));
}

[shader("fragment")]
float4 psAssaoPostprocessImportanceMapA(float4 svPos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target0
{
    let avg = AssaoImportanceAverage(uv, float2(-1.5, -0.5), float2(0.5, -1.5), float2(1.5, 0.5), float2(-0.5, 1.5));
    return float4(avg, avg, avg, avg);
}

struct AssaoImportanceB
{
    float4 importance : SV_Target0;
    // What 12.1 adds to its load counter here: every third texel each way.
    uint load         : SV_Target1;
}

[shader("fragment")]
AssaoImportanceB psAssaoPostprocessImportanceMapB(float4 svPos : SV_POSITION, float2 uv : TEXCOORD0)
{
    let avg = AssaoImportanceAverage(uv, float2(-0.5, -1.5), float2(1.5, -0.5), float2(0.5, 1.5), float2(-1.5, 0.5));
    let pos = uint2(svPos.xy);
    AssaoImportanceB o;
    o.importance = float4(avg, avg, avg, avg);
    o.load = (pos.x % 3) + (pos.y % 3) == 0 ? uint(saturate(avg) * 255.0 + 0.5) : 0;
    return o;
}

// 12.1's atomic sum of those loads, in one texel: every third texel each way
// holds one. An integer sum, so the order 12.1's atomics landed in is moot.
[shader("fragment")]
uint psAssaoLoadCounter(float4 svPos : SV_POSITION) : SV_Target0
{
    uint width;
    uint height;
    gLoads.GetDimensions(width, height);
    uint sum = 0;
    for (uint y = 0; y < height; y += 3)
    {
        for (uint x = 0; x < width; x += 3)
            sum += gLoads.Load(int3(int(x), int(y), 0));
    }
    return sum;
}

// ---- the magic normals, full res ----

float3 SsaoViewAt(float2 pixel, float z)
{
    return float3((pixel * magic.viewRay.xy + magic.viewRay.zw) * z, z);
}

// The prepass normal in 12.1's view space: ours faces −z.
float3 SsaoPrepassNormal(int2 p)
{
    let n = gT1.Load(int3(p, 0)).xyz * 2.0 - 1.0;
    return float3(n.xy, -n.z);
}

// The face normal from the depth where the prepass normal strays from it by
// more than 50°, the prepass normal within 25°, a squared ramp between.
[shader("fragment")]
float4 psSsaoNormals(float4 svPos : SV_POSITION) : SV_Target0
{
    let p = int2(svPos.xy);
    let zC = gT0.Load(int3(p, 0)).x;
    let zL = gT0.Load(int3(p + int2(-1, 0), 0)).x;
    let zT = gT0.Load(int3(p + int2(0, -1), 0)).x;
    let zR = gT0.Load(int3(p + int2(1, 0), 0)).x;
    let zB = gT0.Load(int3(p + int2(0, 1), 0)).x;
    let posC = SsaoViewAt(svPos.xy, zC);
    let dirL = normalize(SsaoViewAt(svPos.xy + float2(-1.0, 0.0), zL) - posC);
    let dirT = normalize(SsaoViewAt(svPos.xy + float2(0.0, -1.0), zT) - posC);
    let dirR = normalize(SsaoViewAt(svPos.xy + float2(1.0, 0.0), zR) - posC);
    let dirB = normalize(SsaoViewAt(svPos.xy + float2(0.0, 1.0), zB) - posC);

    let edgesLRTB = AssaoEdges(zC, zL, zR, zT, zB);
    let accepted = edgesLRTB.xzyw * edgesLRTB.zywx;
    float3 face = float3(0.0, 0.0, -0.0005);
    face += accepted.x * cross(dirL, dirT);
    face += accepted.y * cross(dirT, dirR);
    face += accepted.z * cross(dirR, dirB);
    face += accepted.w * cross(dirB, dirL);
    face = normalize(face);

    let g = SsaoPrepassNormal(p);
    let prepass = g * rsqrt(dot(g, g) + 1.17549435e-38);
    let t = saturate(dot(face, prepass) * magic.blend.x + magic.blend.y);
    let n = face + t * t * (prepass - face);
    return float4(n * 0.5 + 0.5, 1.0);
}
