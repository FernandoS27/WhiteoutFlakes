// ============================================================================
// WhiteoutFlakes Renderer — flat layer: triangles, lines and dots in a plane,
// kept on the card and drawn at their place in an ImGui draw list
// (renderer/imgui/flat_layer.h). A UV layout is one.
//
// Geometry is pulled, as mesh_overlay.slang's is: one buffer of points, one of
// the elements' point numbers (a dot is its point), and one mark per element
// naming its ink. Moving
// or zooming the view changes the constants alone; selecting an element
// rewrites its mark.
//
// Sizes are ImGui's pixels, and a line's or a dot's edge is softened over one
// framebuffer pixel, as ImGui softens its own.
// ============================================================================

// FlatLayerData::ctl.x (renderer::dear_imgui::FlatKind)
static const uint kFlatTriangles = 0u;
static const uint kFlatLines = 1u;
static const uint kFlatDots = 2u;

// FlatLayerData::ctl.y: what the marks buffer holds.
static const uint kFlatMarksInks = 0u;    // a mark per element
static const uint kFlatMarksElements = 1u; // the elements to draw, in ink 1
static const uint kFlatMarksNone = 2u;    // nothing: every element, in ink 1

// A mark (FlatMark): the ink, whether the triangle is hatched, and a colour of
// its own for an ink that takes it.
static const uint kFlatInkMask = 0x7Fu;
static const uint kFlatHatched = 0x80u;
static const uint kFlatOwnColourShift = 8u;
static const uint kFlatInks = 16u;

struct FlatLayerData
{
    // .xy where the plane's origin is on screen, .zw pixels per unit
    float4 view;
    // Pixels to clip space: .xy the scale, .zw the offset
    float4 clip;
    // .x framebuffer pixels per pixel, .y the hatch's step in pixels
    float4 scale;
    // .x the kind, .y what the marks are, .z the first mark, .w whether the
    // target encodes sRGB, so the colours have to be made linear for it
    uint4 ctl;
    float4 hatch;
    float4 color[kFlatInks];
    // .x a line's width or a dot's radius, .y a line's dash, .z a ring's width,
    // .w 1 for an ink whose colour the mark holds
    float4 shape[kFlatInks];
}

[[vk::binding(0, 0)]] ConstantBuffer<FlatLayerData> flat : register(b0);

// VS t16..t18, numbered as mesh_overlay.slang's and cb_structs.slang's are.
#ifdef WGSL_TARGET
[[vk::binding(40, 1)]] StructuredBuffer<float2> gFlatPoints : register(t16);
[[vk::binding(41, 1)]] StructuredBuffer<uint> gFlatElements : register(t17);
[[vk::binding(42, 1)]] StructuredBuffer<uint> gFlatMarks : register(t18);
#else
[[vk::binding(48, 1)]] StructuredBuffer<float2> gFlatPoints : register(t16);
[[vk::binding(49, 1)]] StructuredBuffer<uint> gFlatElements : register(t17);
[[vk::binding(50, 1)]] StructuredBuffer<uint> gFlatMarks : register(t18);
#endif

struct FlatVSOut
{
    float4 position : SV_Position;
    nointerpolation float4 color : COLOR0;
    // A hatched triangle's lines; .a 0 for none.
    nointerpolation float4 hatch : COLOR1;
    // Dots: .xy the offset from the centre. Lines: .x across, .y along in
    // dashes. Triangles: .xy the place on screen.
    float2 at : TEXCOORD0;
    // .x half the width or the radius, .y the ring's width, .z framebuffer
    // pixels per pixel, .w the kind, 3 for a dashed line
    nointerpolation float4 size : TEXCOORD1;
}

// The retail ImGui shader's decode, so a colour is the one ImGui draws.
float3 FlatToLinear(float3 srgb)
{
    let curve = exp2(log2(abs((srgb + 0.0549999997) * 0.947867334)) * 2.4000001);
    let lin = 0.0773993805 * srgb;
    return select(srgb <= float3(0.0404499993), lin, curve);
}

float4 FlatColour(float4 c)
{
    return flat.ctl.w != 0u ? float4(FlatToLinear(c.rgb), c.a) : c;
}

float2 FlatOnScreen(uint point)
{
    return flat.view.xy + gFlatPoints[point] * flat.view.zw;
}

// Outside the clip volume, so the rasteriser drops the element.
FlatVSOut FlatCulled()
{
    FlatVSOut o;
    o.position = float4(2.0, 2.0, 0.5, 1.0);
    o.color = float4(0, 0, 0, 0);
    o.hatch = float4(0, 0, 0, 0);
    o.at = float2(0, 0);
    o.size = float4(0, 0, 1, 0);
    return o;
}

