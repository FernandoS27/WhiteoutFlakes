#include "bls/bls_frame.h"
#include "constants.h"
#include "debug/draw_trace_hooks.h"
#include "core/render_detail.h"
#include "model/actor_manager.h"
#include "shading/shading_model.h"
#include "shading/shading_registry.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/render_service.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace whiteout::flakes::renderer::render_detail {

using namespace ::whiteout::flakes::renderer::model;
using namespace ::whiteout::flakes::renderer::assets;
using namespace ::whiteout::flakes::renderer::bls;

namespace {
using ActorMap = std::unordered_map<u32, std::unique_ptr<model::Actor>>;

bool GeosetDrawable(const model::GPUGeoset& geo) {
    return !geo.Hidden() && geo.unskinnedVb != gfx::BufferHandle::Invalid &&
           geo.ib != gfx::BufferHandle::Invalid && geo.indexCount != 0;
}
} // namespace

void FillRenderableView(RenderableView& view, model::Actor& mi, const ActorMap& actors) {
    view.geosets = &mi.render.gpuGeosets;
    view.surfaceTable = mi.render.surfaceTable.get();
    view.textures = mi.render.textures.get();
    view.skinning = &mi.render.skinning;
    view.texAnimPalette = &mi.render.texAnimPalette;
    view.layerMapAlphaPalette = &mi.render.layerMapAlphaPalette;
    view.layerColorPalette = &mi.render.layerColorPalette;
    view.surfaceAnim = &mi.render.surfaceAnim;
    view.model = &mi.render;
    // Scaled, not raw: `worldTransform` is the host's, in game units. Returns
    // the same object for WC3, whose scale is 1.
    view.worldTransform = mi.ScaledWorldTransform();
    view.worldScale = mi.worldScale;
    view.projectionPad = mi.projectionPad;
    const model::Actor* root = &mi;
    while (root->parent != 0 && (root->role == ActorRole::Attachment || root->role == ActorRole::Skinned)) {
        const auto it = actors.find(root->parent);
        if (it == actors.end() || !it->second)
            break;
        root = it->second.get();
    }
    view.wowUnit = root->wowUnit;
    view.parentVisibility = mi.parentVisibility;
    view.materialTint = mi.materialTint;
    view.renderState = mi.renderState;
    view.mirrored = mi.mirrored;
    view.hasLods = mi.render.hasLods;
    view.teamColor = mi.teamColor;
    view.handle = mi.handle;
    view.actorRole = static_cast<u8>(mi.role);
    view.actorDepth = static_cast<u8>(mi.treeDepth);
    view.spawnEmitterId = mi.spawnEmitterId;
    view.spawnSlotIndex = mi.spawnSlotIndex;
    view.instanceSeed = model::ActorInstanceSeed(mi, actors);
    // Ranking the root against every top-level actor is linear per actor, so
    // it only runs when something is going to read it.
    view.rootActor = debug::DrawTraceEnabled() ? debug::TraceRootOrdinal(actors, mi.handle) : 0;
}

f32 M2ModelDistance(const model::Actor& actor, const ActorMap& actors, const M2SortCamera& camera) {
    const model::Actor* root = &actor;
    while (root->parent != 0 &&
           (root->role == ActorRole::Attachment || root->role == ActorRole::Skinned)) {
        const auto it = actors.find(root->parent);
        if (it == actors.end() || !it->second)
            break;
        root = it->second.get();
    }
    const Vector3f o = whiteout::transform_point({0, 0, 0}, root->ScaledWorldTransform());
    const Vector3f d = {o.x - camera.position.x, o.y - camera.position.y,
                        o.z - camera.position.z};
    return d.x * d.x + d.y * d.y + d.z * d.z;
}

