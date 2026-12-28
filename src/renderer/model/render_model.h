#pragma once

#include "../gfx/gfx.h"
#include "animation/animation.h"
#include "assets/texture_asset_manager.h"
#include "core/mesh_overlay.h"
#include "core/weight_slots.h"
#include "core/surface_table.h"
#include "core/surface_vocabulary.h"
#include "core/vertex_layout.h"
#include "particle.h"
#include "renderer/particle/sc2/sc2_compose.h"
#include "renderer/sc2/sc2_projector_life.h"
#include "whiteout/flakes/model_types.h"
#include "whiteout/flakes/types.h"

#include <algorithm>
#include <array>
#include <memory>
#include <map>
#include <span>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::renderer::model {

/// One geoset's evaluated colour and alpha, replaced for a frame. A host's
/// colour drag writes these so the view follows it before the rebuild
/// (EDIT_MODE_MESH_DESIGN.md §6.5); state, not policy.
struct GeosetTintOverride {
    i32 geosetId = -1;
    Vector3f color{1.0f, 1.0f, 1.0f};
    f32 alpha = 1.0f;
};

/// One layer's texture matrix, replaced for a frame: `uv' = M * (u, v, 1)`,
/// the flat affine a layer's fixed UV transform is, so no game's convention is
/// in it. A host's texture animation drag writes these so the view follows it
/// before the rebuild (EDIT_MODE_TVANIM_DESIGN.md §7); state, not policy. By
/// the drawn file's material and the layer's index in it, so it reaches a
/// layer that names no texture animation yet.
struct LayerUvOverride {
    i32 materialId = -1;
    i32 layerIndex = -1;
    f32 row0[3] = {1.0f, 0.0f, 0.0f};
    f32 row1[3] = {0.0f, 1.0f, 0.0f};
};

/// A host's colour multiplied into whole geosets, after every override: the
/// editor's colour for a mesh that wears no material. State, not policy.
struct GeosetColorScale {
    i32 geosetId = -1;
    Vector3f scale{1.0f, 1.0f, 1.0f};
};

struct StagedTexture {

    std::vector<u8> pixels;
    gfx::Format format = gfx::Format::R8G8B8A8_UNORM;
    i32 width = 0;
    i32 height = 0;
    i32 mipLevels = 1;
    i32 replaceableId = 0;
    u32 wrapFlags = 0x3;
    bool cubeMap = false;    ///< See TextureData::cubeMap.
    bool linearData = false; ///< See TextureData::linearData.

    std::string sharedKey;
};

using StagedMaterialLayer = MaterialLayerData;

struct StagedMaterial {
    std::vector<StagedMaterialLayer> layers;
    i32 priorityPlane = 0;
    i32 sortOrder = 0;
};

/// @brief What the mesh overlay draws a geoset from: the positions and bone
///        bytes its vertex buffers were built from, and its triangles.
///
/// Kept past upload because the staging it comes from is not: an overlay can
/// be switched on long after the model loaded, and reading a vertex buffer back
/// off the GPU is not an option every backend offers. Shared, like the buffers,
/// by every actor on the same template.
struct MeshOverlaySource {
    std::vector<Vector3f> positions;
    /// What See-Through shades the faces by; empty draws them flat.
    std::vector<Vector3f> normals;
    /// Four bytes per vertex when the weights ride inside the vertex record
    /// (`.m3`); empty when a separate bone stream carries them, which the
    /// overlay re-packs from the actor's SkinningSystem exactly as the upload did.
    std::vector<u8> boneWeights;
    std::vector<u8> boneIndices;
    std::vector<u32> indices;

    /// Built on first use.
    const std::vector<core::MeshEdge>& Edges() const {
        if (!edgesBuilt_) {
            edges_ = core::BuildMeshEdges(indices, static_cast<u32>(positions.size()));
            edgesBuilt_ = true;
        }
        return edges_;
    }

private:
    mutable std::vector<core::MeshEdge> edges_;
    mutable bool edgesBuilt_ = false;
};

