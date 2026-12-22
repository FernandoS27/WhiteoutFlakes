#pragma once

#include "bls/bls_frame.h"
#include "core/draw_list.h"
#include "core/surface_table.h"
#include "gfx/gfx.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_settings.h"
#include "renderer/types.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::renderer::bls {
struct FrameInputs;
}

namespace whiteout::flakes::renderer::assets {
class SamplerAssetManager;
}

namespace whiteout::flakes::renderer::shading {
class IShadingModel;
class ShadingRegistry;
}

namespace whiteout::flakes::renderer::render_detail {

struct RenderableView {
    const std::vector<model::GPUGeoset>* geosets = nullptr;
    const core::ISurfaceTable* surfaceTable = nullptr;
    assets::TextureAssetManager::ModelScope* textures = nullptr;
    const animation::SkinningSystem* skinning = nullptr;
    const std::vector<model::RenderModel::TexAnimPaletteEntry>* texAnimPalette = nullptr;
    const std::vector<f32>* layerMapAlphaPalette = nullptr;
    const std::vector<model::RenderModel::LayerColorEntry>* layerColorPalette = nullptr;
    const std::vector<model::RenderModel::SurfaceAnim>* surfaceAnim = nullptr;
    // The mesh overlay's per-actor state, and the deform bytes it repacks
    // positions from. Everything else a draw reads is in the fields above.
    model::RenderModel* model = nullptr;
    Matrix44f worldTransform = Matrix44f::identity();
    // Game units per renderer unit, from Actor::worldScale — 1 for Warcraft III
    // and 100 for World of Warcraft. `worldTransform` already folds it in; this
    // is here for the shading models that need the factor itself, which so far
    // is anything reading a falloff radius authored in game units.
    f32 worldScale = 1.0f;
    // World of Warcraft's projection pad in yards (Actor::projectionPad).
    f32 projectionPad = 4.0f;
    // Actor::wowUnit, its root's for an attached model.
    bool wowUnit = false;
    f32 parentVisibility = 1.0f;
    Vector3f materialTint{1.0f, 1.0f, 1.0f};
    model::ModelRenderState renderState; // WoW's; see Actor::renderState
    bool mirrored = false; // reversed winding — see Actor::mirrored
    bool hasLods = false;
    u32 teamColor = 0x000000FFu;

