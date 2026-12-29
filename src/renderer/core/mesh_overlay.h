#pragma once

// Mesh overlay, device-free half: the edges, vertex dots and flat faces the
// wireframe debug views draw, and the per-element state a model editor will
// select with (DEBUG_VIEW_DESIGN.md §9). The shader half is
// shaders/mesh_overlay.slang, the GPU half renderer/mesh_overlay/.
//
// An element is named in its geoset's own numbering: vertex v is the v-th
// vertex the geoset uploaded, face f the triangle at indices[3f .. 3f+2], and
// edge e the e-th of BuildMeshEdges' list. That is the numbering an editor edits
// in, and nothing here renumbers it. An edge draws its own flags
// (MeshElementKind::Edge) ORed with what it derives from its ends and the faces
// beside it (MeshEdgeState), so a selected face still outlines itself.

#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::renderer::core {

struct DisplayCurve;

// One byte per vertex and per face. Bits, so a hovered selection is both.
enum MeshElementFlag : u8 {
    kMeshElementSelected = 1u << 0,
    kMeshElementHovered = 1u << 1,
    // Not drawn by the overlay. The surface itself is the product's to hide.
    kMeshElementHidden = 1u << 2,
    // A skin edit passes over this vertex (EDIT_MODE_SKIN_DESIGN.md §6.2): it
    // draws dimmed, with a lock-grey dot.
    kMeshElementLocked = 1u << 3,
    // The Problems view tints it (§4.2). What counts as a problem is the
    // host's, as every element state is.
    kMeshElementFlagged = 1u << 4,
    // An edge inside one polygon: its two drawn triangles share a face id
    // (EDIT_MODE_MODELLING_DESIGN.md §6.2). Packed from the geoset's face ids,
    // never set by a host; an element display culls it, or draws it in its own
    // colour under `diagonals`.
    kMeshElementDiagonal = 1u << 5,
    // A UV cut (EDIT_MODE_UV_DESIGN.md §10.2): the edge draws in the seam
    // colour, solid. Edges only.
    kMeshElementSeam = 1u << 6,
    // A UV mark that is not yet a cut: the seam colour, dashed. Edges only.
    kMeshElementMark = 1u << 7,
};

enum class MeshElementKind : u8 { Vertex = 0, Face = 1, Edge = 2 };

// One geoset's element states. An empty vector is "no element of that kind
// carries a flag", which is every geoset nobody has selected in.
struct MeshElementStates {
    std::vector<u8> vertices;
    std::vector<u8> faces;
    std::vector<u8> edges; ///< Indexed like MeshOverlaySource::Edges().

    bool Empty() const {
        return vertices.empty() && faces.empty() && edges.empty();
    }
};

// Applies `flags` under `mask` to the listed elements: state = (state & ~mask)
// | (flags & mask). Grows the vector to `elementCount` on first use; ids past it
// are ignored. Returns whether anything changed.
bool SetMeshElementFlags(MeshElementStates& states, MeshElementKind kind, u32 elementCount,
                         std::span<const u32> ids, u8 mask, u8 flags);

inline constexpr u32 kMeshNoFace = 0xFFFFFFFFu;

// A unique undirected edge (a < b) and the first two faces that share it.
struct MeshEdge {
    u32 a = 0;
    u32 b = 0;
    u32 faces[2] = {kMeshNoFace, kMeshNoFace};
};

// The unique edges of a triangle list, in first-seen order. A degenerate
// triangle contributes only its real edges; an index at or past `vertexCount`
// drops the triangle.
std::vector<MeshEdge> BuildMeshEdges(std::span<const u32> indices, u32 vertexCount);

// Selected or hovered when both ends are, or when a face beside it is; hidden
// when an end is, or when every face beside it is.
u8 MeshEdgeState(const MeshEdge& edge, const MeshElementStates& states);

// Whether any face is selected or hovered — the tint pass is skipped otherwise.
bool AnyMarkedFace(const MeshElementStates& states);