CollectedDrawLists BuildDrawLists(
    const std::unordered_map<u32, std::unique_ptr<model::Actor>>& models, i32 selectedLod,
    const Vector3f& cameraPos, const shading::IShadingModel& shadingModel,
    bool unlitOddGeosets, const shading::ShadingRegistry* registry,
    const M2SortCamera* m2Sort, DrawCull cull) {
    const core::ShadingModelId activeModel = shadingModel.Id();
    CollectedDrawLists out;
    out.views.reserve(models.size());
    out.lists.opaque.reserve(models.size() * 4);
    out.lists.transparent.reserve(models.size() * 2);
    out.sceneLights.reserve(models.size());

    // Iterate by sorted handle, not in map order. ActorManager::Map is an
    // unordered_map, `out.views` is filled in whatever order it yields, and
    // OpaqueOrder compares `a.view < b.view` — raw pointers into that vector.
    // So submit order was a function of container iteration order, which is
    // STL-implementation dependent (a baseline recorded on Windows would not
    // reproduce on Linux CI) and insertion/erasure-history dependent (PE1
    // children spawn and die continuously). Sorting here rather than changing
    // ActorManager::Map to std::map keeps the cost on the one site that needs
    // the guarantee.
    std::vector<u32> handles;
    handles.reserve(models.size());
    for (const auto& [h, miPtr] : models)
        handles.push_back(h);
    std::sort(handles.begin(), handles.end());

    for (u32 h : handles) {
        auto it = models.find(h);
        if (it == models.end() || !it->second)
            continue;
        Actor* mi = it->second.get();
        if (mi->parentVisibility <= 0.02f)
            continue;
        if ((cull == DrawCull::View && mi->viewCulled) || (cull == DrawCull::Shadow && mi->shadowCulled))
            continue;
        // Skip skinned actors whose bone palette hasn't been uploaded yet —
        // drawing here would bind a zero bone palette (matches the old pass).
        if (mi->render.skinning.HasSkeleton() && !mi->render.skinning.IsReady())
            continue;
        // `views` is reserved to models.size() so these pointers stay valid.
        RenderableView& view = out.views.emplace_back();
        FillRenderableView(view, *mi, models);

        // LightState positions/directions already carry the actor's world
        // transform (MdxModelAdapter::Evaluate applies it), so pooling across
        // actors needs no further transform.
        out.sceneLights.insert(out.sceneLights.end(), mi->render.activeLights.begin(),
                               mi->render.activeLights.end());

        // An actor can name its own model — an M2 has no materials, so asking
        // the WC3 model to classify it would mean reading a surface table that
        // was never built. Falls back to the profile's when unset, which is
        // every WC3 actor.
        const core::ShadingModelId actorModel = (mi->shadingModel != core::ShadingModelId::None)
                                                    ? mi->shadingModel
                                                    : activeModel;
        const shading::IShadingModel* classifier = &shadingModel;
        if (actorModel != activeModel && registry) {
            if (auto* m = registry->Get(actorModel))
                classifier = m;
        }

        // Which model each item names. The debug toggle overrides per geoset;
        // see RenderSettings::DebugUnlitOddGeosets for why it has to be per
        // geoset rather than global.
        auto modelFor = [&](i32 geoIdx) {
            return (unlitOddGeosets && (geoIdx & 1)) ? core::ShadingModelId::Unlit : actorModel;
        };

        M2SortInputs m2In;
        if (m2Sort) {
            m2In.camera = *m2Sort;
            m2In.modelDist = M2ModelDistance(*mi, models, *m2Sort);
        }

        const i32 modelLod = mi->lodPin >= 0    ? mi->lodPin
                             : mi->autoLod >= 0 ? mi->autoLod
                             : mi->render.hasLods ? selectedLod
                                                  : 0;
        mi->render.lastSelectedLod = modelLod;
        const i32 geosetCount = static_cast<i32>(mi->render.gpuGeosets.size());
        for (i32 i = 0; i < geosetCount; ++i) {
            const auto& geo = mi->render.gpuGeosets[i];
            if (!GeosetPassesLod(geo.lod, modelLod) || !GeosetDrawable(geo))
                continue;

            // One item per (geoset, surface). `key` arrives pre-filled for a
            // multi-surface geoset and default for a whole-geoset one, so the
            // single-draw path below is bit-for-bit what it always was.
            auto emit = [&](const core::SurfaceClass& sc, core::SurfaceKey key) {
                key.model = modelFor(i);
                if (sc.decal) {
                    key.passes = core::PassMask::Decal;
                    DrawItem d;
                    d.view = &view;
                    d.geoIdx = i;
                    d.key = key;
                    d.priorityPlane = key.priorityPlane ? key.priorityPlane : geo.priorityPlane;
                    out.lists.decal.push_back(d);
                    return;
                }
                if (sc.blend != core::BlendClass::Transparent) {
                    // Opaque: layers in order; the depth buffer sorts it
                    // against the rest of the opaque set.
                    DrawItem o;
                    o.view = &view;
                    o.geoIdx = i;
                    o.key = key;
                    out.lists.opaque.push_back(o);
                } else {
                    // Transparent: sorted back-to-front by world-space centroid.
                    DrawItem t;
                    t.view = &view;
                    t.geoIdx = i;
                    t.key = key;
                    // HD opaque-fading geosets carry the Color depth-fill twin
                    // (WC3 RenderGeoset's DEPTHFILL_COLOR); true blends stay None.
                    t.depthFill = sc.needsDepthFill ? bls::DepthFill::Color : bls::DepthFill::None;
                    // A surface's own plane wins when it has one; the geoset's
                    // is the fallback and the only value WC3 ever sets.
                    t.priorityPlane = key.priorityPlane ? key.priorityPlane : geo.priorityPlane;
                    if (m2Sort) {
                        t.m2.model = mi->handle;
                        classifier->M2SortKeys(view, geo, key.surface, m2In, t.m2);
                        // Both halves of a pair: BeginDraw writes FLT_MAX into
                        // key2 before it copies the element.
                        if (sc.needsDepthTwin)
                            t.m2.key2 = FLT_MAX;
                        t.sqDist = t.m2.key1; // what the draw trace records
                    } else {
                        const Vector3f wc = SortPointWS(view, geo, key);
                        const Vector3f d = {wc.x - cameraPos.x, wc.y - cameraPos.y,
                                            wc.z - cameraPos.z};
                        t.sqDist = d.x * d.x + d.y * d.y + d.z * d.z;
                    }
                    // The depth half, ordered ahead of `t`. Same surface, same
                    // everything — the shading model reads `depthFill` and
                    // forces the blend opaque.
                    if (sc.needsDepthTwin) {
                        DrawItem d2 = t;
                        d2.depthFill = bls::DepthFill::Depth;
                        d2.m2.twin = true;
                        out.lists.transparent.push_back(d2);
                    }
                    t.hairLayers = sc.hairLayers;
                    t.solidCore = sc.solidCore;
                    t.drawsFirst = sc.drawsFirst;
                    t.laysLateDepth = sc.laysLateDepth;
                    out.lists.transparent.push_back(t);
                }
            };

            // Diablo III's distortion half: the SAME geometry drawn again into
            // the distortion buffer after the scene. Deliberately outside
            // `emit` and outside the `visible` test — a surface whose only pass
            // is phase 3 has no colour to contribute and is invisible here,
            // which is exactly the case that must still distort.
            auto emitDistortion = [&](const core::SurfaceClass& sc, core::SurfaceKey key) {
                if (!sc.needsDistortion)
                    return;
                key.model = modelFor(i);
                // The item IS the distortion draw, so it carries the bit
                // SurfacePass gates on. Without it every one of these is
                // dropped by the opt-in check and only the particles reach the
                // buffer — which is a working-looking half-effect.
                key.passes = key.passes | core::PassMask::Distortion;
                DrawItem d;
                d.view = &view;
                d.geoIdx = i;
                d.key = key;
                const Vector3f wc = SortPointWS(view, geo, key);
                const Vector3f v = {wc.x - cameraPos.x, wc.y - cameraPos.y, wc.z - cameraPos.z};
                d.sqDist = v.x * v.x + v.y * v.y + v.z * v.z;
                d.priorityPlane = key.priorityPlane ? key.priorityPlane : geo.priorityPlane;
                out.lists.distortion.push_back(d);
            };

            // What Warcraft III's classifier drops is a geoset whose alpha, or
            // every layer's, is at or under the draw threshold — the source
            // hiding it. With ghosts on it stays, flagged, in the transparent
            // list at its distance, for the overlay to draw. View-hidden and
            // off-LOD geosets never got here: those are choices, not the source.
            auto emitGhost = [&] {
                const core::ShadingModelId model = modelFor(i);
                if (model != core::ShadingModelId::Wc3Sd && model != core::ShadingModelId::Wc3Hd)
                    return;
                DrawItem g;
                g.view = &view;
                g.geoIdx = i;
                g.key.model = model;
                g.ghost = true;
                const Vector3f wc = GeosetCentroidWS(view, geo);
                const Vector3f d = {wc.x - cameraPos.x, wc.y - cameraPos.y, wc.z - cameraPos.z};
                g.sqDist = d.x * d.x + d.y * d.y + d.z * d.z;
                g.priorityPlane = geo.priorityPlane;
                out.lists.transparent.push_back(g);
            };

            if (geo.surfaceCount == 0) {
                // The sole authority. Asked per geoset per frame, through the
                // interface, so a non-WC3 model answers with its own rule. A
                // geoset the host shows see-through is the ghost of what would
                // draw, and of nothing the source hides unless ghosts are on.
                const core::SurfaceClass sc = classifier->Classify(view, geo);
                if (sc.visible && geo.seeThrough)
                    emitGhost();
                else if (sc.visible)
                    emit(sc, core::SurfaceKey{});
                else if (mi->render.ghostHidden)
                    emitGhost();
                emitDistortion(sc, core::SurfaceKey{});
                continue;
            }

            // A submesh with N batches: each is its own material, its own
            // blend class, and its own draw.
            const auto& surfaces = mi->render.surfaces;
            const u32 end =
                (std::min)(geo.surfaceBegin + geo.surfaceCount, static_cast<u32>(surfaces.size()));
            const auto& culled = mi->render.viewCulledSurfaces;
            for (u32 s = geo.surfaceBegin; s < end; ++s) {
                if (cull == DrawCull::View && surfaces[s].surface < culled.size() && culled[surfaces[s].surface])
                    continue;
                // The model's own table index, not the position in `surfaces` —
                // the same value `Draw` reads back off `item.key.surface`.
                const core::SurfaceClass sc =
                    classifier->ClassifySurface(view, geo, surfaces[s].surface);
                if (sc.visible)
                    emit(sc, surfaces[s]);
                emitDistortion(sc, surfaces[s]);
            }
        }
    }

    // stable_sort, not sort: items tying on every comparator key would
    // otherwise resolve in an unspecified order seeded by the input order.
    // With the handle sort above, the input order is now well-defined, so
    // stability is what carries that guarantee through to submit order.
    if (m2Sort) {
        std::stable_sort(out.lists.opaque.begin(), out.lists.opaque.end(), M2OpaqueOrder);
        std::stable_sort(out.lists.transparent.begin(), out.lists.transparent.end(),
                         M2TransparentOrder);
    } else {
        std::stable_sort(out.lists.opaque.begin(), out.lists.opaque.end(), OpaqueOrder);
        std::stable_sort(out.lists.transparent.begin(), out.lists.transparent.end(),
                         TransparentOrder);
    }
    // 12.1 draws its decals by priority byte, in list order on a tie.
    std::stable_sort(out.lists.decal.begin(), out.lists.decal.end(),
                     [](const DrawItem& a, const DrawItem& b) {
                         return a.priorityPlane < b.priorityPlane;
                     });
    return out;
}

