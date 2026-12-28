// ============================================================================
// WhiteoutFlakes Renderer — the game's own G-buffer, turned into ours.
//
// OwGameGBuffer has the game's programs draw into the targets they are compiled
// for. psOwGameDecals makes the target its decals write instead of the flags, and
// psOwGameResolve says it all again as ow_gbuffer.slang does, for ow_lights.slang
// to light. Direct3D 12 alone runs the programs, and so these.
//
//   0  colour; .a the packed map's red
//   1  .r emission as a share of the colour, .g occlusion; .r -1 for a pixel that is
//      its own light, whose colour is then 2's .rga
//   2  .rg the normal, packed as ours, in a view whose X is to the left,
//      .b the depth in metres, under 0 where light wraps around cloth; .a roughness
//   3  .y in its bits 8 to 10 the light: 1 crystals, their strength in .z and angle in
//      .w; 2 leaves, the root of the light's colour through them in .z's two bytes and
//      .w's lower one, and in the other how much they hold back; 3 cloth, whose
//      reflectance is in four bits of 0.a for red, four for blue, and past the point of
//      1.r for green, with a gamma; 4 skin, its bend in .z's low byte; 5 a coat, its
//      normal in .zw and its roughness past the point of 2.a, which counts to 256 then;
//      6 light that spreads inside, as in ice and gems: 2.a and 1.r are half floats whose
//      bits are the roughness, a third of the emission, and a byte beside each; 1.g is how
//      far it spreads. What light does with those is not worked out: lit as the rest
// ============================================================================

import ow_nodes;

// Per-backend binding shifts: see m2_combiners.slang for why these must be stated.
#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D<float4> gColor : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D<float4> gGlow : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D<float4> gNormal : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D<uint4> gFlags : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D<float4> gDecals : register(t4);

// Of 3.y, from bit 8 on.
static const uint kGameGlint = 1;
static const uint kGameLeaves = 2;
static const uint kGameCloth = 3;
static const uint kGameSkin = 4;
static const uint kGameCoat = 5;
static const uint kGameInner = 6;

struct OwScreen
{
    float4 position : SV_POSITION;
}

[shader("vertex")]
OwScreen vsOwGameScreen(uint vid : SV_VertexID)
{
    OwScreen o;
    let uv = float2((vid << 1) & 2, vid & 2);
    o.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

// Reflectance, emission and roughness, which a decal mixes by one weight.
[shader("fragment")]
float4 psOwGameDecals(OwScreen input) : SV_Target
{
    let at = int3(int2(input.position.xy), 0);
    return float4(gColor.Load(at).a, gGlow.Load(at).r, gNormal.Load(at).a, 0.0);
}

struct OwTargets
{
    float4 color    : SV_Target0;
    float4 surface  : SV_Target1;
    float4 normal   : SV_Target2;
    float4 lighting : SV_Target3;
}

[shader("fragment")]
OwTargets psOwGameResolve(OwScreen input)
{
    let at = int3(int2(input.position.xy), 0);
    let normal = gNormal.Load(at);
    let flags = gFlags.Load(at);
    let decals = gDecals.Load(at);
    let color = gColor.Load(at);
    let glow = gGlow.Load(at);
    OwTargets o;
    let kind = (flags.y >> 8) & 7;
    if (glow.r <= -1.0 && kind != kGameInner)
    {
        let light = max(normal.rga, 0.0);
        let most = max(max(light.r, light.g), max(light.b, 1e-6));
        o.color = float4(light / most, 0.0);
        o.surface = float4(0.0, most, 1.0, 0.0);
        o.normal = float4(0.5, 0.5, 0.0, 0.0);
        o.lighting = float4(1.0, OwPackLightModel(5), 0.0, 0.0);
        return o;
    }
    o.color = float4(color.rgb, 0.0);
    o.surface = float4(decals.rgb, 0.0);
    o.normal = float4(1.0 - normal.x, normal.y, 0.0, 0.0);
    o.lighting = float4(glow.g, 0.0, 0.0, 0.0);
    int model = 0;
    let bytes = float4(flags.z & 255, flags.z >> 8, flags.w & 255, flags.w >> 8) / 255.0;
    switch (kind)
    {
    case kGameGlint:
        model = 6;
        o.surface.a = float(flags.z) / 65535.0;
        o.normal.b = float(flags.w) / 65535.0;
        o.lighting.b = 1.0;
        break;
    case kGameLeaves:
        model = 3;
        o.surface.a = bytes.x * bytes.x;
        o.normal.ba = bytes.yz * bytes.yz;
        o.lighting.b = bytes.w;
        break;
    case kGameCloth:
    {
        model = 2;
        let both = uint(color.a * 255.0 + 0.5);
        let sheen = pow(float3(float(both & 15) / 15.0, saturate(frac(glow.r) / 0.99), float(both >> 4) / 15.0), 2.2);
        o.surface = float4(0.0, floor(glow.r) / 8.51667, normal.a, sheen.r);
        o.normal.ba = sheen.gb;
        o.lighting.b = normal.b < 0.0 ? 1.0 : 0.0;
        break;
    }
    case kGameSkin:
        model = 1;
        o.surface.a = bytes.x;
        break;
    case kGameCoat:
        model = 4;
        if (normal.a > 1.0)
        {
            o.surface.b = saturate(floor(normal.a) / 256.0);
            // Ours holds how glossy it is.
            o.surface.a = 1.0 - (saturate(frac(normal.a) / 0.99) - 0.015) / 0.985;
        }
        o.normal.ba = float2(1.0 - float(flags.z) / 65535.0, float(flags.w) / 65535.0);
        break;
    case kGameInner:
    {
        // The upper two bits, then the others but for the last.
        let packed = uint2(f32tof16(glow.r), f32tof16(normal.a));
        let whole = float2(((packed >> 2) & 192) | ((packed >> 10) & 62)) / 255.0;
        o.surface.gb = float2(3.0 * whole.x, whole.y);
        o.lighting.r = 1.0;
        break;
    }
    default:
        break;
    }
    o.lighting.g = OwPackLightModel(model);
    return o;
}