// Whether any vertex or face is selected or hovered.
bool AnyMarkedElement(const MeshElementStates& states);

// Whether any element carries any flag at all — including Locked and Flagged,
// which nothing draws a mark for. What tells a geoset whose states all cleared
// from one nobody has touched (EDIT_MODE_SKIN_DESIGN.md §4.5).
bool AnyElementFlag(const MeshElementStates& states);

// A whole geoset's state (EDIT_MODE_MESH_DESIGN.md §4.1): the element flags'
// vocabulary, one value per geoset, which the overlay ORs into every element of
// it in the shader. Changing one writes a constant, never a buffer.
struct GeosetMark {
    i32 geosetId = -1;
    u8 flags = 0; ///< kMeshElementSelected | kMeshElementHovered.

    bool operator==(const GeosetMark&) const = default;
};

// The mark `marks` (sorted by geoset id) gives `geosetId`; 0 for none.
u8 GeosetMarkOf(std::span<const GeosetMark> marks, i32 geosetId);

// What an element is drawn as: its own state with its geoset's mark ORed in,
// exactly as MeshOverlayVertexStage does before anything reads the state.
inline constexpr u32 MeshOverlayResolveState(u32 elementState, u32 mark) {
    return elementState | mark;
}

// Where each section starts in the element buffer (MeshOverlayData::sections).
// Every element is float4: kMeshOverlayVertexRecords per vertex (position +
// state, weights, indices, normal + soft weight), one per edge (a, b, derived state, own
// state), one per face (a, b, c, state), and, when the host gave face ids, one
// per four triangles (their face ids, in order), and the same again for face
// groups.
inline constexpr u32 kMeshOverlayVertexRecords = 4;

struct MeshOverlayLayout {
    u32 vertexBase = 0;
    u32 edgeBase = 0;
    u32 faceBase = 0;
    u32 faceIdBase = 0;
    u32 groupBase = 0;
    u32 elementCount = 0;
    u32 vertexCount = 0;
    u32 edgeCount = 0;
    u32 faceCount = 0;
    u32 faceIdCount = 0; ///< float4s; 0 when there are no face ids.
    u32 groupCount = 0;  ///< float4s; 0 when there are no face groups.
};

MeshOverlayLayout MeshOverlayLayoutFor(u32 vertexCount, u32 edgeCount, u32 faceCount,
                                       bool faceIds = false, bool faceGroups = false);

// What `MeshOverlayCbData::faceIdBase` says when the geoset has no face ids: a
// hovered face is then matched by its triangle number.
inline constexpr u32 kMeshNoFaceIds = 0xFFFFFFFFu;

// How many elements one hover names at most, its outline's edges included:
// four per uint4, sixteen of them.
inline constexpr u32 kMeshHoverMax = 64;

// A geoset whose elements draw in every view, over whatever the frame's style
// says (EDIT_MODE_MODELLING_DESIGN.md §6.2): a modelling level's own display.
struct GeosetElementDisplay {
    i32 geosetId = -1;
    bool cage = false;      ///< Every edge that is not a diagonal, in the neutral wire colour.
    bool dots = false;      ///< Vertex dots.
    bool diagonals = false; ///< Diagonals too, in their own colour (Turn).
    bool xray = false;      ///< Cage and dots without the depth test (the viewport's Backfaces).
    /// An edge flagged Seam is a hard edge here: twice the cage's width, in the
    /// cage's own colour (EDIT_MODE_NORMALS_DESIGN.md §6.3). No state bit was
    /// free for it, and the workspace that shows hard edges shows no UV cuts.
    bool hardEdges = false;
    /// Each triangle tinted by its group's colour (`SetGeosetFaceGroups`),
    /// under the selection's and the hover's; group 0 is left untinted.
    bool groups = false;
    /// The faces, edges and dots a soft selection reaches in a ramp from the
    /// selection's colour down to blue, by each vertex's share of the move
    /// (`SetGeosetSoftWeights`), under the selection's own and the hover's.
    bool soft = false;
    /// What is left of a cage or dots switched off: the edges, or the vertices,
    /// that are selected or hovered, in every view.
    bool markedEdges = false;
    bool markedDots = false;