void SortD3(CollectedDrawLists& lists, const Vector3f& cameraPos) {
    auto distance = [&](DrawItem& item) {
        if (!item.view || !item.view->geosets || item.geoIdx < 0 ||
            static_cast<usize>(item.geoIdx) >= item.view->geosets->size())
            return;
        const Vector3f wc =
            GeosetCentroidWS(*item.view, (*item.view->geosets)[static_cast<usize>(item.geoIdx)]);
        const Vector3f d = {wc.x - cameraPos.x, wc.y - cameraPos.y, wc.z - cameraPos.z};
        item.sqDist = d.x * d.x + d.y * d.y + d.z * d.z;
    };
    for (auto& item : lists.lists.opaque)
        distance(item);
    std::stable_sort(lists.lists.opaque.begin(), lists.lists.opaque.end(), D3Before);
    std::stable_sort(lists.lists.transparent.begin(), lists.lists.transparent.end(), D3Before);
}

gfx::BufferHandle PickSlot0Vb(const GPUGeoset& geo, i32 coordId) {
    // Slot 0 is always a complete interleaved vertex; coordId only chooses
    // which of the two copies (see core::StreamId). A deformed geoset has one,
    // posed.
    if (coordId == 1 && !geo.deformActive && geo.Stream(core::StreamId::BaseUv1) != gfx::BufferHandle::Invalid)
        return geo.Stream(core::StreamId::BaseUv1);
    return geo.Stream(core::StreamId::Base);
}