[shader("vertex")]
FlatVSOut vsFlatLayer(uint vertex : SV_VertexID)
{
    let kind = flat.ctl.x;
    let corners = kind == kFlatTriangles ? 3u : 6u;
    var element = vertex / corners;
    let corner = vertex % corners;
    var mark = 1u;
    if (flat.ctl.y == kFlatMarksInks)
        mark = gFlatMarks[flat.ctl.z + element];
    else if (flat.ctl.y == kFlatMarksElements)
        element = gFlatMarks[flat.ctl.z + element];
    let ink = mark & kFlatInkMask;
    if (ink == 0u || ink >= kFlatInks)
        return FlatCulled();

    let shape = flat.shape[ink];
    var color = flat.color[ink];
    if (shape.w != 0.0)
    {
        let own = mark >> kFlatOwnColourShift;
        color.rgb = float3(float(own & 0xFFu), float((own >> 8) & 0xFFu), float((own >> 16) & 0xFFu)) / 255.0;
    }

    FlatVSOut o;
    o.color = FlatColour(color);
    o.hatch = float4(0, 0, 0, 0);
    let soft = 0.5 / flat.scale.x;
    var at = float2(0, 0);
    if (kind == kFlatTriangles)
    {
        at = FlatOnScreen(gFlatElements[element * 3u + corner]);
        o.at = at;
        o.size = float4(flat.scale.y, 0.0, flat.scale.x, float(kFlatTriangles));
        if ((mark & kFlatHatched) != 0u)
            o.hatch = FlatColour(flat.hatch);
    }
    else
    {
        // Two triangles: 0 1 2 and 2 1 3 of a quad.
        let k = corner < 3u ? corner : (corner == 3u ? 2u : (corner == 4u ? 1u : 3u));
        let u = float(k & 1u);
        let v = float(k >> 1u) * 2.0 - 1.0;
        if (kind == kFlatLines)
        {
            // Through the pixels' middles, as ImGui's lines go.
            let a = FlatOnScreen(gFlatElements[element * 2u]) + 0.5;
            let b = FlatOnScreen(gFlatElements[element * 2u + 1u]) + 0.5;
            let run = length(b - a);
            if (run < 1e-3)
                return FlatCulled();
            let along = (b - a) / run;
            let reach = 0.5 * shape.x + soft;
            at = lerp(a, b, u) + float2(-along.y, along.x) * (v * reach);
            // A dashed line starts on a dash and is cut into whole ones.
            let dashed = shape.y > 0.0;
            let pieces = dashed ? max(1.0, floor(run / shape.y)) : 0.0;
            o.at = float2(v * reach, u * pieces);
            o.size = float4(0.5 * shape.x, 0.0, flat.scale.x, dashed ? 3.0 : float(kFlatLines));
        }
        else
        {
            let reach = shape.x + 0.5 * shape.z + soft;
            o.at = float2(u * 2.0 - 1.0, v) * reach;
            at = FlatOnScreen(element) + o.at;
            o.size = float4(shape.x, shape.z, flat.scale.x, float(kFlatDots));
        }
    }
    o.position = float4(at * flat.clip.xy + flat.clip.zw, 0.0, 1.0);
    return o;
}

[shader("fragment")]
float4 psFlatLayer(FlatVSOut input) : SV_Target0
{
    let kind = uint(input.size.w + 0.5);
    var color = input.color;
    if (kind == kFlatTriangles)
    {
        if (input.hatch.a > 0.0)
        {
            // One pixel wide, along x + y, laid over the fill.
            let step = input.size.x;
            let from = input.at.x + input.at.y - 1.0;
            let off = abs(from - step * round(from / step)) * 0.70710678;
            let over = input.hatch.a * saturate((0.5 - off) * input.size.z + 0.5);
            let under = color.a * (1.0 - over);
            let alpha = over + under;
            if (alpha > 0.0)
                color = float4((input.hatch.rgb * over + color.rgb * under) / alpha, alpha);
        }
        return color;
    }
    var inside = 0.0;
    if (kind == kFlatDots)
    {
        let off = length(input.at);
        inside = input.size.y > 0.0 ? 0.5 * input.size.y - abs(off - input.size.x) : input.size.x - off;
    }
    else
    {
        inside = input.size.x - abs(input.at.x);
        if (kind == 3u && frac(input.at.y * 0.5) >= 0.5)
            color.a = 0.0;
    }
    color.a *= saturate(inside * input.size.z + 0.5);
    return color;
}
