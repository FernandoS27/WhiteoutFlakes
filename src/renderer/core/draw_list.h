#pragma once

// Draw-list value types + sort comparators for the geoset passes. Pure data and
// pure ordering — no GPU, no behaviour — so the comparators are unit-testable
// and the collection (BuildDrawLists), classification (ClassifyGeoset) and
// submission (DrawLayer) stages communicate only through these POD items.
//
// Ordering mirrors WC3 (ModelRender.cpp): opaque is a state-batching sort;
// transparent is back-to-front by camera distance with the Depth prepass twin
// drawn just before its Color draw.
//
// Opaque order is NOT pixel-neutral, despite the depth buffer. Measured with
// gate G2 (REFACTOR_PLAN.md §2): reversing the actor walk — a pure opaque
// reordering — moved pixels in 5 of the 17 corpus models, from 1 byte on
// Goblin_Combine_HD up to 18645 of 1048576 on nightelf_exp. Coplanar opaque
// surfaces resolve by submit order under a LessEqual depth test, so "the depth
// buffer sorts it" is a batching rationale, not a correctness guarantee. Treat
// any change to these comparators as a pixel change and gate it on G2.

#include "bls/layer_material.h" // bls::DepthFill
#include "core/surface_vocabulary.h"
#include "whiteout/flakes/types.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <vector>

namespace whiteout::flakes::renderer::render_detail {

struct RenderableView;

// One element of 12.1's transparent pass (CM2Scene_BeginDraw), keyed as the
// client keys it — M2_FLAGS_RE.md §3.3. Read only when the profile sorts the
// M2 way (IRenderProfile::TransparentSort); every other item leaves it zero.
struct M2SortKey {
    enum Kind : u8 { Decal = 0, Batch = 2, Ribbon = 4, Particle = 5 };

    f32 key1 = 0.0f; // back to front: the model's distance, or the element's own
    f32 key2 = 0.0f; // back to front inside key1; FLT_MAX on a depth-twin pair
    u8 kind = Batch;
    bool twin = false;     // the depth-only half of a pair, which sorts first
    bool additive = false; // own blend Add / NoAlphaAdd: a run the regroup reorders
    u16 layer = 0;         // the raw M2Batch.materialLayer
    // 12.1 compares model pointers, which are heap order; the actor handle is
    // the viewer's equivalent.
    u32 model = 0;
    // The per-kind ties (sub_1418FAF80 / FB230 / 141967750). Texture ids stand
    // in for the texture pointers the client compares.
    u16 boneCombo = 0;
    u8 blend = 0;    // raw M2 blend: the batch's material, or the particle's
    u8 matFlags = 0; // material flags & 0x1F
    u8 textureCount = 0;
    i32 texture[4] = {-1, -1, -1, -1};
    u32 index = 0; // batch, ribbon or emitter index
};

// One element of StarCraft II's transparent lists (comparator `0x10296F2B0`,
// keys `0x1028AB350`): a list drawn ahead of the sorted one goes by priority
// alone. Depths are planar, along the view.
struct Sc2SortKey {
    enum Stage : u8 {
        Splat,     // on the models that accept it, before anything blends
        HairCore,  // list 12
        DepthLay,  // list 16: a DepthPrepass surface's own depth
        DecalLit,  // list 11
        Sorted,    // list 20
    };
    // The game's type bytes: a particle and a ribbon share one.
    enum Kind : u8 { Geoset = 3, Effect = 5 };