    bool operator==(const GeosetElementDisplay&) const = default;
};

// What the packer reads. The two bone spans are four bytes per vertex, or empty
// for a rigid geoset; weights are UNORM bytes, divided here exactly as the input
// stage divides them.
struct MeshOverlayGeometry {
    std::span<const Vector3f> positions;
    /// Packed as zero when absent, which the shader draws flat.
    std::span<const Vector3f> normals;
    std::span<const u8> boneWeights;
    std::span<const u8> boneIndices;
    std::span<const u32> indices;
    std::span<const MeshEdge> edges;
    /// Per triangle, the face it draws (the host's numbering); empty for none.
    /// An edge whose two triangles share one is packed as a Diagonal.
    std::span<const u32> faceIds;
    /// Per triangle, the group it is tinted as; 0 for none. Empty for no tint.
    std::span<const u32> faceGroups;
    /// Per vertex, its share of a soft move; empty for none.
    std::span<const f32> softWeights;
};

// Fills `out` (layout.elementCount * 4 floats). `states` may be null.
void PackMeshOverlay(std::span<f32> out, const MeshOverlayGeometry& geometry,
                     const MeshElementStates* states, const MeshOverlayLayout& layout);

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

struct MeshOverlayStyle {
    // Faces in the view's face colour, drawn by the overlay instead of the
    // product's surfaces.
    bool faces = false;
    bool edges = false;
    bool vertices = false;
    // Depth-tested against the scene, so the far side of a mesh hides.
    bool occluded = false;
    // The faces blend and write no depth, so what lies behind the mesh shows
    // through it.
    bool translucent = false;
    // Of the translucent faces only the nearest at each pixel blends: they lay
    // a depth of their own first, in a pass of their own, so the layers behind
    // never add up and nothing drawn after them is tested against it
    // (MeshOverlayRenderer::BeginFacePass).
    bool nearest = false;
    // The faces are lit by how squarely they face the eye rather than flat,
    // which is what lets a mesh of one colour read as a shape.
    bool shaded = false;
    // Marked geometry — geoset marks, marked elements and ghosts — is drawn
    // whatever the view (EDIT_MODE_MESH_DESIGN.md §4.2). On its own it draws
    // nothing else; beside a wireframe style it changes nothing, because there
    // a mark is one more element state.
    bool marks = false;
    // The weight views (EDIT_MODE_SKIN_DESIGN.md §4.4): faces tinted by the
    // weight colour at the view's opacity, and dots for the element states.
    // Like `marks`, it draws whatever the view is, and adds nothing else.
    bool weights = false;
    // The edges were asked for OVER the view rather than by it (the host's
    // Edges toggle, core::ResolveDebugFrame). Over drawn surfaces they are the
    // dark edge the unshaded and white-mesh wireframes draw; where the view
    // draws none they are the wire that reads against the background. In a
    // tonemapped frame they take the values that survive it, as marks do.
    bool edgesOver = false;
    // The same for the dots (the host's Vertices toggle).
    bool verticesOver = false;

    bool Any() const {
        return faces || edges || vertices || marks || weights;
    }
    // Only marked geometry: every other geoset is skipped before it packs.
    // A weight view covers the whole model, so it is not marks alone
    // (EDIT_MODE_SKIN_DESIGN.md §4.4) — without this an unselected geoset would
    // be skipped and its heat would simply not be drawn.
    bool MarksOnly() const {
        return marks && !weights && !faces && !edges && !vertices;
    }
};