bool BindSdMeshGeometry(gfx::IGFXCommandList* cmd, const GPUGeoset& geo,
                        gfx::BufferHandle paletteCb, i32 coordId) {

    cmd->BindVertexBuffer(0, PickSlot0Vb(geo, coordId), sizeof(Vertex));
    cmd->BindIndexBuffer(geo.ib, gfx::Format::R32_UINT);

    // A deformed geoset arrives posed: skinning it would pose it twice.
    const bool hasBones = !geo.deformActive && (geo.boneVb != gfx::BufferHandle::Invalid) &&
                          (paletteCb != gfx::BufferHandle::Invalid);
    if (hasBones) {
        cmd->BindVertexBuffer(1, geo.boneVb, sizeof(BoneVertex));
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 3, paletteCb);
    }
    return hasBones;
}

void BindLayerAlbedo(gfx::IGFXCommandList* cmd, TextureAssetManager::ModelScope* scope,
                     i32 textureId, gfx::TextureHandle defaultTex, SamplerAssetManager& samplers,
                     u32 slot) {

    u32 wrapFlags = kSamplerWrapBitsMask;
    bool hasTex = false;
    if (textureId >= 0 && scope) {
        const gfx::TextureHandle h = scope->Get(textureId);
        if (h != gfx::TextureHandle::Invalid) {
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, h);
            wrapFlags = scope->WrapFlags(textureId);
            hasTex = true;
        }
    }
    if (!hasTex)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, defaultTex);
    cmd->BindSampler(gfx::ShaderStage::Pixel, slot, samplers.WrapVariant(wrapFlags));
}

