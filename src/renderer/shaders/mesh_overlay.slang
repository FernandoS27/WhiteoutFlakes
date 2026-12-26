// ============================================================================
// WhiteoutFlakes Renderer — mesh overlay: edges, vertex dots and flat faces.
//
// What the wireframe debug views draw, and what a model editor will select
// with. Nothing here knows a product. Each product's overlay entry points
// (m3_overlay.slang, wc3_overlay.slang, …) implement IMeshOverlaySkin with that
// product's OWN vertex code, so an edge lies exactly on the surface the product
// drew — a wireframe that drifts off its mesh looks exactly like a skinning bug.
//
// Geometry is pulled, not streamed. One StructuredBuffer<float4> per geoset
// holds the vertex records, the unique edges, the triangles and every
// element's state (core/mesh_overlay.h packs it), and SV_VertexID walks it: no
// input layout and no index buffer, so one draw shape serves a WC3 interleaved
// vertex, an `.m3` blob and a Diablo III cloth alike. Selecting an element is
// rewriting one state value; nothing here has to be rebuilt.
//
// The constant buffer is not declared here, for debug_view.slang's reason: the
// products read it at different slots, so their entries declare it and pass
// the value in.
// ============================================================================

// MeshOverlayData::ctl.x
public static const uint kMeshOverlayFaces = 0;
public static const uint kMeshOverlayEdges = 1;
public static const uint kMeshOverlayVertices = 2;

// MeshOverlayData::ctl.y
public static const uint kMeshOverlayTargetEncodesSrgb = 1u;
// Faces pass that draws only the marked (selected / hovered) faces, as a tint
// over surfaces the product already drew.
public static const uint kMeshOverlayMarkedFacesOnly = 2u;
// Faces lit by how squarely they face the eye (the see-through mesh).
public static const uint kMeshOverlayShadeFaces = 4u;
// Edges pass that draws only the marked edges: a mark's outline.
public static const uint kMeshOverlayMarkedEdgesOnly = 8u;
// The colours are already linear for the target (an HDR scene the tonemap
// follows), so no display-to-linear conversion.
public static const uint kMeshOverlayColorsLinear = 16u;
// Full faces pull toward the eye as marked ones do (a ghost).
public static const uint kMeshOverlayPullFaces = 32u;
// Faces tinted by the weight view in ctl.w (EDIT_MODE_SKIN_DESIGN.md §4).
public static const uint kMeshOverlayWeightFaces = 64u;
// The weight view's own dot pass: which vertices get one is ctl.w's Points
// field (EDIT_MODE_SKIN_DESIGN.md §2.5, §4.3).
public static const uint kMeshOverlayWeightDots = 128u;
// An element display's edges: diagonals culled, or drawn in the Diagonal
// colour (EDIT_MODE_MODELLING_DESIGN.md §6.2).
public static const uint kMeshOverlayHideDiagonals = 256u;
public static const uint kMeshOverlayShowDiagonals = 512u;
// A Seam-flagged edge is a hard edge: twice the width, in the edge colour.
public static const uint kMeshOverlayHardEdges = 1024u;
// What is left of every other edge's opacity under that display.
static const float kMeshOverlaySoftEdge = 0.22;
// A faces pass that tints each triangle by its group; group 0 draws nothing.
public static const uint kMeshOverlayGroupFaces = 2048u;
// A soft selection's colours, by each vertex's weight: a faces pass that draws
// that tint alone, or the cage and the dots in it.
public static const uint kMeshOverlaySoft = 4096u;

// Element state bits (core::MeshElementFlag).
public static const uint kMeshElementSelected = 1u;
public static const uint kMeshElementHovered = 2u;
public static const uint kMeshElementHidden = 4u;
public static const uint kMeshElementLocked = 8u;
public static const uint kMeshElementFlagged = 16u;
public static const uint kMeshElementDiagonal = 32u;
// A UV cut, solid, and a mark not yet a cut, dashed (EDIT_MODE_UV_DESIGN.md §10.2).
public static const uint kMeshElementSeam = 64u;
public static const uint kMeshElementMark = 128u;
// A dashed line's period, in pixels: on for half, off for half.
public static const float kMeshOverlayDashPx = 8.0;
// Above the state byte, set in the vertex stage alone: the element is drawn
// bolder, a wider edge or a bigger dot, for its own selection or the hover,
// and a little for a hovered geoset's mark. A selected mesh's every edge in
// bold would be a smear.
static const uint kMeshOverlayBoldSelected = 256u;
static const uint kMeshOverlayBoldHovered = 512u;
static const uint kMeshOverlayBoldMark = 1024u;

// core::MeshElementKind, as MeshOverlayData::sections.w names a hover's kind.
public static const uint kMeshElementKindVertex = 0u;
public static const uint kMeshElementKindFace = 1u;
public static const uint kMeshElementKindEdge = 2u;
public static const uint kMeshNoFaceIds = 0xFFFFFFFFu;

// ctl.w, packed by core::PackWeightView: the mode, a contour bit, the opacity
// and the Count view's limit.
public static const uint kWeightViewModeMask = 7u;
public static const uint kWeightViewContours = 8u;
public static const uint kWeightViewOpacityShift = 4u;
public static const uint kWeightViewLimitShift = 12u;
public static const uint kWeightViewPointsShift = 16u;
public static const uint kWeightViewPointsMask = 3u;
public static const uint kWeightPointsSelected = 0u;
public static const uint kWeightPointsAll = 1u;
public static const uint kWeightPointsNone = 2u;
public static const uint kWeightViewBone = 1u;
public static const uint kWeightViewInfluences = 2u;
public static const uint kWeightViewCount = 3u;
public static const uint kWeightViewProblems = 4u;
public static const uint kWeightViewStretch = 5u;

// A slot table entry (core::weight_slots.h): the colour, how many bones the
// slot stands for, and whether it holds the Bone view's bone.
public static const uint kWeightSlotColourMask = 0x00FFFFFFu;
public static const uint kWeightSlotCountShift = 24u;
public static const uint kWeightSlotCountMask = 0x0F000000u;
public static const uint kWeightSlotIsViewBone = 0x10000000u;