/// @brief One actor's mesh overlay: the element states a host set, and the
///        packed buffers the overlay draws (mesh_overlay/mesh_overlay_renderer.h).
struct MeshOverlayActorState {
    /// By geoset id — what an editor names a geoset by, and stable across a
    /// re-upload that reorders the GPU geosets.
    std::unordered_map<i32, core::MeshElementStates> states;
    /// The last revision handed out. A change takes the next one and stamps
    /// only the geoset it touched (EDIT_MODE_SKIN_DESIGN.md §4.5): selecting
    /// points happens on most frames of a marquee, and one shared revision
    /// repacked every drawn geoset of the actor — about 2 MB for the HD
    /// footman — each time.
    u64 revision = 1;
    /// Per geoset id, the revision its state or its weights last moved at; a
    /// packed buffer older than it repacks. Absent is 0, which is older than
    /// any buffer, so a geoset nobody has touched never repacks.
    std::unordered_map<i32, u64> geosetRevision;

    /// Stamps @p geosetId as changed and returns the revision it took.
    u64 Touch(i32 geosetId) {
        return geosetRevision[geosetId] = ++revision;
    }
    u64 RevisionOf(i32 geosetId) const {
        const auto it = geosetRevision.find(geosetId);
        return it != geosetRevision.end() ? it->second : 0;
    }
    /// A geoset whose states all cleared carries no entry at all, and the
    /// actor's `anyMarked` is what the frame asks (`marksWanted`): a selection
    /// that has been cleared stops asking for the marks style, where an entry
    /// left sized-but-zero kept asking for the rest of the session.
    void Forget(i32 geosetId) {
        if (auto it = states.find(geosetId);
            it != states.end() && !core::AnyElementFlag(it->second))
            states.erase(it);
        RecomputeAnyMarked();
    }

    /// Clears @p mask from every element of every geoset: a changed geoset
    /// repacks, one left with no flag at all is forgotten, and `anyMarked` is
    /// recomputed, so a clear with no set after it turns the marks style off
    /// (C35).
    void Clear(u8 mask) {
        std::vector<i32> emptied;
        for (auto& [id, entry] : states) {
            bool changed = false;
            for (auto* v : {&entry.vertices, &entry.faces, &entry.edges})
                for (u8& s : *v) {
                    changed |= (s & mask) != 0;
                    s = static_cast<u8>(s & ~mask);
                }
            if (changed)
                Touch(id);
            if (!core::AnyElementFlag(entry))
                emptied.push_back(id);
        }
        for (const i32 id : emptied)
            states.erase(id);
        RecomputeAnyMarked();
    }

    /// Some geoset carries a Selected or Hovered element, an element display
    /// or the hover. Locked and Flagged are element states too, and neither
    /// draws a mark, so neither counts. Every setter that moves one of them
    /// recomputes it (C35: a clear once left it on).
    bool anyMarked = false;
    void RecomputeAnyMarked() {
        anyMarked = !display.empty() || !hoverIds.empty();
        for (const auto& [id, entry] : states)
            anyMarked = anyMarked || core::AnyMarkedElement(entry);
    }

    /// Per geoset id, the WEM face of each drawn triangle
    /// (EDIT_MODE_MODELLING_DESIGN.md §6.2), applied when the geoset packs: an
    /// edge whose two triangles share one is a Diagonal. Held by id, so a set
    /// that arrives before the upload lands with it.
    std::unordered_map<i32, std::vector<u32>> faceIds;
    /// Per geoset id, the group each drawn triangle is tinted as
    /// (`GeosetElementDisplay::groups`); 0 for none. Held by id, as face ids are.
    std::unordered_map<i32, std::vector<u32>> faceGroups;
    /// Per geoset id, each vertex's share of a soft move
    /// (`GeosetElementDisplay::soft`). Held by id, as face ids are.
    std::unordered_map<i32, std::vector<f32>> softWeights;
    /// The geosets whose element display draws in every view, sorted by id.
    std::vector<core::GeosetElementDisplay> display;
    /// The elements under the pointer: one geoset's, of one kind, drawn Hovered
    /// from the constant buffer. A change repacks nothing.
    i32 hoverGeoset = -1;
    core::MeshElementKind hoverKind = core::MeshElementKind::Vertex;
    std::vector<u32> hoverIds;
    /// Edges drawn Hovered beside them: a hovered polygon's outline.
    std::vector<u32> hoverOutline;

    const core::GeosetElementDisplay* DisplayOf(i32 geosetId) const {
        const auto it = std::lower_bound(
            display.begin(), display.end(), geosetId,
            [](const core::GeosetElementDisplay& d, i32 id) { return d.geosetId < id; });
        return it != display.end() && it->geosetId == geosetId ? &*it : nullptr;
    }
    bool Hovers(i32 geosetId) const {
        return hoverGeoset == geosetId && !hoverIds.empty();
    }