inline constexpr MeshOverlayStyle MeshOverlayStyleFor(DebugView v) {
    MeshOverlayStyle s;
    switch (v) {
    case DebugView::Wireframe:
        s.edges = true;
        break;
    case DebugView::WireframeVertices:
    case DebugView::WireframeWhite:
        s.edges = true;
        s.vertices = v == DebugView::WireframeVertices;
        s.occluded = true;
        break;
    case DebugView::WireframeTeamColor:
        s.faces = true;
        s.edges = true;
        s.occluded = true;
        break;
    case DebugView::SeeThrough:
        s.faces = true;
        s.translucent = true;
        s.nearest = true;
        s.shaded = true;
        break;
    default:
        break;
    }
    return s;
}

// MeshOverlayData::ctl.x
enum class MeshOverlayPass : u32 { Faces = 0, Edges = 1, Vertices = 2 };

// MeshOverlayData::ctl.y
inline constexpr u32 kMeshOverlayTargetEncodesSrgb = 1u;
inline constexpr u32 kMeshOverlayMarkedFacesOnly = 2u;
inline constexpr u32 kMeshOverlayShadeFaces = 4u;
// Edges pass that draws only the marked edges (a marked geoset's, or one a
// marked element touches) — the outline a mark draws in a shaded view.
inline constexpr u32 kMeshOverlayMarkedEdgesOnly = 8u;
// The colours are already the linear values the target wants (an HDR scene a
// tonemap follows), so the display-to-linear conversion is skipped.
inline constexpr u32 kMeshOverlayColorsLinear = 16u;
// Full faces pull toward the eye as marked ones do: a ghost wins against a
// shown surface at its own depth and still loses to one in front of it.
inline constexpr u32 kMeshOverlayPullFaces = 32u;
// Faces tinted by the weight view in `MeshOverlayCbData::weightView`, from the
// record's own weights and slots and the slot table at vertex t18 (§4.1).
inline constexpr u32 kMeshOverlayWeightFaces = 64u;
// The weight view's own dot pass, which draws only the vertices §2.5's Points
// setting asks for. Set on the Vertices pass the weight block issues, never on
// a wireframe view's own.
inline constexpr u32 kMeshOverlayWeightDots = 128u;
// An element display's edges (EDIT_MODE_MODELLING_DESIGN.md §6.2): diagonals
// culled, or drawn in the Diagonal colour. Neither outside a displayed geoset,
// so no diagonal leaks into another workspace's Wireframe.
inline constexpr u32 kMeshOverlayHideDiagonals = 256u;
inline constexpr u32 kMeshOverlayShowDiagonals = 512u;
// An element display's hard edges: a Seam-flagged edge at twice the width, in
// the edge colour (`GeosetElementDisplay::hardEdges`).
inline constexpr u32 kMeshOverlayHardEdges = 1024u;
// A faces pass that tints each triangle by its group and draws nothing for
// group 0 (`GeosetElementDisplay::groups`).
inline constexpr u32 kMeshOverlayGroupFaces = 2048u;
// A soft selection's colours (`GeosetElementDisplay::soft`): on a faces pass,
// the tint alone; on the cage and the dots, over their own colour.
inline constexpr u32 kMeshOverlaySoft = 4096u;