public struct MeshOverlayData
{
    // .x kind, .y flags, .z the geoset's mark (core::GeosetMark), ORed into
    // every element's state
    public uint4 ctl;
    // Where each section starts in the element buffer: .x vertex records
    // (three per vertex), .y edges, .z faces; .w the hover: how many of
    // `hover`'s ids count (low byte), their element kind above it, and above
    // that how many edge ids follow them (a hovered polygon's outline).
    public uint4 sections;
    // .xy half the viewport in pixels, .z edge width, .w vertex dot diameter.
    public float4 viewport;
    // .x clip-space z subtracted so an element wins against its own surface;
    // .yzw what a shaded face scales its clip position by to put it in view
    // space (core::MeshOverlayClipToView).
    public float4 depth;
    public float4 faceColor;
    public float4 edgeColor;
    public float4 vertexColor;
    public float4 selectedColor;
    public float4 hoveredColor;
    public float4 diagonalColor;
    // .x where the per-triangle face ids start (four per element), or
    // kMeshNoFaceIds; .y the seam colour, packed r | g << 8 | b << 16 | a << 24;
    // .z where the per-triangle face groups start, or kMeshNoFaceIds.
    public uint4 ext;
    // The hovered elements, four per uint4: a change writes the constant,
    // never the element buffer.
    public uint4 hover[16];
};

// VS t17, numbered past both stages' texture slots the way cb_structs.slang
// numbers t_hdBones (VsBufferBindingOffset): the backends' 2 * stage shift.
#ifdef WGSL_TARGET
[[vk::binding(41, 1)]] StructuredBuffer<float4> gMeshOverlayElements : register(t17);
// VS t18: the weight views' slot table, 256 entries. Every overlay draw binds
// one — the actor's on palette Path A, the geoset's on Path B, or a shared
// table of zeroes — so no product ever reads an unbound slot.
[[vk::binding(42, 1)]] StructuredBuffer<uint> gMeshOverlaySlots : register(t18);
#else
[[vk::binding(49, 1)]] StructuredBuffer<float4> gMeshOverlayElements : register(t17);
[[vk::binding(50, 1)]] StructuredBuffer<uint> gMeshOverlaySlots : register(t18);
#endif

// One vertex, in the form the input stage would have handed the product:
// UNORM weights already divided, indices as integers.
public struct MeshOverlayVertex
{
    public float3 position;
    public float4 weights;
    public uint4 indices;
    // Zero where the geoset has none.
    public float3 normal;
};

public interface IMeshOverlaySkin
{
    // Clip-space position of one vertex through the product's vertex stage.
    static float4 ClipPosition(MeshOverlayVertex v);
    // The same vertex skinned, in the space the record's rest positions are
    // in: the Stretch view compares the two, and only the product knows how
    // its own skinning gets there.
    static float3 PosedPosition(MeshOverlayVertex v);
};

public struct MeshOverlayVSOut
{
    public float4 position : SV_Position;
    public float4 color : COLOR0;
    // Dots only: the ring drawn around the fill.
    public float4 rim : COLOR1;
    // The Bone view's weight at this vertex, interpolated so the pixel stage
    // can draw contours from its own derivative. Unused by every other view.
    public float weight : TEXCOORD2;
    // The Stretch view: this corner skinned, and where it rests. The pixel
    // stage compares how far a pixel's neighbourhood spans in each, which is
    // the same measure as an edge ratio and costs one skinned position per
    // corner rather than a triangle's three (fxc will not unroll those).
    // A soft selection's face or line instead has 1 in `posed.x`, whether its
    // colours are to be made linear in `posed.y`, and the selection's colour in
    // `rest`: the pixel stage walks the ramp by `weight`, so a face between two
    // far weights shows every colour between.
    public float3 posed : TEXCOORD3;
    public float3 rest : TEXCOORD4;
    // .xy pixel offset from the element's centre (lines use .y alone), .z the
    // half extent in pixels, .w shape: 0 flat, 1 line, 2 dot, 3 shaded face.
    public noperspective float4 shape : TEXCOORD0;
    // Shaded faces only: the view-space position plus a constant, whose screen
    // derivatives span the face.
    public float3 facet : TEXCOORD1;
    // Shaded faces only: the vertex normal in view space, unnormalised; zero
    // where the geoset has none, which shades the face by its facet instead.
    public float3 normal : TEXCOORD5;
};

static const float kMeshOverlayNearW = 1e-4;
// core::kMeshOverlayVertexRecords: position + state, weights, indices, normal.
static const uint kMeshOverlayVertexRecords = 4u;

MeshOverlayVertex MeshOverlayFetch(MeshOverlayData d, uint v, out uint state)
{
    let base = d.sections.x + v * kMeshOverlayVertexRecords;
    let p = gMeshOverlayElements[base];
    MeshOverlayVertex o;
    o.position = p.xyz;
    o.weights = gMeshOverlayElements[base + 1u];
    // Small integers, exact in a float.
    o.indices = uint4(gMeshOverlayElements[base + 2u] + 0.5);
    o.normal = gMeshOverlayElements[base + 3u].xyz;
    state = uint(p.w + 0.5);
    return o;
}

float3 MeshOverlaySrgbToLinear(float3 c)
{
    c = saturate(c);
    let lo = c / 12.92;
    let hi = pow((c + 0.055) / 1.055, float3(2.4, 2.4, 2.4));
    return lerp(hi, lo, step(c, float3(0.04045, 0.04045, 0.04045)));
}

// The colours arrive as display values; an sRGB target would encode them again.
float4 MeshOverlayOut(MeshOverlayData d, float4 c)
{
    if ((d.ctl.y & kMeshOverlayTargetEncodesSrgb) != 0u &&
        (d.ctl.y & kMeshOverlayColorsLinear) == 0u)
        c.rgb = MeshOverlaySrgbToLinear(c.rgb);
    return c;
}