    /// `RenderService::SetGeosetElementDisplay`: replaces the set; false when
    /// it is the set already held.
    bool SetDisplay(std::span<const core::GeosetElementDisplay> set) {
        std::vector<core::GeosetElementDisplay> sorted(set.begin(), set.end());
        std::sort(sorted.begin(), sorted.end(),
                  [](const auto& x, const auto& y) { return x.geosetId < y.geosetId; });
        if (sorted == display)
            return false;
        display = std::move(sorted);
        RecomputeAnyMarked();
        return true;
    }
    /// `RenderService::SetGeosetFaceIds`: a change repacks that geoset alone.
    bool SetFaceIds(i32 geosetId, std::span<const u32> triangleFaces) {
        std::vector<u32>& held = faceIds[geosetId];
        if (std::ranges::equal(held, triangleFaces))
            return false;
        held.assign(triangleFaces.begin(), triangleFaces.end());
        Touch(geosetId);
        return true;
    }
    /// `RenderService::SetGeosetFaceGroups`: a change repacks that geoset alone;
    /// an empty set drops the section.
    bool SetFaceGroups(i32 geosetId, std::span<const u32> triangleGroups) {
        return Hold(faceGroups, geosetId, triangleGroups);
    }
    /// `RenderService::SetGeosetSoftWeights`: the same, per vertex.
    bool SetSoftWeights(i32 geosetId, std::span<const f32> weights) {
        return Hold(softWeights, geosetId, weights);
    }
    template <class T>
    bool Hold(std::unordered_map<i32, std::vector<T>>& sets, i32 geosetId, std::span<const T> now) {
        const auto found = sets.find(geosetId);
        if (now.empty() && found == sets.end())
            return false;
        if (found != sets.end() && std::ranges::equal(found->second, now))
            return false;
        if (now.empty())
            sets.erase(found);
        else
            sets[geosetId].assign(now.begin(), now.end());
        Touch(geosetId);
        return true;
    }
    /// `RenderService::SetMeshHover`: a change moves no revision, since the
    /// hover lives in the constant buffer.
    bool SetHover(i32 geosetId, core::MeshElementKind kind, std::span<const u32> ids,
                  std::span<const u32> outline = {}) {
        const std::span<const u32> kept = ids.first(std::min<usize>(ids.size(), core::kMeshHoverMax));
        const std::span<const u32> edges =
            kept.empty() ? std::span<const u32>{}
                         : outline.first(std::min<usize>(outline.size(), core::kMeshHoverMax - kept.size()));
        const i32 geoset = kept.empty() ? -1 : geosetId;
        if (hoverGeoset == geoset && hoverKind == kind && std::ranges::equal(hoverIds, kept) &&
            std::ranges::equal(hoverOutline, edges))
            return false;
        hoverGeoset = geoset;
        hoverKind = kind;
        hoverIds.assign(kept.begin(), kept.end());
        hoverOutline.assign(edges.begin(), edges.end());
        RecomputeAnyMarked();
        return true;
    }

    /// The weight view this actor's overlay draws, and the slot tables it
    /// resolves through: one for the actor on palette Path A, one per geoset on
    /// Path B (EDIT_MODE_SKIN_DESIGN.md §4.1).
    core::WeightView weightView;
    core::WeightSlotTable actorSlots;
    std::unordered_map<i32, core::WeightSlotTable> geosetSlots;
    /// False until the tables have been built from the actor's `SkinningData`.
    bool slotsBuilt = false;

    struct Geoset {
        const MeshOverlaySource* source = nullptr;
        gfx::BufferHandle elements = gfx::BufferHandle::Invalid;
        u32 capacity = 0; ///< float4 elements `elements` holds
        u64 revision = 0;
        gfx::BufferHandle slots = gfx::BufferHandle::Invalid; ///< The t18 table.
        u64 slotRevision = 0;
        /// And the view's bone it was written for: a sum of the two would take
        /// (R, n) and (R + k, n - k) for the same table.
        i32 slotNode = -2;
        core::MeshOverlayLayout layout;
        bool markedFaces = false;
    };
    /// Parallel to RenderModel::gpuGeosets.
    std::vector<Geoset> geosets;