/// The display colour of face group @p group, as mesh_overlay.slang derives it:
/// hues a golden-ratio step apart, so neighbouring numbers never look alike.
inline void MeshOverlayGroupColor(u32 group, f32 out[3]) {
    const f32 turn = static_cast<f32>(group) * 0.61803398875f;
    const f32 h = (turn - static_cast<f32>(static_cast<u32>(turn))) * 6.0f;
    const auto clamp01 = [](f32 v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
    const auto absf = [](f32 v) { return v < 0.0f ? -v : v; };
    const f32 pure[3] = {clamp01(absf(h - 3.0f) - 1.0f), clamp01(2.0f - absf(h - 2.0f)),
                         clamp01(2.0f - absf(h - 4.0f))};
    for (i32 i = 0; i < 3; ++i)
        out[i] = (1.0f + (pure[i] - 1.0f) * 0.75f) * 0.95f;
}

// Display colours, 0..1 with alpha.
struct MeshOverlayColors {
    f32 face[4] = {0, 0, 0, 1};
    f32 edge[4] = {0, 0, 0, 1};
    f32 vertex[4] = {0, 0, 0, 1};
    f32 selected[4] = {1.0f, 0.55f, 0.1f, 1.0f};
    f32 hovered[4] = {1.0f, 0.85f, 0.35f, 1.0f};
    f32 diagonal[4] = {0.35f, 0.62f, 0.95f, 0.9f};
    /// The neutral wire colour a modelling level's cage draws in whatever the
    /// view (EDIT_MODE_MODELLING_DESIGN.md §6.2): the Wireframe's edge, which
    /// reads against the background. Host-side only; it rides `edgeColor`.
    f32 wire[4] = {0.85f, 0.87f, 0.90f, 1.0f};
    /// A UV cut or mark (EDIT_MODE_UV_DESIGN.md §10.2). Rides `ext.y` packed
    /// as RGBA8, so the constant buffer keeps its shape on every backend.
    f32 seam[4] = {0.92f, 0.31f, 0.27f, 1.0f};
};

/// @p c as r | g << 8 | b << 16 | a << 24, each channel clamped: how the seam
/// colour rides a spare word of the constant buffer.
inline u32 PackOverlayColor(const f32 (&c)[4]) {
    u32 out = 0;
    for (u32 i = 0; i < 4; ++i) {
        const f32 v = c[i] < 0.0f ? 0.0f : (c[i] > 1.0f ? 1.0f : c[i]);
        out |= static_cast<u32>(v * 255.0f + 0.5f) << (8u * i);
    }
    return out;
}

/// A mark colour the host left to the overlay: `MeshOverlayColors`' own.
inline constexpr u32 kMeshMarkUnset = 0xFF000000u;

// Colours are packed r | g << 8 | b << 16, as Actor::teamColor and the
// background setting store them. A bare wireframe has only the background to
// read against, so its edges take the opposite brightness.
//
// `hdrExposure` > 0 asks for linear HDR values that the ACES tonemap at that
// exposure maps back onto these colours' hue (core/tonemap_math.h) — for marks
// drawn into an HDR scene the tonemap follows, so that a selected mesh in HD is
// the Nodes markers' orange, not the curve's red. A colour whose brightest
// channel would need a scene value past 1 is dimmed in linear until it needs 1
// exactly: the curve never reaches 1, and the ~7.0 a display red of 1 needs
// swamps every blended pixel and blooms. The orange comes out ~9% darker.
//
// `selectedRgb` and `hoveredRgb` are the host's own colours for a selected
// element and the one under the pointer, packed the same way; kMeshMarkUnset
// leaves the struct's.
MeshOverlayColors MeshOverlayColorsFor(DebugView view, u32 teamColorRgb, u32 backgroundRgb,
                                       f32 hdrExposure = 0.0f, u32 selectedRgb = kMeshMarkUnset,
                                       u32 hoveredRgb = kMeshMarkUnset);
// The same through the frame's own curve (a StarCraft II frame's is not ACES).
MeshOverlayColors MeshOverlayColorsFor(DebugView view, u32 teamColorRgb, u32 backgroundRgb,
                                       const DisplayCurve& hdr, u32 selectedRgb = kMeshMarkUnset,
                                       u32 hoveredRgb = kMeshMarkUnset);
// The display values alone, which is what the colours are with no exposure.
MeshOverlayColors MeshOverlayDisplayColors(DebugView view, u32 teamColorRgb, u32 backgroundRgb,
                                           u32 selectedRgb = kMeshMarkUnset,
                                           u32 hoveredRgb = kMeshMarkUnset);

// Clip-space z an overlay element subtracts to win against its own surface:
// `fraction` of the eye distance at every depth. For either handedness of
// Matrix44f::perspective_fov_*, |P[3][2]| = fn / (f - n), and moving a point a
// fraction k toward the eye moves NDC z by k * fn / ((f - n) * w).
//
// An orthographic projection (its last diagonal term is 1) has no eye distance
// in it and no divide: the pull is `fraction` of three half heights of the view,
// about what a perspective one of that height is seen from, as clip z.
inline f32 MeshOverlayDepthPull(const Matrix44f& projection, f32 fraction) {
    const auto size = [](f32 v) { return v < 0.0f ? -v : v; };
    if (projection.data[3][3] != 0.0f)
        return fraction * 3.0f * size(projection.data[2][2]) / size(projection.data[1][1]);
    return fraction * size(projection.data[3][2]);
}

// What a shaded face scales its clip position by: the reciprocal of the
// projection's diagonal. A clip position is an affine function of the view-space
// one, so scaled this way it is the view-space position plus a constant, and its
// screen derivatives span the face in view space. The camera builds no
// off-centre frustum, so the diagonal is the whole of the linear part that
// matters here.
inline void MeshOverlayClipToView(const Matrix44f& projection, f32 out[3]) {
    for (i32 i = 0; i < 3; ++i) {
        const f32 d = projection.data[i][i];
        out[i] = (d > 1e-12f || d < -1e-12f) ? 1.0f / d : 0.0f;
    }
}

// A shaded face's facing term, as psMeshOverlay takes it from two directions
// across the face in (scaled) view space: 1 face-on, 0 edge-on, either side.
inline f32 MeshOverlayFacing(const Vector3f& across, const Vector3f& down) {
    const Vector3f n = whiteout::cross(across, down);
    const f32 length = n.length();
    return length > 1e-20f ? (n.z < 0.0f ? -n.z : n.z) / length : 0.0f;
}

// MeshOverlayData in shaders/mesh_overlay.slang.
struct MeshOverlayCbData {
    u32 pass = 0;
    u32 flags = 0;
    u32 mark = 0; ///< ctl.z: the geoset's GeosetMark flags, ORed into every element.
    /// ctl.w: the weight view, packed by `core::PackWeightView` (weight_slots.h).
    u32 weightView = 0;
    u32 vertexBase = 0;
    u32 edgeBase = 0;
    u32 faceBase = 0;
    /// sections.w: how many `hoverIds` count (low byte), their
    /// MeshElementKind above it, and above that how many edge ids follow them.
    u32 hover = 0;
    f32 halfViewport[2] = {0, 0};
    f32 edgeWidth = 1.0f;
    f32 vertexSize = 6.0f;
    f32 depthPull = 0.0f;
    f32 clipToView[3] = {0, 0, 0};
    f32 faceColor[4] = {0, 0, 0, 1};
    f32 edgeColor[4] = {0, 0, 0, 1};
    f32 vertexColor[4] = {0, 0, 0, 1};
    f32 selectedColor[4] = {0, 0, 0, 1};
    f32 hoveredColor[4] = {0, 0, 0, 1};
    f32 diagonalColor[4] = {0, 0, 0, 1};
    /// ext.x: where the face ids start, or kMeshNoFaceIds.
    u32 faceIdBase = kMeshNoFaceIds;
    /// ext.y: the seam colour, `PackOverlayColor`.
    u32 seamColor = 0;
    /// ext.z: where the face groups start, or kMeshNoFaceIds.
    u32 groupBase = kMeshNoFaceIds;
    u32 extReserved = 0;
    /// The hovered elements (uint4 hover[16] in the shader): a change writes
    /// the constant, never the element buffer.
    u32 hoverIds[kMeshHoverMax] = {};
};

// sections.w for a hover of @p count elements of @p kind, and @p outline edges
// drawn Hovered beside them (a polygon's own), as many as fit after them.
inline constexpr u32 PackMeshHover(MeshElementKind kind, u32 count, u32 outline = 0) {
    const u32 kept = count < kMeshHoverMax ? count : kMeshHoverMax;
    const u32 room = kMeshHoverMax - kept;
    return kept | (static_cast<u32>(kind) << 8) | ((outline < room ? outline : room) << 16);
}

} // namespace whiteout::flakes::renderer::core