float4 MeshOverlayStateColor(MeshOverlayData d, float4 base, uint state)
{
    let selected = (state & kMeshElementSelected) != 0u;
    let hovered = (state & kMeshElementHovered) != 0u;
    if (selected && hovered)
        return float4(lerp(d.selectedColor.rgb, float3(1, 1, 1), 0.35), d.selectedColor.a);
    if (selected)
        return d.selectedColor;
    if (hovered)
        return d.hoveredColor;
    return base;
}

// Outside the clip volume on x, so every corner of the element fails the same
// plane and the rasteriser drops the whole thing.
MeshOverlayVSOut MeshOverlayCulled()
{
    MeshOverlayVSOut o;
    o.position = float4(2.0, 2.0, 0.5, 1.0);
    o.color = float4(0, 0, 0, 0);
    o.rim = float4(0, 0, 0, 0);
    o.weight = 0;
    o.posed = float3(0, 0, 0);
    o.rest = float3(0, 0, 0);
    o.shape = float4(0, 0, 0, 0);
    o.facet = float3(0, 0, 0);
    o.normal = float3(0, 0, 0);
    return o;
}

// ---------------------------------------------------------------------------
// The weight views (EDIT_MODE_SKIN_DESIGN.md §4.2)
// ---------------------------------------------------------------------------

float3 MeshOverlaySlotColour(uint entry)
{
    return float3(float(entry & 0xFFu), float((entry >> 8) & 0xFFu),
                  float((entry >> 16) & 0xFFu)) / 255.0;
}

// The share of a lane that lands on the view's bone: all of it for the bone's
// own slot, 1/k for a pseudo slot of k bones holding it, and none otherwise —
// which is exactly what the game averages.
float MeshOverlayBoneShare(uint entry)
{
    if ((entry & kWeightSlotIsViewBone) == 0u)
        return 0.0;
    let count = max((entry & kWeightSlotCountMask) >> kWeightSlotCountShift, 1u);
    return 1.0 / float(count);
}

// Blue (a little) through cyan, green and yellow to red (all of it). Exactly 0
// is not tinted at all, so "no influence" and "a little" never look alike.
float3 MeshOverlayWeightRamp(float w)
{
    let t = saturate(w);
    if (t < 0.25) return lerp(float3(0.15, 0.30, 0.95), float3(0.10, 0.85, 0.95), t / 0.25);
    if (t < 0.50) return lerp(float3(0.10, 0.85, 0.95), float3(0.20, 0.85, 0.25), (t - 0.25) / 0.25);
    if (t < 0.75) return lerp(float3(0.20, 0.85, 0.25), float3(0.95, 0.90, 0.20), (t - 0.50) / 0.25);
    return lerp(float3(0.95, 0.90, 0.20), float3(0.95, 0.15, 0.15), (t - 0.75) / 0.25);
}

// A soft selection's weight as a colour: blue for a little, through cyan,
// green and yellow to @p top, the selection's own, for all of it; violet for a
// weight below none, which a bubble can give and which moves the other way.
// @p top is as the target wants it, and so is the result.
float3 MeshOverlaySoftRamp(float w, float3 top, bool toLinear)
{
    var low = float3(0.60, 0.25, 0.95);
    var high = low;
    var t = 0.0;
    if (w >= 0.0)
    {
        t = saturate(w) * 4.0;
        if (t < 1.0)      { low = float3(0.15, 0.35, 0.95); high = float3(0.10, 0.80, 0.95); }
        else if (t < 2.0) { low = float3(0.10, 0.80, 0.95); high = float3(0.20, 0.85, 0.25); t -= 1.0; }
        else if (t < 3.0) { low = float3(0.20, 0.85, 0.25); high = float3(0.95, 0.90, 0.20); t -= 2.0; }
        else              { low = float3(0.95, 0.90, 0.20); high = low; t -= 3.0; }
    }
    let atTop = w >= 0.75;
    var c = atTop ? low : lerp(low, high, t);
    if (toLinear)
        c = MeshOverlaySrgbToLinear(c);
    return atTop ? lerp(c, top, t) : c;
}

// How much of the ramp a weight takes over what is under it: none at 0, so the
// reach fades out where it ends.
float MeshOverlaySoftCover(float w)
{
    return saturate(abs(w) * 6.0);
}

// 1 grey, 2 green, 3 yellow, 4 orange, 5 to 8 purple; red past the limit.
float3 MeshOverlayCountColour(uint bones, uint limit)
{
    if (bones > limit) return float3(0.95, 0.15, 0.15);
    if (bones <= 1u)   return float3(0.70, 0.70, 0.72);
    if (bones == 2u)   return float3(0.20, 0.85, 0.25);
    if (bones == 3u)   return float3(0.95, 0.90, 0.20);
    if (bones == 4u)   return float3(0.95, 0.55, 0.15);
    return float3(0.65, 0.35, 0.90);
}

// One vertex's weight on the view's bone, through the slot table.
//
// The four lanes are written out rather than looped: fxc will not unroll a
// loop that indexes a vector by its own counter inside a switch, and every one
// of these sits in one.
float MeshOverlayBoneWeight(MeshOverlayVertex v)
{
    return v.weights.x * MeshOverlayBoneShare(gMeshOverlaySlots[v.indices.x & 0xFFu]) +
           v.weights.y * MeshOverlayBoneShare(gMeshOverlaySlots[v.indices.y & 0xFFu]) +
           v.weights.z * MeshOverlayBoneShare(gMeshOverlaySlots[v.indices.z & 0xFFu]) +
           v.weights.w * MeshOverlayBoneShare(gMeshOverlaySlots[v.indices.w & 0xFFu]);
}

uint MeshOverlaySlotBones(uint slot, float weight)
{
    let entry = gMeshOverlaySlots[slot & 0xFFu];
    return (weight > 0.0) ? max((entry & kWeightSlotCountMask) >> kWeightSlotCountShift, 1u) : 0u;
}