    void Release(gfx::IGFXDevice& gfx) {
        for (auto& g : geosets) {
            gfx.Destroy(g.elements);
            gfx.Destroy(g.slots);
        }
        geosets.clear();
    }
};

struct StagedGeoset {
    std::vector<Vertex> vertices;
    std::vector<u32> indices;

    std::vector<Vector4f> tangents;
    /// @brief Second UV set, as a standalone stream (TEXCOORD1).
    ///
    /// Reforged HD geosets unwrap twice: set 0 is the texture atlas, set 1 a
    /// non-overlapping bake unwrap that `hd_ps` samples the occlusion channel
    /// (ORM.x) through. Kept beside `vertices` rather than inside it so the
    /// 48-byte interleaved vertex every other path shares does not grow.
    std::vector<Vector2f> uv1;
    i32 materialId = -1;
    u32 lod = 0;

    /// @brief Already-interleaved vertex data, uploaded verbatim. When this
    ///        is valid `vertices` is empty and the two fields below carry
    ///        what the upload would otherwise have read out of it.
    MeshBuffer baked;
    /// @brief Vertex count and local bounds centre for the baked path,
    ///        computed at stage time from the source positions — the
    ///        renderer never decodes `baked.data` to recover them.
    i32 bakedVertexCount = 0;
    Vector3f centroid = {0, 0, 0};

    /// @brief Range into RenderModel::surfaces, copied straight to the
    ///        GPUGeoset at upload. Count 0 is the whole-geoset default.
    u32 surfaceBegin = 0;
    u32 surfaceCount = 0;

    /// @brief `MeshData::deformable` — retain the bytes past upload.
    bool deformable = false;

    /// @brief `MeshData::instances`, uploaded to GPUGeoset::instanceVb.
    MeshBuffer instances;

    /// @brief Moved to GPUGeoset::overlaySource at upload.
    std::shared_ptr<const MeshOverlaySource> overlaySource;
};

/// @brief The mesh overlay's copy of one source mesh: its positions, its
///        triangles, and the bone bytes when its baked record carries them.
std::shared_ptr<const MeshOverlaySource> MakeMeshOverlaySource(const MeshData& mesh);

struct GPUGeoset {
    i32 geosetId = -1;
    gfx::BufferHandle ib = gfx::BufferHandle::Invalid;

    gfx::BufferHandle unskinnedVb = gfx::BufferHandle::Invalid;

    gfx::BufferHandle unskinnedVb1 = gfx::BufferHandle::Invalid;

    gfx::BufferHandle tangentVb = gfx::BufferHandle::Invalid;

    /// @brief Standalone TEXCOORD1 stream (`Vector2f` per vertex), or Invalid.
    ///        Present whenever the source geoset carried a second UV set; the
    ///        HD pass binds it and turns the AO_MAP permutation on.
    gfx::BufferHandle uv1Vb = gfx::BufferHandle::Invalid;

    gfx::BufferHandle boneVb = gfx::BufferHandle::Invalid;
    /// The per-instance stream of an instanced geoset (`MeshData::instances`),
    /// or Invalid: `instanceCount` records of `instanceStride` bytes.
    gfx::BufferHandle instanceVb = gfx::BufferHandle::Invalid;
    u32 instanceStride = 0;
    u32 instanceCount = 0;
    /// This actor's own, CPU-writable copy of `boneVb`, made by
    /// `RenderService::EnableLiveSkin` — freed with the actor even where the
    /// rest of the geoset is a template's (EDIT_MODE_SKIN_DESIGN.md §11.6).
    bool ownsBoneVb = false;

    gfx::BufferHandle bonePaletteCb = gfx::BufferHandle::Invalid;
    i32 indexCount = 0;
    i32 vertexCount = 0;
    i32 materialId = -1;
    /// Diablo III dye row for this geoset (FrameState::geosetDyes). 0 = undyed.
    i32 dye = 0;
    u32 lod = 0;

    bool hasSkinning = false;

    /// @brief Per-frame rebuilt copy of the Base stream, or Invalid.
    ///
    /// When set it replaces @ref unskinnedVb for the draw and `hasSkinning` is
    /// forced off, because a deformed vertex is already posed. The static
    /// buffer is kept rather than replaced: the deform can stop (a look change
    /// drops the cloth) and the geoset has to go back to being skinned.
    gfx::BufferHandle deformVb = gfx::BufferHandle::Invalid;
    /// True while @ref deformVb holds this frame's geometry.
    bool deformActive = false;

