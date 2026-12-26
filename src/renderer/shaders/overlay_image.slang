// ============================================================================
// WhiteoutFlakes Renderer — a host's picture on a quad (scene_overlay.h).
//
// A reference sheet laid in the scene to model over: the texture as the file
// has it, at an opacity, with a grid drawn on it where the host asks for one.
// It is a display colour, like every overlay line, so it passes through the
// table the CPU builds for this frame's target (debug/overlay_image_pass.cpp):
// the scene colour the tonemap maps back onto it, or the value itself.
// ============================================================================

#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_BIND_OFFSET = 16;
#endif

struct OverlayImageData
{
    float4x4 view;
    float4x4 projection;
    // .x the opacity, .y a major grid line every this many cells (0: none),
    // .z the grid's line width in pixels.
    float4 params;
    // .a 0: no grid.
    float4 gridColor;
    // Display value i/255 to what the target holds, entry i at lut[i/4][i%4].
    float4 lut[64];
}

// Both stages read it, so it stays on the vertex slot (m2_decal.slang).
[[vk::binding(0, 0)]] ConstantBuffer<OverlayImageData> image : register(b0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D gImage : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState gSampler : register(s0);

// One TEXCOORD0, as d3_standard packs its two sets: Slang names a struct's
// TEXCOORD1 TEXCOORD10 on D3D, which no input layout here asks for.
struct VsIn
{
    float3 position : POSITION;
    float4 uvGrid   : TEXCOORD0; // .xy the picture's UV, .zw the grid's
}

struct VsOut
{
    float4 position : SV_POSITION;
    float4 uvGrid   : TEXCOORD0;
}

[shader("vertex")]
VsOut vsOverlayImage(VsIn input)
{
    VsOut o;
    let viewPos = mul(float4(input.position, 1.0), image.view);
    o.position = mul(viewPos, image.projection);
    o.uvGrid = input.uvGrid;
    return o;
}

float LinearToSrgb(float c)
{
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

float LutAt(uint i)
{
    let entry = image.lut[i >> 2];
    let k = i & 3u;
    return k == 0u ? entry.x : (k == 1u ? entry.y : (k == 2u ? entry.z : entry.w));
}

float ToTarget(float display)
{
    let x = saturate(display) * 255.0;
    let i = min(uint(x), 254u);
    return lerp(LutAt(i), LutAt(i + 1u), x - float(i));
}

float3 ToTarget3(float3 display)
{
    return float3(ToTarget(display.x), ToTarget(display.y), ToTarget(display.z));
}

// How much of a line of @p widthPx pixels covers this pixel, for lines where
// @p g is whole; none once the cells are too small on screen to read.
float LineCoverage(float2 g, float widthPx)
{
    // fwidth(g), which Slang refuses in a Metal fragment program.
    let w = max(abs(ddx(g)) + abs(ddy(g)), float2(1e-6, 1e-6));
    let d = abs(frac(g - 0.5) - 0.5) / w;
    let cover = saturate(widthPx * 0.5 + 0.5 - min(d.x, d.y));
    return cover * (1.0 - saturate((max(w.x, w.y) - 0.15) / 0.2));
}

[shader("pixel")]
float4 psOverlayImage(VsOut input) : SV_Target0
{
    let texel = gImage.Sample(gSampler, input.uvGrid.xy);
    let grid = input.uvGrid.zw;
    let alpha = texel.a * image.params.x;
    var rgb = ToTarget3(float3(LinearToSrgb(texel.r), LinearToSrgb(texel.g), LinearToSrgb(texel.b))) * alpha;
    var cover = alpha;
    if (image.gridColor.a > 0.0)
    {
        var g = LineCoverage(grid, image.params.z) * 0.6;
        if (image.params.y > 0.0)
            g = max(g, LineCoverage(grid / image.params.y, image.params.z * 1.5));
        g *= image.gridColor.a;
        // The grid over the picture, premultiplied as the blend takes it.
        rgb = ToTarget3(image.gridColor.rgb) * g + rgb * (1.0 - g);
        cover = g + cover * (1.0 - g);
    }
    // Nothing here: no depth either, so what is behind shows through.
    if (cover < 1.0 / 255.0)
        discard;
    return float4(rgb, cover);
}