// The colour one vertex draws in, and (for the Bone view) the weight the pixel
// stage draws contours from. `tinted` is false where the view leaves the
// surface alone.
float3 MeshOverlayWeightColour(MeshOverlayData d, MeshOverlayVertex v, uint state,
                               out float weight, out bool tinted)
{
    let mode = d.ctl.w & kWeightViewModeMask;
    let limit = max((d.ctl.w >> kWeightViewLimitShift) & 0xFu, 1u);
    weight = 0.0;
    tinted = true;
    switch (mode)
    {
    case kWeightViewInfluences:
    {
        let sum = MeshOverlaySlotColour(gMeshOverlaySlots[v.indices.x & 0xFFu]) * v.weights.x +
                  MeshOverlaySlotColour(gMeshOverlaySlots[v.indices.y & 0xFFu]) * v.weights.y +
                  MeshOverlaySlotColour(gMeshOverlaySlots[v.indices.z & 0xFFu]) * v.weights.z +
                  MeshOverlaySlotColour(gMeshOverlaySlots[v.indices.w & 0xFFu]) * v.weights.w;
        let total = v.weights.x + v.weights.y + v.weights.z + v.weights.w;
        tinted = total > 0.0;
        return total > 0.0 ? sum / total : float3(0.5, 0.5, 0.5);
    }
    case kWeightViewCount:
    {
        // A pseudo slot counts the bones of its whole group.
        uint bones = MeshOverlaySlotBones(v.indices.x, v.weights.x) +
                     MeshOverlaySlotBones(v.indices.y, v.weights.y) +
                     MeshOverlaySlotBones(v.indices.z, v.weights.z) +
                     MeshOverlaySlotBones(v.indices.w, v.weights.w);
        // The document can hold more than the file does, so a vertex the host
        // flagged counts as past the limit whatever its lanes say.
        if ((state & kMeshElementFlagged) != 0u)
            bones = max(bones, limit + 1u);
        return MeshOverlayCountColour(bones, limit);
    }
    case kWeightViewProblems:
    {
        // Magenta where the host flagged it, grey everywhere else (§4.2). The
        // grey IS the answer: a model with nothing wrong has to look different
        // from the view being off, or "no problems" and "not looking" read the
        // same.
        let flagged = (state & kMeshElementFlagged) != 0u;
        return flagged ? float3(0.95, 0.20, 0.85) : float3(0.55, 0.55, 0.58);
    }
    case kWeightViewStretch:
        // The pixel stage measures it (shape.w == 4) and colours it there.
        return float3(1, 1, 1);
    default:
    {
        weight = MeshOverlayBoneWeight(v);
        tinted = weight > 0.0;
        return MeshOverlayWeightRamp(weight);
    }
    }
}

float4 MeshOverlayPixelToClip(MeshOverlayData d, float2 px, float4 anchor)
{
    return float4(px / d.viewport.xy * anchor.w, anchor.z - d.depth.x, anchor.w);
}

// What one overlay corner needs before any product code runs: the element's
// state, the (up to two) vertices to position, and where this corner sits.
struct MeshOverlayCorner
{
    uint state;
    uint vertex[2];
    uint corner;
};

// Six corners per edge, two triangles: (end, side).
static const float kMeshOverlayEdgeEnd[6] = { 0, 1, 1, 0, 1, 0 };
static const float kMeshOverlayEdgeSide[6] = { -1, -1, 1, -1, 1, 1 };