    // Byte stride of the Base stream, and which interned layout describes
    // it. WC3 leaves these at `sizeof(Vertex)` / kWc3Interleaved; a geoset
    // uploaded from a MeshBuffer carries that buffer's own stride and its
    // interned id. Only shading models that draw baked geometry read them
    // — every WC3 bind site passes sizeof(Vertex) as a literal, as before.
    u32 baseStride = sizeof(Vertex);
    u32 layoutId = core::VertexLayoutCache::kWc3Interleaved;

    // The four buffers named by core::StreamId. Base and BaseUv1 are two
    // complete interleaved copies differing only in which UV set is baked into
    // `uv`; the draw path picks between them per layer by coordId.
    gfx::BufferHandle Stream(core::StreamId s) const {
        switch (s) {
        case core::StreamId::Base:
            return deformActive ? deformVb : unskinnedVb;
        case core::StreamId::BaseUv1:
            return unskinnedVb1;
        case core::StreamId::Tangent:
            return tangentVb;
        case core::StreamId::Bone:
            return boneVb;
        case core::StreamId::Uv:
            return uv1Vb;
        default:
            // Colors is a standalone stream no WC3 geoset uploads.
            return gfx::BufferHandle::Invalid;
        }
    }

    /// What the mesh overlay draws this geoset from. Shared like the buffers.
    std::shared_ptr<const MeshOverlaySource> overlaySource;

    /// Live geometry (`RenderService::SetGeosetGeometry`): the geoset's base,
    /// tangent and UV1 streams are this actor's own CPU-writable ones, and
    /// `liveOverlay` is the mutable owner `overlaySource` points at, whose
    /// positions each write rewrites in place.
    bool liveGeometry = false;
    std::shared_ptr<MeshOverlaySource> liveOverlay;

    f32 geosetAlpha = 1.0f;
    /// Not in the draw list at all this frame — see `FrameState::geosetHidden`.
    bool hidden = false;
    /// Hidden from view by the host (RenderModel::viewHiddenGeosets), whatever
    /// the source says.
    bool viewHidden = false;
    bool Hidden() const {
        return hidden || viewHidden;
    }
    /// Drawn as a ghost in place of its surfaces, by the host's choice
    /// (RenderModel::seeThroughGeosets): a view option, like `viewHidden`.
    bool seeThrough = false;
    Vector3f geosetColor = {1, 1, 1};
    Matrix44f worldMatrix = Matrix44f::identity();
    i32 priorityPlane = 0;

    // Local-space bounds center, computed once at upload. Transformed by the
    // actor world matrix at collection time to give a per-geoset sort position
    // for the back-to-front transparent pass (mirrors WC3's geoset centroid).
    Vector3f localCentroid = {0, 0, 0};

    // Range into RenderModel::surfaces this geoset draws, one DrawItem each.
    // Count 0 means "one whole-geoset draw" — every WC3 geoset, and what keeps
    // BuildDrawLists byte-identical for them. M2 needs the range because a
    // submesh carries N batches, each its own material and its own draw.
    u32 surfaceBegin = 0;
    u32 surfaceCount = 0;

    void Release(gfx::IGFXDevice& gfx, bool freeSharedBuffers = true) {
        if (ownsBoneVb) {
            gfx.Destroy(boneVb);
            boneVb = gfx::BufferHandle::Invalid;
            ownsBoneVb = false;
        }
        if (freeSharedBuffers) {
            gfx.Destroy(ib);
            gfx.Destroy(unskinnedVb);
            gfx.Destroy(unskinnedVb1);
            gfx.Destroy(tangentVb);
            gfx.Destroy(uv1Vb);
            gfx.Destroy(boneVb);
            gfx.Destroy(instanceVb);
        }
        gfx.Destroy(bonePaletteCb);
        liveGeometry = false;
        liveOverlay.reset();
        // Per-instance whatever the template says, like `bonePaletteCb`: a
        // shared geoset is shared geometry, and a deform is this actor's.
        gfx.Destroy(deformVb);
        deformVb = gfx::BufferHandle::Invalid;
        deformActive = false;
        ib = gfx::BufferHandle::Invalid;
        unskinnedVb = gfx::BufferHandle::Invalid;
        unskinnedVb1 = gfx::BufferHandle::Invalid;
        tangentVb = gfx::BufferHandle::Invalid;
        uv1Vb = gfx::BufferHandle::Invalid;
        boneVb = gfx::BufferHandle::Invalid;
        instanceVb = gfx::BufferHandle::Invalid;
        instanceCount = 0;
        bonePaletteCb = gfx::BufferHandle::Invalid;
        indexCount = 0;
        vertexCount = 0;
    }
};