    // Structural actor identity for the draw trace (see debug/draw_trace.h).
    // `Actor::handle` is not usable here: child handles come from
    // AllocActorId() called while iterating unordered maps, so which child
    // gets which number is hash-order dependent. The top-level ancestor's
    // handle plus (role, depth, emitter/slot) is a function of the scene.
    u32 rootActor = 0;
    // The actor itself, for a shading that asks a service about it this frame
    // (a D2R surface an effect draws); never for anything the trace records.
    u32 handle = 0;
    u8 actorRole = 0;
    u8 actorDepth = 0;
    i32 spawnEmitterId = -1;
    i32 spawnSlotIndex = -1;
    // `PoseRequest::instanceSeed`: per actor, stable across runs.
    u32 instanceSeed = 0;
};

// The point WC3's RenderGeosetPrep feeds to GxuLightSelect: the geoset's local
// centroid pushed through the actor's world transform. Also what the
// transparent pass sorts by, so the two agree by construction.
inline Vector3f GeosetCentroidWS(const RenderableView& view, const model::GPUGeoset& geo) {
    return whiteout::transform_point(geo.localCentroid, view.worldTransform);
}
// Where a surface's transparent draw sorts from: its geoset's centroid, or its
// actor's origin (SurfaceKey::fromActor).
inline Vector3f SortPointWS(const RenderableView& view, const model::GPUGeoset& geo, const core::SurfaceKey& key) {
    return key.fromActor ? whiteout::transform_point(Vector3f{}, view.worldTransform) : GeosetCentroidWS(view, geo);
}

// Owns the per-actor views the draw items point into (kept stable for the
// frame), plus the classified + sorted opaque/transparent lists. Replaces the
// per-geoset bucket model with WC3's per-layer opaque / whole-geoset transparent
// split (see ClassifyGeoset / draw_list.h).
struct CollectedDrawLists {
    std::vector<RenderableView> views;
    DrawLists lists;
    // Every visible actor's lights, already in world space. WC3 keeps one
    // global registry any geoset can draw from; collecting per scene here is
    // the same thing scoped to what BuildDrawLists was handed.
    std::vector<model::FrameState::LightState> sceneLights;
};

// The camera as 12.1's sort keys read it. The client's view space looks down
// +Z, which `forward` stands in for.
struct M2SortCamera {
    Vector3f position = {0, 0, 0};
    Vector3f forward = {0, 0, 1}; // unit
};

// What IShadingModel::M2SortKeys reads besides the surface.
struct M2SortInputs {
    M2SortCamera camera;
    f32 modelDist = 0.0f;
};

// 12.1's `modelDist` (sub_1418C9EF0): the model origin's squared distance from
// the camera. An attachment or a collections piece takes the model it rides.
f32 M2ModelDistance(const model::Actor& actor,
                    const std::unordered_map<u32, std::unique_ptr<model::Actor>>& actors,
                    const M2SortCamera& camera);

// `shadingModel` both stamps every item's SurfaceKey and answers what each
// geoset currently classifies as. Classification is asked every frame and is
// never cached: WC3's rule is genuinely animated — it reports "some layer is
// *currently* visible" and "this HD opaque layer has *faded* below full" — so
// SurfaceKey::blend is a load-time bucket-reservation hint and nothing here
// reads it.
//
// One WC3 model is live per frame — RenderMode picks which — so it also
// decides every WC3 surface's SurfaceKey::model. Actors carrying their own
// `shadingModel` (M2/M3, which name UnlitShading) override that per actor,
// which is what lets a foreign model draw beside a WC3 one. Deriving it from
// layer.shaderId instead would route a shaderId-1 surface in SD mode to the HD
// model — a behaviour change disguised as a refactor, since the classification
// rule is render-mode independent and applies the HD fading test regardless.
// `unlitOddGeosets` is RenderSettings::DebugUnlitOddGeosets — see there for
// why the multi-model toggle has to be per-geoset. It changes only which model
// each item *names*; classification and collection stay the WC3 model's, so
// with the flag false every key is what it was.
// `m2Sort` is set when the profile's DrawSort() is M2: the transparent items
// then carry 12.1's keys (M2SortKey) and both lists sort with the M2
// comparators.
// `cull` drops what the pass does not gather: View, what the viewport's camera
// does not see (Actor::viewCulled, RenderModel::viewCulledSurfaces), for the
// main passes; Shadow, what casts no sun shadow (Actor::shadowCulled).
enum class DrawCull : u8 { None, View, Shadow };
CollectedDrawLists BuildDrawLists(
    const std::unordered_map<u32, std::unique_ptr<model::Actor>>& models, i32 selectedLod,
    const Vector3f& cameraPos, const shading::IShadingModel& shadingModel,
    bool unlitOddGeosets = false, const shading::ShadingRegistry* registry = nullptr,
    const M2SortCamera* m2Sort = nullptr, DrawCull cull = DrawCull::None);

// Diablo III's order over lists BuildDrawLists collected: every item's camera
// distance, then D3Before on both colour lists. Distortion keeps submission
// order, which is what the engine draws phase 3 in.
void SortD3(CollectedDrawLists& lists, const Vector3f& cameraPos);

// Bind a RenderableView to an actor's render state. Shared by BuildDrawLists
// and by the shadow pass, which classifies casters with the same rule the
// scene passes use but runs before the draw lists are collected.
void FillRenderableView(RenderableView& view, model::Actor& mi,
                        const std::unordered_map<u32, std::unique_ptr<model::Actor>>& actors);

// `paletteCb` is the bone-palette CB to bind when this geoset has
// skinning data. Pass `geo.bonePaletteCb` directly when the actor is
// on Path B (per-geoset palette); pass `actor.skinning.ActorPaletteCb()`
// when the actor is on Path A. The caller picks because BindSdMeshGeometry
// itself has no view of the actor. Skinning is considered active iff
// both `geo.boneVb` and `paletteCb` are valid.
bool BindSdMeshGeometry(gfx::IGFXCommandList* cmd, const model::GPUGeoset& geo,
                        gfx::BufferHandle paletteCb, i32 coordId = 0);

gfx::BufferHandle PickSlot0Vb(const model::GPUGeoset& geo, i32 coordId);

void BindLayerAlbedo(gfx::IGFXCommandList* cmd, assets::TextureAssetManager::ModelScope* scope,
                     i32 textureId, gfx::TextureHandle defaultTex,
                     assets::SamplerAssetManager& samplers, u32 slot = 0);

struct CbPerFrameDesc {
    Matrix44f world = Matrix44f::identity();
    Matrix44f view = Matrix44f::identity();
    Matrix44f projection = Matrix44f::identity();
    Vector4f lightDir = {0.0f, 0.0f, 0.0f, 0.0f};
    Vector4f lightColor = {1.0f, 1.0f, 1.0f, 1.0f};
    Vector4f ambientColor = {1.0f, 1.0f, 1.0f, 0.0f};
    Vector4f extraParams = {1.0f, 1.0f, 1.0f, 1.0f};
    Vector4f texAnimParams = {0.0f, 0.0f, 1.0f, 1.0f};
    Vector4f materialFlags = {0.0f, 0.0f, 0.0f, 0.0f};
};

void WriteCbPerFrame(gfx::IGFXDevice* gfx, gfx::BufferHandle cb, const CbPerFrameDesc& d);

// The host's world fog (RenderSettings) as the BLS banks take it.
bls::FogParams FogParamsFrom(const RenderSettings::WorldFog& fog);

Vector4f NormalizedLightDir4(const Vector4f& dir);

/// A layer's texture matrix this frame: the host's where it overrides layer
/// @p layerIndex of material @p materialId (`Actor::layerUvOverrides`), else
/// the palette's entry for the layer's texture animation, else the identity.
/// Every pass that samples a layer asks here, so they cannot disagree.
bls::ShaderTexMtx LayerTexMatrix(const RenderableView& view, i32 materialId, i32 layerIndex,
                                 i32 textureAnimationId);

void ApplyTexAnimPaletteToFrame(bls::FrameInputs& frame, const RenderableView& view, i32 materialId,
                                i32 layerIndex, i32 textureAnimationId);

} // namespace whiteout::flakes::renderer::render_detail