bls::FogParams FogParamsFrom(const RenderSettings::WorldFog& fog) {
    bls::FogParams out;
    out.mode = std::clamp(fog.mode, 0, 6);
    out.colorSrgb = {fog.color[0] / 255.0f, fog.color[1] / 255.0f, fog.color[2] / 255.0f};
    out.start = fog.start;
    out.end = fog.end;
    out.density = fog.density;
    out.heightTop = fog.heightTop;
    out.heightBottom = fog.heightBottom;
    out.radialInner = fog.radialInner;
    out.radialOuter = fog.radialOuter;
    out.radialStrength = fog.radialStrength;
    out.everywhere = fog.everywhere;
    return out;
}

void WriteCbPerFrame(gfx::IGFXDevice* gfx, gfx::BufferHandle cb, const CbPerFrameDesc& d) {
    if (!gfx || cb == gfx::BufferHandle::Invalid)
        return;
    auto* p = static_cast<CBPerFrame*>(gfx->MapBuffer(cb));
    if (!p)
        return;
    p->world = d.world.transpose();
    p->view = d.view.transpose();
    p->projection = d.projection.transpose();
    p->lightDir = d.lightDir;
    p->lightColor = d.lightColor;
    p->ambientColor = d.ambientColor;
    p->extraParams = d.extraParams;
    p->texAnimParams = d.texAnimParams;
    p->materialFlags = d.materialFlags;
    gfx->UnmapBuffer(cb);
}

Vector4f NormalizedLightDir4(const Vector4f& dir) {
    const f32 n = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
    if (n <= 1e-6f)
        return {0.0f, 0.0f, 0.0f, 0.0f};
    return {dir.x / n, dir.y / n, dir.z / n, 0.0f};
}

bls::ShaderTexMtx LayerTexMatrix(const RenderableView& view, i32 materialId, i32 layerIndex,
                                 i32 textureAnimationId) {
    if (view.model) {
        if (const model::LayerUvOverride* o = view.model->LayerUvOverrideOf(materialId, layerIndex)) {
            bls::ShaderTexMtx m;
            m.rows[0] = {o->row0[0], o->row0[1], 0.0f, o->row0[2]};
            m.rows[1] = {o->row1[0], o->row1[1], 0.0f, o->row1[2]};
            return m;
        }
    }
    const auto* palette = view.texAnimPalette;
    if (!palette || textureAnimationId < 0 || textureAnimationId >= static_cast<i32>(palette->size()))
        return bls::IdentityTexMtx();
    const auto& e = (*palette)[textureAnimationId];
    bls::ShaderTexMtx m;
    m.rows[0] = {e.row0[0], e.row0[1], e.row0[2], e.row0[3]};
    m.rows[1] = {e.row1[0], e.row1[1], e.row1[2], e.row1[3]};
    return m;
}

void ApplyTexAnimPaletteToFrame(bls::FrameInputs& frame, const RenderableView& view, i32 materialId,
                                i32 layerIndex, i32 textureAnimationId) {
    frame.texMtx0 = LayerTexMatrix(view, materialId, layerIndex, textureAnimationId);
    frame.texMtx1 = bls::IdentityTexMtx();
}

} // namespace whiteout::flakes::renderer::render_detail