struct ModelData;

/// @brief The geosets several actors of one source draw from (the doodads of
///        one model in a WMO): uploaded once by the first actor, freed with
///        the last. Each actor keeps its own GPUGeoset, holding these handles.
struct SharedGeometry {
    gfx::IGFXDevice* device = nullptr;
    std::map<i32, GPUGeoset> geosets; ///< by geoset id: buffers and counts only
    bool uploaded = false;
    /// The source's Build(), kept until the first upload has staged from it.
    std::shared_ptr<const ModelData> data;

    SharedGeometry() = default;
    SharedGeometry(const SharedGeometry&) = delete;
    SharedGeometry& operator=(const SharedGeometry&) = delete;
    ~SharedGeometry() {
        if (device)
            for (auto& [id, g] : geosets)
                g.Release(*device);
    }
};

struct GPUMaterial {
    StagedMaterial cpu;
};

struct CollisionShape {
    i32 type = 0;
    Vector3f vmin = {0, 0, 0};
    Vector3f vmax = {0, 0, 0};
    f32 radius = 0;
    Vector3f pivot = {0, 0, 0};
    Matrix44f transform = Matrix44f::identity();
    /// CollisionBodyKind — which overlay draws this, and in which colour.
    /// Re-resolved every frame from `bodyIndex`: a StarCraft II body is
    /// kinematic or dynamic by channel, not by authorship.
    i32 bodyKind = 0;
    i32 bodyIndex = -1;               ///< Into FrameState::physicsBodyDynamic, or -1.
    std::vector<Vector3f> hullPoints; ///< CollisionShapeType::Hull only.
    std::vector<u16> hullEdges;       ///< Index pairs into `hullPoints`.
};

/// @brief One cloth's overlay: what it is, plus where it is this frame.
///
/// The static half is copied from the source at spawn; the two resolved arrays
/// are refilled from the skinning palette every frame, the same way a collision
/// shape's `transform` is. Resolving here rather than in the overlay keeps the
/// debug pass out of the palette, which it has no other reason to read.
struct ClothOverlay {
    ClothOverlayData def;
    std::vector<Vector3f> particles;  ///< Model space, per particle.
    std::vector<Matrix44f> colliders; ///< Model space, per collider.
    bool active = true;               ///< `PHCL.active` this frame.
};

struct TexAnimData {
    f32 uOff = 0, vOff = 0, uTile = 1, vTile = 1, rotation = 0;
};

struct PE2State {
    f32 lastEmissionRate = 0.0f;
    bool emissionValid = false;
};

/// @brief Last frame's squirt state for one SC2 `PAR_` emitter.
///
/// A squirt burst fires when the clock STEPS OVER an authored key, so deciding
/// one needs the previous cursor as well as this frame's clock. It lives beside
/// `pe2State` for the same reason that does: it is per-actor memory the
/// emitter must not hold, because the emitter has no idea what an animation is
/// (design R5 — the actor layer owns the crossing, the emitter owns the burst).
using Sc2ParticleClock = particle::sc2::SquirtMemory;

struct RenderModel {

    // Ordered by geoset id: UploadStagedGeosets drains this into gpuGeosets,
    // and that vector's order is the `geoIdx` OpaqueOrder tie-breaks on for
    // every SpawnUnitFromSource actor (Max plugin, CornEffectSource, M2/M3).
    std::map<i32, StagedGeoset> stagedGeosets;
    std::unordered_map<i32, StagedMaterial> stagedMaterials;
    std::unordered_map<i32, StagedTexture> stagedTextures;
    bool stagedDirty = false;
    bool stagedClear = false;