    u8 stage = Sorted;
    u8 kind = Geoset;
    u8 part = 0;            // a hair's back faces ahead of its front ones
    f32 modelDepth = 0.0f;  // of the model's own node
    f32 elementDepth = 0.0f; // of the region's root bone, the bounds' centre or the ribbon's node
    u32 model = 0;          // the actor handle, for the pointer the game compares
    u32 index = 0;          // the file's order, which settles every tie
};

// Which of a hair surface's draws an item is.
enum class HairPart : u8 { None = 0, Core = 1, Back = 2, Front = 3, LateDepth = 4 };

// One draw: a whole geoset (all its visible layers, drawn in layer order so a
// base layer precedes any additive detail on top). Drawing whole geosets
// matches per-layer splitting visually and fits both the SD and the HD
// (internal-prepass) submission paths.
//
// One struct for both lists. The old OpaqueItem / TransparentItem already
// shared `view` + `geoIdx`; the transparent one's extra fields are the
// superset, and an opaque item leaves them at their defaults — which is why
// unifying them changes no ordering: OpaqueOrder never looked at them.
//
// `depthFill` stays None on the SD path — SD never depth-fills and HD does its
// fade internally; the field is the seam for a WC3-exact HD Color/Depth split.
// `key` is unpopulated until P3a fills the surface tables; nothing reads it yet.
struct DrawItem {
    const RenderableView* view = nullptr;
    i32 geoIdx = -1;
    core::SurfaceKey key;
    bls::DepthFill depthFill = bls::DepthFill::None;
    f32 sqDist = 0.0f; // squared camera distance (back-to-front key)
    i32 priorityPlane = 0;
    bool underWater = false;
    M2SortKey m2;
    // A geoset the source hides, kept for the mesh overlay to draw as a ghost
    // (EDIT_MODE_MESH_DESIGN.md §4.3): the product binds it, draws no layer and
    // emits the overlay. Only Warcraft III's products ever see one.
    bool ghost = false;
    // StarCraft II (SurfaceClass's fields of the same names); the transparent
    // scene splits a hair's item into its parts.
    HairPart hair = HairPart::None;
    bool hairLayers = false;
    bool solidCore = false;
    bool drawsFirst = false;
    bool laysLateDepth = false;
};

/// @brief Diablo III's `SurfaceKey::sortOrder`: this draw's sub-object also
///        draws the depth prepass, which its phase's comparator puts first
///        (record flag 0x4000).
inline constexpr i16 kD3SortPrepassed = 1;

struct DrawLists {
    std::vector<DrawItem> opaque;
    std::vector<DrawItem> transparent;
    // Diablo III's distortion buffer. Not a third blend bucket: the same
    // geometry, drawn a second time into a different render target after the
    // transparent scene. Sorted back-to-front like `transparent`, because the
    // shipped passes blend (SRCALPHA, INVSRCALPHA) into the buffer.
    std::vector<DrawItem> distortion;
    // World of Warcraft's box decals, in priority-plane order: never geometry,
    // so in neither colour list.
    std::vector<DrawItem> decal;
};

// Opaque order: group by shading model, then walk the scene. `view` points into
// the frame's `views` vector, which BuildDrawLists fills in ascending
// actor-handle order, so this is a strict total order keyed on the scene rather
// than on container layout. (WC3 additionally batches by texture/material to cut
// state changes; that's a perf optimization we can layer on later.)
//
// `key.model` leads because a model change is the most expensive transition in
// the list — SurfacePass closes one model's pass and opens another's, which
// rebinds every pass-global constant buffer, sampler and probe. Grouping makes
// that O(models) instead of O(draws).
//
// It costs nothing to add while one model is live: an equal leading key leaves
// the comparator exactly as it was, so this is provably order-preserving and
// stays byte-identical. That is why it lands *before* two models coexist rather
// than with them — landing it alongside would make a pixel change and an
// ordering change arrive in one untestable step.
inline bool OpaqueOrder(const DrawItem& a, const DrawItem& b) {
    if (a.key.model != b.key.model)
        return static_cast<u8>(a.key.model) < static_cast<u8>(b.key.model);
    if (a.view != b.view)
        return a.view < b.view;
    if (a.geoIdx != b.geoIdx)
        return a.geoIdx < b.geoIdx;
    // Keeps a multi-surface geoset's draws adjacent and in authored order.
    // Zero for every WC3 item, so the comparator is unchanged for them.
    return a.key.surface < b.key.surface;
}

// Transparent order mirrors CTransparentObject::HasHigherPriority: underwater
// first, priorityPlane ascending, distance back-to-front, then the Depth
// prepass twin (2) before its Color draw (1) at the same position.
//
// The trailing (view, geoIdx) term is not cosmetic. The depth-buffer argument
// that lets the opaque list be loosely ordered covers only the opaque list —
// two transparent geosets tying on all four keys (duplicate actors at the same
// position, or two geosets sharing a centroid) reorder freely, and
// back-to-front blend order does change pixels. With the term this is a strict
// total order, which is also what makes stable_sort provably a no-op here.
inline bool TransparentOrder(const DrawItem& a, const DrawItem& b) {
    if (a.underWater != b.underWater)
        return a.underWater;
    if (a.priorityPlane != b.priorityPlane)
        return a.priorityPlane < b.priorityPlane;
    if (a.sqDist != b.sqDist)
        return a.sqDist > b.sqDist;
    if (a.depthFill != b.depthFill)
        return static_cast<u8>(a.depthFill) > static_cast<u8>(b.depthFill);
    if (a.view != b.view)
        return a.view < b.view;
    // One actor's draws that sort from its own place tie on distance: Diablo IV
    // then goes by shader and pass, so a ghost lays the depth of every geoset
    // before the colour of any.
    if (a.key.fromActor != b.key.fromActor)
        return a.key.fromActor;
    if (a.key.fromActor && a.key.sortOrder != b.key.sortOrder)
        return a.key.sortOrder < b.key.sortOrder;
    if (a.geoIdx != b.geoIdx)
        return a.geoIdx < b.geoIdx;
    return a.key.surface < b.key.surface;
}

// One entry in the unified back-to-front transparent queue (WC3's
// IModelRenderSceneTransparent). `kind` selects which producer draws it and
// `unit` indexes into that producer's per-unit list. Sorting is producer-
// agnostic: priorityPlane ascending, then camera distance back-to-front.
enum class TransparentKind : u8 { Geoset = 0, Particle = 1, Ribbon = 2, Corn = 3, Splat = 4 };

struct TransparentDraw {
    f32 sqDist = 0.0f;
    i32 priorityPlane = 0;
    TransparentKind kind = TransparentKind::Geoset;
    u32 unit = 0;
    M2SortKey m2;
    // A PopcornFX effect's `DrawOrder`. The game puts it ahead of the depth
    // (`SortViewDrawCalls` 0x140305b20) among its PopcornFX draw calls; here,
    // where those interleave with geosets, it settles the effects at one depth,
    // which a model's all are.
    i32 cornOrder = 0;
    Sc2SortKey sc2;
    // StarCraft II: a heat haze, which bends what the queue drew before it.
    bool haze = false;
};

inline bool TransparentDrawOrder(const TransparentDraw& a, const TransparentDraw& b) {
    if (a.priorityPlane != b.priorityPlane)
        return a.priorityPlane < b.priorityPlane;
    if (a.sqDist != b.sqDist)
        return a.sqDist > b.sqDist; // farther first (back-to-front)
    if (a.kind != b.kind)
        return static_cast<u8>(a.kind) < static_cast<u8>(b.kind);
    if (a.cornOrder != b.cornOrder)
        return a.cornOrder < b.cornOrder;
    return a.unit < b.unit;
}

// ---------------------------------------------------------------------------
// World of Warcraft 12.1 (M2_FLAGS_RE.md §3.3)
// ---------------------------------------------------------------------------

// Where a shading model's opaque list sits in 12.1's world pass: its world
// objects' list ahead of its models' (WMO_RE.md, RE_BLEND_ORDER §3).
inline u8 M2ListRank(core::ShadingModelId model) {
    return model == core::ShadingModelId::WmoUber ? 0 : static_cast<u8>(static_cast<u8>(model) + 1);
}

// The opaque comparator (sub_1418FB1F0) reads a state key led by the material
// layer, so every model's layer-0 batches draw before any layer-1 batch.
// `key.model` still leads for OpaqueOrder's reason.
inline bool M2OpaqueOrder(const DrawItem& a, const DrawItem& b) {
    if (a.key.model != b.key.model)
        return M2ListRank(a.key.model) < M2ListRank(b.key.model);
    if (a.key.sortOrder != b.key.sortOrder)
        return a.key.sortOrder < b.key.sortOrder;
    if (a.view != b.view)
        return a.view < b.view;
    return a.key.surface < b.key.surface;
}

// The transparent comparator (sub_1418FB420, then sub_1418FB230 per kind).
// @p pa and @p pb are the elements' priority planes, which the queue items
// keep beside their keys. The client's pointer tiebreaks (PSO, model, texture)
// fall to the actor handle and texture ids; with no custom effects its sixth
// term is always equal.
inline bool M2Before(const M2SortKey& a, i32 pa, const M2SortKey& b, i32 pb) {
    const bool decalA = a.kind == M2SortKey::Decal;
    if (decalA != (b.kind == M2SortKey::Decal))
        return decalA;
    if (a.key1 > b.key1)
        return true;
    if (a.key1 < b.key1)
        return false;
    if (pa != pb)
        return pa < pb;
    if (a.key2 > b.key2)
        return true;
    if (a.key2 < b.key2)
        return false;
    if (a.twin != b.twin)
        return a.twin;
    if (a.model != b.model)
        return a.model < b.model;
    if (a.kind != b.kind)
        return a.kind < b.kind;
    if (a.kind <= M2SortKey::Batch && a.layer != b.layer)
        return a.layer < b.layer;
    if (a.kind == M2SortKey::Batch && a.boneCombo != b.boneCombo)
        return a.boneCombo < b.boneCombo;
    if (a.kind != M2SortKey::Ribbon) {
        if (a.blend != b.blend)
            return a.blend < b.blend;
        if (a.matFlags != b.matFlags)
            return a.matFlags < b.matFlags;
    }
    const u8 shared = a.textureCount < b.textureCount ? a.textureCount : b.textureCount;
    for (u8 t = 0; t < shared && t < 4; ++t) {
        if (a.texture[t] != b.texture[t])
            return a.texture[t] < b.texture[t];
    }
    if (a.textureCount != b.textureCount)
        return a.textureCount < b.textureCount;
    return a.index < b.index;
}

// StarCraft II's transparent comparator. Its material compare only groups a
// particle's or a ribbon's equal depths by state, which the file's order
// stands in for here.
inline bool Sc2Before(const Sc2SortKey& a, i32 pa, const Sc2SortKey& b, i32 pb) {
    if (a.stage != b.stage)
        return a.stage < b.stage;
    const bool sorted = a.stage == Sc2SortKey::Sorted;
    if (sorted && a.modelDepth != b.modelDepth)
        return a.modelDepth > b.modelDepth;
    if (sorted && a.model != b.model)
        return a.model < b.model;
    if (pa != pb)
        return pa < pb;
    if (sorted && a.elementDepth != b.elementDepth)
        return a.elementDepth > b.elementDepth;
    if (sorted && a.kind != b.kind)
        return a.kind < b.kind;
    if (a.model != b.model)
        return a.model < b.model;
    if (a.index != b.index)
        return a.index < b.index;
    return a.part < b.part;
}

inline bool Sc2TransparentDrawOrder(const TransparentDraw& a, const TransparentDraw& b) {
    return Sc2Before(a.sc2, a.priorityPlane, b.sc2, b.priorityPlane);
}

inline bool M2TransparentOrder(const DrawItem& a, const DrawItem& b) {
    return M2Before(a.m2, a.priorityPlane, b.m2, b.priorityPlane);
}

inline bool M2TransparentDrawOrder(const TransparentDraw& a, const TransparentDraw& b) {
    return M2Before(a.m2, a.priorityPlane, b.m2, b.priorityPlane);
}

// The second pass over a sorted list (sub_1418F2030): every maximal run of
// additive elements becomes one group, inside which particles draw first,
// ordered among themselves by blend and textures (sub_141967750). The rest
// keep their places. Additive blending commutes, so only rounding moves.
inline void M2RegroupAdditive(std::vector<TransparentDraw>& list) {
    auto particleFirst = [](const TransparentDraw& a, const TransparentDraw& b) {
        const bool pa = a.m2.kind == M2SortKey::Particle;
        if (pa != (b.m2.kind == M2SortKey::Particle))
            return pa;
        if (!pa)
            return false;
        if (a.m2.blend != b.m2.blend)
            return a.m2.blend < b.m2.blend;
        for (u8 t = 0; t < 3; ++t) {
            if (a.m2.texture[t] != b.m2.texture[t])
                return a.m2.texture[t] < b.m2.texture[t];
        }
        return false;
    };
    for (usize i = 0; i < list.size();) {
        if (!list[i].m2.additive) {
            ++i;
            continue;
        }
        usize end = i + 1;
        while (end < list.size() && list[end].m2.additive)
            ++end;
        std::stable_sort(list.begin() + static_cast<std::ptrdiff_t>(i),
                         list.begin() + static_cast<std::ptrdiff_t>(end), particleFirst);
        i = end;
    }
}

// ---------------------------------------------------------------------------
// Diablo III (D3_RENDER_AUDIT/pipeline.md P7)
// ---------------------------------------------------------------------------

// The render phases a model draws in, in the frame's order
// (`RenderThread_RenderFrame` 0x58C260): Depth Prepass, Floors, Opaque, Sky,
// Transparent Ground, Ground FX, Auras, Projected Additive, Reflection,
// Transparent, Bloom. Distortion (3) has its own list; the engine and UI phases
// (4, 8, 9, 10, 16, 17, 20, 23, 26) never draw in a viewer.
inline constexpr i32 kD3PhaseOrder[] = {21, 12, 5, 0, 2, 14, 13, 15, 11, 6, 7};
// The first rank the transparent queue draws, where particles join: phase 6.
inline constexpr i32 kD3FirstTransparentRank = 9;

inline i32 D3PhaseRank(i32 phase) {
    for (i32 i = 0; i < static_cast<i32>(std::size(kD3PhaseOrder)); ++i)
        if (kD3PhaseOrder[i] == phase)
            return i;
    return -1;
}

// A draw's plane: the phase's rank, then its material priority
// (`dwMaterialFlags & 0xFFF`, signed). Rank-major, so the transparent queue's
// "plane ascending, then far to near" is phase 6's own comparator.
inline i32 D3SortPlane(i32 rank, i32 priority) {
    return rank * 65536 + (priority + 32768);
}
inline i32 D3RankOfPlane(i32 plane) {
    return plane >> 16;
}
inline i32 D3PriorityOfPlane(i32 plane) {
    return (plane & 0xFFFF) - 32768;
}

// `sub_745AF0`'s per-phase stable sorts: 0/2/5/7/13/14 prepass first, then
// priority, then far to near (`sub_746AC0`); 6 priority, then far to near
// (`sub_749AE0`); 12 near to far (`sub_748A60`); 15 priority alone; the rest in
// submission order, which the trailing (view, geoset, surface) term is.
inline bool D3Before(const DrawItem& a, const DrawItem& b) {
    const i32 ra = D3RankOfPlane(a.key.priorityPlane);
    const i32 rb = D3RankOfPlane(b.key.priorityPlane);
    if (ra != rb)
        return ra < rb;
    const i32 phase =
        (ra >= 0 && ra < static_cast<i32>(std::size(kD3PhaseOrder))) ? kD3PhaseOrder[ra] : -1;
    const i32 pa = D3PriorityOfPlane(a.key.priorityPlane);
    const i32 pb = D3PriorityOfPlane(b.key.priorityPlane);
    switch (phase) {
    case 0:
    case 2:
    case 5:
    case 7:
    case 13:
    case 14:
        if (a.key.sortOrder != b.key.sortOrder)
            return a.key.sortOrder == kD3SortPrepassed;
        [[fallthrough]];
    case 6:
        if (pa != pb)
            return pa < pb;
        if (a.sqDist != b.sqDist)
            return a.sqDist > b.sqDist;
        break;
    case 12:
        if (a.sqDist != b.sqDist)
            return a.sqDist < b.sqDist;
        break;
    case 15:
        if (pa != pb)
            return pa < pb;
        break;
    default:
        break;
    }
    if (a.view != b.view)
        return a.view < b.view;
    if (a.geoIdx != b.geoIdx)
        return a.geoIdx < b.geoIdx;
    return a.key.surface < b.key.surface;
}

} // namespace whiteout::flakes::renderer::render_detail