static const float2 kMeshOverlayQuad[6] = {
    float2(-1, -1), float2(1, -1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(-1, 1)
};

MeshOverlayCorner MeshOverlayResolveCorner(MeshOverlayData d, uint vid)
{
    MeshOverlayCorner c;
    switch (d.ctl.x)
    {
    case kMeshOverlayFaces:
    {
        let tri = gMeshOverlayElements[d.sections.z + vid / 3u];
        c.corner = vid % 3u;
        c.state = uint(tri.w + 0.5);
        c.vertex[0] = uint(tri[c.corner] + 0.5);
        c.vertex[1] = c.vertex[0];
        break;
    }
    case kMeshOverlayEdges:
    {
        let edge = gMeshOverlayElements[d.sections.y + vid / 6u];
        c.corner = vid % 6u;
        // What the ends and faces derive, and the edge's own state.
        c.state = uint(edge.z + 0.5) | uint(edge.w + 0.5);
        c.vertex[0] = uint(edge.x + 0.5);
        c.vertex[1] = uint(edge.y + 0.5);
        break;
    }
    default:
    {
        c.corner = vid % 6u;
        c.vertex[0] = vid / 6u;
        c.vertex[1] = c.vertex[0];
        let record = d.sections.x + c.vertex[0] * kMeshOverlayVertexRecords;
        c.state = uint(gMeshOverlayElements[record].w + 0.5);
        break;
    }
    }
    return c;
}

// A face corner drawn as a weight view: the surface itself, tinted by what
// skins it. The vertex's OWN state decides the Problems tint, not the face's.
MeshOverlayVSOut MeshOverlayWeightFace(MeshOverlayData d, MeshOverlayVertex v, uint vertexState,
                                       float3 posed, float4 clip)
{
    float weight;
    bool tinted;
    let rgb = MeshOverlayWeightColour(d, v, vertexState, weight, tinted);
    let opacity = float((d.ctl.w >> kWeightViewOpacityShift) & 0xFFu) / 255.0;

    MeshOverlayVSOut o;
    o.position = clip;
    // Over the product's own surface, so it has to win that depth.
    o.position.z -= d.depth.x;
    o.color = MeshOverlayOut(d, float4(rgb, tinted ? opacity : 0.0));
    o.rim = float4(0, 0, 0, 0);
    // The pixel stage draws contours from this, and has no constant buffer of
    // its own to read the bit from: a weight of -1 is "no contours here".
    o.weight = ((d.ctl.w & kWeightViewContours) != 0u && tinted) ? weight : -1.0;
    // Shape 4 is a weight face whose colour the pixel stage finishes; every
    // other view has its colour already.
    let stretchView = (d.ctl.w & kWeightViewModeMask) == kWeightViewStretch;
    o.posed = posed;
    o.rest = v.position;
    o.shape = float4(0, 0, 0, stretchView ? 4.0 : 0.0);
    o.facet = float3(0, 0, 0);
    o.normal = float3(0, 0, 0);
    return o;
}

// The group triangle @p tri is tinted as; 0 for none.
uint MeshOverlayGroup(MeshOverlayData d, uint tri)
{
    if (d.ext.z == kMeshNoFaceIds)
        return 0u;
    // By compare, as the face ids are: fxc will not take a dynamic index here.
    let four = gMeshOverlayElements[d.ext.z + tri / 4u];
    let k = tri & 3u;
    let id = k == 0u ? four.x : (k == 1u ? four.y : (k == 2u ? four.z : four.w));
    return uint(id + 0.5);
}

// core::MeshOverlayGroupColor: hues a golden-ratio step apart.
float3 MeshOverlayGroupColour(uint group)
{
    let h = frac(float(group) * 0.61803398875) * 6.0;
    let pure = saturate(float3(abs(h - 3.0) - 1.0, 2.0 - abs(h - 2.0), 2.0 - abs(h - 4.0)));
    return lerp(float3(1, 1, 1), pure, 0.75) * 0.95;
}

// Whether the ramp's display colours are to be made linear for this target.
bool MeshOverlaySoftLinear(MeshOverlayData d)
{
    return (d.ctl.y & (kMeshOverlayTargetEncodesSrgb | kMeshOverlayColorsLinear)) != 0u;
}

// What the pixel stage walks the ramp by, into @p o (MeshOverlayVSOut::posed).
MeshOverlayVSOut MeshOverlaySoftened(MeshOverlayData d, MeshOverlayVSOut o, float weight)
{
    o.weight = weight;
    o.posed = float3(1, MeshOverlaySoftLinear(d) ? 1 : 0, 0);
    o.rest = MeshOverlayOut(d, d.selectedColor).rgb;
    return o;
}

// A vertex's soft weight, the spare word of its record.
float MeshOverlaySoftWeight(MeshOverlayData d, uint v)
{
    return gMeshOverlayElements[d.sections.x + v * kMeshOverlayVertexRecords + 3u].w;
}

MeshOverlayVSOut MeshOverlayFace(MeshOverlayData d, MeshOverlayCorner c, float4 clip,
                                 float3 viewNormal, uint tri)
{
    if ((d.ctl.y & kMeshOverlaySoft) != 0u)
    {
        // A selected face says so itself, and so does the hovered one.
        if ((c.state & (kMeshElementSelected | kMeshElementHovered)) != 0u)
            return MeshOverlayCulled();
        MeshOverlayVSOut s = MeshOverlayCulled();
        s.position = clip;
        s.position.z -= d.depth.x;
        s.color = float4(0, 0, 0, 0.45);
        return MeshOverlaySoftened(d, s, MeshOverlaySoftWeight(d, c.vertex[0]));
    }
    if ((d.ctl.y & kMeshOverlayGroupFaces) != 0u)
    {
        let group = MeshOverlayGroup(d, tri);
        if (group == 0u)
            return MeshOverlayCulled();
        MeshOverlayVSOut g;
        g.position = clip;
        // A tint over the product's own surface, as a marked face is.
        g.position.z -= d.depth.x;
        g.color = MeshOverlayOut(d, float4(MeshOverlayGroupColour(group), 0.45));
        g.rim = float4(0, 0, 0, 0);
        g.weight = 0;
        g.posed = float3(0, 0, 0);
        g.rest = float3(0, 0, 0);
        g.shape = float4(0, 0, 0, 0);
        g.facet = float3(0, 0, 0);
        g.normal = float3(0, 0, 0);
        return g;
    }
    let markedOnly = (d.ctl.y & kMeshOverlayMarkedFacesOnly) != 0u;
    let marked = (c.state & (kMeshElementSelected | kMeshElementHovered)) != 0u;
    let flagged = (c.state & kMeshElementFlagged) != 0u;
    if (markedOnly && !marked && !flagged)
        return MeshOverlayCulled();

    MeshOverlayVSOut o;
    o.position = clip;
    float4 color;
    if (markedOnly)
    {
        // A tint over the product's own surface, so it has to win that depth.
        o.position.z -= d.depth.x;
        // A flagged face alone is the Problems view's magenta; a selection
        // over it keeps the selection's colour.
        color = marked ? MeshOverlayStateColor(d, float4(0, 0, 0, 0), c.state) : float4(0.95, 0.20, 0.85, 1.0);
        color.a *= 0.4;
    }
    else
    {
        if ((d.ctl.y & kMeshOverlayPullFaces) != 0u)
            o.position.z -= d.depth.x;
        color = d.faceColor;
        if (marked)
            color.rgb = lerp(color.rgb, MeshOverlayStateColor(d, color, c.state).rgb, 0.6);
    }
    let shaded = !markedOnly && (d.ctl.y & kMeshOverlayShadeFaces) != 0u;
    o.color = MeshOverlayOut(d, color);
    o.rim = float4(0, 0, 0, 0);
    o.weight = 0;
    o.posed = float3(0, 0, 0);
    o.rest = float3(0, 0, 0);
    o.shape = float4(0, 0, 0, shaded ? 3.0 : 0.0);
    o.facet = shaded ? clip.xyz * d.depth.yzw : float3(0, 0, 0);
    o.normal = shaded ? viewNormal : float3(0, 0, 0);
    return o;
}

MeshOverlayVSOut MeshOverlayEdge(MeshOverlayData d, MeshOverlayCorner c, float4 a, float4 b)
{
    if ((d.ctl.y & kMeshOverlayMarkedEdgesOnly) != 0u &&
        (c.state & (kMeshElementSelected | kMeshElementHovered)) == 0u)
        return MeshOverlayCulled();
    // A polygon draws as a polygon: its diagonals go, whatever a selected face
    // beside them derives, unless the display asks for them.
    let diagonal = (c.state & kMeshElementDiagonal) != 0u;
    if (diagonal && (d.ctl.y & kMeshOverlayHideDiagonals) != 0u)
        return MeshOverlayCulled();
    // Under a hard-edge display the Seam bit says "hard": bold, and the cage's
    // own colour. Every other edge steps back, so the shading under the cage
    // is what reads.
    let hardDisplay = (d.ctl.y & kMeshOverlayHardEdges) != 0u;
    let hardEdge = hardDisplay && (c.state & kMeshElementSeam) != 0u;
    let seam = !hardEdge && (c.state & (kMeshElementSeam | kMeshElementMark)) != 0u;
    let dashed = !hardEdge && (c.state & kMeshElementMark) != 0u && (c.state & kMeshElementSeam) == 0u;
    let seamColor = float4(float((d.ext.y >> 0u) & 255u), float((d.ext.y >> 8u) & 255u),
                           float((d.ext.y >> 16u) & 255u), float((d.ext.y >> 24u) & 255u)) / 255.0;
    var wire = seam ? seamColor
                    : ((diagonal && (d.ctl.y & kMeshOverlayShowDiagonals) != 0u) ? d.diagonalColor
                                                                                 : d.edgeColor);
    if (hardDisplay && !hardEdge)
        wire.a *= kMeshOverlaySoftEdge;
    if (a.w <= kMeshOverlayNearW && b.w <= kMeshOverlayNearW)
        return MeshOverlayCulled();
    // Slide an end that sits behind the eye up to it; the rasteriser's own near
    // clip takes the rest.
    if (a.w <= kMeshOverlayNearW)
        a = lerp(a, b, (kMeshOverlayNearW - a.w) / (b.w - a.w));
    else if (b.w <= kMeshOverlayNearW)
        b = lerp(b, a, (kMeshOverlayNearW - b.w) / (a.w - b.w));

    let pa = a.xy / a.w * d.viewport.xy;
    let pb = b.xy / b.w * d.viewport.xy;
    var dir = pb - pa;
    let len = length(dir);
    dir = (len > 1e-4) ? dir / len : float2(1, 0);
    let across = float2(-dir.y, dir.x);
    // One pixel past the width to feather into, half of one past each end.
    let bold = (c.state & kMeshOverlayBoldHovered) != 0u    ? 2.4
               : (c.state & kMeshOverlayBoldSelected) != 0u ? 1.8
               : (c.state & kMeshOverlayBoldMark) != 0u     ? 1.4
                                                            : 1.0;
    let width = hardEdge ? d.viewport.z * max(bold, 2.0) : d.viewport.z * bold;
    // The hover takes a rim of the opposite brightness, as a dot does: a pale
    // hover colour on a pale surface reads by it. A pixel each side, past the
    // width, so the colour keeps its own.
    let rimmed = (c.state & kMeshOverlayBoldHovered) != 0u;
    let rimWidth = rimmed ? 1.0 : 0.0;
    let halfWidth = width * 0.5 + rimWidth + 1.0;
    let atB = kMeshOverlayEdgeEnd[c.corner] > 0.5;
    let side = kMeshOverlayEdgeSide[c.corner];
    let px = (atB ? pb : pa) + across * side * halfWidth + dir * (atB ? 0.5 : -0.5);

    MeshOverlayVSOut o;
    o.position = MeshOverlayPixelToClip(d, px, atB ? b : a);
    let fill = MeshOverlayStateColor(d, wire, c.state);
    o.color = MeshOverlayOut(d, fill);
    let luma = dot(fill.rgb, float3(0.2126, 0.7152, 0.0722));
    o.rim = rimmed ? MeshOverlayOut(d, (luma > 0.5) ? float4(0, 0, 0, fill.a) : float4(1, 1, 1, fill.a))
                   : float4(0, 0, 0, 0);
    o.weight = 0;
    o.posed = float3(0, 0, 0);
    o.rest = float3(0, 0, 0);
    // .x the pixel distance along the edge from A, for a dashed mark; a dashed
    // line is still a line (.w < 1.5), marked by the quarter.
    let along = atB ? len + 0.5 : -0.5;
    o.shape = float4(along, side * halfWidth, width * 0.5 + rimWidth + 0.5, dashed ? 1.25 : 1.0);
    o.facet = float3(0, 0, 0);
    o.normal = float3(0, 0, 0);
    // Its own state is its colour; without one, a soft selection's.
    if ((d.ctl.y & kMeshOverlaySoft) != 0u &&
        (c.state & (kMeshElementSelected | kMeshElementHovered)) == 0u)
        o = MeshOverlaySoftened(d, o, MeshOverlaySoftWeight(d, atB ? c.vertex[1] : c.vertex[0]));
    return o;
}

MeshOverlayVSOut MeshOverlayDot(MeshOverlayData d, MeshOverlayCorner c, float4 clip)
{
    if (clip.w <= kMeshOverlayNearW)
        return MeshOverlayCulled();

    // The weight view's dots are per §2.5's Points setting: every vertex, only
    // the ones that ARE something, or none. A dense mesh's every-vertex dots
    // cover the very surface the heat is drawn on.
    if ((d.ctl.y & kMeshOverlayWeightDots) != 0u)
    {
        let points = (d.ctl.w >> kWeightViewPointsShift) & kWeightViewPointsMask;
        let stated = (c.state & (kMeshElementSelected | kMeshElementHovered |
                                 kMeshElementLocked | kMeshElementFlagged)) != 0u;
        if (points == kWeightPointsNone || (points == kWeightPointsSelected && !stated))
            return MeshOverlayCulled();
    }

    let bold = (c.state & kMeshOverlayBoldHovered) != 0u    ? 1.6
               : (c.state & kMeshOverlayBoldSelected) != 0u ? 1.3
                                                            : 1.0;
    let radius = d.viewport.w * 0.5 * bold;
    let offset = kMeshOverlayQuad[c.corner] * (radius + 1.0);
    var fill = MeshOverlayStateColor(d, d.vertexColor, c.state);
    // A dot says what the vertex is, under whatever the faces show: a locked
    // point is lock grey, a flagged one magenta, and a selected one keeps the
    // selection colour over both (EDIT_MODE_SKIN_DESIGN.md §4.3).
    let marked = (c.state & (kMeshElementSelected | kMeshElementHovered)) != 0u;
    if (!marked && (c.state & kMeshElementFlagged) != 0u)
        fill = float4(0.95, 0.20, 0.85, fill.a);
    else if (!marked && (c.state & kMeshElementLocked) != 0u)
        fill = float4(0.55, 0.55, 0.58, fill.a * 0.8);
    let soft = !marked && (d.ctl.y & kMeshOverlaySoft) != 0u ? MeshOverlaySoftWeight(d, c.vertex[0]) : 0.0;
    let cover = MeshOverlaySoftCover(soft);
    var shown = MeshOverlayOut(d, fill);
    if (cover > 0.0)
    {
        let top = MeshOverlayOut(d, d.selectedColor).rgb;
        shown.rgb = lerp(shown.rgb, MeshOverlaySoftRamp(soft, top, MeshOverlaySoftLinear(d)), cover);
        fill.rgb = lerp(fill.rgb, MeshOverlaySoftRamp(soft, d.selectedColor.rgb, false), cover);
    }
    // A ring of the opposite brightness keeps a dot readable on any surface.
    let luma = dot(fill.rgb, float3(0.2126, 0.7152, 0.0722));
    let rim = (luma > 0.5) ? float4(0, 0, 0, fill.a) : float4(1, 1, 1, fill.a);

    MeshOverlayVSOut o;
    o.position = MeshOverlayPixelToClip(d, clip.xy / clip.w * d.viewport.xy + offset, clip);
    o.color = shown;
    o.rim = MeshOverlayOut(d, rim);
    o.weight = 0;
    o.posed = float3(0, 0, 0);
    o.rest = float3(0, 0, 0);
    o.shape = float4(offset, radius + 0.5, 2);
    o.facet = float3(0, 0, 0);
    o.normal = float3(0, 0, 0);
    return o;
}

// The face triangle @p tri draws: its id from the host, or the triangle itself.
uint MeshOverlayFaceId(MeshOverlayData d, uint tri)
{
    if (d.ext.x == kMeshNoFaceIds)
        return tri;
    // Components picked by compare, not by a dynamic index: fxc's internal
    // "operand type mismatch" on the latter.
    let four = gMeshOverlayElements[d.ext.x + tri / 4u];
    let k = tri & 3u;
    let id = k == 0u ? four.x : (k == 1u ? four.y : (k == 2u ? four.z : four.w));
    return uint(id + 0.5);
}

// Whether @p id is one of the hover's ids from @p begin up to @p end.
bool MeshOverlayHoverHas(MeshOverlayData d, uint id, uint begin, uint end)
{
    [loop]
    for (uint j = begin / 4u; j * 4u < end; ++j)
    {
        let q = d.hover[j];
        let at = j * 4u;
        if ((q.x == id && at >= begin && at < end) || (q.y == id && at + 1u >= begin && at + 1u < end) ||
            (q.z == id && at + 2u >= begin && at + 2u < end) || (q.w == id && at + 3u >= begin && at + 3u < end))
            return true;
    }
    return false;
}

// The hover, drawn Hovered as a mark is: a vertex its dot, an edge its own
// segment, a face every triangle of its polygon and the edges round it.
uint MeshOverlayHoverState(MeshOverlayData d, MeshOverlayCorner c, uint vid)
{
    let count = min(d.sections.w & 0xFFu, 64u);
    if (count == 0u)
        return 0u;
    let kind = (d.sections.w >> 8u) & 0xFFu;
    let outline = min((d.sections.w >> 16u) & 0xFFu, 64u - count);
    uint id = 0xFFFFFFFFu;
    uint begin = 0u;
    uint end = count;
    if (d.ctl.x == kMeshOverlayFaces && kind == kMeshElementKindFace)
        id = MeshOverlayFaceId(d, vid / 3u);
    else if (d.ctl.x == kMeshOverlayEdges && kind == kMeshElementKindEdge)
        id = vid / 6u;
    else if (d.ctl.x == kMeshOverlayEdges && outline != 0u)
    {
        id = vid / 6u;
        begin = count;
        end = count + outline;
    }
    else if (d.ctl.x == kMeshOverlayVertices && kind == kMeshElementKindVertex)
        id = c.vertex[0];
    return (id != 0xFFFFFFFFu && MeshOverlayHoverHas(d, id, begin, end)) ? kMeshElementHovered : 0u;
}

public MeshOverlayVSOut MeshOverlayVertexStage<S : IMeshOverlaySkin>(MeshOverlayData d, uint vid)
{
    var c = MeshOverlayResolveCorner(d, vid);
    // The geoset's mark is one more element state (core::MeshOverlayResolveState),
    // and so is the hover. Bold is taken before the mark joins in.
    let own = c.state | MeshOverlayHoverState(d, c, vid);
    let bold = ((own & kMeshElementHovered) != 0u ? kMeshOverlayBoldHovered : 0u) |
               ((own & kMeshElementSelected) != 0u ? kMeshOverlayBoldSelected : 0u) |
               ((d.ctl.z & kMeshElementHovered) != 0u ? kMeshOverlayBoldMark : 0u);
    c.state = own | d.ctl.z | bold;
    if ((c.state & kMeshElementHidden) != 0u)
        return MeshOverlayCulled();

    // The product's vertex code runs from this one site. fxc inlines every
    // call, and a skinning loop inlined once per element kind is more than it
    // will unroll.
    float4 clip[2];
    uint vertexState[2];
    MeshOverlayVertex vertex[2];
    // A face's second position is its first moved along the normal, through
    // the same skinning: every product's clip position is affine in the
    // vertex, so the two apart are the skinned normal, mapped as the facet is.
    let faces = d.ctl.x == kMeshOverlayFaces;
    [unroll]
    for (int k = 0; k < 2; ++k)
    {
        vertex[k] = MeshOverlayFetch(d, c.vertex[k], vertexState[k]);
        if (k == 1 && faces)
            vertex[k].position += vertex[k].normal;
        clip[k] = S.ClipPosition(vertex[k]);
    }

    if ((d.ctl.y & kMeshOverlayWeightFaces) != 0u && d.ctl.x == kMeshOverlayFaces)
    {
        let stretchView = (d.ctl.w & kWeightViewModeMask) == kWeightViewStretch;
        let posed = stretchView ? S.PosedPosition(vertex[0]) : float3(0, 0, 0);
        // The vertex's own state, plus the geoset's mark: the face's state
        // says nothing about what skins this corner.
        return MeshOverlayWeightFace(d, vertex[0], vertexState[0] | d.ctl.z, posed, clip[0]);
    }

    switch (d.ctl.x)
    {
    case kMeshOverlayFaces:
        return MeshOverlayFace(d, c, clip[0], (clip[1].xyz - clip[0].xyz) * d.depth.yzw, vid / 3u);
    case kMeshOverlayEdges: return MeshOverlayEdge(d, c, clip[0], clip[1]);
    default: return MeshOverlayDot(d, c, clip[0]);
    }
}

// -50% blue, rest white, +100% red (EDIT_MODE_SKIN_DESIGN.md §4.2).
float3 MeshOverlayStretchColour(float stretch)
{
    let t = saturate(stretch < 0.0 ? 0.5 + stretch : 0.5 + stretch * 0.5);
    return (t < 0.5) ? lerp(float3(0.20, 0.35, 0.95), float3(1, 1, 1), t / 0.5)
                     : lerp(float3(1, 1, 1), float3(0.95, 0.20, 0.20), (t - 0.5) / 0.5);
}

// A see-through face: thin face-on and dense edge-on, as an X-ray is, so the
// outlines and folds read through it; a little darker as it turns away, so
// the facets of one colour still read as a shape.
float4 MeshOverlayShadeFace(float4 c, float facing)
{
    return float4(c.rgb * (0.8 + 0.2 * facing), saturate(c.a * (1.75 - 1.25 * facing)));
}

[shader("fragment")]
float4 psMeshOverlay(MeshOverlayVSOut input) : SV_Target
{
    // Before any branch: a derivative under control flow that differs between
    // neighbouring pixels is undefined, and WGSL will not compile one.
    let across = ddx(input.facet);
    let down = ddy(input.facet);
    // How far this pixel's neighbourhood spans posed against at rest: the
    // square root of the area ratio, which is the edge ratio for any uniform
    // stretch and the mean of the two for a shear.
    let posedArea = length(cross(ddx(input.posed), ddy(input.posed)));
    let restArea = length(cross(ddx(input.rest), ddy(input.rest)));
    let stretch = (restArea > 1e-12) ? sqrt(posedArea / restArea) - 1.0 : 0.0;

    if (input.shape.w > 3.5)
    {
        // A Stretch face: the colour is this pixel's own measurement.
        return float4(MeshOverlayStretchColour(stretch), input.color.a);
    }

    // A soft selection's face or line: its own colour, and the ramp's by how
    // much of it the weight here takes.
    let softened = input.posed.x > 0.5;
    var color = input.color;
    if (softened)
    {
        let ramp = MeshOverlaySoftRamp(input.weight, input.rest, input.posed.y > 0.5);
        let cover = MeshOverlaySoftCover(input.weight);
        color = input.shape.w < 0.5 ? float4(ramp, color.a * cover) : float4(lerp(color.rgb, ramp, cover), color.a);
    }

    if (input.shape.w < 0.5)
    {
        if (softened)
            return color;
        // Iso-lines every 0.1 of the Bone view's weight, a pixel wide whatever
        // the zoom: a harsh transition shows as lines packed together
        // (EDIT_MODE_SKIN_DESIGN.md §4.2).
        if (input.weight > 0.0)
        {
            let band = input.weight * 10.0;
            let width = max(abs(ddx(band)) + abs(ddy(band)), 1e-5);
            let line = abs(frac(band) - 0.5) / width;
            let contour = 1.0 - saturate(line - 0.5);
            if (contour > 0.0)
                return float4(lerp(input.color.rgb, float3(0.05, 0.05, 0.05), contour * 0.75),
                              max(input.color.a, contour * 0.6));
        }
        return input.color;
    }

    if (input.shape.w > 2.5)
    {
        // The vertex normals, or where the geoset has none the facet's:
        // core::MeshOverlayFacing, which the G0 test holds to the view normal.
        let smooth = length(input.normal);
        let n = cross(across, down);
        let len = length(n);
        let facing = (smooth > 1e-20) ? abs(input.normal.z) / smooth
                     : (len > 1e-20)  ? abs(n.z) / len
                                      : 1.0;
        return MeshOverlayShadeFace(input.color, facing);
    }

    if (input.shape.w < 1.5)
    {
        // Coverage across the line: full inside the width, a pixel of falloff.
        let cover = saturate(input.shape.z - abs(input.shape.y));
        if (cover <= 0.0)
            discard;
        // A mark that is not yet a cut: on for half the period, off for half.
        if (input.shape.w > 1.1 && frac(input.shape.x / kMeshOverlayDashPx) < 0.5)
            discard;
        // A rimmed line's outer pixel each side is its rim, as a dot's is.
        if (input.rim.a > 0.0)
        {
            let inner = saturate(input.shape.z - 1.0 - abs(input.shape.y));
            let c = lerp(input.rim, input.color, inner);
            return float4(c.rgb, c.a * cover);
        }
        return float4(color.rgb, color.a * cover);
    }

    let r = length(input.shape.xy);
    let cover = saturate(input.shape.z - r);
    if (cover <= 0.0)
        discard;
    // The outer pixel of the dot is its rim.
    let inner = saturate(input.shape.z - 1.0 - r);
    let c = lerp(input.rim, input.color, inner);
    return float4(c.rgb, c.a * cover);
}