    std::vector<GPUGeoset> gpuGeosets;
    /// Where `gpuGeosets`' buffers belong when this actor shares them, or null.
    std::shared_ptr<SharedGeometry> sharedGeometry;
    /// Per surface-table index, nonzero for a surface the viewport being drawn
    /// does not see (Actor::viewCulled's per-surface twin); empty for none.
    std::vector<u8> viewCulledSurfaces;
    /// The world box in yards a profile's shadow gather tests each cascade
    /// with (a WMO doodad's placed model box); none, every cascade.
    bool hasCasterBox = false;
    Vector3f casterMin = {0.0f, 0.0f, 0.0f};
    Vector3f casterMax = {0.0f, 0.0f, 0.0f};
    std::unique_ptr<assets::TextureAssetManager::ModelScope> textures;
    // The product's own material data, behind the core interface. Built by
    // the loader; recovered by a shading model via SurfaceTableCast.
    std::unique_ptr<core::ISurfaceTable> surfaceTable;
    // One key per surface, parallel to the table. Populated at upload; what
    // SurfaceKey::surface indexes into.
    std::vector<core::SurfaceKey> surfaces;

    animation::SkinningSystem skinning;
    bool skinDirty = false;
    /// This actor has its own `SkinningData` and bone streams, so a host can
    /// rewrite its weights without a respawn (`RenderService::EnableLiveSkin`).
    /// Every other actor of the same template keeps the shared, immutable ones.
    bool liveSkin = false;
    std::vector<u32> billboardFlags;
    std::vector<Vector3f> nodePivots;
    std::vector<i32> nodeParents;
    // What the actor was built from, for a host's face: names, parents,
    // pivots, `.mdx` bind frames and the face rig. A template's actors share
    // the template's own.
    std::shared_ptr<const SkeletonData> skeleton;

    std::vector<PE2State> pe2State;
    /// Per SC2 `PAR_`, index-parallel with the actor's registered emitters.
    std::vector<Sc2ParticleClock> sc2ParticleClocks;
    /// Per `FOR_`: strength, width, height and length as last updated, which a
    /// field the runtime stops updating keeps (the constructor's 0, 1, 1, 1
    /// before its first update).
    std::vector<std::array<f32, 4>> sc2ForceHold;
    /// Per `PROJ`: the splats it has spawned and is fading (ApplySc2Projectors).
    std::vector<sc2::Sc2ProjectorLife> sc2ProjectorLife;
    // Trails themselves live in the scene's RibbonService, keyed by actor
    // handle; only the upload buffer is per-actor.
    gfx::BufferHandle ribbonVB = gfx::BufferHandle::Invalid;
    i32 ribbonVBSize = 0;
    /// The SC2 strips, in the M3 material's own vertex (sc2::M3WorldVertex).
    gfx::BufferHandle ribbonSc2VB = gfx::BufferHandle::Invalid;
    i32 ribbonSc2VBSize = 0;
    /// The `.m3` projectors' splats on the ground, in the same vertex.
    gfx::BufferHandle splatSc2VB = gfx::BufferHandle::Invalid;
    i32 splatSc2VBSize = 0;
    std::vector<CollisionShape> collisionShapes;
    std::vector<ClothOverlay> cloths;

    /// @brief The retained upload bytes of every `deformable` geoset, keyed by
    ///        geoset id. Only positions and normals are ever overwritten, so
    ///        this is what supplies every other attribute each frame.
    std::unordered_map<i32, std::vector<u8>> deformStaging;
    /// @brief This frame's deforms, copied out of `FrameState` by
    ///        `ApplyFrameState` and drained by the pipeline's upload.
    std::vector<FrameState::GeosetDeform> pendingDeforms;

    std::unordered_map<i32, TexAnimData> matTexAnim;

    struct TexAnimPaletteEntry {
        f32 row0[4];
        f32 row1[4];
    };
    std::vector<TexAnimPaletteEntry> texAnimPalette;
    /// @brief This frame's `Actor::layerUvOverrides`: where one names a layer,
    ///        every pass draws the layer with it and not with the palette.
    std::vector<LayerUvOverride> layerUvOverrides;

    /// @brief Per-frame `FrameState::layerMapAlphas`, dense by layer id;
    ///        @ref kNoLayerMapAlpha where no track drove the layer this frame.
    ///        A sample may be any number, negative too: nothing clamps it.
    static constexpr f32 kNoLayerMapAlpha = -3.0e38f;
    std::vector<f32> layerMapAlphaPalette;

    /// @brief Per-frame `FrameState::layerColors`, dense by layer id. An entry
    ///        with `driven` false is a layer no track drove this frame.
    struct LayerColorEntry {
        f32 color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        f32 multiply = 1.0f;
        f32 add = 0.0f;
        bool driven = false;
    };
    std::vector<LayerColorEntry> layerColorPalette;

    /// @brief Per-frame `FrameState::SurfaceState`, indexed by surface.
    ///
    /// Kept here rather than written back into `surfaceTable` because the table
    /// is the *static* half by contract (core/surface_table.h) — a shading
    /// model reads the load-time constant from the table and the animated value
    /// from here, and an actor whose source animates nothing simply leaves this
    /// empty.
    struct SurfaceAnim {
        Vector3f color = {1.0f, 1.0f, 1.0f};
        f32 alpha = 1.0f;
        f32 unitWeights[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    };
    std::vector<SurfaceAnim> surfaceAnim;

    /// World of Warcraft's box decals: each decal surface's texture planes
    /// (u, v), kept across frames because 12.1 keeps the last solve when a
    /// frame's is degenerate. Indexed by surface; empty until a decal draws.
    std::vector<std::array<Vector4f, 2>> decalPlanes;

    std::vector<FrameState::LightState> activeLights;
    std::vector<FrameState::CameraPose> cameraPoses;
    std::vector<FrameState::ProjectorState> activeProjectors;
    std::vector<f32> compositeWeights;
    std::vector<f32> volumeDensities;
    std::vector<f32> displaceStrengths;
    /// `FrameState::geosetSortPoints`, this frame's.
    std::vector<Vector3f> geosetSortPoints;
    std::vector<FrameState::ReflectionState> reflections;
    std::vector<FrameState::VolumeNoiseState> volumeNoises;
    std::vector<FrameState::LensFlareState> activeLensFlares;

    MeshOverlayActorState overlay;

    /// Geoset ids the host hid from view, sorted: a viewer's display option,
    /// on top of what the source hides and never written back to the model.
    /// By id, like `overlay.states`, so it outlives an upload that reorders
    /// or adds GPU geosets.
    std::vector<i32> viewHiddenGeosets;
    /// Geoset ids the host shows see-through, sorted: each drawn as a ghost
    /// (§4.3's) where it would have drawn its surfaces. By id, as above.
    std::vector<i32> seeThroughGeosets;

    /// Whole-geoset states the overlay draws in every view, sorted by geoset
    /// id (EDIT_MODE_MESH_DESIGN.md §4.1). Read at draw time through the id, so
    /// nothing re-marks after an upload, and a change repacks no buffer: it
    /// bumps no `overlay.revision`.
    std::vector<core::GeosetMark> geosetMarks;
    /// Draw the geosets the source hides — an alpha at or under the draw
    /// threshold — as ghosts rather than skipping them (§4.3). Warcraft III's.
    bool ghostHidden = false;
    /// The LOD the last draw-list build selected for this actor; 0 for a model
    /// without LODs. With several viewports, the last one's.
    i32 lastSelectedLod = 0;

    bool hasLods = false;

    /// Replaces `geosetMarks` with `marks`, sorted by id with unmarked entries
    /// and repeats dropped. Returns whether it changed.
    bool SetGeosetMarks(std::span<const core::GeosetMark> marks);

    /// Marks every GPU geoset from `viewHiddenGeosets` and `seeThroughGeosets`:
    /// when the host sets either, and after an upload brings geosets they may
    /// name.
    void ApplyViewHidden();
    void ApplyGeosetStates(const FrameState& state);
    void ApplyLayerStates(const FrameState& state);
    /// Overrides the evaluated colour and alpha of the geosets named, by id.
    void ApplyGeosetTintOverrides(std::span<const GeosetTintOverride> overrides);
    /// Multiplies the colour of the geosets named, by id.
    void ApplyGeosetColorScales(std::span<const GeosetColorScale> scales);
    /// Holds the layers' texture matrices named for the frame; none clears them.
    void ApplyLayerUvOverrides(std::span<const LayerUvOverride> overrides);
    /// The override on layer @p layerIndex of material @p materialId, or null.
    const LayerUvOverride* LayerUvOverrideOf(i32 materialId, i32 layerIndex) const;
};

} // namespace whiteout::flakes::renderer::model
