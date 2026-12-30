// ============================================================================
// ModelLoader — extracted from RenderService.
//
// Owns model creation, staging, and per-frame GPU-upload commit. Reaches into
// RenderService::Impl directly via friend access (same pattern used by
// FrameTicker and the other in-tree subsystems — see render_service_impl.h).
// ============================================================================

#include "model/model_loader.h"

#include "../io/mdx_model_adapter.h"
#include "assets/asset_manager.h"
#include "assets/replaceable_texture_manager.h"
#include "assets/sampler_asset_manager.h"
#include "assets/texture_asset_manager.h"
#include "bls/bls_cb_layout.h"
#include "bls/bls_draw_helpers.h"
#include "effects/spn_spawner.h"
#include "io/file_content_provider.h" // FileContentProvider::SetGame
#include "io/storage/storage_paths.h"
#include "io/wem/interchange_import.h"
#include "io/wem/wem_import.h"
#include "whiteout/flakes/util/path_utf8.h"
#include "io/wem/wem_profiles.h"
#include "model/model_instance.h"
#include "model/model_template.h"
#include "model/model_template_manager.h"
#include "render_service.h"
#include "render_service_impl.h"
#include "renderer/particle/base/particle2_emitter.h"
#include "renderer/particle/emitter_factory.h"
#include "renderer/particle/particle_adapters.h"
#include "scene_manager.h"

#include "dbg_print.h"

#include "renderer/animation/anim_math.h"
#include "renderer/core/render_profile.h" // IRenderProfile::WorldScale
#if WDX_ENABLE_M3
#include "io/m3/m3_model_adapter.h"
#include "renderer/profiles/sc2_heroes/m3_surface_table.h"
#include "renderer/profiles/sc2_heroes/sc2_light_rig.h"
#include "renderer/profiles/sc2_heroes/sc2_model_catalog.h"
#endif
#if WDX_ENABLE_D3
#include "io/d3/d3_cosmetics.h"
#include "io/d3/d3_effect_resolver.h"
#include "io/d3/d3_model_adapter.h"
#include "io/d3/d3_particle_adapter.h"
#include "renderer/particle/d3/d3_emitter.h"
#include "renderer/profiles/diablo3/d3_core_textures.h"
#include "renderer/profiles/diablo3/d3_particle_shading.h"
#include "renderer/profiles/diablo3/d3_surface_table.h"
#if WDX_HAS_PHYSICS
#include "renderer/profiles/diablo3/d3_physics.h"
#endif
#endif
#if WDX_ENABLE_D2R
#include "io/d2r/d2r_animation.h"
#include "io/d2r/d2r_asset_cache.h"
#include "io/d2r/d2r_model_adapter.h"
#include "io/d2r/d2r_paths.h"
#include "io/d2r/d2r_unit_assembly.h"
#include "renderer/profiles/diablo2r/d2r_surface_table.h"
#include "renderer/profiles/diablo2r/d2r_unit_appearance.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_model_adapter.h"
#include "io/ow/ow_paths.h"
#include "renderer/profiles/overwatch/ow_surface_table.h"

#include <whiteout/models/ow/parser.h>
#endif
#if WDX_ENABLE_D4
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_particle_adapter.h"
#include "io/d4/d4_paths.h"
#include "io/d4/d4_weather.h"
#include "renderer/effects/d4_actor_effects.h"
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/profiles/diablo4/d4_particle_shading.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/player.h>
#if WDX_HAS_PHYSICS
#include "renderer/profiles/diablo4/d4_physics.h"
#endif
#endif
#if WDX_ENABLE_M2
#include <whiteout/models/m2/types.h>
#include "io/m2/m2_model_adapter.h"
#include "model/wow_restyle.h"
#include "io/wow/place_names.h"
#include "io/wow/wmo_model_adapter.h"
#include "renderer/profiles/wow/m2_surface_table.h"
#include "renderer/profiles/wow/wmo_doodads.h"
#include "renderer/profiles/wow/wmo_surface_table.h"
#include "renderer/profiles/wow/wow_character_appearance.h"
#include "renderer/profiles/wow/wow_replaceable_textures.h"
#endif
#include "renderer/profiles/wc3/wc3_surface_table.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace whiteout::flakes::renderer::model {

using namespace ::whiteout::flakes::renderer::animation;
using namespace ::whiteout::flakes::renderer::effects;
using namespace ::whiteout::flakes::renderer::particle;
using namespace ::whiteout::flakes::renderer::assets;
using namespace ::whiteout::flakes::renderer::bls;

// The WEM profile axis. Named the way io/wem/ names it, so the two spellings of
// `ProfileId` in this file — the format's and the scene's ProductId — cannot be
// confused for each other.
namespace wem = ::whiteout::models::wem;
using namespace ::whiteout::flakes::io;

namespace {
// Where a trail emitter's textures are bound on the OWNING actor's scope. A
// trail's record indexes its own model's texture array, so its ids have to live
// somewhere no real texture id can reach; the scope is an id->entry map, so a
// sparse high id costs nothing. Four per parent emitter, the client's cap.
constexpr i32 kTrailTextureIdBase = 0x40000;

// The actor's WC3 table, created on first use. Every WC3 load path funnels
// through here, so an actor never has a null table by the time anything draws.
//
// Null when the actor's table belongs to another product — an `.m2` carries an
// M2SurfaceTable built at spawn. Returning null rather than asserting is the
// point: these call sites run for every actor in the scene, and a foreign one
// simply has no WC3 material to read.
profiles::wc3::Wc3SurfaceTable* Wc3TableFor(RenderModel& render) {
    if (!render.surfaceTable)
        render.surfaceTable = std::make_unique<profiles::wc3::Wc3SurfaceTable>();
    if (render.surfaceTable->Product() != core::ProductId::Wc3)
        return nullptr;
    return static_cast<profiles::wc3::Wc3SurfaceTable*>(render.surfaceTable.get());
}

// The public `flakes::ProductId`, which is what SceneView reports — not the
// renderer-internal twin in core/surface_table.h.
const char* ProductName(::whiteout::flakes::ProductId p) {
    switch (p) {
    case ::whiteout::flakes::ProductId::Wc3:
        return "Warcraft III";
    case ::whiteout::flakes::ProductId::Wow:
        return "World of Warcraft";
    case ::whiteout::flakes::ProductId::Sc2:
        return "StarCraft II";
    case ::whiteout::flakes::ProductId::D3:
        return "Diablo III";
    case ::whiteout::flakes::ProductId::D2r:
        return "Diablo II Resurrected";
    case ::whiteout::flakes::ProductId::D4:
        return "Diablo IV";
    case ::whiteout::flakes::ProductId::Overwatch:
        return "Overwatch";
    default:
        return "no product";
    }
}

// Local-space bounds center of a geoset. Used as its sort position in the
// back-to-front transparent pass (transformed by the actor world matrix at
// collection time). `get(i)` returns vertex i's position.
template <class Get>
Vector3f GeosetBoundsCenter(i32 count, Get&& get) {
    if (count <= 0)
        return {0, 0, 0};
    Vector3f lo = get(0), hi = lo;
    for (i32 i = 1; i < count; ++i) {
        const Vector3f p = get(i);
        lo.x = std::min(lo.x, p.x);
        lo.y = std::min(lo.y, p.y);
        lo.z = std::min(lo.z, p.z);
        hi.x = std::max(hi.x, p.x);
        hi.y = std::max(hi.y, p.y);
        hi.z = std::max(hi.z, p.z);
    }
    return {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
}

// True when a layer of the material draws through UV set 1, which is what
// makes the second interleaved copy worth uploading. Templated over the layer
// container because the two upload paths hold different material shapes.
template <class Layers>
bool AnyLayerReadsUv1(const Layers& layers) {
    for (const auto& lay : layers)
        if (lay.coordId == 1)
            return true;
    return false;
}

// The second interleaved copy of a geoset's vertices: the same base with `uv`
// carrying the second unwrap. `PickSlot0Vb` hands it to a layer whose
// `coordId` names set 1, and both upload paths — the shared template's and a
// document's own geosets — build it here, so an edited `.wem` draws its
// occlusion layer exactly as the `.mdx` it came from.
std::vector<Vertex> MakeUv1Vertices(const std::vector<Vertex>& base,
                                    const std::vector<Vector2f>& uv1) {
    std::vector<Vertex> out = base;
    const usize n = std::min(out.size(), uv1.size());
    for (usize i = 0; i < n; ++i)
        out[i].uv = uv1[i];
    return out;
}
/// A child's own scale inside its hardpoint's frame.
Matrix44f ScaledOffset(const Matrix44f& offset, f32 scale) {
    return scale != 1.0f ? Matrix44f::scaling({scale, scale, scale}) * offset : offset;
}

} // namespace

ModelLoader::ModelLoader(RenderService& rs) : rs_(rs) {}
ModelLoader::~ModelLoader() = default;

#if WDX_ENABLE_OVERWATCH
io::OwAssetCache& ModelLoader::OwCache() {
    if (!owCache_)
        owCache_ = std::make_unique<io::OwAssetCache>(rs_.Scene().ActiveContentProvider());
    // As Diablo IV's: they come with the next load, whatever the device.
    owCache_->SetGamePrograms(rs_.Settings().OwRouteB());
    return *owCache_;
}

std::shared_ptr<io::OwModelAdapter> ModelLoader::OwAdapterOf(u32 actorHandle) {
    Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    return actor ? std::dynamic_pointer_cast<io::OwModelAdapter>(actor->animation.Source())
                 : nullptr;
}

void ModelLoader::RestyleOwModel(u32 actorHandle) {
    // Which geosets draw is frame state, read on the next Evaluate; the box the
    // shadow fits follows what is shown.
    if (const auto adapter = OwAdapterOf(actorHandle))
        rs_.Scene().Actors().Find(actorHandle)->bounds = adapter->GetBounds();
}
#endif

#if WDX_ENABLE_D2R
io::D2rAssetCache& ModelLoader::D2rCache() {
    if (!d2rCache_)
        d2rCache_ = std::make_unique<io::D2rAssetCache>(rs_.Scene().ActiveContentProvider());
    return *d2rCache_;
}

profiles::diablo2r::D2rUnitAppearance& ModelLoader::D2rUnits() {
    if (!d2rUnits_)
        d2rUnits_ = std::make_unique<profiles::diablo2r::D2rUnitAppearance>();
    return *d2rUnits_;
}

std::shared_ptr<io::D2rModelAdapter> ModelLoader::D2rAdapterOf(u32 actorHandle) {
    Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    if (!actor)
        return nullptr;
    return std::dynamic_pointer_cast<io::D2rModelAdapter>(actor->animation.Source());
}

bool ModelLoader::RestyleD2rUnit(u32 actorHandle) {
    Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    if (!actor)
        return false;
    auto unit = std::dynamic_pointer_cast<io::D2rModelAdapter>(actor->animation.Source());
    // A player's items are geometry the unit was assembled with: another item
    // is another assembly, so the host reloads.
    if (!unit || !D2rUnits().ItemsCurrent(*unit))
        return false;
    const io::D2rAnimation* animation = unit->Animation();
    const u32 generation = animation ? animation->Generation() : 0;
    if (!D2rUnits().Apply(*unit))
        return false;
    // Another weapon class is another clip list: the driver re-reads it, and
    // the state it plays goes on with the new class's clip.
    if (animation && animation->Generation() != generation) {
        const animation::AnimationDriver was = std::exchange(actor->animation, {});
        actor->animation.Bind(unit);
        actor->animation.TakeOver(was, actor->cursor.actorTimeMs);
    }
    // Which geosets draw is frame state, read on the next Evaluate; the box
    // the shadow fits follows what is shown.
    actor->bounds = unit->GetBounds();
    return true;
}
#endif

#if WDX_ENABLE_D4
io::D4AssetCache& ModelLoader::D4Cache() {
    // The active scene's provider each time: a tab reads through its own, and
    // the one a closed tab leaves is gone.
    auto* provider = rs_.Scene().ActiveContentProvider();
    if (!d4Cache_)
        d4Cache_ = std::make_unique<io::D4AssetCache>(provider);
    else
        d4Cache_->SetContentProvider(provider);
    // Route B's programs come with the next load, on any backend: the device
    // decides at draw time. The module finds its slots by them.
    d4Cache_->SetGamePrograms(rs_.Settings().D4RouteB() || rs_.Settings().D4Module());
    return *d4Cache_;
}

io::D4Weathers& ModelLoader::D4Weathers() {
    if (!d4Weathers_)
        d4Weathers_ = std::make_unique<io::D4Weathers>();
    return *d4Weathers_;
}

const profiles::diablo4::D4WeatherLight& ModelLoader::D4WeatherLightNow() {
    return D4Weathers().Light(D4Cache(), rs_.Settings().D4Weather(), rs_.Settings().D4TimeOfDayMinutes());
}

std::shared_ptr<io::D4ModelAdapter> ModelLoader::D4AdapterOf(u32 actorHandle) {
    Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    if (!actor)
        return nullptr;
    return std::dynamic_pointer_cast<io::D4ModelAdapter>(actor->animation.Source());
}

void ModelLoader::SetD4Ragdoll(u32 actorHandle, bool on) {
#if WDX_HAS_PHYSICS
    if (Actor* actor = rs_.Scene().Actors().Find(actorHandle))
        if (auto* control = profiles::diablo4::D4PhysicsControlOf(actor->animation.PoseStages()))
            control->simulating = on;
#else
    (void)actorHandle;
    (void)on;
#endif
}

bool ModelLoader::D4Ragdoll(u32 actorHandle) const {
#if WDX_HAS_PHYSICS
    if (const Actor* actor = rs_.Scene().Actors().Find(actorHandle))
        if (const auto* control = profiles::diablo4::D4PhysicsControlOf(actor->animation.PoseStages()))
            return control->simulating;
#else
    (void)actorHandle;
#endif
    return false;
}

bool ModelLoader::SetD4Dye(u32 actorHandle, const std::string& dyeName) {
    Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    if (!actor || !D4AdapterOf(actorHandle))
        return false;
    auto* table = core::SurfaceTableCast<profiles::diablo4::D4SurfaceTable>(actor->render.surfaceTable.get());
    if (!table)
        return false;
    if (dyeName.empty()) {
        table->SetAppearance(profiles::diablo4::D4ActorAppearance::Off());
        return true;
    }
    const sno::d4::Game* game = D4Cache().Game();
    const sno::TocEntry* entry = game ? game->find(sno::SnoGroup::Dye, dyeName) : nullptr;
    const auto dye = entry ? game->dye(entry->snoId) : std::nullopt;
    if (!dye)
        return false;
    table->SetAppearance(profiles::diablo4::D4ActorAppearance::FromDye(*dye));
    return true;
}

const ModelLoader::D4ParticleModel* ModelLoader::ResolveD4ParticleModel(i32 snoId, u32 lookHash,
                                                                        std::optional<u32> state) {
    // The models are the open install's: none is read without one, and
    // another install's are forgotten.
    const std::shared_ptr<const sno::d4::Game> game = D4Cache().SharedGame();
    if (!game)
        return nullptr;
    if (game != d4ParticleGame_) {
        d4ParticleModels_.clear();
        d4ParticleGame_ = game;
    }
    const auto key = std::make_tuple(snoId, lookHash, state);
    auto it = d4ParticleModels_.find(key);
    if (it == d4ParticleModels_.end()) {
        // A system births dozens of these a second: read and built once.
        D4ParticleModel m;
        m.adapter = io::D4ModelAdapter::LoadBySno(snoId, D4Cache(), lookHash, state);
        if (m.adapter)
            m.data = std::make_shared<const ModelData>(m.adapter->Build());
        else
            std::fprintf(stderr, "[d4] model %d not readable\n", snoId);
        it = d4ParticleModels_.emplace(key, std::move(m)).first;
    }
    return &it->second;
}

void ModelLoader::PreloadD4ParticleModel(Actor& owner, i32 snoId, u32 lookHash, std::optional<u32> state) {
    // Under the keys UploadStagedTextures binds the child's with: a D4
    // texture is a storage path, never cube or linear.
    const D4ParticleModel* m = ResolveD4ParticleModel(snoId, lookHash, state);
    if (!m || !m->adapter)
        return;
    for (const auto& tex : m->adapter->GetTextures()) {
        if (!tex.sharedKey.empty())
            owner.assetClaims.push_back(
                rs_.Assets().Acquire(AssetKind::Texture, assets::kSoleSubKind, ContentRef::FromPath(tex.sharedKey)));
    }
}

void ModelLoader::PreloadD4EffectActors(Actor& owner, const io::D4ModelAdapter& adapter, i32 depth) {
    if (depth <= 0)
        return;
    for (const io::D4ModelAdapter::ActorPayload& p : adapter.ActorPayloads()) {
        PreloadD4ParticleModel(owner, p.snoId, p.lookHash, p.state);
        const D4ParticleModel* m = ResolveD4ParticleModel(p.snoId, p.lookHash, p.state);
        if (!m || !m->adapter)
            continue;
        for (const io::D4ModelAdapter::ParticleEntry& e : m->adapter->Particles())
            if (e.desc->Meshes() && e.desc->meshSno >= 0)
                PreloadD4ParticleModel(owner, e.desc->meshSno);
        PreloadD4EffectActors(owner, *m->adapter, depth - 1);
    }
}

Actor* ModelLoader::SpawnD4EffectActor(Actor& parent, i32 snoId, u32 lookHash, std::optional<u32> state, i32 node,
                                       const Matrix44f& offset, bool detached) {
    if (parent.treeDepth >= kMaxD4AttachDepth)
        return nullptr;
    const D4ParticleModel* m = ResolveD4ParticleModel(snoId, lookHash, state);
    if (!m || !m->adapter)
        return nullptr;
    const std::shared_ptr<IModelSource> source = m->adapter;
    Actor* child = SpawnUnitFromData(source, *m->data, parent.worldTransform, 0, nullptr);
    if (!child)
        return nullptr;
    LinkSourceChild(parent, *child, ActorRole::Attachment);
    FinishNativeActor(*child, source);
    child->ridesParentBone = true;
    child->attachParentBone = node;
    child->attachParentOffset = offset;
    // Placed now, off the parent's palette, as SpawnD3ChildActor's are.
    child->worldTransform = BoneRidingTransform(parent, parent.render.skinning.NodeMatrices(), *child);
    child->ridesParentBone = !detached;
    // Lit as its owner: a monster's weapon is a monster's pixels [inferred].
    auto* own = dynamic_cast<profiles::diablo4::D4SurfaceTable*>(child->render.surfaceTable.get());
    if (const auto* from = dynamic_cast<const profiles::diablo4::D4SurfaceTable*>(parent.render.surfaceTable.get());
        own && from) {
        own->SetHeroLights(from->HeroLights());
        own->SetActorStencil(from->ActorStencil());
    }
    return child;
}

void ModelLoader::SpawnPendingD4Attachments() {
    std::vector<u32> pending;
    pending.swap(d4PendingAttachments_);
    for (const u32 h : pending) {
        const auto d4 = D4AdapterOf(h);
        if (!d4)
            continue;
        for (const io::D4ModelAdapter::Attachment& at : d4->Attachments())
            if (Actor* owner = rs_.Scene().Actors().Find(h))
                SpawnD4EffectActor(*owner, at.actor, 0, std::nullopt, at.node, at.offset, false);
    }
}

Actor* ModelLoader::SpawnD4ParticleActor(Actor& owner, i32 snoId, const Matrix44f& initialTm, u32 forceHandle,
                                         const Vector4f& values, const Vector4f& fade) {
    const D4ParticleModel* m = ResolveD4ParticleModel(snoId);
    if (!m || !m->adapter)
        return nullptr;
    const std::shared_ptr<IModelSource> source = m->adapter;
    Actor* child = SpawnUnitFromData(source, *m->data, initialTm, forceHandle, nullptr);
    if (!child)
        return nullptr;
    LinkSourceChild(owner, *child, ActorRole::PE1);
    FinishNativeActor(*child, source);
    PlaceD4ParticleActor(child->handle, initialTm, values, fade);
    return child;
}

void ModelLoader::PlaceD4ParticleActor(u32 handle, const Matrix44f& rendered, const Vector4f& values,
                                       const Vector4f& fade) {
    Actor* a = rs_.Scene().Actors().Find(handle);
    if (!a)
        return;
    if (auto* table = core::SurfaceTableCast<profiles::diablo4::D4SurfaceTable>(a->render.surfaceTable.get()))
        table->SetEffect(values, fade);
    // The emitter places the model in the rendered world; its own world scale
    // and basis, which ScaledWorldTransform applies on top, come off first.
    Matrix44f own = Matrix44f::scaling({a->worldScale, a->worldScale, a->worldScale});
    if (a->sourceSpace != kDefaultCoordSpace)
        own = CoordinateSystem::BasisChange(a->sourceSpace, kDefaultCoordSpace) * own;
    a->worldTransform = Matrix44f::inverse(own) * rendered;
}
#endif

#if WDX_ENABLE_D3
namespace {
// Defined with the other surface builders further down; declared here because
// RestyleD3Model needs it and sits with the rest of the D3 plumbing.
void BuildD3Surfaces(Actor& actor);
} // namespace

io::D3SnoCache& ModelLoader::D3Cache() {
    if (!d3Cache_)
        d3Cache_ = std::make_unique<io::D3SnoCache>(rs_.Scene().ActiveContentProvider());
    return *d3Cache_;
}

const std::vector<std::string>& ModelLoader::D3WeatherNames() {
    auto* provider = rs_.Scene().ActiveContentProvider();
    const io::InstallRef from(provider);
    if (d3WeathersOf_ && from.Same(*d3WeathersOf_))
        return d3Weathers_;
    d3WeathersOf_ = from;
    d3Weathers_.clear();
    if (!provider)
        return d3Weathers_;
    for (const std::string& path : provider->ListFiles("base/weather", false)) {
        const usize slash = path.find_last_of("/\\");
        const std::string file = path.substr(slash == std::string::npos ? 0 : slash + 1);
        if (file.size() > 4 && file.ends_with(".wth"))
            d3Weathers_.push_back(file.substr(0, file.size() - 4));
    }
    std::sort(d3Weathers_.begin(), d3Weathers_.end());
    return d3Weathers_;
}

std::shared_ptr<io::D3ModelAdapter> ModelLoader::D3Drawable(
    const std::shared_ptr<io::D3ModelAdapter>& fresh) {
    // A player character's is its own: what it wears is kept with it.
    if (!fresh || fresh->AppearanceSno() <= 0 || D3Characters().IsCharacter(*fresh))
        return fresh;
    const u64 key = (static_cast<u64>(static_cast<u32>(fresh->AppearanceSno())) << 8) |
                    (fresh->LookIndex() & 0xFFu);
    if (auto it = d3Drawables_.find(key); it != d3Drawables_.end()) {
        auto held = it->second.lock();
        // A host that moved the look on a shared adapter has invalidated the
        // key it was filed under; drop the stale entry rather than handing back
        // a drawable that no longer matches what was asked for.
        if (held && held->LookIndex() == fresh->LookIndex())
            return held;
        d3Drawables_.erase(it);
    }
    // Weak, so an entry does not pin a 4.5 MB parse after every actor using it
    // is gone. The parse itself stays in D3SnoCache, which is budgeted; this
    // map only decides whether two actors share one drawable.
    d3Drawables_.emplace(key, fresh);
    return fresh;
}

profiles::diablo3::D3CharacterAppearance& ModelLoader::D3Characters() {
    if (!d3Characters_) {
        d3Characters_ = std::make_unique<profiles::diablo3::D3CharacterAppearance>();
        // The hair cutaway reads tag 0x10404 off the helm's per-class attach
        // model, which is an Actor the appearance discovers it needs mid-equip.
        d3Characters_->SetActorSource([this](i32 sno) { return D3Cache().Actor(sno); });
        d3Characters_->SetCosmeticSource([this](i32 effectGroup, io::d3n::PlayerClass cls, io::d3n::Gender gender) {
            return io::ResolveD3Cosmetic(effectGroup, cls, gender, D3Cache());
        });
    }
    return *d3Characters_;
}

io::D3ItemRegistry& ModelLoader::D3Items() {
    if (!d3Items_)
        d3Items_ = std::make_unique<io::D3ItemRegistry>();
    return *d3Items_;
}

std::shared_ptr<io::D3ModelAdapter> ModelLoader::D3AdapterOf(u32 actorHandle) {
    Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    if (!actor)
        return nullptr;
    return std::dynamic_pointer_cast<io::D3ModelAdapter>(actor->animation.Source());
}

void ModelLoader::SetD3Ragdoll(u32 actorHandle, bool on) {
#if WDX_HAS_PHYSICS
    if (Actor* actor = rs_.Scene().Actors().Find(actorHandle))
        if (auto* control = profiles::diablo3::D3PhysicsControlOf(actor->animation.PoseStages()))
            control->simulating = on;
#else
    (void)actorHandle;
    (void)on;
#endif
}

bool ModelLoader::D3Ragdoll(u32 actorHandle) const {
#if WDX_HAS_PHYSICS
    if (const Actor* actor = rs_.Scene().Actors().Find(actorHandle))
        if (const auto* control = profiles::diablo3::D3PhysicsControlOf(actor->animation.PoseStages()))
            return control->simulating;
#else
    (void)actorHandle;
#endif
    return false;
}

bool ModelLoader::RestyleD3Model(u32 actorHandle) {
    Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    if (!actor)
        return false;
    auto d3 = std::dynamic_pointer_cast<io::D3ModelAdapter>(actor->animation.Source());
    if (!d3 || !D3Characters().Apply(*d3))
        return false;

    // Geosets need nothing more — which of them draw is frame state, so the
    // next Evaluate already reports the new set. The materials do: a look is
    // *which variant of its material* a piece wears, and that is a different
    // texture as well as a different colour set.
    auto table = profiles::diablo3::BuildD3SurfaceTable(
        d3->SourceAppearance(), d3->LookIndex(),
        io::CollectD3Textures(d3->SourceAppearance(), d3->LookIndex(), d3->EmittedSubObjects(),
                              d3->GeosetLooks(), &D3Cache()),
        d3->EmittedSubObjects(), &D3Cache(), d3->GeosetLooks());
    bool anyValid = false;
    for (const auto& sf : table->Surfaces())
        anyValid |= sf.valid;
    if (!anyValid)
        return false;
    actor->render.surfaceTable = std::move(table);
    BuildD3Surfaces(*actor);
    StageTextures(*actor, d3->GetTextures());
    actor->render.stagedDirty = true;
    SyncD3Equipment(actorHandle);
    return true;
}

bool ModelLoader::SetD3WeaponClass(u32 actorHandle, i32 weaponClass) {
    const auto d3 = D3AdapterOf(actorHandle);
    Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    if (!d3 || !actor)
        return false;
    const i32 now = actor->animation.ActiveSequenceIndex();
    const i32 tag = d3->TagOfSequence(now);
    if (!d3->SetWeaponClass(weaponClass))
        return false;
    actor->d3Attachments.ForgetClips(actorHandle, &rs_.Particles());
    actor->animation.RefreshSequences();
    if (const i32 same = d3->SequenceForTag(tag); same != now)
        actor->animation.CutToSequenceIndex(std::max(same >= 0 ? same : d3->RestSequence(), 0));
    return true;
}

std::vector<ModelLoader::D3WornModel> ModelLoader::D3WornModels(u32 actorHandle) const {
    std::vector<D3WornModel> out;
    if (const auto it = d3Equipment_.find(actorHandle); it != d3Equipment_.end())
        for (const D3EquipChild& c : it->second)
            out.push_back({c.visualSlot, c.hardpoint, c.child});
    return out;
}

void ModelLoader::SyncD3Equipment(u32 actorHandle) {
    Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    if (!actor)
        return;
    auto d3 = std::dynamic_pointer_cast<io::D3ModelAdapter>(actor->animation.Source());
    if (!d3)
        return;
    const auto wanted = D3Characters().OutfitAttachments(*d3);
    auto& have = d3Equipment_[actorHandle];

    // Drop entries whose child died some other way (a reload, a Clear), so a
    // stale handle can never despawn an unrelated actor that reused it.
    have.erase(std::remove_if(have.begin(), have.end(),
                              [&](const D3EquipChild& c) {
                                  const Actor* ch = rs_.Scene().Actors().Find(c.child);
                                  return !ch || ch->parent != actorHandle;
                              }),
               have.end());

    const auto& app = d3->SourceAppearance();

    // Match existing children to wanted entries. A shoulder item wants two
    // children under one (slot, gbid) — possibly the same sno — so matching
    // consumes entries: exact hardpoint first, then same-model-anywhere,
    // which is the sheathe toggle and becomes a MOVE, never a respawn.
    std::vector<bool> consumed(wanted.size(), false);
    auto claim = [&](const D3EquipChild& c, bool exactHardpoint) -> i32 {
        for (usize i = 0; i < wanted.size(); ++i) {
            if (consumed[i])
                continue;
            const auto& w = wanted[i];
            if (w.visualSlot != c.visualSlot || w.itemGbid != c.itemGbid ||
                w.actorSno != c.actorSno)
                continue;
            if (exactHardpoint && c.hardpoint != w.hardpoint)
                continue;
            consumed[i] = true;
            return static_cast<i32>(i);
        }
        return -1;
    };
    std::vector<i32> match(have.size(), -1);
    for (usize h = 0; h < have.size(); ++h)
        match[h] = claim(have[h], /*exactHardpoint*/ true);
    for (usize h = 0; h < have.size(); ++h)
        if (match[h] < 0)
            match[h] = claim(have[h], /*exactHardpoint*/ false);

    // The engine stamps an attached item's dye onto every sub-object of the
    // child (ActorModel_AttachItemModel, retail 0x750A70).
    auto stampDye = [&](u32 childHandle, i32 dye) {
        Actor* ch = rs_.Scene().Actors().Find(childHandle);
        if (!ch)
            return;
        if (auto ca = std::dynamic_pointer_cast<io::D3ModelAdapter>(ch->animation.Source()))
            ca->SetGeosetDyes(std::vector<i32>(ca->EmittedSubObjects().size(),
                                               (dye >= 2 && dye <= 22) ? dye : 0));
    };

    std::vector<D3EquipChild> kept;
    for (usize h = 0; h < have.size(); ++h) {
        if (match[h] < 0) {
            DestroyActor(have[h].child);
            continue;
        }
        const auto& w = wanted[static_cast<usize>(match[h])];
        stampDye(have[h].child, w.dyeType);
        if (have[h].hardpoint != w.hardpoint) {
            const auto at = io::d3::ResolveD3Attach(app, w.hardpoint);
            if (Actor* ch = rs_.Scene().Actors().Find(have[h].child)) {
                ch->attachParentBone = at.bone;
                ch->attachParentOffset = ScaledOffset(at.offset, w.scale);
                ch->worldTransform =
                    BoneRidingTransform(*actor, actor->render.skinning.NodeMatrices(), *ch);
            }
            have[h].hardpoint = w.hardpoint;
        }
        kept.push_back(std::move(have[h]));
    }
    for (usize i = 0; i < wanted.size(); ++i) {
        if (consumed[i])
            continue;
        const auto& w = wanted[i];
        const auto at = io::d3::ResolveD3Attach(app, w.hardpoint);
        Actor* child =
            SpawnD3ChildActor(*actor, w.actorSno, at.bone, at.offset, false, w.scale, 0x11000, /*own*/ true);
        if (!child)
            continue;
        stampDye(child->handle, w.dyeType);
        D3EquipChild rec;
        rec.visualSlot = w.visualSlot;
        rec.itemGbid = w.itemGbid;
        rec.actorSno = w.actorSno;
        rec.hardpoint = w.hardpoint;
        rec.scale = w.scale;
        rec.child = child->handle;
        kept.push_back(std::move(rec));
    }
    std::vector<io::D3ModelAdapter::Worn> worn;
    for (const D3EquipChild& c : kept)
        if (const Actor* child = rs_.Scene().Actors().Find(c.child))
            worn.push_back({c.visualSlot, c.hardpoint, c.scale,
                            std::dynamic_pointer_cast<const io::D3ModelAdapter>(child->animation.Source())});
    d3->SetWornModels(std::move(worn));
    have = std::move(kept);
    if (have.empty())
        d3Equipment_.erase(actorHandle);
}

void ModelLoader::SetupD3Actor(Actor& actor, const std::shared_ptr<io::D3ModelAdapter>& d3) {
    // Warm the core textures with the actor (D3CoreTextures): the shading
    // binds them where a material supplies nothing, and would otherwise acquire
    // them on the first draw — a draw-time acquire is a mid-capture asset need
    // the dtrace harness rightly aborts on. The AssetManager dedupes by ref, so
    // the shading model's later Acquire lands on these already-loaded slots.
    for (u32 k = 1; k < static_cast<u32>(io::D3CoreTexture::Count); ++k) {
        const auto kind = static_cast<io::D3CoreTexture>(k);
        actor.assetClaims.push_back(rs_.Assets().Acquire(
            AssetKind::Texture, profiles::diablo3::D3CoreTextureSubKind(kind),
            profiles::diablo3::D3CoreTextureRef(rs_.Scene().ActiveContentProvider(), kind)));
    }

    // Built off the parsed appearance, M2's and M3's precedent — per-look
    // material data does not fit MaterialData. Stamped only when something
    // resolved: a table with no valid entry leaves the whole actor on Unlit,
    // which draws where this model would vanish.
    auto table = profiles::diablo3::BuildD3SurfaceTable(
        d3->SourceAppearance(), d3->LookIndex(),
        io::CollectD3Textures(d3->SourceAppearance(), d3->LookIndex(), d3->EmittedSubObjects(),
                              d3->GeosetLooks(), &D3Cache()),
        d3->EmittedSubObjects(), &D3Cache(), d3->GeosetLooks());
    bool anyValid = false;
    for (const auto& s : table->Surfaces())
        anyValid |= s.valid;
    if (anyValid) {
        actor.render.surfaceTable = std::move(table);
        BuildD3Surfaces(actor);
        actor.shadingModel = core::ShadingModelId::D3Standard;
    }

    // What a TriggerEvent reaches, and it is not only particles.
    //
    // The route that carries the shipped content is a TriggerEvent on the
    // ACTOR, fired by message 1000 when the actor comes into existence and
    // resolving through an EffectGroup more often than not. Its payload is a
    // `.prt` 10,690 times and a whole other `.acr` 594 — a relic on its altar,
    // a banner on its pole — and the second kind becomes a child model here.
    // The third route, `BoneStructure::snoParticle`, is real but rare: 5 of the
    // first 2,500 `.app`, 33 attachments, 3 distinct files. See
    // io/d3/d3_effect_resolver.h for the census that ranks them, and
    // renderer/effects/d3_attachment_pool.h for the fourth, which is per frame.
    //
    // None of them carries per-emitter animation tracks of the kind `.mdx` and
    // `.m2` do. Everything animated lives inside the `.prt`, on the system's
    // own clock, so all the host owes an emitter per frame is the world matrix
    // of the bone (and hardpoint) it rides.
    const auto& app = d3->SourceAppearance();
    i32 emitterId = 0;

    // Emitter shapes 6, 7 and 11 spray off the model's own surface, so they
    // need its triangles. Built at most once per actor and shared by every
    // emitter that asks — 6.7% of the corpus does, and an actor that carries
    // none never pays for it.
    std::shared_ptr<const particle::d3::EmitMesh> emitMesh;
    bool emitMeshTried = false;

    // What the load-time route starts that a stop can end, the stops it
    // resolved, and its timed actors: handed to the attachment pool once bound.
    struct TrackedEmitter {
        u32 key;
        i32 emitterId;
        particle::ParticleOutput output;
    };
    std::vector<TrackedEmitter> trackedEmitters;
    std::vector<std::pair<u32, u32>> trackedChildren; // key, handle
    std::vector<const io::d3::ResolvedEffect*> loadStops;
    std::vector<std::pair<u32, const io::d3::ResolvedEffect*>> timedChildren;
    std::vector<io::d3::ResolvedEffect> actorFx;
    struct Repeat {
        const io::d3::ResolvedEffect* fx;
        i32 emitterId;
        particle::ParticleOutput output;
        u32 child;
    };
    std::vector<Repeat> repeats;

    // `TriggerConditions_RollDelay` S:0x710060CEA0 rolls the chance and draws
    // the delay inside its spread at each play, the load's too; off the actor,
    // as the attachment pool's rolls are.
    auto roll = [&](usize k, const io::d3::ResolvedEffect& fx, i32& delayTicks) {
        const u32 h = particle::MixSeed(actor.handle, 0xD3A00000u + static_cast<u32>(k));
        const f32 spread = static_cast<f32>(particle::MixSeed(h, 0x9E3779B9u) >> 8) / 16777216.0f;
        delayTicks = fx.tmDelayMin + static_cast<i32>(spread * static_cast<f32>(std::max(0, fx.tmDelayRange)));
        return static_cast<f32>(h >> 8) / 16777216.0f < fx.chance;
    };

    auto addEmitter = [&](i32 snoParticle, i32 bone, const Matrix44f& offset,
                          const io::d3::ResolvedEffect* fx, i32 delayTicks) {
        auto prt = D3Cache().Particle(snoParticle);
        if (!prt)
            return;
        auto desc = io::d3::BuildD3EmitterDesc(*prt, snoParticle, &D3Cache());
        profiles::diablo3::D3ResolveParticleMaterial(*prt, &D3Cache(), desc->d3mat);
        profiles::diablo3::D3BindParticleTextures(actor, desc);
        WarmD3SubSystems(actor, desc.get());
        const bool samplesSurface = desc->SamplesModelSurface();
        auto em = particle::EmitterFactory::CreateD3(
            std::move(desc), bone, offset, particle::MixSeed(actor.handle, (u32)emitterId),
            {actor.handle, emitterId, [this] { return rs_.Scene().AllocActorId(); }});
        if (fx) {
            if (auto* d3em = em->AsD3()) {
                d3em->SetDetached(fx->triggerType == io::d3::kD3TriggerSpawnAttached);
                d3em->SetStartDelay(static_cast<f32>(delayTicks) / 60.0f);
                d3em->SetSpawnScalar(fx->driverT);
            }
            if (fx->triggerType == 0)
                trackedEmitters.push_back({fx->key, emitterId, em->DrawHeader().output});
            if (fx->tmRepeat > 0)
                repeats.push_back({fx, emitterId, em->DrawHeader().output, 0});
        }
        if (samplesSurface) {
            if (!emitMeshTried) {
                emitMeshTried = true;
                emitMesh = io::d3::BuildD3EmitMesh(app, d3->EmittedSubObjects());
            }
            em->SetEmitMesh(emitMesh);
        }
        // Registered in the space its own output declares: a type 1/3/4 system
        // emits models, and the two spaces are separate id ranges.
        rs_.Particles().AddEmitter(actor.handle, emitterId++, std::move(em));
    };

    if (const io::d3n::Actor* acr = d3->SourceActor()) {
        std::string_view look;
        if (d3->LookIndex() < d3->Looks().size())
            look = d3->Looks()[d3->LookIndex()];
        actorFx = io::d3::ResolveActorEffects(*acr, io::d3::kD3MsgActorSpawned, D3Cache(), look, true);
        // The load plays once, so a weighted group is drawn once, off the actor.
        io::d3::KeepD3Choices(actorFx, [&](i32 choice) {
            const u32 h = particle::MixSeed(actor.handle, 0xC401CE00u + static_cast<u32>(choice));
            return static_cast<f32>(h >> 8) / 16777216.0f;
        });
        for (usize k = 0; k < actorFx.size(); ++k) {
            const auto& fx = actorFx[k];
            if (fx.kind == io::d3::ResolvedEffect::Kind::Stop) {
                loadStops.push_back(&fx);
                continue;
            }
            i32 delayTicks = 0;
            if (!roll(k, fx, delayTicks)) {
                // Lost this play; a repeating one rolls again at each period.
                if (fx.tmRepeat > 0)
                    repeats.push_back({&fx, -1, particle::ParticleOutput::Billboard, 0});
                continue;
            }
            const auto at = io::d3::ResolveD3Attach(app, fx.hardpoint);
            if (fx.kind == io::d3::ResolvedEffect::Kind::Actor) {
                const bool detached = fx.triggerType == io::d3::kD3TriggerSpawnAttached;
                Actor* c = SpawnD3ChildActor(actor, fx.sno, at.bone, at.offset, detached,
                                             io::d3::D3ActorPayloadScale(fx, D3Cache()), fx.animTag);
                if (c && fx.triggerType == 0)
                    trackedChildren.push_back({fx.key, c->handle});
                if (c && detached && fx.tmDuration > 0)
                    timedChildren.push_back({c->handle, &fx});
                if (fx.tmRepeat > 0)
                    repeats.push_back({&fx, -1, particle::ParticleOutput::Billboard, c ? c->handle : 0u});
            } else {
                addEmitter(fx.sno, at.bone, at.offset, &fx, delayTicks);
            }
        }
    }

    for (usize b = 0; b < app.arBones.size(); ++b)
        if (app.arBones[b].snoParticle.valid())
            addEmitter(app.arBones[b].snoParticle.id, static_cast<i32>(b), Matrix44f::identity(),
                       nullptr, 0);

    // Past every id the load-time route just used, so the two never collide.
    actor.d3Attachments.Bind(
        d3, &D3Cache(), emitterId, [this] { return rs_.Scene().AllocActorId(); },
        [this](u32 h) { return rs_.Scene().Actors().Find(h); },
        [this](Actor& a, const void* desc) { WarmD3SubSystems(a, desc); });
    const i32 now = rs_.Scene().GetAnimationTime();
    for (const auto& t : trackedEmitters)
        actor.d3Attachments.Track(t.key, t.emitterId, t.output, 0);
    for (const auto& [key, handle] : trackedChildren)
        actor.d3Attachments.Track(key, -1, particle::ParticleOutput::Billboard, handle);
    for (const auto* s : loadStops)
        actor.d3Attachments.ScheduleStop(now + (s->tmDelayMin * 1000) / 60, s->triggerType, s->key);
    for (const auto& [handle, fx] : timedChildren)
        actor.d3Attachments.NoteTimedChild(handle, now, static_cast<f32>(fx->tmDuration) / 60.0f,
                                           D3ActorFadeSeconds(fx->sno));
    for (const Repeat& r : repeats)
        actor.d3Attachments.NoteRepeat(*r.fx, now, r.emitterId, r.output, r.child);
}

Actor* ModelLoader::SpawnD3ParticleActor(Actor& owner, i32 snoActor, const Matrix44f& initialTm,
                                         u32 forceHandle) {
    if (owner.treeDepth >= kMaxD3AttachDepth)
        return nullptr;
    auto adapter =
        io::D3ModelAdapter::LoadActorBySno(snoActor, D3Cache(), rs_.Settings().D3LazyAnimations());
    if (!adapter)
        return nullptr;
    adapter = D3Drawable(adapter);

    Actor* child = SpawnChildFromSource(owner, ActorRole::PE1, adapter, forceHandle);
    if (!child)
        return nullptr;
    // A free placement, not a bone ride: `Actor_SpawnFromSno` takes a transform
    // and the system never sends another one.
    child->worldTransform = initialTm;
    child->shadingModel = core::ShadingModelId::Unlit;
    SetupD3Actor(*child, adapter);
    return child;
}

namespace {
/// The engine's live-system cap (`ParticleSystem_Spawn` @0x71000AB680), here
/// over the systems `.prt` events spawn — the ones that can multiply.
constexpr usize kMaxD3EventSystems = 256;
/// Their emitter ids, past any an actor's own routes hand out.
constexpr i32 kD3SubSystemIdBase = 1 << 28;
} // namespace

bool ModelLoader::SpawnD3SubSystem(Actor& owner, i32 snoParticle, u32 handle,
                                   const Matrix44f& at, f32 driverT) {
    if (snoParticle < 0 || handle == 0 || d3SubSystems_.size() >= kMaxD3EventSystems)
        return false;
    // One desc per (actor, `.prt`): its textures are bound in the actor's own
    // scope, and a per-particle event would otherwise parse the file per birth.
    const u64 descKey = (static_cast<u64>(owner.handle) << 32) | static_cast<u32>(snoParticle);
    std::shared_ptr<const particle::d3::EmitterDesc> desc;
    if (auto it = d3SubDescs_.find(descKey); it != d3SubDescs_.end()) {
        desc = std::static_pointer_cast<const particle::d3::EmitterDesc>(it->second);
    } else {
        auto prt = D3Cache().Particle(snoParticle);
        if (!prt)
            return false;
        auto built = io::d3::BuildD3EmitterDesc(*prt, snoParticle, &D3Cache());
        profiles::diablo3::D3ResolveParticleMaterial(*prt, &D3Cache(), built->d3mat);
        profiles::diablo3::D3BindParticleTextures(owner, built);
        desc = built;
        d3SubDescs_.emplace(descKey, desc);
    }
    if (desc->maxInstances > 0) {
        i32 live = 0;
        for (const auto& [h, s] : d3SubSystems_)
            live += s.sno == snoParticle ? 1 : 0;
        if (live >= desc->maxInstances)
            return false;
    }
    const i32 id = kD3SubSystemIdBase | static_cast<i32>(handle & 0x0FFFFFFFu);
    auto em = particle::EmitterFactory::CreateD3(
        desc, -1, Matrix44f::identity(), particle::MixSeed(owner.handle, static_cast<u32>(id)),
        {owner.handle, id, [this] { return rs_.Scene().AllocActorId(); }});
    em->SetSpawnScalar(driverT);
    em->PlaceAt(at);
    const auto output = em->DrawHeader().output;
    rs_.Particles().AddEmitter(owner.handle, id, std::move(em));
    d3SubSystems_[handle] = {owner.handle, id, static_cast<u8>(output), snoParticle};
    return true;
}

void ModelLoader::WarmD3SubSystems(Actor& owner, const void* descPtr, i32 depth) {
    // The events nest (a spawned system's own events), so bounded like the
    // effect resolver's groups.
    if (!descPtr || depth >= 8)
        return;
    const auto& desc = *static_cast<const particle::d3::EmitterDesc*>(descPtr);
    for (const auto& ev : desc.events) {
        if (ev.snoParticle < 0)
            continue;
        const u64 key = (static_cast<u64>(owner.handle) << 32) | static_cast<u32>(ev.snoParticle);
        if (d3SubDescs_.count(key))
            continue;
        auto prt = D3Cache().Particle(ev.snoParticle);
        if (!prt)
            continue;
        auto built = io::d3::BuildD3EmitterDesc(*prt, ev.snoParticle, &D3Cache());
        profiles::diablo3::D3ResolveParticleMaterial(*prt, &D3Cache(), built->d3mat);
        profiles::diablo3::D3BindParticleTextures(owner, built);
        d3SubDescs_.emplace(key, std::shared_ptr<const particle::d3::EmitterDesc>(built));
        WarmD3SubSystems(owner, built.get(), depth + 1);
    }
}

void ModelLoader::PlaceD3SubSystem(u32 handle, const Matrix44f& at) {
    const auto it = d3SubSystems_.find(handle);
    if (it == d3SubSystems_.end())
        return;
    const auto& s = it->second;
    auto* em = rs_.Particles().GetEmitter(s.owner, static_cast<particle::ParticleOutput>(s.output),
                                          s.emitterId);
    if (auto* d3 = em ? em->AsD3() : nullptr)
        d3->PlaceAt(at);
}

void ModelLoader::StopD3SubSystem(u32 handle, i32 stopType) {
    const auto it = d3SubSystems_.find(handle);
    if (it == d3SubSystems_.end())
        return;
    const auto s = it->second;
    const auto output = static_cast<particle::ParticleOutput>(s.output);
    auto* em = rs_.Particles().GetEmitter(s.owner, output, s.emitterId);
    auto* d3 = em ? em->AsD3() : nullptr;
    if (!d3)
        return;
    if (stopType == io::d3::kD3TriggerStopNow) {
        // `TrackedInstance_Release`: released now, and what it reports on the
        // way out is harvested by the removal.
        d3->Release();
        rs_.Particles().RemoveEmitter(s.owner, output, s.emitterId);
        d3SubSystems_.erase(it);
        return;
    }
    d3->RequestStop();
}

void ModelLoader::ReapD3SubSystems() {
    for (auto it = d3SubSystems_.begin(); it != d3SubSystems_.end();) {
        const auto& s = it->second;
        const auto output = static_cast<particle::ParticleOutput>(s.output);
        auto* em = rs_.Scene().Actors().Find(s.owner)
                       ? rs_.Particles().GetEmitter(s.owner, output, s.emitterId)
                       : nullptr;
        auto* d3 = em ? em->AsD3() : nullptr;
        if (d3 && !d3->Finished()) {
            ++it;
            continue;
        }
        if (d3)
            rs_.Particles().RemoveEmitter(s.owner, output, s.emitterId);
        it = d3SubSystems_.erase(it);
    }
    for (auto it = d3SubDescs_.begin(); it != d3SubDescs_.end();) {
        if (!rs_.Scene().Actors().Find(static_cast<u32>(it->first >> 32)))
            it = d3SubDescs_.erase(it);
        else
            ++it;
    }
}

f32 ModelLoader::D3ActorFadeSeconds(i32 snoActor) {
    return io::d3::D3ActorExpiryFade(snoActor, D3Cache());
}

Actor* ModelLoader::SpawnD3ChildActor(Actor& parent, i32 snoActor, i32 bone,
                                      const Matrix44f& offset, bool detached, f32 scale,
                                      i32 animTag, bool own) {
    if (parent.treeDepth >= kMaxD3AttachDepth)
        return nullptr;
    auto adapter =
        io::D3ModelAdapter::LoadActorBySno(snoActor, D3Cache(), rs_.Settings().D3LazyAnimations());
    if (!adapter)
        return nullptr;
    // Shared on `(appearanceSno, lookIndex)` like any other D3 drawable. A
    // hardpoint child is exactly the kind of model a scene holds several of.
    if (!own)
        adapter = D3Drawable(adapter);

    Actor* child = SpawnChildFromSource(parent, ActorRole::Attachment, adapter);
    if (!child)
        return nullptr;
    child->ridesParentBone = true;
    child->attachParentBone = bone;
    child->attachParentOffset = ScaledOffset(offset, scale);
    child->shadingModel = core::ShadingModelId::Unlit;
    // Placed now, off the parent's live palette, rather than waiting for the
    // next evaluation pass: an anim attachment spawns *after* the walk that
    // would place it, and the frame it appears is a frame it would otherwise
    // spend at the parent's origin.
    child->worldTransform =
        BoneRidingTransform(parent, parent.render.skinning.NodeMatrices(), *child);
    child->ridesParentBone = !detached;
    if (const i32 seq = adapter->SequenceForTag(animTag); seq >= 0)
        child->animation.SetActiveSequenceIndex(seq);
    // A spawned `.acr` is an actor like any other: its own materials, its own
    // spawn-message effects, its own keyframed attachments.
    SetupD3Actor(*child, adapter);
    return child;
}
#endif

#if WDX_ENABLE_M2
profiles::wow::WowReplaceableTextures& ModelLoader::WowReplaceables() {
    if (!wowReplaceables_)
        wowReplaceables_ = std::make_unique<profiles::wow::WowReplaceableTextures>();
    // A thumbnail's spawn may have left it on another build's tables.
    if (auto* provider = rs_.Scene().ActiveContentProviderIfAny())
        wowReplaceables_->SetContentProvider(provider);
    return *wowReplaceables_;
}

profiles::wow::WowCharacterAppearance& ModelLoader::WowCharacters() {
    if (!wowCharacters_)
        wowCharacters_ = std::make_unique<profiles::wow::WowCharacterAppearance>();
    if (auto* provider = rs_.Scene().ActiveContentProviderIfAny())
        wowCharacters_->SetContentProvider(provider);
    return *wowCharacters_;
}

io::wow::BoneWindTable& ModelLoader::WowBoneWind() {
    if (!wowBoneWind_)
        wowBoneWind_ = std::make_unique<io::wow::BoneWindTable>();
    return *wowBoneWind_;
}

io::wow::AnimationDataTable& ModelLoader::WowAnimationData() {
    if (!wowAnimationData_)
        wowAnimationData_ = std::make_unique<io::wow::AnimationDataTable>();
    return *wowAnimationData_;
}

io::wow::WindSettingsTable& ModelLoader::WowWindSettings() {
    if (!wowWindSettings_)
        wowWindSettings_ = std::make_unique<io::wow::WindSettingsTable>();
    return *wowWindSettings_;
}

io::wow::LightTables& ModelLoader::WowLightTables() {
    if (!wowLightTables_)
        wowLightTables_ = std::make_unique<io::wow::LightTables>();
    return *wowLightTables_;
}

io::wow::PlaceNames& ModelLoader::WowPlaceNames() {
    if (!wowPlaceNames_)
        wowPlaceNames_ = std::make_unique<io::wow::PlaceNames>();
    return *wowPlaceNames_;
}
#endif

#if WDX_ENABLE_M3
profiles::sc2_heroes::Sc2ModelCatalog& ModelLoader::Sc2Catalog() {
    if (!sc2Catalog_)
        sc2Catalog_ = std::make_unique<profiles::sc2_heroes::Sc2ModelCatalog>();
    return *sc2Catalog_;
}

profiles::sc2_heroes::Sc2LightRigs& ModelLoader::Sc2LightRigs() {
    if (!sc2LightRigs_)
        sc2LightRigs_ = std::make_unique<profiles::sc2_heroes::Sc2LightRigs>();
    return *sc2LightRigs_;
}
#endif

#if WDX_ENABLE_M2

bool ModelLoader::RestyleWowModel(u32 actorHandle, const ContentRef& ref) {
    Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    if (!actor)
        return false;
    auto m2 = std::dynamic_pointer_cast<io::M2ModelAdapter>(actor->animation.Source());
    if (!m2)
        return false;

    // The same pair TrySpawnForeign runs, in the same order and for the same
    // reason — see there.
    auto* provider = rs_.Scene().ActiveContentProvider();
    auto& replaceables = WowReplaceables();
    replaceables.SetContentProvider(provider);
    replaceables.Apply(*m2, ref);
    auto& characters = WowCharacters();
    characters.SetContentProvider(provider);
    const std::vector<io::wow::WornModel> worn = characters.Apply(*m2, ref);

    // Geosets need nothing more: which submeshes draw is frame state, so the
    // next Evaluate already reports the new set. The textures do — GetTextures
    // re-reads the slots the two passes just filled, and staging them again
    // makes UploadStagedTextures replace each one where it stands.
    StageTextures(*actor, m2->GetTextures());
    actor->render.stagedDirty = true;
    // Particles do NOT re-read anything: their colours were baked into an
    // EmitterDesc at spawn, so they need the new skin pushed at them.
    RestyleWowParticleColors(actorHandle, *m2);
    actor->wowUnit = replaceables.IsCreatureModel(ref);
    // The one part of a restyle that is not in place: these are other files.
    WearWowModels(actorHandle, *m2, worn);
    return true;
}

void ModelLoader::RestyleWowParticleColors(u32 handle, io::M2ModelAdapter& m2) {
    const auto& records = m2.SourceModel().particleEmitters;
    // Nothing to do for the 13 596 of 14 060 corpus models that carry no
    // recolourable emitter, and answering that costs a walk over a short array
    // rather than a rebuild of every emitter the actor has.
    const bool any = std::any_of(records.begin(), records.end(), [](const auto& e) {
        return M2ParticleColorOverride::SlotOf(e.particleColorIndex) >= 0;
    });
    if (!any)
        return;

    const auto configs = m2.GetM2ParticleConfigs();
    const bool linear = rs_.Pipeline().LoadTimeProfile().LinearShading();
    const usize n = (std::min)(configs.size(), records.size());
    for (usize i = 0; i < n; ++i) {
        // Only the emitters the skin can actually touch. Re-describing the rest
        // would drop nothing visible but would re-arm their squirt for no
        // reason, and this runs on a user gesture.
        if (M2ParticleColorOverride::SlotOf(records[i].particleColorIndex) < 0)
            continue;
        auto desc = particle::DescFromM2Config(configs[i], linear);
        // SetDesc substitutes a default for anything shapeless, so a desc that
        // did not build would quietly turn a working emitter inert rather than
        // leave it alone. Leaving it alone is the right answer.
        if (!desc || !desc->shape)
            continue;
        // A new desc rather than a new emitter: the pool, the seed and the
        // trails stay exactly as they were, so a skin change recolours the fire
        // instead of putting it out and lighting it again.
        for (const particle::ParticleOutput output :
             {particle::ParticleOutput::Billboard, particle::ParticleOutput::ChildModel}) {
            auto* registered = rs_.Particles().GetEmitter(handle, output, static_cast<i32>(i));
            if (auto* em = registered ? registered->AsEmitter2() : nullptr) {
                const bool squirt = em->SquirtPending();
                em->SetDesc(desc);
                em->SetSquirtPending(squirt);
            }
        }
    }
}
#endif

Actor* ModelLoader::SpawnChild(Actor& parent, ActorRole role, std::shared_ptr<ModelTemplate> tmpl,
                               const Matrix44f& initialTm, u32 forceHandle) {
    if (!tmpl)
        return nullptr;

    const u32 childH = forceHandle != 0 ? forceHandle : rs_.Scene().AllocActorId();
    auto child = std::make_unique<Actor>();
    child->scene = rs_.ActiveSceneId();
    child->handle = childH;
    child->parent = parent.handle;
    child->role = role;
    child->treeDepth = parent.treeDepth + 1;
    child->worldTransform = initialTm;
    child->teamColor = parent.teamColor; // inherit
    if (tmpl->adapter)
        child->animation.Bind(tmpl->adapter);

    // Default birth-time policy by role: Attachment / PE1 children pause with
    // their ancestor (use ancestor's actorTimeMs so paused parents pause their
    // visual children too); SPN children continue using the wall clock since
    // their lifetime is wall-clock-managed by SpnSpawner.
    // Callers may override via animation.SetBirthTimeMs after this call.
    if (role == ActorRole::SPN) {
        child->animation.SetBirthTimeMs(rs_.Scene().GetAnimationTime());
    } else {
        child->animation.SetBirthTimeMs(AncestorActorTimeMs(parent, rs_.Scene().Actors()));
    }

    StageActor(child.get(), tmpl);
    parent.children.push_back(childH);

    Actor* ptr = child.get();
    rs_.Scene().Actors().All()[childH] = std::move(child);
    if (role == ActorRole::PE1)
        rs_.Scene().IncrementPE1Instances();

    // A child carries attachments of its own, and the top-level spawn is not
    // the only place that has to wire them: a Definitive building's birth model
    // is a CONTAINER — two additive glow geosets plus an `UBirth.mdl`
    // attachment holding every visible piece — so stopping the tree at depth 1
    // renders the birth as nothing at all. Bounded by the depth cap the PE1
    // route already uses, since an attachment chain that loops back on itself
    // would otherwise spawn actors without end.
    if (ptr->treeDepth < kMaxChildModelDepth) {
        if (!tmpl->attachmentConfigs.empty())
            SetAttachmentConfigs(childH, tmpl->attachmentConfigs);
        PreloadChildTemplates(*ptr, *tmpl);
    }
    return ptr;
}

Actor* ModelLoader::AttachChild(Actor& parent, std::optional<i32> attachmentId,
                                std::shared_ptr<IModelSource> source, const Matrix44f& pose, bool mirrored) {
    Actor::HungModel hung{0, -1, pose, mirrored};
    if (attachmentId) {
        const auto slot = std::find_if(
            parent.attachmentSlots.begin(), parent.attachmentSlots.end(),
            [&](const Actor::AttachmentSlot& s) { return s.config.attachmentId == *attachmentId; });
        if (slot == parent.attachmentSlots.end())
            return nullptr;
        hung.slot = static_cast<i32>(slot - parent.attachmentSlots.begin());
    }
    const u32 parentHandle = parent.handle;
    Actor* child = SpawnChildFromSource(parent, ActorRole::Attachment, std::move(source));
    // The spawn may have moved the parent.
    if (Actor* p = rs_.Scene().Actors().Find(parentHandle); p && child) {
        hung.handle = child->handle;
        p->hungModels.push_back(hung);
    }
    return child;
}

Actor* ModelLoader::SpawnChildFromSource(Actor& parent, ActorRole role,
                                         std::shared_ptr<IModelSource> source, u32 forceHandle) {
    Actor* child = SpawnUnitFromSource(std::move(source), parent.worldTransform, forceHandle);
    if (!child)
        return nullptr;
    LinkSourceChild(parent, *child, role);
    return child;
}

Actor* ModelLoader::SpawnSharedChild(Actor& parent, ActorRole role,
                                     const std::shared_ptr<IModelSource>& source, SharedSpawn& shared) {
    if (!source)
        return nullptr;
    if (!shared.data)
        shared.data = std::make_shared<const ModelData>(source->Build());
    // A deforming geoset rewrites its own copy every frame: nothing to share.
    const bool deforms = std::any_of(shared.data->meshes.begin(), shared.data->meshes.end(),
                                     [](const MeshData& mesh) { return mesh.deformable; });
    Actor* child = SpawnUnitFromData(source, *shared.data, parent.worldTransform, 0,
                                     deforms ? nullptr : &shared);
    if (!child)
        return nullptr;
    LinkSourceChild(parent, *child, role);
    return child;
}

void ModelLoader::LinkSourceChild(Actor& parent, Actor& child, ActorRole role) {
    // SpawnUnitFromSource built a top-level actor; this is the linking half of
    // SpawnChild applied on top. Kept as two steps rather than a shared helper
    // because the orders differ — a template child is linked before staging,
    // a source child is built before there is anything to link.
    child.parent = parent.handle;
    child.role = role;
    child.treeDepth = parent.treeDepth + 1;
    child.teamColor = parent.teamColor;
    child.animation.SetBirthTimeMs(AncestorActorTimeMs(parent, rs_.Scene().Actors()));
    parent.children.push_back(child.handle);
    // Paired with DestroyActor's decrement, which keys off the role and not off
    // how the child was spawned. Missing it once model particles took this route
    // would have driven the instance counter negative rather than merely made
    // the cap generous.
    if (role == ActorRole::PE1)
        rs_.Scene().IncrementPE1Instances();
}

struct ModelLoader::KeptEffects {
    std::vector<std::pair<particle::EmitterKey, std::unique_ptr<particle::ParticleEmitter>>> particles;
    std::vector<ribbon::RibbonService::Detached> ribbons;
    std::vector<std::pair<i32, std::unique_ptr<corn_effects::CornEffectsEmitter>>> corn;
};

Actor* ModelLoader::RespawnWemDocument(u32 handle, const io::WemDocument& document, wem::ProfileId profile,
                                       const Matrix44f& initialTm, const io::WemMdxOptions& mdx, bool oneSet,
                                       bool keepEffects, std::optional<u32> cornSeed) {
    // Out of the services before the destroy, whose RemoveModel would free them.
    KeptEffects kept;
    if (keepEffects) {
        kept.particles = rs_.Particles().DetachModel(handle);
        kept.ribbons = rs_.Ribbons().DetachModel(handle);
        kept.corn = rs_.CornEffects().DetachModel(handle);
    }
    DestroyActor(handle);
    respawn_ = {handle, keepEffects ? &kept : nullptr, cornSeed};
    Actor* actor = SpawnWemDocument(document, profile, initialTm, mdx, oneSet);
    respawn_ = {};
    // What no emitter of the new document took dies with `kept`.
    return actor;
}

void ModelLoader::DestroyActor(u32 handle) {
    auto& actors = rs_.Scene().Actors().All();
    auto it = actors.find(handle);
    if (it == actors.end())
        return;

    // Recurse into children first — destroying them while the parent's
    // services are still alive avoids any reentrant lookups.
    // Copy because each DestroyActor call mutates the parent's vector.
    auto childList = it->second->children;
    for (u32 ch : childList)
        DestroyActor(ch);

    it = actors.find(handle);
    if (it == actors.end())
        return;
    Actor& a = *it->second;

    if (a.parent != 0) {
        if (auto* p = rs_.Scene().Actors().Find(a.parent)) {
            auto& cs = p->children;
            cs.erase(std::remove(cs.begin(), cs.end(), handle), cs.end());
            std::erase_if(p->hungModels, [&](const Actor::HungModel& h) { return h.handle == handle; });
        }
    }

    if (a.role == ActorRole::PE1)
        rs_.Scene().DecrementPE1Instances();

    rs_.Replaceables().UnregisterModel(a);
    if (rs_.Pipeline().Gfx())
        a.ReleaseGPU(*rs_.Pipeline().Gfx());
    actors.erase(it);
#if WDX_ENABLE_M2
    wowWorn_.erase(handle);
#endif
    rs_.Particles().RemoveModel(handle);
    rs_.Ribbons().RemoveModel(handle);
    rs_.CornEffects().RemoveModel(handle);
}

void ModelLoader::RequestClearAll() {
    for (auto& [h, mi] : rs_.Scene().Actors().All()) {
        mi->render.stagedClear = true;
        mi->render.stagedDirty = true;
    }
    rs_.Particles().Clear();
    rs_.Splats().Clear();
    rs_.Spn().Clear();
    rs_.Sc2Events().Clear();
    rs_.CornEffects().Clear();
}

void ModelLoader::AddM2Emitter(u32 handle, i32 index,
                               std::shared_ptr<const particle::EmitterDesc> desc,
                               const core::ParticleBehavior& behavior) {
    // One M2 emitter is either quads or models, never both, so the index cannot
    // collide across the two id spaces and the seed stays a function of
    // (actor, emitter index) either way.
    if (desc && desc->output == particle::ParticleOutput::ChildModel)
        PreloadModelParticleGeometry(handle, desc->ChildModelPath());
    const std::string trailKey = desc ? desc->trailModelPath : std::string();
    auto em = particle::EmitterFactory::Create(std::move(desc), behavior,
                                               particle::MixSeed(handle, (u32)index),
                                               {handle, index, [this] { return rs_.Scene().AllocActorId(); }});
    if (!trailKey.empty())
        AttachTrailEmitters(handle, index, *em, trailKey, behavior);
    rs_.Particles().AddEmitter(handle, index, std::move(em));
}

void ModelLoader::AttachTrailEmitters(u32 handle, i32 index, particle::Emitter2& parent,
                                      const std::string& key,
                                      const core::ParticleBehavior& behavior) {
#if WDX_ENABLE_M2
    auto model = ResolveParticleModel(key);
    auto* a = rs_.Scene().Actors().Find(handle);
    if (!model || !a)
        return;

    const bool linear = rs_.Pipeline().LoadTimeProfile().LinearShading();
    const auto configs = model->GetM2ParticleConfigs();
    const auto textures = model->GetTextures();
    constexpr i32 kMax = static_cast<i32>(particle::Emitter2::kMaxTrails);

    i32 childIdx = 0;
    for (const auto& tcfg : configs) {
        // The client takes min(count, 4) emitters in file order and asserts on
        // the fifth (`RecursiveEmitterModelLoaded` @0x1016a6b60). No shipped
        // recursion model has more than one.
        if (childIdx >= kMax)
            break;
        // Three shapes we do not carry, each dropped rather than half-built:
        // a trail of trails (the client would nest without limit and nothing
        // ships it), a trail whose particles are themselves models (it would
        // need a child-actor channel per trail particle), and a bone generator
        // (it would spawn off the OTHER model's skeleton, which no actor here
        // poses).
        if (!tcfg.recursionModelPath.empty() || !tcfg.geometryModelPath.empty() ||
            tcfg.generator == M2ParticleEmitterConfig::Generator::Bone) {
            std::fprintf(stderr, "[wow] trail emitter %s[%d] unsupported shape, dropped\n",
                         key.c_str(), childIdx);
            ++childIdx;
            continue;
        }

        auto desc =
            std::make_shared<particle::EmitterDesc>(*particle::DescFromM2Config(tcfg, linear));

        // The texture id in a trail's record indexes ITS model's array, which
        // this actor has never staged. Staging it at a reserved id on the
        // owning actor lets the draw path resolve it with no special case: the
        // scope is an id->entry map, so a sparse high id costs nothing.
        if (tcfg.textureId >= 0 && static_cast<usize>(tcfg.textureId) < textures.size()) {
            TextureData td = textures[static_cast<usize>(tcfg.textureId)];
            td.textureId = kTrailTextureIdBase + index * kMax + childIdx;
            desc->material.textureId = td.textureId;
            StageTextures(*a, {td});
            a->render.stagedDirty = true;
        } else {
            desc->material.textureId = -1;
        }

        // A range no other emitter of this actor occupies, so the stream stays
        // a function of (actor, emitter index, trail index) alone.
        auto trail = particle::EmitterFactory::Create(
            std::move(desc), behavior,
            particle::MixSeed(handle,
                              particle::kTrailSeedSalt + static_cast<u32>(index * kMax + childIdx)));
        trail->SetTrailState(particle::TrailStateFromM2Config(tcfg));
        parent.AddTrail(std::move(trail));
        ++childIdx;
    }
#else
    (void)handle;
    (void)index;
    (void)parent;
    (void)key;
    (void)behavior;
#endif
}

void ModelLoader::SetM2ParticleConfigs(u32 handle,
                                       const std::vector<M2ParticleEmitterConfig>& configs) {
    auto* mi = rs_.Scene().Actors().Find(handle);
    if (!mi)
        return;
    const particle::ParticleBehavior behavior = rs_.Pipeline().LoadTimeProfile().Particles();
    const bool linear = rs_.Pipeline().LoadTimeProfile().LinearShading();
    for (i32 i = 0; i < (i32)configs.size(); i++)
        AddM2Emitter(handle, i, particle::DescFromM2Config(configs[i], linear), behavior);
    if (mi->render.pe2State.size() < configs.size())
        mi->render.pe2State.resize(configs.size());
}

void ModelLoader::SetAttachmentConfigs(u32 handle, const std::vector<AttachmentConfig>& configs) {
    auto* mi = rs_.Scene().Actors().Find(handle);
    if (!mi)
        return;
    mi->attachmentSlots.clear();

    for (auto& cfg : configs) {
        Actor::AttachmentSlot slot;
        slot.config = cfg;
        slot.loaded = cfg.modelPath.empty();
        mi->attachmentSlots.push_back(std::move(slot));
    }
}

void ModelLoader::SetPE1Configs(u32 handle, const std::vector<PE1EmitterConfig>& configs) {
    auto* mi = rs_.Scene().Actors().Find(handle);
    if (!mi)
        return;
    for (i32 i = 0; i < (i32)configs.size(); i++) {
        if (configs[i].modelPath.empty())
            continue;
        rs_.Particles().AddEmitter(
            handle, i,
            particle::EmitterFactory::Create(
                particle::DescFromWc3ChildModelConfig(configs[i]),
                rs_.Pipeline().LoadTimeProfile().Particles(),
                particle::MixSeed(handle, particle::kPe1SeedSalt + static_cast<u32>(i)),
                {handle, i, [this] { return rs_.Scene().AllocActorId(); }}));
    }
}

void ModelLoader::PreloadChildTemplates(Actor& a, const ModelTemplate& tmpl) {
    PreloadChildTemplates(a, tmpl.pe1Configs, tmpl.attachmentConfigs);
    // Corn-fx .pkb / .pkfx — Acquire one Particle slot per unique pkb
    // path the template references. The AssetManager OnApplied hook
    // walks the parsed EffectAssetModel and Acquires the diffuse
    // textures it references, tied to this Particle slot via
    // AddDependency. Everything releases together with the actor.
    std::unordered_set<std::string> seenPkb;
    for (const auto& ce : tmpl.cornEmitterInits) {
        if (ce.pkbPath.empty())
            continue;
        if (!seenPkb.insert(ce.pkbPath).second)
            continue;
        a.assetClaims.push_back(
            rs_.Assets().Acquire(assets::AssetKind::Effect, assets::kSoleSubKind, ce.pkbPath));
    }
}

void ModelLoader::PreloadChildTemplates(Actor& a, const std::vector<PE1EmitterConfig>& pe1Cfgs,
                                        const std::vector<AttachmentConfig>& attachCfgs) {
    // Acquire one ChildModel slot per unique path the actor's template
    // references. The claim stays on `a.assetClaims` for the actor's
    // lifetime so the host pump's fetch + parse work is amortized
    // across every birth / attachment-load. Attachment paths share the
    // slot with attachmentSlots[i].asset (set later in UpdateAttachments).
    std::unordered_set<std::string> seen;
    auto hold = [&](const std::string& path) {
        if (path.empty())
            return;
        if (!seen.insert(path).second)
            return;
        a.assetClaims.push_back(
            rs_.Assets().Acquire(assets::AssetKind::Model, assets::kSoleSubKind, path));
    };
    for (const auto& cfg : pe1Cfgs)
        hold(cfg.modelPath);
    for (const auto& cfg : attachCfgs)
        hold(cfg.modelPath);
}

void ModelLoader::StageActor(Actor* mi, std::shared_ptr<ModelTemplate> tmpl) {
    if (!tmpl)
        return;

    mi->sourceTemplate = tmpl;

    // Game units → renderer units, stamped once. The value is a property of
    // the profile the scene is running, so it is read here rather than per
    // frame; nothing about it changes while the actor lives.
    //
    // Exactly 1.0 for Warcraft III (pinned by tests/render_profile_test.cpp),
    // and ScaledWorldTransform short-circuits on that, so no WC3 matrix is
    // touched at all.
    mi->worldScale = rs_.Pipeline().ActiveProfile().WorldScale();
    mi->sourceSpace = rs_.Pipeline().ActiveProfile().SourceSpace();
    mi->bounds = tmpl->bounds;

    if (tmpl->adapter)
        mi->animation.Bind(tmpl->adapter);

    for (auto& tex : tmpl->textures) {
        StagedTexture& st = mi->render.stagedTextures[tex.textureId];
        st.width = tex.width;
        st.height = tex.height;
        st.mipLevels = tex.mipLevels;
        st.replaceableId = tex.replaceableId;
        st.wrapFlags = tex.wrapFlags;
        st.cubeMap = tex.cubeMap;
        st.linearData = tex.linearData;
        st.format = tex.format;
        st.sharedKey = tex.sharedKey;
        // Pixels only flow through staging for synthetic textures (no
        // path). File-backed textures route through AssetManager slots
        // via UploadStagedTextures, so their pixels are never staged.
        if (tex.sharedKey.empty())
            st.pixels = tex.pixels;
        if (tex.replaceableId != 0)
            rs_.Replaceables().RegisterModelSlot(*mi, tex);
    }

    for (auto& mat : tmpl->materials) {
        StagedMaterial& sm = mi->render.stagedMaterials[mat.materialId];
        sm.layers = mat.layers;
        sm.priorityPlane = mat.priorityPlane;
        sm.sortOrder = mat.sortOrder;
    }

    if (tmpl->skinningData && tmpl->skinningData->nodeCount > 0) {
        mi->render.skinning.SetSharedData(tmpl->skinningData);

        mi->render.skinDirty = true;
    }
    if (tmpl->skeleton.nodeCount > 0)
        mi->render.skeleton = std::shared_ptr<const SkeletonData>(tmpl, &tmpl->skeleton);

    // Build the immutable descriptions once per template; every actor spawned
    // from it shares them rather than carrying its own copy of every key,
    // material and sprite-sheet constant.
    // A template outlives a switch of the graphics mode, which these follow.
    const bool linearScene = rs_.Pipeline().LoadTimeProfile().LinearShading();
    if (tmpl->pe2Descs.size() != tmpl->pe2Configs.size() ||
        (!tmpl->pe2Descs.empty() && tmpl->pe2Descs.front()->decodesColor != linearScene)) {
        tmpl->pe2Descs.clear();
        tmpl->pe2Descs.reserve(tmpl->pe2Configs.size());
        for (const auto& pcfg : tmpl->pe2Configs)
            tmpl->pe2Descs.push_back(particle::DescFromWc3Config(pcfg, linearScene));
    }
    // The dialect is a load-time decision the emitter caches, so it reads the
    // live mode's profile rather than the frame latch — same rule the texture
    // colour space follows.
    const particle::ParticleBehavior particleBehavior =
        rs_.Pipeline().LoadTimeProfile().Particles();
    for (i32 i = 0; i < (i32)tmpl->pe2Configs.size(); i++) {
        // Seed from stable identity, not construction order, so the same scene
        // reproduces its particle motion across runs.
        rs_.Particles().AddEmitter(
            mi->handle, i,
            particle::EmitterFactory::Create(tmpl->pe2Descs[i], particleBehavior,
                                             particle::MixSeed(mi->handle, (u32)i)));
    }
    // `.m2` emitters register into the same Billboard id space: a model has
    // MDX emitters or M2 ones, never both, so the ids cannot collide.
    if (tmpl->m2ParticleDescs.size() != tmpl->m2ParticleConfigs.size()) {
        const bool linear = rs_.Pipeline().LoadTimeProfile().LinearShading();
        tmpl->m2ParticleDescs.clear();
        tmpl->m2ParticleDescs.reserve(tmpl->m2ParticleConfigs.size());
        for (const auto& mcfg : tmpl->m2ParticleConfigs)
            tmpl->m2ParticleDescs.push_back(particle::DescFromM2Config(mcfg, linear));
    }
    for (i32 i = 0; i < (i32)tmpl->m2ParticleConfigs.size(); i++)
        AddM2Emitter(mi->handle, i, tmpl->m2ParticleDescs[i], particleBehavior);
    mi->render.pe2State.resize((std::max)(tmpl->pe2Configs.size(), tmpl->m2ParticleConfigs.size()));

    // The profile answers the WC3/WoW sub-dialect; it rides on the desc, so
    // registration takes one argument and cannot disagree with the family.
    const ribbon::RibbonBehavior ribbonBehavior = rs_.Pipeline().LoadTimeProfile().Ribbons();
    for (i32 i = 0; i < (i32)tmpl->ribbonConfigs.size(); i++) {
        ribbon::RibbonDesc desc = ribbon::DescFromWc3Config(tmpl->ribbonConfigs[i], linearScene);
        desc.behavior = ribbonBehavior;
        rs_.Ribbons().AddEmitter(mi->handle, i, desc);
    }

    // PE1 ("particles that ARE models") registers in the same service as the
    // billboards — same pool, same sim, different output.
    if (tmpl->pe1Descs.size() != tmpl->pe1Configs.size()) {
        tmpl->pe1Descs.clear();
        tmpl->pe1Descs.reserve(tmpl->pe1Configs.size());
        for (const auto& cfg : tmpl->pe1Configs)
            tmpl->pe1Descs.push_back(particle::DescFromWc3ChildModelConfig(cfg));
    }
    for (i32 i = 0; i < (i32)tmpl->pe1Configs.size(); i++) {
        // Emitters with no spawn model still occupy an index (see
        // GetPE1Configs) but have nothing to spawn.
        if (tmpl->pe1Configs[i].modelPath.empty())
            continue;
        rs_.Particles().AddEmitter(
            mi->handle, i,
            particle::EmitterFactory::Create(
                tmpl->pe1Descs[i], particleBehavior,
                particle::MixSeed(mi->handle, particle::kPe1SeedSalt + static_cast<u32>(i)),
                {mi->handle, i, [this] { return rs_.Scene().AllocActorId(); }}));
    }

    // CornFx (CornEmitter) — register one emitter per init in the
    // service's per-(actor, emitterId) map. The emitter Acquires a
    // Particle slot on AssetManager for its .pkb; per-frame state
    // flows through FrameState::cornStates → ApplyCornFrameStates.
    const Vector4f teamRGBA = {
        ((mi->teamColor) & 0xFF) / 255.0f,
        ((mi->teamColor >> 8) & 0xFF) / 255.0f,
        ((mi->teamColor >> 16) & 0xFF) / 255.0f,
        1.0f,
    };
    for (const auto& cinit : tmpl->cornEmitterInits) {
        if (cinit.pkbPath.empty())
            continue;
        auto em = std::make_unique<corn_effects::CornEffectsEmitter>(
            rs_.Assets(), cinit.pkbPath, cinit.animVisibilityGuide, cinit.replaceableId,
            cinit.cornEffectsScaling);
        em->SetEmissionRateMultiplier(cinit.defaultEmissionRate);
        em->SetLifeSpanMultiplier(cinit.defaultLifeSpan);
        em->SetSpeedMultiplier(cinit.defaultSpeed);
        em->SetColor(cinit.defaultColor);
        // Another game's effect simulates in its own axes and in model units.
        if (cinit.hasSimAxes)
            em->SetSimFrame(cinit.simAxes, cinit.simWorldScale > 0.0f ? cinit.simWorldScale
                                           : mi->worldScale > 0.0f    ? mi->worldScale
                                                                      : 1.0f);
        if (cinit.triggered)
            em->SetTriggered(cinit.triggerFollows);
        if (cinit.replayWhenDone)
            em->SetReplayWhenDone(true);
        // Seed Game.TeamColor from the actor's own swatch so the first
        // frame's color matches even before ApplyCornFrameStates runs.
        em->SetReplaceableColor(teamRGBA);
        // A Mesh renderer's particles are models, minted in this scene.
        rs_.CornEffects().SetChildHandleAllocator([&scene = rs_.Scene()] { return scene.AllocActorId(); });
        rs_.CornEffects().AddCornEmitter(mi->handle, cinit.emitterId, std::move(em));
    }

    mi->events.Reset(tmpl->eventObjects, tmpl->globalSequences);

    mi->render.stagedDirty = true;
}

void ModelLoader::UpdateMaterials(u32 handle, const std::vector<MaterialData>& materials,
                                  const std::vector<TextureData>& textures) {
    auto* mi = rs_.Scene().Actors().Find(handle);
    if (!mi)
        return;

    for (auto& tex : textures) {
        StagedTexture& st = mi->render.stagedTextures[tex.textureId];
        st.width = tex.width;
        st.height = tex.height;
        st.mipLevels = tex.mipLevels;
        st.replaceableId = tex.replaceableId;
        st.wrapFlags = tex.wrapFlags;
        st.cubeMap = tex.cubeMap;
        st.linearData = tex.linearData;
        st.format = tex.format;
        st.pixels = tex.pixels;
        st.sharedKey = tex.sharedKey;
        if (tex.replaceableId != 0)
            rs_.Replaceables().RegisterModelSlot(*mi, tex);
    }

    for (auto& mat : materials) {
        StagedMaterial& sm = mi->render.stagedMaterials[mat.materialId];
        sm.layers = mat.layers;
        sm.priorityPlane = mat.priorityPlane;
        sm.sortOrder = mat.sortOrder;
    }

    mi->render.stagedDirty = true;
}

void ModelLoader::StageTextures(Actor& mi, const std::vector<TextureData>& textures) {
    for (const auto& tex : textures) {
        StagedTexture& st = mi.render.stagedTextures[tex.textureId];
        st.width = tex.width;
        st.height = tex.height;
        st.mipLevels = tex.mipLevels;
        st.replaceableId = tex.replaceableId;
        st.wrapFlags = tex.wrapFlags;
        st.cubeMap = tex.cubeMap;
        st.linearData = tex.linearData;
        st.format = tex.format;
        st.pixels = tex.pixels;
        st.sharedKey = tex.sharedKey;

        if (tex.replaceableId != 0)
            rs_.Replaceables().RegisterModelSlot(mi, tex);
    }
}

namespace {

// One mesh's geometry into its staged geoset: everything the upload reads,
// and nothing about its surfaces.
void StageMesh(StagedGeoset& sg, const MeshData& mesh) {
    sg.overlaySource = MakeMeshOverlaySource(mesh);
    i32 vc = (i32)mesh.positions.size();
    // The sort centroid comes off `positions` either way — it is the CPU
    // copy, and the baked path deliberately never decodes its own blob.
    sg.centroid = GeosetBoundsCenter(vc, [&](i32 i) { return mesh.positions[i]; });
    if (mesh.baked.Valid()) {
        // Already a GPU vertex buffer. Uploaded verbatim, so there is
        // nothing to interleave and `vertices` stays empty.
        //
        // Copied, not moved: `meshes` is a const ref and the signature is
        // shared with the MDX path. No worse than what it replaces — the
        // array path allocated and filled a 48-byte `Vertex` per vertex
        // right here, and a baked record is never larger than that.
        sg.baked = mesh.baked;
        sg.bakedVertexCount = (i32)sg.baked.VertexCount();
        sg.indices = mesh.indices;
        sg.instances = mesh.instances;
        return;
    }
    sg.vertices.resize(vc);
    for (i32 i = 0; i < vc; i++) {
        sg.vertices[i].position = mesh.positions[i];
        sg.vertices[i].normal = (i < (i32)mesh.normals.size()) ? mesh.normals[i] : Vector3f{0, 0, 1};
        sg.vertices[i].uv = (i < (i32)mesh.uvs.size()) ? mesh.uvs[i] : Vector2f{0, 0};
        sg.vertices[i].color = {1.0f, 1.0f, 1.0f, 1.0f};
    }
    if ((i32)mesh.tangents.size() == vc)
        sg.tangents = mesh.tangents;
    if ((i32)mesh.uvs1.size() == vc)
        sg.uv1 = mesh.uvs1;
    sg.indices = mesh.indices;
}

} // namespace

u32 ModelLoader::AddModel(const std::vector<MeshData>& meshes,
                          const std::vector<TextureData>& textures,
                          const std::vector<MaterialData>& materials, const SkeletonData& skeleton,
                          const std::vector<SkinWeightData>& skinWeights,
                          const std::vector<ParticleEmitterConfig>& particleConfigs,
                          const std::vector<RibbonEmitterConfig>& ribbonConfigs,
                          const std::vector<CollisionShapeData>& collisions, u32 forceHandle,
                          SharedSpawn* shared) {
    u32 handle = (forceHandle != 0) ? forceHandle : rs_.Scene().AllocActorId();
    auto mi = std::make_unique<Actor>();
    mi->handle = handle;
    mi->scene = rs_.ActiveSceneId();
    // Same stamp StageActor applies, because this path never reaches it: a
    // live IModelSource has no ModelTemplate, so SpawnUnitFromSource builds
    // the actor here instead. Missing it left every M2 at scale 1 while the
    // profile said 20 — which renders, plausibly, at a twentieth of the right
    // size, and is exactly the failure a golden cannot distinguish from
    // "loaded fine".
    mi->worldScale = rs_.Pipeline().ActiveProfile().WorldScale();
    mi->sourceSpace = rs_.Pipeline().ActiveProfile().SourceSpace();

    StageTextures(*mi, textures);

    for (auto& mat : materials) {
        StagedMaterial& sm = mi->render.stagedMaterials[mat.materialId];
        sm.layers = mat.layers;
        sm.priorityPlane = mat.priorityPlane;
        sm.sortOrder = mat.sortOrder;
    }

    // A shared spawn's geometry is staged by whichever of its actors uploads
    // first, from the one Build() the share keeps (UploadStagedGeosets).
    if (shared) {
        if (!shared->geometry) {
            shared->geometry = std::make_shared<SharedGeometry>();
            shared->geometry->device = rs_.Pipeline().Gfx();
            shared->geometry->data = shared->data;
        }
        mi->render.sharedGeometry = shared->geometry;
    }
    for (auto& mesh : meshes) {
        StagedGeoset& sg = mi->render.stagedGeosets[mesh.geosetId];
        sg.materialId = mesh.materialId;
        sg.lod = mesh.lod;
        sg.deformable = mesh.deformable;
        if (!shared)
            StageMesh(sg, mesh);
    }

    // The tables a shared spawn's first actor builds, the rest take.
    const bool shareSkinning = shared && shared->skinning;
    if (skeleton.nodeCount > 0) {
        if (!shareSkinning) {
            std::vector<f32> invBindFlat(skeleton.nodeCount * 16);
            for (i32 i = 0; i < skeleton.nodeCount; i++) {
                memcpy(&invBindFlat[i * 16], &skeleton.inverseBindMatrices[i].data[0][0], 64);
            }
            mi->render.skinning.SetSkeleton(skeleton.nodeCount, invBindFlat.data());
        }
        mi->render.billboardFlags = skeleton.billboardFlags;
        mi->render.nodePivots = skeleton.nodePivots;
        mi->render.nodeParents = skeleton.nodeParents;
        mi->render.skeleton = std::make_shared<const SkeletonData>(skeleton);
        mi->render.skinDirty = true;
    }
    if (shareSkinning)
        mi->render.skinning.SetSharedData(shared->skinning);

    // Same Path A/B decision as the template manager — direct-load
    // path (no shared template) needs the same load-time rewrite so
    // its vertex buffer's boneIdx values are global slot indices when
    // the actor lands on Path A. `skinWeights` is passed as const so
    // we copy into a local that DecidePaletteLayoutAndRewrite can
    // mutate in-place; the rewritten copy then feeds the per-geoset
    // weight + vertex-buffer setup below.
    std::vector<SkinWeightData> rewrittenSkinWeights = shareSkinning ? std::vector<SkinWeightData>{} : skinWeights;
    auto paletteDecision =
        animation::DecidePaletteLayoutAndRewrite(skeleton.nodeCount, rewrittenSkinWeights);
    if (auto data = mi->render.skinning.SharedData(); data && !shareSkinning) {
        // SharedData was set by SetSkeleton above (which calls
        // ensureOwnedData internally) — apply the decision to the
        // owned instance.
        data->actorPaletteSize = paletteDecision.actorPaletteSize;
        data->usesPerActorPalette = paletteDecision.usesPerActorPalette;
        data->globalGroupAverages = std::move(paletteDecision.globalGroupAverages);
    }

    for (auto& sw : rewrittenSkinWeights) {
        i32 vc = (i32)sw.influences.size();
        std::vector<i32> boneIdx(vc * 4);
        std::vector<f32> weights(vc * 4);
        for (i32 v = 0; v < vc; v++) {
            for (i32 j = 0; j < 4; j++) {
                boneIdx[v * 4 + j] = sw.influences[v].boneIdx[j];
                weights[v * 4 + j] = sw.influences[v].weight[j];
            }
        }
        mi->render.skinning.SetGeosetWeights(sw.geosetId, vc, boneIdx.data(), weights.data());
        GeosetPaletteLayout layout;
        layout.subsetNodeIndices = sw.subsetNodeIndices;
        layout.groupAverages = sw.groupAverages;
        mi->render.skinning.SetGeosetLayout(sw.geosetId, std::move(layout));
    }
    if (!skinWeights.empty())
        mi->render.skinDirty = true;
    if (shared && !shareSkinning)
        shared->skinning = mi->render.skinning.SharedData();

    const particle::ParticleBehavior particleBehavior =
        rs_.Pipeline().LoadTimeProfile().Particles();
    const bool linear = rs_.Pipeline().LoadTimeProfile().LinearShading();
    KeptEffects* kept = respawn_.handle == handle ? respawn_.kept : nullptr;
    for (usize i = 0; i < particleConfigs.size(); i++) {
        const auto& pcfg = particleConfigs[i];
        auto desc = particle::DescFromWc3Config(pcfg, linear);
        std::unique_ptr<particle::ParticleEmitter> emitter;
        if (kept) {
            for (auto& [key, held] : kept->particles) {
                particle::Emitter2* e2 = held ? held->AsEmitter2() : nullptr;
                if (!e2 || key.id != (i32)i || key.output != particle::ParticleOutput::Billboard)
                    continue;
                // A new desc on the live pool, as a skin's restyle does: SetDesc
                // re-arms the squirt, which the emitter had not asked for.
                const bool squirt = e2->SquirtPending();
                e2->SetDesc(desc);
                e2->SetSquirtPending(squirt);
                emitter = std::move(held);
                break;
            }
        }
        if (!emitter)
            emitter = particle::EmitterFactory::Create(desc, particleBehavior, particle::MixSeed(handle, (u32)i));
        rs_.Particles().AddEmitter(handle, (i32)i, std::move(emitter));
    }
    mi->render.pe2State.resize(particleConfigs.size());

    const ribbon::RibbonBehavior ribbonBehavior = rs_.Pipeline().LoadTimeProfile().Ribbons();
    for (usize i = 0; i < ribbonConfigs.size(); i++) {
        ribbon::RibbonDesc desc = ribbon::DescFromWc3Config(ribbonConfigs[i], linear);
        desc.behavior = ribbonBehavior;
        if (kept)
            for (auto& held : kept->ribbons)
                if (!held.empty() && held.key().id == (i32)i) {
                    rs_.Ribbons().Adopt(std::move(held));
                    break;
                }
        rs_.Ribbons().AddEmitter(handle, (i32)i, desc);
    }

    for (auto& cs : collisions) {
        CollisionShape shape;
        shape.type = cs.type;
        shape.vmin = cs.vertices[0];
        shape.vmax = cs.vertices[1];
        shape.radius = cs.radius;
        shape.pivot = cs.pivot;
        shape.bodyKind = cs.bodyKind;
        shape.bodyIndex = cs.bodyIndex;
        shape.hullPoints = cs.hullPoints;
        shape.hullEdges = cs.hullEdges;
        mi->render.collisionShapes.push_back(shape);
    }

    mi->render.stagedDirty = true;
    rs_.Scene().Actors().All()[handle] = std::move(mi);
    return handle;
}

u32 ModelLoader::AddModelByPath(const std::string& mdxPath, const Matrix44f& initialTm) {
    // Everything that reaches here is an MDX/MDL — SpawnUnit routes `.m2` and
    // `.m3` away first — so this is one of the two places a session commits to
    // Warcraft III content, and therefore to opening its install.
    //
    // Settle the product first, for the same reason TrySpawnForeign settles it
    // before parsing: on a scene that owns its provider, that is what re-points
    // the storage, and everything below — the game data, the template, its
    // textures — reads through it. Leaving a previous `.m2`/`.m3` load's product
    // standing would also hand this model that game's render profile.
    if (rs_.Scene().Product() != ProductId::Wc3) {
        rs_.Scene().SetProduct(ProductId::Wc3);
        rs_.Settings().MarkRenderModeDirty();
    }
    rs_.EnsureWc3GameData();

    auto tmpl = rs_.Scene().Templates().GetOrLoadSync(mdxPath);
    if (!tmpl)
        return 0;

    // Settle the scene's mode from what was actually parsed, BEFORE anything
    // below latches: the texture-slot colour space, particle/ribbon
    // LinearShading and the provider's HD overlay are all captured at load
    // time against the profile this choice selects. Which file the parse read
    // was the pre-load overlay's pick (the host's arm), so this is the
    // true-up: an HD file makes an HD scene. Hosts that script modes
    // explicitly (the gate harnesses) turn FollowModelRenderMode off.
    if (rs_.Settings().FollowModelRenderMode()) {
        const RenderMode want = tmpl->PreferredRenderMode();
        const bool changed = rs_.EffectiveRenderMode() != want;
        rs_.Scene().SetRenderMode(want);
        if (changed)
            rs_.Settings().MarkRenderModeDirty();
        // The tier trues up in the same breath, after SetRenderMode (which
        // forwards its implied tier) and before textures resolve. Only a
        // storage path says where the model came from; a loose file keeps the
        // global setting.
        if (io::HasWc3ModChain(mdxPath))
            rs_.Scene().SetArtTier(io::Wc3TierForModel(mdxPath, want == RenderMode::HD));
    }

    u32 handle;
    {
        handle = rs_.Scene().AllocActorId();
        auto mi = std::make_unique<Actor>();
        mi->handle = handle;
        mi->scene = rs_.ActiveSceneId();
        mi->worldTransform = initialTm;
        StageActor(mi.get(), tmpl);
        for (auto& cs : tmpl->collisionConfigs) {
            CollisionShape shape;
            shape.type = cs.type;
            shape.vmin = cs.vertices[0];
            shape.vmax = cs.vertices[1];
            shape.radius = cs.radius;
            shape.pivot = cs.pivot;
            // Carried, as the other path does. The two overlays *partition* the shape list on
            // this field, so dropping it files every physics body under Collision Markers and
            // leaves all three physics toggles showing nothing.
            shape.bodyKind = cs.bodyKind;
            shape.bodyIndex = cs.bodyIndex;
            shape.hullPoints = cs.hullPoints;
            shape.hullEdges = cs.hullEdges;
            mi->render.collisionShapes.push_back(shape);
        }
        rs_.Scene().Actors().All()[handle] = std::move(mi);
    }

    if (!tmpl->attachmentConfigs.empty())
        SetAttachmentConfigs(handle, tmpl->attachmentConfigs);

    // Acquire (and hold for the actor's lifetime) one ChildModel slot
    // per unique PE1 / attachment child MDX. The host pump fetches +
    // parses each in the background so Birth events / attachment loads
    // land with a ready template; refs are released in DestroyActor.
    if (auto* a = rs_.Scene().Actors().Find(handle))
        PreloadChildTemplates(*a, *tmpl);

    return handle;
}

#if WDX_ENABLE_M2
namespace {
// 'MD20' / 'MD21' little-endian, the two `.m2` chunk magics.
bool LooksLikeM2(std::span<const u8> bytes) {
    if (bytes.size() < 4)
        return false;
    const u32 tag = static_cast<u32>(bytes[0]) | (static_cast<u32>(bytes[1]) << 8) |
                    (static_cast<u32>(bytes[2]) << 16) | (static_cast<u32>(bytes[3]) << 24);
    return tag == ::whiteout::m2::MD20_TAG || tag == ::whiteout::m2::MD21_TAG;
}

// A `.wmo` root: MVER, then MOHD. A group file opened on its own is not a
// model — it is one piece of one.
bool LooksLikeWmo(std::span<const u8> bytes) {
    return ::whiteout::models::wow::wmo::detectFileKind(bytes) ==
           ::whiteout::models::wow::wmo::FileKind::Root;
}

// Group the M2 table's batches by the submesh they draw and publish the result
// as `surfaces` + a per-geoset range. Ordering inside a group is materialLayer
// then file order, which is the order the client draws a submesh's layers in.
//
// Runs at spawn, before the geosets exist: the range lands on the staged geoset
// and rides the normal staged→GPU copy, so nothing has to re-find it later.
void BuildM2Surfaces(Actor& actor) {
    const auto* table =
        static_cast<const profiles::wow::M2SurfaceTable*>(actor.render.surfaceTable.get());
    if (!table)
        return;

    const auto& src = table->Surfaces();
    std::vector<u32> order(src.size());
    for (u32 i = 0; i < order.size(); ++i)
        order[i] = i;
    // A batch's geoset is its LOD skin's section: `lod · stride + section`.
    const auto geosetOf = [&](u32 i) {
        return static_cast<i32>(src[i].lod) * profiles::wow::kM2LodGeosetStride +
               static_cast<i32>(src[i].skinSectionIndex);
    };
    std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) {
        if (geosetOf(a) != geosetOf(b))
            return geosetOf(a) < geosetOf(b);
        return src[a].materialLayer < src[b].materialLayer;
    });

    auto& surfaces = actor.render.surfaces;
    surfaces.clear();
    surfaces.reserve(order.size());

    for (u32 pos = 0; pos < order.size();) {
        const i32 geoset = geosetOf(order[pos]);
        const u32 begin = static_cast<u32>(surfaces.size());
        u32 count = 0;
        for (; pos < order.size() && geosetOf(order[pos]) == geoset; ++pos, ++count) {
            const auto& s = src[order[pos]];
            core::SurfaceKey key;
            key.model = core::ShadingModelId::M2Combiners;
            key.surface = order[pos];
            using profiles::wow::M2Blend;
            key.blend = (s.blend == M2Blend::Opaque)     ? core::BlendClass::Opaque
                        : (s.blend == M2Blend::AlphaKey) ? core::BlendClass::AlphaKey
                                                         : core::BlendClass::Transparent;
            key.priorityPlane = s.priorityPlane;
            key.sortOrder = static_cast<i16>(s.materialLayer);
            surfaces.push_back(key);
        }
        auto it = actor.render.stagedGeosets.find(geoset);
        if (it != actor.render.stagedGeosets.end()) {
            it->second.surfaceBegin = begin;
            it->second.surfaceCount = count;
        }
    }
}
// One surface per WMO geoset, in emission order: the adapter makes a geoset
// per batch, so surface `i` is geoset `i`.
void BuildWmoSurfaces(Actor& actor) {
    const auto* table =
        static_cast<const profiles::wow::WmoSurfaceTable*>(actor.render.surfaceTable.get());
    if (!table)
        return;
    auto& surfaces = actor.render.surfaces;
    surfaces.clear();
    surfaces.reserve(table->Count());
    for (u32 i = 0; i < table->Count(); ++i) {
        core::SurfaceKey key;
        key.model = core::ShadingModelId::WmoUber;
        key.surface = i;
        const profiles::wow::WmoSurface* s = table->Surface(i);
        const bool transparent = s->liquid ? s->liquidTransparent : profiles::wow::WmoStateClass(s->state) == 2;
        key.blend = transparent ? core::BlendClass::Transparent : core::BlendClass::Opaque;
        surfaces.push_back(key);
        auto it = actor.render.stagedGeosets.find(static_cast<i32>(i));
        if (it != actor.render.stagedGeosets.end()) {
            it->second.surfaceBegin = i;
            it->second.surfaceCount = 1;
        }
    }
}
} // namespace
#endif

#if WDX_ENABLE_M3
namespace {
// "43DM" / "33DM" — MD34 (release) and MD33 (beta) written little-endian, so
// the four leading bytes read reversed. Spelled as the on-disk bytes rather
// than reusing the parser's tag constants, which live in WhiteoutLib's private
// `src/` tree and are stored pre-reversed for chunk comparison.
bool LooksLikeM3(std::span<const u8> bytes) {
    if (bytes.size() < 4)
        return false;
    return bytes[2] == 'D' && bytes[3] == 'M' && bytes[1] == '3' &&
           (bytes[0] == '4' || bytes[0] == '3');
}

// One surface per geoset — M3SurfaceTable entry g IS geoset g's resolved
// material, so unlike BuildM2Surfaces there is no grouping to do. Runs at
// spawn, before the geosets exist, for the same reason: the range lands on
// the staged geoset and rides the staged→GPU copy.
void BuildM3Surfaces(Actor& actor) {
    const auto* table =
        static_cast<const profiles::sc2_heroes::M3SurfaceTable*>(actor.render.surfaceTable.get());
    if (!table)
        return;
    const auto& src = table->Surfaces();
    auto& surfaces = actor.render.surfaces;
    surfaces.clear();
    surfaces.reserve(src.size());
    for (u32 g = 0; g < src.size(); ++g) {
        core::SurfaceKey key;
        key.model = core::ShadingModelId::M3Standard;
        key.surface = g;
        key.blend = profiles::sc2_heroes::M3ClassifySurface(src[g]).blend;
        key.priorityPlane = src[g].priority;
        const u32 begin = static_cast<u32>(surfaces.size());
        surfaces.push_back(key);
        auto it = actor.render.stagedGeosets.find(static_cast<i32>(g));
        if (it != actor.render.stagedGeosets.end()) {
            it->second.surfaceBegin = begin;
            it->second.surfaceCount = 1;
        }
    }
}
} // namespace
#endif

#if WDX_ENABLE_D3
namespace {
// One surface per DRAW — every pass of every sub-object (D3SurfaceTable::Draws),
// which the table emits grouped by geoset, so each geoset owns one run. The
// key's plane is the pass's phase rank and material priority, which is what
// the D3 profile's sort reads (render_detail::D3Before).
void BuildD3Surfaces(Actor& actor) {
    const auto* table =
        static_cast<const profiles::diablo3::D3SurfaceTable*>(actor.render.surfaceTable.get());
    if (!table)
        return;
    const auto& draws = table->Draws();
    auto& surfaces = actor.render.surfaces;
    surfaces.clear();
    surfaces.reserve(draws.size());
    // A restyle finds the geosets uploaded, and a look may draw in other passes.
    for (GPUGeoset& g : actor.render.gpuGeosets)
        g.surfaceBegin = g.surfaceCount = 0;
    for (u32 k = 0; k < draws.size();) {
        const u32 geoset = draws[k].geoset;
        const u32 begin = static_cast<u32>(surfaces.size());
        u32 count = 0;
        for (; k < draws.size() && draws[k].geoset == geoset; ++k, ++count) {
            core::SurfaceKey key;
            key.model = core::ShadingModelId::D3Standard;
            key.surface = k;
            key.blend = profiles::diablo3::D3ClassifySurface(draws[k]).blend;
            key.priorityPlane = profiles::diablo3::D3DrawPlane(draws[k]);
            key.sortOrder = profiles::diablo3::D3DrawSortOrder(draws[k]);
            surfaces.push_back(key);
        }
        auto it = actor.render.stagedGeosets.find(static_cast<i32>(geoset));
        if (it != actor.render.stagedGeosets.end()) {
            it->second.surfaceBegin = begin;
            it->second.surfaceCount = count;
        }
        for (GPUGeoset& g : actor.render.gpuGeosets)
            if (g.geosetId == static_cast<i32>(geoset)) {
                g.surfaceBegin = begin;
                g.surfaceCount = count;
            }
    }
}
} // namespace
#endif

#if WDX_ENABLE_D2R
namespace {
// One surface per geoset, in geoset order (BuildD2rSurfaceTable), and a hair
// geoset's blended twin after its own.
void BuildD2rSurfaces(Actor& actor) {
    const auto* table =
        static_cast<const profiles::diablo2r::D2rSurfaceTable*>(actor.render.surfaceTable.get());
    if (!table)
        return;
    auto& surfaces = actor.render.surfaces;
    surfaces.clear();
    surfaces.reserve(table->Count());
    auto push = [&](u32 s) {
        core::SurfaceKey key;
        key.model = core::ShadingModelId::D2rStandard;
        key.surface = s;
        key.blend = table->Surface(s)->blend;
        surfaces.push_back(key);
    };
    for (u32 g = 0; g < table->Count(); ++g) {
        const auto* surface = table->Surface(g);
        if (surface->hairFringe)
            continue;
        const u32 begin = static_cast<u32>(surfaces.size());
        push(g);
        if (surface->fringe >= 0)
            push(static_cast<u32>(surface->fringe));
        auto it = actor.render.stagedGeosets.find(static_cast<i32>(g));
        if (it != actor.render.stagedGeosets.end()) {
            it->second.surfaceBegin = begin;
            it->second.surfaceCount = static_cast<u32>(surfaces.size()) - begin;
        }
    }
}
} // namespace
#endif

#if WDX_ENABLE_OVERWATCH
namespace {
// A geoset's surface and, for strands, the soft one over it (OwSurfaceTable).
void BuildOwSurfaces(Actor& actor) {
    const auto* table =
        static_cast<const profiles::overwatch::OwSurfaceTable*>(actor.render.surfaceTable.get());
    if (!table)
        return;
    auto& surfaces = actor.render.surfaces;
    surfaces.clear();
    surfaces.reserve(table->Count());
    const auto push = [&](u32 s) {
        core::SurfaceKey key;
        key.model = core::ShadingModelId::OwStandard;
        key.surface = s;
        key.blend = table->Surface(s)->blend;
        surfaces.push_back(key);
    };
    for (u32 g = 0; g < table->Count() && !table->Surface(g)->soft; ++g) {
        const u32 softOver = table->Surface(g)->softOver;
        auto it = actor.render.stagedGeosets.find(static_cast<i32>(g));
        if (it != actor.render.stagedGeosets.end()) {
            it->second.surfaceBegin = static_cast<u32>(surfaces.size());
            it->second.surfaceCount = softOver != 0 ? 2 : 1;
        }
        push(g);
        if (softOver != 0)
            push(softOver);
    }
}
} // namespace
#endif

#if WDX_ENABLE_D4
namespace {
// Each geoset's own surface, then those of its later passes (BuildD4SurfaceTable).
void BuildD4Surfaces(Actor& actor) {
    const auto* table =
        static_cast<const profiles::diablo4::D4SurfaceTable*>(actor.render.surfaceTable.get());
    if (!table)
        return;
    auto& surfaces = actor.render.surfaces;
    surfaces.clear();
    surfaces.reserve(table->Count());
    const auto push = [&](u32 s) {
        const profiles::diablo4::D4Surface& surface = *table->Surface(s);
        core::SurfaceKey key;
        key.model = core::ShadingModelId::D4Standard;
        key.surface = s;
        key.blend = surface.blend;
        key.priorityPlane = surface.plane;
        key.fromActor = surface.fromActor;
        key.sortOrder = surface.order;
        surfaces.push_back(key);
    };
    for (u32 g = 0; g < table->Count() && !table->Surface(g)->later; ++g) {
        const profiles::diablo4::D4Surface& surface = *table->Surface(g);
        auto it = actor.render.stagedGeosets.find(static_cast<i32>(g));
        if (it != actor.render.stagedGeosets.end()) {
            it->second.surfaceBegin = static_cast<u32>(surfaces.size());
            it->second.surfaceCount = 1 + surface.laterCount;
        }
        push(g);
        for (u32 s = 0; s < surface.laterCount; ++s)
            push(surface.laterBegin + s);
    }
}
} // namespace
#endif

Actor* ModelLoader::SpawnUnit(const ContentRef& ref, const Matrix44f& initialTm,
                              const io::D4PlayerDesc* d4Outfit, bool d4RestOnly) {
    // Format detection by content, not by name. A fileDataID has no extension
    // to branch on, and that is exactly the reference a chunked `.m2` names
    // its siblings with — so sniffing the magic is the only rule that works
    // for both halves of ContentRef.
    if (auto* foreign = TrySpawnForeign(ref, initialTm, d4Outfit, d4RestOnly))
        return foreign;

    if (!ref.IsPath())
        return nullptr; // not an M2/M3, and nothing else loads by id yet
    const u32 h = AddModelByPath(ref.path, initialTm);
    if (h == 0)
        return nullptr;
    return rs_.Scene().Actors().Find(h);
}

void ModelLoader::SettleForeignProduct(ProductId product, const std::string& what) {
    if (rs_.Scene().Product() != product) {
        const ProductId was = rs_.Scene().Product();
        rs_.Scene().SetProduct(product);
        // Detection changed the profile, so the host's re-stage trigger has to
        // fire exactly as it would for an explicit SceneView::SetProduct.
        rs_.Settings().MarkRenderModeDirty();
        if (was != ProductId::Neutral) {
            // Worth saying out loud: it also re-points the content provider at
            // a different game's storage, which is the difference between the
            // model's textures resolving and not.
            std::fprintf(stderr, "[model] '%s' is %s content; switching the scene from %s\n", what.c_str(),
                         ProductName(product), ProductName(was));
        }
    }
    // Foreign products' profiles ignore the SD/HD axis (the product picks the
    // profile), but the mode still feeds SceneTargetFormat's pre-latch
    // fallback and the provider's HD overlay — settle it to what a non-WC3
    // template always reports (see ModelTemplate::PreferredRenderMode).
    if (rs_.Settings().FollowModelRenderMode())
        rs_.Scene().SetRenderMode(RenderMode::SD);
}

// Reads the bytes once, sniffs the magic, and routes an `.m2` or `.m3` through
// SpawnUnitFromSource. Returns null for anything else, including every MDX, so
// the caller falls through to the path route unchanged.
//
// Each format is compiled out with its own CMake option — see there for why
// they are opt-in rather than always present. With both off this reduces to
// `return nullptr` and the single read below disappears with it.
Actor* ModelLoader::TrySpawnForeign(const ContentRef& ref, const Matrix44f& initialTm,
                                    [[maybe_unused]] const io::D4PlayerDesc* d4Outfit,
                                    [[maybe_unused]] bool d4RestOnly) {
    auto* provider = rs_.Scene().ActiveContentProvider();
    if (!provider)
        return nullptr;
    auto bytes = provider->ReadFile(ref);
#if WDX_ENABLE_D2R
    // A Diablo II Resurrected model named the way the game's own files name
    // one (no `data:` root, no LOD suffix) reads under its storage name.
    std::optional<ContentRef> d2rRef;
    if ((!bytes || bytes->empty()) && ref.IsPath() && io::D2rIsModelPath(ref.path)) {
        for (const std::string& candidate : io::D2rModelCandidates(ref.path)) {
            bytes = provider->ReadFile(candidate);
            if (bytes && !bytes->empty()) {
                d2rRef = ContentRef::FromPath(candidate);
                break;
            }
        }
    }
    // A unit file by its game path, which reads under the storage's root.
    if ((!bytes || bytes->empty()) && ref.IsPath() && io::D2rIsUnitFilePath(ref.path)) {
        const std::string stored = io::D2rCascPath(ref.path);
        bytes = provider->ReadFile(stored);
        if (bytes && !bytes->empty())
            d2rRef = ContentRef::FromPath(stored);
    }
    // A bare name (`fallen2`) is a monster, drawn by the unit monsters.json
    // names for it. No other game's files go by a name with no extension.
    if ((!bytes || bytes->empty()) && ref.IsPath() && !ref.path.empty() &&
        ref.path.find_first_of("/\\.:") == std::string::npos) {
        auto& cache = D2rCache();
        cache.SetContentProvider(provider);
        if (const auto unit = io::D2rUnitForMonster(cache, ref.path)) {
            bytes = provider->ReadFile(io::D2rCascPath(*unit));
            if (bytes && !bytes->empty())
                d2rRef = ContentRef::FromPath(*unit);
        }
    }
#endif
    if (!bytes || bytes->empty())
        return nullptr;
    const std::span<const ::whiteout::u8> data(bytes->data(), bytes->size());

    // WEM first, and unconditionally: the module is in whiteout_lib whatever
    // this build enables, and a `.wem` is not one of the three formats below —
    // it is a container that becomes one. Which one is the profile's answer,
    // and with nobody here to ask, the document's own default stands.
    if (auto document = io::ParseWemDocument(data, ref.Describe()))
        return SpawnWemDocument(*document, wem::ProfileId::Count, initialTm);

    // glTF next, and through the same machinery: the import is a
    // Generic-profile document that derives into Reforged on open
    // (GLTF_DESIGN §2). A `.glb` announces itself by magic; a bare-JSON
    // `.gltf` has none, so the ref's own extension is the fallback — the one
    // entry in this cascade that needs one.
    bool gltfByName = false;
    if (ref.IsPath()) {
        std::string lower = ref.path;
        for (char& c : lower)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        gltfByName = lower.ends_with(".gltf") || lower.ends_with(".glb");
    }
    if (io::LooksLikeGlb(data) || gltfByName) {
        if (auto document = io::ParseGltfDocument(data, ref.Describe(), io::ProviderReader(*provider, ref)))
            return SpawnWemDocument(*document, wem::ProfileId::Count, initialTm);
        return nullptr; // It said glTF and did not parse; the log already says why.
    }

    // The DCC formats (FBX_OBJ_DESIGN §2): an `.obj` has no magic either, so
    // its name is the test, and its material library is read beside it.
    if (ref.IsPath() && io::LooksLikeObjPath(io::FsPathFromUtf8(ref.path))) {
        if (auto document =
                io::ParseObjDocument(data, ref.Describe(), io::ProviderReader(*provider, ref)))
            return SpawnWemDocument(*document, wem::ProfileId::Count, initialTm);
        return nullptr;
    }
    // A binary FBX announces itself; an ASCII one only by name. Its textures
    // are left for the provider's own search, which has no cheap probe.
    if (io::LooksLikeFbx(data) || (ref.IsPath() && io::LooksLikeFbxPath(io::FsPathFromUtf8(ref.path)))) {
        if (auto document = io::ParseFbxDocument(data, ref.Describe(), {}))
            return SpawnWemDocument(*document, wem::ProfileId::Count, initialTm);
        return nullptr;
    }

#if WDX_ENABLE_M2 || WDX_ENABLE_M3 || WDX_ENABLE_D3 || WDX_ENABLE_D2R || WDX_ENABLE_D4 || WDX_ENABLE_OVERWATCH

    // Detection settles the scene's product. A model of a given format having
    // been recognised is direct evidence of one, and it outranks whatever the
    // product happened to be — including a value restored from the settings
    // file, which is where it usually comes from.
    //
    // This used to defer to any non-Neutral product on the grounds that an
    // explicit host choice should be left alone. In practice that made an
    // `.m2` opened in a scene left on `wc3` load its geometry and then silently
    // lose every texture: the product is what selects the storage the content
    // provider opens, so a WoW model in a WC3 scene has no WoW CASC to resolve
    // its fileDataID textures against, and each one falls back to white. The
    // profile is wrong for it too — WC3's WorldScale is 1 where WoW's is 100.
    // One scene renders one product; mixing them is what multi-scene is for.
    //
    // Decided from the magic alone, and *before* anything is parsed. Parsing an
    // `.m2` reads its `.skin` and `.anim` siblings back through this same
    // provider, so settling the product afterwards sent every one of those
    // reads to the previous game's storage — a guaranteed miss, and an install
    // opened to serve it.
#if WDX_ENABLE_OVERWATCH
    // By its place in the storage: an entity's or a hero's bytes are structured
    // data like any other. A model outside it says what it is itself.
    const bool isOw = (ref.IsPath() && io::OwIsCascPath(ref.path)) || ::whiteout::models::ow::Parser::isModel(data);
#else
    constexpr bool isOw = false;
#endif
#if WDX_ENABLE_M2
    const bool isM2 = !isOw && LooksLikeM2(data);
    const bool isWmo = !isOw && !isM2 && LooksLikeWmo(data);
#else
    constexpr bool isM2 = false;
    constexpr bool isWmo = false;
#endif
#if WDX_ENABLE_M3
    const bool isM3 = !isOw && !isM2 && !isWmo && LooksLikeM3(data);
#else
    constexpr bool isM3 = false;
#endif
#if WDX_ENABLE_D4
    // Diablo IV's files open with D3's magic too, then 0 or a format hash
    // where D3 keeps its version: so ahead of D3, whose test is the magic
    // alone. A name under `base:` is D4's storage whatever the bytes say.
    const bool isD4 = !isOw && !isM2 && !isWmo && !isM3 &&
                      (io::LooksLikeD4(data) || (ref.IsPath() && io::D4IsCascPath(ref.path)));
#else
    constexpr bool isD4 = false;
#endif
#if WDX_ENABLE_D3
    // Every D3 SNO asset opens 0xDEADBEEF, so the magic identifies the family
    // and not the format; which group it is comes out of the version word (or
    // the ref's extension) once the product is settled. Last of the three
    // because it is the broadest test.
    const bool isD3 = !isOw && !isM2 && !isWmo && !isM3 && !isD4 && io::LooksLikeD3(data);
#else
    constexpr bool isD3 = false;
#endif
#if WDX_ENABLE_D2R
    // Granny's magic AND the game's own type tag: Granny alone is not a game.
    // A unit file is JSON that says what it is.
    const bool isD2rUnit = !isOw && !isM2 && !isWmo && !isM3 && !isD4 && !isD3 && io::LooksLikeD2rUnit(data);
    const bool isD2r =
        isD2rUnit || (!isOw && !isM2 && !isWmo && !isM3 && !isD4 && !isD3 && io::LooksLikeD2r(data));
#else
    constexpr bool isD2r = false;
#endif
    const ProductId product = isM2 || isWmo ? ProductId::Wow
                              : isM3        ? ProductId::Sc2
                              : isD4        ? ProductId::D4
                              : isD3        ? ProductId::D3
                              : isD2r       ? ProductId::D2r
                              : isOw        ? ProductId::Overwatch
                                            : ProductId::Neutral;
    if (product == ProductId::Neutral)
        return nullptr;
    SettleForeignProduct(product, ref.Describe());

    // Parse only now — the provider is pointed at the right game's storage.
    std::shared_ptr<IModelSource> source;
#if WDX_ENABLE_M2
    std::shared_ptr<io::M2ModelAdapter> m2;
    std::vector<io::wow::WornModel> wornModels;
    if (isM2) {
        m2 = io::M2ModelAdapter::Load(ref, data, provider, rs_.Settings().M2LazyAnimations());
        if (m2) {
            // Before Build(), which is where GetTextures turns the slots into
            // asset keys. The scene's product was settled above, so the tables
            // are read from the same install the model came from.
            auto& replaceables = WowReplaceables();
            replaceables.SetContentProvider(provider);
            replaceables.Apply(*m2, ref);

            // Characters and creatures fill disjoint slot families — 1/6/8
            // against 11/12/13 — so both run and at most one finds anything.
            auto& characters = WowCharacters();
            characters.SetContentProvider(provider);
            wornModels = characters.Apply(*m2, ref);

            // Bone wind: the sway comes from the model's FileDataID's
            // `BoneWindModifiers` rows, and the scene's source walks a
            // `WindSettings` row (FrameTicker).
            if (m2->HasBoneWind() && provider) {
                const u32 fileId = ref.IsFileId() ? ref.fileId : provider->FileIdForPath(ref.path);
                if (WowBoneWind().Load(*provider))
                    m2->SetBoneWind(WowBoneWind().ForModel(fileId));
                WowWindSettings().Load(*provider);
            }
            if (provider) {
                WowAnimationData().Load(*provider);
                // Every `.m2` is lit by the zone (FrameTicker).
                WowLightTables().Load(*provider);
            }
        }
        source = m2;
    }
    if (isWmo) {
        auto wmo = io::WmoModelAdapter::Load(ref, data, provider);
        // A world map object is lit by the zone like any `.m2`, and its
        // liquids read their types from the same tables.
        if (wmo && provider && WowLightTables().Load(*provider))
            wmo->SetWowTables(&WowLightTables());
        source = wmo;
    }
#endif
#if WDX_ENABLE_M3
    std::shared_ptr<io::M3ModelAdapter> m3;
    if (isM3) {
        // No provider needed to PARSE it: an `.m3` is one self-contained file
        // with no siblings to resolve, which is the whole difference from `.m2`.
        m3 = io::M3ModelAdapter::Load(ref, data);
        if (m3) {
            // Its animations are another matter. A hero's `.m3` carries almost
            // none of its own — Stand, Walk, Attack, the facial and portrait
            // sets are separate `.m3a` files, and nothing in the model names
            // them. The game reads them off the model's catalog entry, so we
            // do too; 1,331 Heroes models and 333 StarCraft II ones need it,
            // and without it they open in bind pose.
            //
            // Before the actor is built, like the `.m2` pair above: the merged
            // sequences have to be in GetSequences() by the time the animation
            // driver binds.
            auto& catalog = Sc2Catalog();
            catalog.SetContentProvider(provider);
            catalog.Apply(*m3, ref);
            // The rigs it is lit by, from the same install: Heroes' own when
            // the model is a Heroes asset.
            Sc2LightRigs().SetContentProvider(provider, m3->FromHeroes());
        }
        source = m3;
    }
#endif
#if WDX_ENABLE_D3
    std::shared_ptr<io::D3ModelAdapter> d3;
    if (isD3) {
        auto& cache = D3Cache();
        cache.SetContentProvider(provider);
        // An `.acr` names an `.app` and an AnimSet; an `.app` is the model
        // itself. Which one this is comes from the ref's extension where there
        // is one and from the version word otherwise — never from the magic,
        // which only says "some D3 asset".
        const auto group = io::D3GroupFor(ref, data);
        if (group == io::d3n::Group::Actor) {
            // The drawable is keyed on `(appearanceSno, lookIndex)` and not on
            // the `.acr`: 594 actors name one appearance, and keying on the
            // file that was asked for would build 594 separate drawables off
            // one correctly-shared parse. Neither the `.acr` nor the `.app` is
            // re-read to get here — both come out of D3SnoCache.
            d3 = D3Drawable(
                io::D3ModelAdapter::LoadActor(ref, data, cache, rs_.Settings().D3LazyAnimations()));
        } else if (group == io::d3n::Group::Appearance) {
            d3 = D3Drawable(io::D3ModelAdapter::LoadAppearance(ref, data, cache));
        } else {
            std::fprintf(stderr,
                         "[d3] '%s' is a Diablo III asset this build does not draw "
                         "(neither Actor nor Appearance)\n",
                         ref.Describe().c_str());
        }
        if (d3) {
            // Before the surface table, which resolves each geoset's material
            // at the look this chooses for it — and before GetTextures, which
            // collects exactly those variants' textures. A model with no
            // wardrobe is left alone and keeps drawing everything.
            D3Characters().Apply(*d3);
        }
        source = d3;
    }
#endif
#if WDX_ENABLE_D2R
    if (isD2r) {
        auto& cache = D2rCache();
        cache.SetContentProvider(provider);
        const ContentRef& named = d2rRef ? *d2rRef : ref;
        if (isD2rUnit) {
            // The whole character, with the items its unit's choices carry;
            // which variant of each slot shows is the appearance's, before the
            // surface table and the template's bounds read it.
            auto& units = D2rUnits();
            auto unit = io::AssembleD2rUnit(named.path, data, cache, units.ItemsFor(named.path));
            if (unit)
                units.Apply(*unit);
            source = unit;
        } else {
            source = io::D2rModelAdapter::LoadModel(named, data, cache);
        }
    }
#endif
#if WDX_ENABLE_OVERWATCH
    if (isOw) {
        auto& cache = OwCache();
        cache.SetContentProvider(provider);
        source = io::OwModelAdapter::Load(ref, data, cache);
    }
#endif
#if WDX_ENABLE_D4
    if (isD4) {
        // The Game the host opened with the storage; a spawn that comes
        // first opens it here.
        source = io::D4ModelAdapter::Load(ref, D4Cache(), d4Outfit, d4RestOnly);
    }
#endif
    if (!source)
        return nullptr;

    Actor* actor = SpawnUnitFromSource(source, initialTm);
    if (!actor)
        return nullptr;

    FinishNativeActor(*actor, source);
#if WDX_ENABLE_M3
    if (m3)
        actor->sc2PortraitLight = Sc2Catalog().PortraitLightFor(ref);
#endif

#if WDX_ENABLE_M2
    // Not in FinishNativeActor: these models are what the character *pass*
    // asked for, and that pass runs off the ContentRef this route has and the
    // WEM route does not. A `.wem` names its own textures, so it has nothing to
    // look up.
    if (m2) {
        // A creature's or a character's model is a unit, whose ambient takes
        // the area's multiplier.
        actor->wowUnit = WowReplaceables().IsCreatureModel(ref);
        const u32 handle = actor->handle;
        WearWowModels(handle, *m2, wornModels);
        // The spawns may have moved it.
        actor = rs_.Scene().Actors().Find(handle);
    }
#endif
    return actor;
#else
    // Nothing but WEM is compiled in, and the arm above already answered.
    return nullptr;
#endif
}

// ---------------------------------------------------------------------------
// The per-format half of a spawn, shared by the file route and the WEM route
// ---------------------------------------------------------------------------

void ModelLoader::FinishNativeActor(Actor& actor, const std::shared_ptr<IModelSource>& source) {
    // Warcraft III keeps the scene's own shading model and gets its table from
    // Wc3TableFor on first use, so there is nothing to stamp — and stamping
    // Unlit would take it off the WC3 path entirely.
    if (dynamic_cast<io::MdxModelAdapter*>(source.get()))
        return;

    // Per actor, which model can draw this. Saying so per actor is what lets a
    // foreign model and a WC3 model coexist in one scene.
    actor.shadingModel = core::ShadingModelId::Unlit;

#if WDX_ENABLE_M2
    if (auto* m2 = dynamic_cast<io::M2ModelAdapter*>(source.get())) {
        // Built here rather than through GetMaterials: M2's per-batch binding
        // does not fit MaterialData, and the parsed model is right here.
        actor.render.surfaceTable =
            profiles::wow::BuildM2SurfaceTable(m2->SourceModel(), m2->ProfileIndex());
        BuildM2Surfaces(actor);
        actor.shadingModel = core::ShadingModelId::M2Combiners;
        return;
    }
    if (auto* wmo = dynamic_cast<io::WmoModelAdapter*>(source.get())) {
        actor.render.surfaceTable = profiles::wow::BuildWmoSurfaceTable(
            wmo->SourceModel(), wmo->Batches(), wmo->MaterialTextures(), wmo->RootFileId(), {},
            wmo->Liquids(), wmo->DetailDoodads());
        BuildWmoSurfaces(actor);
        actor.shadingModel = core::ShadingModelId::WmoUber;
        SpawnWmoDoodads(actor, *wmo);
        return;
    }
#endif
#if WDX_ENABLE_D3
    if (auto d3 = std::dynamic_pointer_cast<io::D3ModelAdapter>(source)) {
        // The client makes an actor's UV states at its spawn
        // (`MatTex_InitUvState`), so its scrolls and clamped reveals start
        // there, not at the scene's start: the clock its surfaces read is
        // its age.
        actor.animation.SetBirthTimeMs(rs_.Scene().GetAnimationTime());
        SetupD3Actor(actor, d3);
        return;
    }
#endif
#if WDX_ENABLE_D2R
    if (auto* d2r = dynamic_cast<io::D2rModelAdapter*>(source.get())) {
        // The table off the adapter's geosets, as D3's is built off its
        // appearance: per-material data does not fit MaterialData.
        actor.render.surfaceTable = profiles::diablo2r::BuildD2rSurfaceTable(*d2r);
        BuildD2rSurfaces(actor);
        actor.shadingModel = core::ShadingModelId::D2rStandard;
        return;
    }
#endif
#if WDX_ENABLE_OVERWATCH
    if (auto* ow = dynamic_cast<io::OwModelAdapter*>(source.get())) {
        actor.render.surfaceTable = profiles::overwatch::BuildOwSurfaceTable(*ow);
        BuildOwSurfaces(actor);
        // What it reflects, with the model rather than on the first draw
        // (SetupD3Actor's note).
        if (const std::string& cube = OwCache().Environment().reflections; !cube.empty())
            actor.assetClaims.push_back(rs_.Assets().Acquire(
                AssetKind::Texture, assets::kTextureCubeSubKind, ContentRef::FromPath(cube)));
        actor.shadingModel = core::ShadingModelId::OwStandard;
        return;
    }
#endif
#if WDX_ENABLE_D4
    if (auto* d4 = dynamic_cast<io::D4ModelAdapter*>(source.get())) {
        actor.render.surfaceTable = profiles::diablo4::BuildD4SurfaceTable(*d4);
        BuildD4Surfaces(actor);
        actor.shadingModel = core::ShadingModelId::D4Standard;
        // A mesh system's model is read with the actor, an effect's too: one
        // read mid-play would be an asset need the frame did not have.
        for (const io::D4ModelAdapter::ParticleEntry& p : d4->Particles())
            if (p.desc->Meshes() && p.desc->meshSno >= 0)
                PreloadD4ParticleModel(actor, p.desc->meshSno);
        PreloadD4EffectActors(actor, *d4, kMaxD4AttachDepth - actor.treeDepth);
        if (!d4->Attachments().empty()) {
            for (const io::D4ModelAdapter::Attachment& at : d4->Attachments())
                PreloadD4ParticleModel(actor, at.actor);
            d4PendingAttachments_.push_back(actor.handle);
        }
        if (d4->PlaysParticlesAlone() && !d4->Effects()) {
            // A `.prt` opened alone: its system at the origin, started over
            // when it ends.
            for (usize i = 0; i < d4->Particles().size(); ++i) {
                auto em = effects::MakeD4Emitter(*d4, i, particle::MixSeed(actor.handle, 0xD4u));
                em->SetRestartWhenDone(true);
                const i32 emitterId = static_cast<i32>(i);
                em->SetChildOwner(actor.handle, emitterId, [this] { return rs_.Scene().AllocActorId(); });
                rs_.Particles().AddEmitter(actor.handle, emitterId, std::move(em));
            }
            return;
        }
        if (d4->Effects()) {
            auto fx = std::make_shared<effects::D4ActorEffects>();
            fx->Bind(std::dynamic_pointer_cast<io::D4ModelAdapter>(source), particle::MixSeed(actor.handle, 0xD4EFu),
                     [this] { return rs_.Scene().AllocActorId(); });
            if (!fx->Empty())
                actor.d4Effects = std::move(fx);
        }
        return;
    }
#endif
#if WDX_ENABLE_M3
    if (auto* m3 = dynamic_cast<io::M3ModelAdapter*>(source.get())) {
        // Built off the raw model, M2's precedent — per-batch binding does not
        // fit MaterialData. Stamped whenever the model has surfaces, valid or
        // not: a model whose every material is a terrain, flare or volume one
        // draws nothing here, as the game draws nothing standard for it, where
        // Unlit would draw its meshes as grey slabs.
        const bool heroesRibbons =
            m3->FromHeroes() || profiles::sc2_heroes::M3AsksHeroesRibbons(m3->SourceModel());
        auto table = profiles::sc2_heroes::BuildM3SurfaceTable(
            m3->SourceModel(), m3->EmittedRegions(), m3->EmittedMaterials(), heroesRibbons);
        const bool hasSurfaces = !table->Surfaces().empty();

        // The `RIB_` emitters register here rather than beside the WC3 loop:
        // their descs carry the surfaces this table just appended for each
        // ribbon material and the first one's priority as the transparent sort
        // key (RIBBON_SERVICE.md §4). A material with no standard form gets no
        // surface, and the ribbon draws nothing, as the game draws no
        // standard pass for it.
        const auto sc2Ribbons = m3->GetSc2RibbonConfigs();
        // A respawn that keeps state hands back what the old actor ran, by id,
        // as the WC3 loops take theirs.
        KeptEffects* kept = respawn_.handle == actor.handle ? respawn_.kept : nullptr;
        for (i32 i = 0; i < (i32)sc2Ribbons.size(); ++i) {
            ribbon::RibbonDesc desc = ribbon::DescFromSc2Config(sc2Ribbons[i]);
            desc.sc2.heroesUv = heroesRibbons;
            const auto range = table->RibbonSurfaces(static_cast<usize>(i));
            if (range.count > 0) {
                desc.sc2.m3Surface = range.first;
                desc.sc2.m3SurfaceCount = range.count;
                desc.priorityPlane = table->Surface(static_cast<u32>(range.first))->priority;
            } else {
                desc.sc2.unresolved = true;
            }
            if (kept)
                for (auto& held : kept->ribbons)
                    if (!held.empty() && held.key().id == i) {
                        rs_.Ribbons().Adopt(std::move(held));
                        break;
                    }
            rs_.Ribbons().AddEmitter(actor.handle, i, desc);
        }

        // The `PAR_` emitters, on the same terms and out of the same table.
        // They register in the particle service rather than the ribbon one, and
        // in the id space their own output declares: a ModelParticles emitter
        // emits child models, and the two spaces are separate id ranges.
        const auto sc2Particles = m3->GetSc2ParticleConfigs();
        if (!sc2Particles.empty()) {
            // Shape 7 needs the model's own triangles. Built at most once per
            // TEMPLATE and shared by every actor of it; an actor spawned from a
            // live source has no template and builds its own.
            // Which regions any Mesh-shape emitter names — the union, so a
            // model with forty regions and one emitter born off two builds two.
            std::vector<u8> wanted;
            for (const auto& c : sc2Particles) {
                if (c.emitShape != static_cast<u8>(::whiteout::m3::EmitterShape::Mesh))
                    continue;
                for (const i32 r : c.shapeRegions) {
                    if (r < 0)
                        continue;
                    if (static_cast<usize>(r) >= wanted.size())
                        wanted.resize(static_cast<usize>(r) + 1, 0);
                    wanted[static_cast<usize>(r)] = 1;
                }
            }
            std::shared_ptr<const particle::EmitMesh> ownEmitMesh;
            bool ownTried = false;
            auto& emitMeshTried =
                actor.sourceTemplate ? actor.sourceTemplate->sc2EmitMeshTried : ownTried;
            auto& emitMesh = actor.sourceTemplate ? actor.sourceTemplate->sc2EmitMesh : ownEmitMesh;
            if (!wanted.empty() && !emitMeshTried) {
                emitMeshTried = true;
                emitMesh = io::BuildM3EmitMesh(m3->SourceModel(), m3->DivisionIndex(), wanted);
            }

            for (i32 i = 0; i < (i32)sc2Particles.size(); ++i) {
                auto desc = particle::DescFromSc2ParticleConfig(sc2Particles[i], sc2Particles);
                // Stamped BEFORE the desc is frozen, so nothing looks a
                // material up at draw time. The draw dispatcher branches on
                // the material's index, as `DrawRibbonStrip` does; a material
                // with no standard form leaves none, and the emitter simulates
                // but draws nothing (SC2_RENDER_PLAN.md P2).
                const auto range = table->ParticleSurfaces(static_cast<usize>(i));
                if (range.count > 0) {
                    const auto* surf = table->Surface(static_cast<u32>(range.first));
                    desc->material.m3Surface = range.first;
                    desc->material.m3SurfaceCount = range.count;
                    desc->sc2.look.flipbookUv = profiles::sc2_heroes::M3ParticleFlipbookUv(*surf);
                    desc->priorityPlane = surf->priority;
                } else {
                    desc->material.sc2Unresolved = true;
                }
                // A ModelParticles emitter reports its particles as child
                // actors, through the same handle allocator M2's use.
                if (desc->output == particle::ParticleOutput::ChildModel) {
                    for (const auto& path : desc->childModelPaths)
                        PreloadSc2ModelParticle(actor, path);
                }
                // Seeded from stable identity, as every other dialect's are:
                // the runtime's own generator takes it, so two actors of one
                // model do not emit one cloud.
                std::unique_ptr<particle::ParticleEmitter> em;
                if (kept)
                    for (auto& [key, held] : kept->particles) {
                        particle::Emitter2* e2 = held ? held->AsEmitter2() : nullptr;
                        if (!e2 || !e2->IsSc2() || key.id != i || key.output != desc->output)
                            continue;
                        e2->SetDesc(desc);
                        em = std::move(held);
                        break;
                    }
                if (!em)
                    em = particle::EmitterFactory::Create(
                        desc, rs_.Pipeline().LoadTimeProfile().Particles(),
                        particle::MixSeed(actor.handle, (u32)i),
                        {actor.handle, i, [this] { return rs_.Scene().AllocActorId(); }});
                if (emitMesh && sc2Particles[i].emitShape ==
                                    static_cast<u8>(::whiteout::m3::EmitterShape::Mesh)) {
                    em->SetEmitMesh(emitMesh);
                }
                rs_.Particles().AddEmitter(actor.handle, i, std::move(em));
            }
            actor.render.sc2ParticleClocks.assign(sc2Particles.size(), {});
        }

        if (hasSurfaces) {
            actor.render.surfaceTable = std::move(table);
            BuildM3Surfaces(actor);
            actor.shadingModel = core::ShadingModelId::M3Standard;
        }
        return;
    }
#endif
}

#if WDX_ENABLE_M2

namespace {

// A MODN name as the `.m2` loader opens it: the pre-Wrath `.mdx`/`.mdl`
// spelling becomes `.m2`.
std::string DoodadM2Path(std::string_view path) {
    std::string out(path);
    const usize dot = out.find_last_of('.');
    if (dot == std::string::npos)
        return out;
    std::string ext = out.substr(dot + 1);
    for (char& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == "mdx" || ext == "mdl")
        out.replace(dot + 1, std::string::npos, "m2");
    return out;
}

} // namespace

void ModelLoader::SpawnWmoDoodads(Actor& actor, io::WmoModelAdapter& wmo) {
    namespace wmof = ::whiteout::models::wow::wmo;
    // Every child that rides the WMO is a doodad, so a set change replaces them all.
    std::vector<u32> old;
    for (u32 h : actor.children) {
        if (const Actor* c = rs_.Scene().Actors().Find(h); c && c->ridesParentBone)
            old.push_back(h);
    }
    for (u32 h : old)
        DestroyActor(h);

    auto* table = static_cast<profiles::wow::WmoSurfaceTable*>(actor.render.surfaceTable.get());
    const std::vector<u16> sets = table ? table->DoodadSets() : std::vector<u16>{};
    const wmof::Model& model = wmo.SourceModel();
    const wmof::Root& root = model.root;
    const auto ambient = wmof::ambientColors(root, sets);
    // The roots whose set-0 doodads take the placement's fade
    // (`CMapObj_CreateFromRootData` 0x141A7E9A2, table 0x1439F3C20).
    static constexpr std::array<u32, 10> kFadeWithPlacement = {1724958, 1724965, 1724957, 1724952, 1695687,
                                                               1685905, 3012252, 3035021, 3038195, 3606232};
    const bool listedRoot = std::find(kFadeWithPlacement.begin(), kFadeWithPlacement.end(), wmo.RootFileId()) !=
                            kFadeWithPlacement.end();
    std::vector<profiles::wow::WmoSurfaceTable::DoodadCull> cull;
    std::unordered_map<u32, u32> cullByIndex;
    // Hundreds of doodads are a few dozen models: each model is built and
    // uploaded once.
    std::unordered_map<const io::M2ModelAdapter*, SharedSpawn> shares;
    std::vector<std::shared_ptr<io::M2ModelAdapter>> placed(root.doodadDefs.size());
    for (const wmof::PlacedDoodad& d : wmof::placedDoodads(model, sets)) {
        const wmof::DoodadDef& def = root.doodadDefs[d.index];
        const wmof::DoodadModel name = wmof::doodadModel(root, def);
        const std::string key =
            name.fileId != 0 ? "#" + std::to_string(name.fileId) : DoodadM2Path(name.path);
        // An `.m3` doodad goes through 12.1's other model loader; not drawn here.
        auto m2 = key.empty() ? nullptr : ResolveParticleModel(key);
        if (!m2)
            continue;
        Actor* child = SpawnSharedChild(actor, ActorRole::Attachment, m2, shares[m2.get()]);
        if (!child)
            continue;
        placed[d.index] = m2;
        cullByIndex[d.index] = static_cast<u32>(cull.size());
        cull.push_back({child->handle, d.index,
                        ((def.nameAndFlags >> 24) & 0x20u) != 0 || (listedRoot && d.set == 0)});
        // Placed in the WMO's space; the ride puts that under the WMO's world.
        child->ridesParentBone = true;
        child->attachParentBone = -1;
        child->attachParentOffset = profiles::wow::WmoDoodadTransform(def);
        FinishNativeActor(*child, m2);

        auto* m2Table = static_cast<profiles::wow::M2SurfaceTable*>(child->render.surfaceTable.get());
        if (m2Table && d.group < root.groups.size())
            m2Table->SetInteriorFog(!(root.groups[d.group].flags & 0x48u));
        if (d.interior && d.group < model.groups.size() && model.groups[d.group]) {
            // Its model's box, placed, is where the light aims.
            const ModelBounds b = m2->GetBounds();
            Vector3f lo{0.0f, 0.0f, 0.0f}, hi{0.0f, 0.0f, 0.0f};
            for (u32 corner = 0; corner < 8; ++corner) {
                const Vector3f p = whiteout::transform_point(
                    {(corner & 1) ? b.max.x : b.min.x, (corner & 2) ? b.max.y : b.min.y,
                     (corner & 4) ? b.max.z : b.min.z},
                    child->attachParentOffset);
                lo = corner == 0 ? p : Vector3f{std::min(lo.x, p.x), std::min(lo.y, p.y),
                                                std::min(lo.z, p.z)};
                hi = corner == 0 ? p : Vector3f{std::max(hi.x, p.x), std::max(hi.y, p.y),
                                                std::max(hi.z, p.z)};
            }
            const wmof::DoodadLighting lit =
                wmof::doodadLighting(root, d.index, *model.groups[d.group], lo, hi, ambient);
            if (m2Table)
                m2Table->SetDoodadLight(profiles::wow::WmoDoodadLight(lit, def));
        }
        child->worldTransform = BoneRidingTransform(actor, {}, *child);
    }
    wmo.SetPlacedDoodads(sets, std::move(placed));
    if (table) {
        // Each group's doodads, for the view cull to gather through it.
        std::vector<std::vector<u32>> byGroup(model.groups.size());
        for (u32 g = 0; g < model.groups.size(); ++g) {
            if (!model.groups[g])
                continue;
            for (const u32 d : wmof::activeDoodads(root, *model.groups[g], sets))
                if (const auto it = cullByIndex.find(d); it != cullByIndex.end())
                    byGroup[g].push_back(it->second);
        }
        table->CullDoodads() = std::move(cull);
        table->GroupDoodads() = std::move(byGroup);
    }
}

std::vector<u16> ModelLoader::WmoDoodadSets(u32 actorHandle) {
    const Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    if (!actor || !std::dynamic_pointer_cast<io::WmoModelAdapter>(actor->animation.Source()))
        return {};
    const auto* table =
        static_cast<const profiles::wow::WmoSurfaceTable*>(actor->render.surfaceTable.get());
    return table ? table->DoodadSets() : std::vector<u16>{};
}

std::vector<std::string> ModelLoader::WmoDoodadSetNames(u32 actorHandle) {
    const Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    if (!actor)
        return {};
    const auto wmo = std::dynamic_pointer_cast<io::WmoModelAdapter>(actor->animation.Source());
    if (!wmo)
        return {};
    std::vector<std::string> names;
    for (const auto& set : wmo->SourceModel().root.doodadSets)
        names.emplace_back(set.nameView());
    return names;
}

bool ModelLoader::SetWmoDoodadSets(u32 actorHandle, std::vector<u16> sets) {
    Actor* actor = rs_.Scene().Actors().Find(actorHandle);
    if (!actor)
        return false;
    auto wmo = std::dynamic_pointer_cast<io::WmoModelAdapter>(actor->animation.Source());
    if (!wmo)
        return false;
    std::erase(sets, u16{0});
    std::sort(sets.begin(), sets.end());
    sets.erase(std::unique(sets.begin(), sets.end()), sets.end());
    actor->render.surfaceTable = profiles::wow::BuildWmoSurfaceTable(
        wmo->SourceModel(), wmo->Batches(), wmo->MaterialTextures(), wmo->RootFileId(), sets,
        wmo->Liquids(), wmo->DetailDoodads());
    BuildWmoSurfaces(*actor);
    SpawnWmoDoodads(*actor, *wmo);
    return true;
}

#endif

// ---------------------------------------------------------------------------
// WEM
// ---------------------------------------------------------------------------

Actor* ModelLoader::SpawnWem(const ContentRef& ref, wem::ProfileId profile,
                             const Matrix44f& initialTm) {
    auto* provider = rs_.Scene().ActiveContentProvider();
    if (!provider)
        return nullptr;
    auto bytes = provider->ReadFile(ref);
    if (!bytes || bytes->empty())
        return nullptr;
    auto document = io::ParseWemDocument(
        std::span<const ::whiteout::u8>(bytes->data(), bytes->size()), ref.Describe());
    if (!document) {
        std::fprintf(stderr, "[wem] '%s' is not a WEM file this build can read\n",
                     ref.Describe().c_str());
        return nullptr;
    }
    return SpawnWemDocument(*document, profile, initialTm);
}

Actor* ModelLoader::SpawnWemDocument(const io::WemDocument& document, wem::ProfileId profile,
                                     const Matrix44f& initialTm, const io::WemMdxOptions& mdx,
                                     bool oneSet) {
    const wem::ProfileId chosen = SettleWemProfile(document, profile);
    // Re-read: settling re-points the provider at another game's storage.
    auto* provider = rs_.Scene().ActiveContentProvider();
    const io::WemSourceResult built = io::BuildWemSource(document, chosen, {}, provider,
#if WDX_ENABLE_D3
                                                         &D3Cache(),
#else
                                                         nullptr,
#endif
                                                         mdx, oneSet);
    return SpawnWemSource(document, built, initialTm);
}

wem::ProfileId ModelLoader::SettleWemProfile(const io::WemDocument& document, wem::ProfileId profile) {
    // The product is settled from the PROFILE and before anything is staged,
    // for the reason the format sniff above settles it before parsing: the
    // product picks the storage every texture reference resolves against, and
    // a document that names its textures by fileDataID resolves them against a
    // World of Warcraft install or against nothing at all.
    //
    // Which means the profile has to be decided first, and by the same call the
    // host's dialog decided it with, so the two cannot disagree.
    const wem::ProfileId chosen =
        profile == wem::ProfileId::Count ? io::DefaultWemProfile(document.document) : profile;
    if (chosen != wem::ProfileId::Count) {
        const ProductId product = io::ProductForWemProfile(chosen);
        if (rs_.Scene().Product() != product) {
            const ProductId was = rs_.Scene().Product();
            rs_.Scene().SetProduct(product);
            rs_.Settings().MarkRenderModeDirty();
            if (was != ProductId::Neutral) {
                std::fprintf(stderr,
                             "[wem] '%s' opens as %s content; switching the scene from %s\n",
                             document.name.c_str(), ProductName(product), ProductName(was));
            }
        }
        // A shared provider still reading the last spawn's asset game finds
        // this game's own data too: the light rig below is read before this
        // document's spawn settles the provider (`SpawnWemSource`).
        if (auto* files = dynamic_cast<io::FileContentProvider*>(rs_.Scene().ActiveContentProvider());
            files && files->Game() != product)
            files->SetFallbackGame(product);
        // The same commitment AddModelByPath makes, for the same reason: a
        // Warcraft III `.wem` is Warcraft III content, and the day/night rig
        // and the environment probes are realised by nothing but a spawn. A
        // scene that skips this draws on the fixed studio light, which is not
        // an error and is not the game's lighting either.
        if (product == ProductId::Wc3)
            rs_.EnsureWc3GameData();
        // The mode settles from the profile the same way the product does —
        // it is the profile's HD-ness, decided by the same call the host's
        // dialog used — and before BuildWemSource stages anything that
        // latches (see AddModelByPath).
        if (rs_.Settings().FollowModelRenderMode()) {
            const RenderMode want =
                io::WemProfileIsHd(chosen) ? RenderMode::HD : RenderMode::SD;
            const bool changed = rs_.EffectiveRenderMode() != want;
            rs_.Scene().SetRenderMode(want);
            if (changed)
                rs_.Settings().MarkRenderModeDirty();
        }
        // After the mode, which forwards the tier it implies: a Definitive
        // profile states its own, and an asset latches the tier it is
        // acquired under, so before anything is staged.
        if (const auto tier = io::WemProfileArtTier(chosen))
            rs_.Scene().SetArtTier(*tier);
    }
    return chosen;
}

Actor* ModelLoader::SpawnWemSource(const io::WemDocument& document, const io::WemSourceResult& built,
                                   const Matrix44f& initialTm) {
    auto* provider = rs_.Scene().ActiveContentProvider();
    if (!built.ok()) {
        // The diagnostics are the most useful thing there is on this path: a
        // derive that cost 400 rows and a converter that refused the profile
        // say very different things, and the one-line error cannot tell them
        // apart.
        std::fprintf(stderr, "[wem] %s\n%s", built.error.c_str(),
                     io::DescribeWemDiagnostics(built.diagnostics).c_str());
        return nullptr;
    }
    if (!built.diagnostics.empty()) {
        // Not an error path. A lossy conversion that succeeded and one that
        // failed are different states and both have something to say — the
        // clips no `toX` writes are reported here every single time.
        std::fprintf(stderr, "[wem] '%s' as %s: %zu diagnostic(s)\n%s", document.name.c_str(),
                     wem::Profile(built.profile).displayName, built.diagnostics.size(),
                     io::DescribeWemDiagnostics(built.diagnostics).c_str());
    }

    // The scene product is two decisions at once — which render profile draws,
    // and which install every asset resolves against — and this is the one path
    // where they legitimately disagree. The profile keeps the product it was
    // opened as; the provider goes back to the game the CONTENT came from, or a
    // Diablo III appearance opened as Warcraft III resolves none of its SNOs
    // and stages a white placeholder per texture slot.
    //
    // It outlives the spawn on purpose: `Acquire` only records the reference and
    // the host's needs pump does the read, so the install has to still be the
    // right one several frames later. The next model added resets it, which is
    // the same one-game-per-scene rule every other path already follows.
    if (built.assetProduct != ProductId::Neutral && built.assetProduct != rs_.Scene().Product()) {
        if (auto* files = dynamic_cast<io::FileContentProvider*>(provider)) {
            files->SetGame(built.assetProduct);
            // What the drawn game itself supplies -- its stock maps, its
            // replaceables, its light rig -- is still read from it.
            files->SetFallbackGame(rs_.Scene().Product());
        }
    }

    Actor* actor = SpawnUnitFromSource(built.source, initialTm, respawn_.handle);
    if (!actor)
        return nullptr;
    // Restamped, because the spawn read it off the ACTIVE profile and this is
    // the one actor whose geometry may not be in that profile's units — a
    // Diablo III `.wem` opened as Warcraft III is still authored at 17.
    actor->worldScale = built.worldScale;
    FinishNativeActor(*actor, built.source);
#if WDX_ENABLE_M3
    // Lit as the file it is edited from is.
    if (!document.path.empty() && dynamic_cast<io::M3ModelAdapter*>(built.source.get())) {
        Sc2Catalog().SetContentProvider(provider);
        actor->sc2PortraitLight = Sc2Catalog().PortraitLightFor(ContentRef::FromPath(document.path));
    }
#endif
    return actor;
}

std::shared_ptr<io::M2ModelAdapter> ModelLoader::ResolveParticleModel(const std::string& key) {
#if WDX_ENABLE_M2
    if (key.empty())
        return nullptr;
    auto cached = particleModels_.find(key);
    if (cached != particleModels_.end())
        return cached->second;

    std::shared_ptr<io::M2ModelAdapter> built;
    if (auto* provider = rs_.Scene().ActiveContentProvider()) {
        // `#<id>` is ContentRef::Describe's form, and GPID is the only thing
        // that names a geometry model in shipped data — no record in the corpus
        // carries the inline filename the pre-Legion layout had.
        const ContentRef ref = (key[0] == '#') ? ContentRef::FromFileId(static_cast<u32>(
                                                     std::strtoul(key.c_str() + 1, nullptr, 10)))
                                               : ContentRef::FromPath(key);
        if (auto bytes = provider->ReadFile(ref); bytes && !bytes->empty()) {
            built = io::M2ModelAdapter::Load(
                ref, std::span<const ::whiteout::u8>(bytes->data(), bytes->size()), provider,
                rs_.Settings().M2LazyAnimations());
        }
        if (!built)
            std::fprintf(stderr, "[wow] model %s not readable\n", key.c_str());
    }
    // Cached even when null: an emitter births every frame, and re-reading a
    // model that is not there would re-read it every frame.
    return particleModels_.emplace(key, std::move(built)).first->second;
#else
    (void)key;
    return nullptr;
#endif
}

void ModelLoader::PreloadModelParticleGeometry(u32 handle, const std::string& key) {
#if WDX_ENABLE_M2
    // Same job PreloadChildTemplates does for PE1, and for the same reason: the
    // first birth must not be the first time an asset is asked for. A PE1 child
    // is a template the AssetManager fetches, so holding its Model slot is
    // enough; a geometry model is parsed here, so what is left to warm is its
    // TEXTURES — and those are what a mid-capture need would otherwise be.
    auto model = ResolveParticleModel(key);
    auto* a = rs_.Scene().Actors().Find(handle);
    if (!model || !a)
        return;
    for (const auto& tex : model->GetTextures()) {
        if (tex.sharedKey.empty())
            continue;
        const ContentRef ref = (tex.sharedKey[0] == '#')
                                   ? ContentRef::FromFileId(static_cast<u32>(
                                         std::strtoul(tex.sharedKey.c_str() + 1, nullptr, 10)))
                                   : ContentRef::FromPath(tex.sharedKey);
        a->assetClaims.push_back(
            rs_.Assets().Acquire(AssetKind::Texture, assets::kSoleSubKind, ref));
    }
#else
    (void)handle;
    (void)key;
#endif
}

#if WDX_ENABLE_M3
std::shared_ptr<io::M3ModelAdapter> ModelLoader::ResolveSc2ParticleModel(const std::string& key) {
    if (key.empty())
        return nullptr;
    auto cached = sc2ParticleModels_.find(key);
    if (cached != sc2ParticleModels_.end())
        return cached->second;

    std::shared_ptr<io::M3ModelAdapter> built;
    if (auto* provider = rs_.Scene().ActiveContentProvider()) {
        const ContentRef ref = ContentRef::FromPath(key);
        if (auto bytes = provider->ReadFile(ref); bytes && !bytes->empty()) {
            built = io::M3ModelAdapter::Load(
                ref, std::span<const ::whiteout::u8>(bytes->data(), bytes->size()));
            if (built) {
                // The same catalog pass a top-level `.m3` takes, so a particle
                // model with external animations plays them.
                auto& catalog = Sc2Catalog();
                catalog.SetContentProvider(provider);
                catalog.Apply(*built, ref);
            }
        }
        if (!built)
            std::fprintf(stderr, "[sc2] particle model %s not readable\n", key.c_str());
    }
    return sc2ParticleModels_.emplace(key, std::move(built)).first->second;
}

void ModelLoader::PreloadSc2ModelParticle(Actor& owner, const std::string& key) {
    // The child spawns through `SpawnChildFromSource`, and `UploadStagedTextures`
    // binds its textures through (kind, sub-kind, ref) slots — so these are
    // warmed under exactly those keys, or the warm-up would fill slots the
    // child never reads. Without it a shell's textures were first asked for on
    // the frame the first shell was born.
    auto m3 = ResolveSc2ParticleModel(key);
    if (!m3)
        return;
    for (const auto& tex : m3->GetTextures()) {
        if (tex.sharedKey.empty())
            continue;
        const ContentRef ref = (tex.sharedKey[0] == '#')
                                   ? ContentRef::FromFileId(static_cast<u32>(
                                         std::strtoul(tex.sharedKey.c_str() + 1, nullptr, 10)))
                                   : ContentRef::FromPath(tex.sharedKey);
        const assets::AssetSubKind subKind = tex.cubeMap      ? assets::kTextureCubeSubKind
                                             : tex.linearData ? assets::kTextureLinearSubKind
                                                              : assets::kSoleSubKind;
        owner.assetClaims.push_back(rs_.Assets().Acquire(AssetKind::Texture, subKind, ref));
    }
}
#endif

Actor* ModelLoader::SpawnSc2EventModel(Actor& owner, const std::string& path, const Matrix44f& world) {
#if WDX_ENABLE_M3
    auto m3 = ResolveSc2ParticleModel(path);
    if (!m3)
        return nullptr;
    Actor* child = SpawnChildFromSource(owner, ActorRole::SPN, m3);
    if (!child)
        return nullptr;
    FinishNativeActor(*child, m3);
    // The actor's own scale goes on under its world matrix (ScaledWorldTransform).
    const f32 s = child->worldScale != 0.0f ? 1.0f / child->worldScale : 1.0f;
    child->worldTransform = Matrix44f::scaling({s, s, s}) * world;
    return child;
#else
    (void)owner;
    (void)path;
    (void)world;
    return nullptr;
#endif
}

Actor* ModelLoader::SpawnModelParticle(Actor& owner, const std::string& key,
                                       const Matrix44f& initialTm, u32 forceHandle) {
#if WDX_ENABLE_M3
    // A StarCraft II model particle names its `.m3` by path. The child is a
    // native actor like any other `.m3`: its own surfaces, and its own `PAR_`
    // and `RIB_` emitters, under the depth and instance caps the caller holds.
    std::string lower = key;
    for (char& c : lower)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.ends_with(".m3")) {
        auto m3 = ResolveSc2ParticleModel(key);
        if (!m3)
            return nullptr;
        Actor* child = SpawnChildFromSource(owner, ActorRole::PE1, m3, forceHandle);
        if (!child)
            return nullptr;
        child->worldTransform = initialTm;
        FinishNativeActor(*child, m3);
        return child;
    }
#endif
#if WDX_ENABLE_M2
    auto model = ResolveParticleModel(key);
    if (!model)
        return nullptr;

    Actor* child = SpawnChildFromSource(owner, ActorRole::PE1, model, forceHandle);
    if (!child)
        return nullptr;
    child->worldTransform = initialTm;
    // The two things TrySpawnForeign sets by hand for a top-level `.m2`, and
    // that nothing on the child-spawn path does: without them the model draws
    // through the WC3 program with no surface bindings, which is a silhouette.
    child->shadingModel = core::ShadingModelId::M2Combiners;
    child->render.surfaceTable =
        profiles::wow::BuildM2SurfaceTable(model->SourceModel(), model->ProfileIndex());
    BuildM2Surfaces(*child);
    return child;
#else
    (void)owner;
    (void)key;
    (void)initialTm;
    (void)forceHandle;
    return nullptr;
#endif
}

Actor* ModelLoader::SpawnUnitFromSource(std::shared_ptr<IModelSource> source,
                                        const Matrix44f& initialTm, u32 forceHandle) {
    if (!source)
        return nullptr;
    const ModelData data = source->Build();
    return SpawnUnitFromData(source, data, initialTm, forceHandle, nullptr);
}

Actor* ModelLoader::SpawnUnitFromData(const std::shared_ptr<IModelSource>& source,
                                      const ModelData& data, const Matrix44f& initialTm,
                                      u32 forceHandle, SharedSpawn* shared) {
    const u32 h =
        AddModel(data.meshes, data.textures, data.materials, data.skeleton, data.skinWeights,
                 data.pe2Configs, data.ribbonConfigs, data.collisionConfigs, forceHandle, shared);
    Actor* actor = rs_.Scene().Actors().Find(h);
    if (!actor)
        return nullptr;

    actor->worldTransform = initialTm;
    actor->animation.Bind(source);
    // The template path stamps these from ModelTemplate; this one has no
    // template, so it takes them from the same Build() snapshot.
    actor->bounds = data.bounds;
    actor->events.Reset(data.eventObjects, data.globalSequences);
    // Only `.m3` and `.app` carry cloth, and both spawn here — the template
    // path never sees a source with a soft-body solver behind it.
    for (const auto& c : data.clothOverlays) {
        ClothOverlay overlay;
        overlay.def = c;
        actor->render.cloths.push_back(std::move(overlay));
    }

    if (!data.attachmentConfigs.empty())
        SetAttachmentConfigs(h, data.attachmentConfigs);
    if (!data.pe1Configs.empty())
        SetPE1Configs(h, data.pe1Configs);
    if (!data.m2ParticleConfigs.empty())
        SetM2ParticleConfigs(h, data.m2ParticleConfigs);

    // CornEffect (PopcornFX) emitters — mirror StageActor's template path so a
    // live source (e.g. a directly-loaded .pkb) gets its effect too. Per-frame
    // multipliers/visibility flow through FrameState::cornStates afterward.
    {
        const Vector4f teamRGBA = {
            ((actor->teamColor) & 0xFF) / 255.0f,
            ((actor->teamColor >> 8) & 0xFF) / 255.0f,
            ((actor->teamColor >> 16) & 0xFF) / 255.0f,
            1.0f,
        };
        KeptEffects* kept = respawn_.handle == actor->handle ? respawn_.kept : nullptr;
        for (const auto& cinit : data.cornEmitterInits) {
            if (cinit.pkbPath.empty())
                continue;
            std::unique_ptr<corn_effects::CornEffectsEmitter> em;
            if (kept)
                for (auto& [id, held] : kept->corn)
                    if (held && id == cinit.emitterId &&
                        held->Matches(cinit.pkbPath, cinit.animVisibilityGuide, cinit.replaceableId,
                                      cinit.cornEffectsScaling)) {
                        em = std::move(held);
                        break;
                    }
            if (!em) {
                em = std::make_unique<corn_effects::CornEffectsEmitter>(
                    rs_.Assets(), cinit.pkbPath, cinit.animVisibilityGuide, cinit.replaceableId,
                    cinit.cornEffectsScaling);
                if (respawn_.handle == actor->handle && respawn_.cornSeed)
                    em->SetFixedSeed(respawn_.cornSeed);
                if (cinit.hasSimAxes)
                    em->SetSimFrame(cinit.simAxes, cinit.simWorldScale > 0.0f ? cinit.simWorldScale
                                                   : actor->worldScale > 0.0f ? actor->worldScale
                                                                              : 1.0f);
                if (cinit.triggered)
                    em->SetTriggered(cinit.triggerFollows);
                if (cinit.replayWhenDone)
                    em->SetReplayWhenDone(true);
            }
            em->SetEmissionRateMultiplier(cinit.defaultEmissionRate);
            em->SetLifeSpanMultiplier(cinit.defaultLifeSpan);
            em->SetSpeedMultiplier(cinit.defaultSpeed);
            em->SetColor(cinit.defaultColor);
            em->SetReplaceableColor(teamRGBA);
            // A Mesh renderer's particles are models, minted in this scene.
            rs_.CornEffects().SetChildHandleAllocator([&scene = rs_.Scene()] { return scene.AllocActorId(); });
            rs_.CornEffects().AddCornEmitter(actor->handle, cinit.emitterId, std::move(em));
        }
    }

    // Same as the template-based path: Acquire+hold slots so the host
    // pump fetches + parses each child MDX up front and refs are
    // released when the actor dies.
    PreloadChildTemplates(*actor, data.pe1Configs, data.attachmentConfigs);

    return actor;
}

void ModelLoader::UploadStagedTextures(Actor& mi) {
    if (!mi.render.textures)
        mi.render.textures = rs_.Textures().CreateModelScope(&rs_.Assets());
    for (auto& [id, st] : mi.render.stagedTextures) {
        // File-backed textures: bind through an AssetManager slot. The
        // slot exists from the moment we Acquire — placeholder white
        // until the host fetches and Apply pushes the real bytes; the
        // ModelScope picks up the swap automatically via Get().
        if (!st.sharedKey.empty()) {
            // `#<id>` is ContentRef::Describe's form for an id-addressed ref,
            // which is how a chunked `.m2` names its textures. Everything else
            // is a path.
            const ContentRef ref = (st.sharedKey[0] == '#')
                                       ? ContentRef::FromFileId(static_cast<u32>(
                                             std::strtoul(st.sharedKey.c_str() + 1, nullptr, 10)))
                                       : ContentRef::FromPath(st.sharedKey);
            // Cube outranks linear: the only cube slot is the environment map,
            // which is colour, so the two never contend.
            const assets::AssetSubKind subKind = st.cubeMap      ? assets::kTextureCubeSubKind
                                                 : st.linearData ? assets::kTextureLinearSubKind
                                                                 : assets::kSoleSubKind;
            mi.render.textures->BindSlot(id, rs_.Assets().Acquire(AssetKind::Texture, subKind, ref), st.wrapFlags);
            continue;
        }
        // Synthetic (no path, just CPU-side pixels — e.g. the 4x4 white
        // the MDX adapter generates for textures with no file name).
        if (st.width <= 0 || st.height <= 0)
            continue;
        const gfx::Format texFormat =
            (st.format == gfx::Format::Unknown) ? gfx::Format::R8G8B8A8_UNORM : st.format;
        const gfx::TextureDesc desc{
            .width = st.width,
            .height = st.height,
            .mipLevels = (std::max)(1, st.mipLevels),
            .format = texFormat,
            .usage = gfx::TextureUsage::ShaderResource,
        };
        mi.render.textures->Upload(id, desc, st.pixels.data(), st.wrapFlags);
    }
    mi.render.stagedTextures.clear();
}

void ModelLoader::uploadTemplateGpu(ModelTemplate& tmpl) {
    if (tmpl.gpuUploaded)
        return;
    // Stash the device so ~ModelTemplate can auto-release the shared
    // GPU buffers when the last actor's sourceTemplate strong-ref
    // drops (templates live in the manager's weak cache now, so
    // there's no other strong owner to call ReleaseGPU explicitly).
    tmpl.gpuDevice = rs_.Pipeline().Gfx();
    tmpl.sharedGeosets.clear();
    tmpl.sharedGeosets.reserve(tmpl.meshes.size());

    std::unordered_map<i32, const SkinWeightData*> weightsByGeoset;
    weightsByGeoset.reserve(tmpl.skinWeights.size());
    for (const auto& sw : tmpl.skinWeights)
        weightsByGeoset[sw.geosetId] = &sw;

    for (const auto& mesh : tmpl.meshes) {
        ModelTemplate::SharedGeoset sg;
        sg.geosetId = mesh.geosetId;
        sg.materialId = mesh.materialId;
        sg.lod = mesh.lod;
        sg.vertexCount = (i32)mesh.positions.size();
        sg.indexCount = (i32)mesh.indices.size();
        sg.localCentroid =
            GeosetBoundsCenter(sg.vertexCount, [&](i32 i) { return mesh.positions[i]; });
        sg.overlaySource = MakeMeshOverlaySource(mesh);

        std::vector<Vertex> vertices(sg.vertexCount);
        for (i32 i = 0; i < sg.vertexCount; i++) {
            vertices[i].position = mesh.positions[i];
            vertices[i].normal =
                (i < (i32)mesh.normals.size()) ? mesh.normals[i] : Vector3f{0, 0, 1};
            vertices[i].uv = (i < (i32)mesh.uvs.size()) ? mesh.uvs[i] : Vector2f{0, 0};
            vertices[i].color = {1.0f, 1.0f, 1.0f, 1.0f};
        }
        sg.unskinnedVb = rs_.Pipeline().Gfx()->CreateBuffer(
            {
                .size = (u32)(sizeof(Vertex) * sg.vertexCount),
                .usage = gfx::BufferUsage::Vertex,
            },
            vertices.data());

        const bool hasUv1Data = (i32)mesh.uvs1.size() == sg.vertexCount && sg.vertexCount > 0;
        // Standalone TEXCOORD1 stream. Unconditional where the data exists,
        // unlike `unskinnedVb1` below: that one is an alternative slot-0 copy
        // for a layer whose coordId names set 1, while this one rides
        // alongside set 0 so `hd_ps` can read baked AO through the second
        // unwrap in the same draw.
        if (hasUv1Data) {
            sg.uv1Vb = rs_.Pipeline().Gfx()->CreateBuffer(
                {
                    .size = (u32)(sizeof(Vector2f) * sg.vertexCount),
                    .usage = gfx::BufferUsage::Vertex,
                },
                mesh.uvs1.data());
        }
        bool wantsUv1 = false;
        if (hasUv1Data && mesh.materialId >= 0) {
            for (const auto& mat : tmpl.materials) {
                if (mat.materialId != mesh.materialId)
                    continue;
                wantsUv1 = AnyLayerReadsUv1(mat.layers);
                break;
            }
        }
        if (wantsUv1) {
            const std::vector<Vertex> verticesUv1 = MakeUv1Vertices(vertices, mesh.uvs1);
            sg.unskinnedVb1 = rs_.Pipeline().Gfx()->CreateBuffer(
                {
                    .size = (u32)(sizeof(Vertex) * sg.vertexCount),
                    .usage = gfx::BufferUsage::Vertex,
                },
                verticesUv1.data());
        }

        sg.ib = rs_.Pipeline().Gfx()->CreateBuffer(
            {
                .size = (u32)(sizeof(u32) * sg.indexCount),
                .usage = gfx::BufferUsage::Index,
            },
            mesh.indices.data());

        if ((i32)mesh.tangents.size() == sg.vertexCount) {
            sg.tangentVb = rs_.Pipeline().Gfx()->CreateBuffer(
                {
                    .size = (u32)(sizeof(Vector4f) * sg.vertexCount),
                    .usage = gfx::BufferUsage::Vertex,
                },
                mesh.tangents.data());
        }

        auto wIt = weightsByGeoset.find(mesh.geosetId);
        if (wIt != weightsByGeoset.end() && (i32)wIt->second->influences.size() == sg.vertexCount) {
            const auto& sw = *wIt->second;
            std::vector<BoneVertex> bv(sg.vertexCount);
            for (i32 v = 0; v < sg.vertexCount; v++) {
                const auto& inf = sw.influences[v];
                i32 idxArr[4] = {inf.boneIdx[0], inf.boneIdx[1], inf.boneIdx[2], inf.boneIdx[3]};
                f32 wtArr[4] = {inf.weight[0], inf.weight[1], inf.weight[2], inf.weight[3]};
                bls::PackBoneVertex(bv[v], idxArr, wtArr);
            }
            sg.boneVb = rs_.Pipeline().Gfx()->CreateBuffer(
                {
                    .size = (u32)(sizeof(BoneVertex) * sg.vertexCount),
                    .usage = gfx::BufferUsage::Vertex,
                },
                bv.data());
        }

        tmpl.sharedGeosets.push_back(sg);
    }

    // Template-side textures used to be pre-bound here against the
    // legacy shared cache. With AssetManager, texture lifetimes are
    // entirely actor-owned (Actor.render.textures takes the slot ref).
    // Pre-binding on the template would just double-refcount the slot
    // for no benefit, so the loop is gone.
    tmpl.gpuUploaded = true;
}

void ModelLoader::UploadStagedGeosets(Actor& mi) {
    if (mi.sourceTemplate) {

        auto& tmpl = *mi.sourceTemplate;
        uploadTemplateGpu(tmpl);
        if (mi.render.gpuGeosets.empty()) {

            for (const auto& shared : tmpl.sharedGeosets) {
                GPUGeoset gg;
                gg.geosetId = shared.geosetId;
                gg.materialId = shared.materialId;
                gg.lod = shared.lod;
                gg.ib = shared.ib;
                gg.unskinnedVb = shared.unskinnedVb;
                gg.unskinnedVb1 = shared.unskinnedVb1;
                gg.tangentVb = shared.tangentVb;
                gg.uv1Vb = shared.uv1Vb;
                gg.boneVb = shared.boneVb;
                gg.indexCount = shared.indexCount;
                gg.vertexCount = shared.vertexCount;
                gg.localCentroid = shared.localCentroid;
                gg.overlaySource = shared.overlaySource;
                gg.hasSkinning = true;
                if (auto* t = Wc3TableFor(mi.render))
                    if (const auto* m = t->Material(shared.materialId))
                        gg.priorityPlane = m->cpu.priorityPlane;
                mi.render.gpuGeosets.push_back(gg);
            }
        } else {

            for (auto& gg : mi.render.gpuGeosets) {
                if (auto* t = Wc3TableFor(mi.render))
                    if (const auto* m = t->Material(gg.materialId))
                        gg.priorityPlane = m->cpu.priorityPlane;
            }
        }
        mi.render.stagedGeosets.clear();
    } else if (mi.render.sharedGeometry && mi.render.sharedGeometry->uploaded) {
        // Another actor of the source uploaded them: this one draws the same
        // buffers through its own surfaces.
        for (auto& [id, sg] : mi.render.stagedGeosets) {
            const auto it = mi.render.sharedGeometry->geosets.find(id);
            if (it == mi.render.sharedGeometry->geosets.end())
                continue;
            GPUGeoset gg = it->second;
            gg.materialId = sg.materialId;
            gg.lod = sg.lod;
            gg.surfaceBegin = sg.surfaceBegin;
            gg.surfaceCount = sg.surfaceCount;
            gg.priorityPlane = 0;
            if (auto* t = Wc3TableFor(mi.render))
                if (const auto* m = t->Material(sg.materialId))
                    gg.priorityPlane = m->cpu.priorityPlane;
            mi.render.gpuGeosets.push_back(gg);
        }
        mi.render.stagedGeosets.clear();
    } else {
        // The first of a shared spawn to upload stages its geometry now, from
        // the one Build() the share kept for it.
        if (mi.render.sharedGeometry && mi.render.sharedGeometry->data) {
            for (const MeshData& mesh : mi.render.sharedGeometry->data->meshes)
                if (auto it = mi.render.stagedGeosets.find(mesh.geosetId); it != mi.render.stagedGeosets.end())
                    StageMesh(it->second, mesh);
        }

        for (auto& [id, sg] : mi.render.stagedGeosets) {
            GPUGeoset gg;
            gg.geosetId = id;
            gg.materialId = sg.materialId;
            gg.lod = sg.lod;
            const bool baked = sg.baked.Valid();
            gg.indexCount = (i32)sg.indices.size();
            gg.vertexCount = baked ? sg.bakedVertexCount : (i32)sg.vertices.size();
            gg.localCentroid = sg.centroid;
            gg.overlaySource = std::move(sg.overlaySource);
            gg.surfaceBegin = sg.surfaceBegin;
            gg.surfaceCount = sg.surfaceCount;
            gg.hasSkinning = true;

            if (auto* t = Wc3TableFor(mi.render))
                if (const auto* m = t->Material(sg.materialId))
                    gg.priorityPlane = m->cpu.priorityPlane;

            const GeosetSkinInfo* skinInfo = mi.render.skinning.GetGeosetWeights(id);

            // Two shapes, one buffer. A baked blob goes up byte for byte and
            // brings its own stride and layout description; everything else
            // is WC3's interleaved Vertex at layout 0, exactly as before.
            if (baked) {
                gg.baseStride = sg.baked.stride;
                gg.layoutId = rs_.Pipeline().VertexLayouts().Intern(sg.baked.attributes);
                gg.unskinnedVb = rs_.Pipeline().Gfx()->CreateBuffer(
                    {
                        .size = (u32)sg.baked.data.size(),
                        .usage = gfx::BufferUsage::Vertex,
                    },
                    sg.baked.data.data());
                // The one place the upload bytes are still in hand. A deformed
                // geoset rewrites two of its attributes per frame and needs the
                // other four from somewhere, and reading them back off the GPU
                // is not somewhere.
                if (sg.deformable)
                    mi.render.deformStaging[id] = sg.baked.data;
            } else {
                gg.unskinnedVb = rs_.Pipeline().Gfx()->CreateBuffer(
                    {
                        .size = (u32)(sizeof(Vertex) * sg.vertices.size()),
                        .usage = gfx::BufferUsage::Vertex,
                    },
                    sg.vertices.data());
                // The editor's cloth deforms WC3 geosets too.
                if (sg.deformable) {
                    const auto* bytes = reinterpret_cast<const u8*>(sg.vertices.data());
                    mi.render.deformStaging[id].assign(bytes, bytes + sizeof(Vertex) * sg.vertices.size());
                }
            }

            gg.ib = rs_.Pipeline().Gfx()->CreateBuffer(
                {
                    .size = (u32)(sizeof(u32) * sg.indices.size()),
                    .usage = gfx::BufferUsage::Index,
                },
                sg.indices.data());

            if (sg.instances.Valid()) {
                gg.instanceStride = sg.instances.stride;
                gg.instanceCount = sg.instances.VertexCount();
                gg.instanceVb = rs_.Pipeline().Gfx()->CreateBuffer(
                    {
                        .size = (u32)sg.instances.data.size(),
                        .usage = gfx::BufferUsage::Vertex,
                    },
                    sg.instances.data.data());
            }

            if ((i32)sg.tangents.size() == gg.vertexCount) {
                gg.tangentVb = rs_.Pipeline().Gfx()->CreateBuffer(
                    {
                        .size = (u32)(sizeof(Vector4f) * sg.tangents.size()),
                        .usage = gfx::BufferUsage::Vertex,
                    },
                    sg.tangents.data());
            }

            if ((i32)sg.uv1.size() == gg.vertexCount && gg.vertexCount > 0) {
                gg.uv1Vb = rs_.Pipeline().Gfx()->CreateBuffer(
                    {
                        .size = (u32)(sizeof(Vector2f) * sg.uv1.size()),
                        .usage = gfx::BufferUsage::Vertex,
                    },
                    sg.uv1.data());

                // The slot-0 twin a layer with coordId 1 draws from (see
                // PickSlot0Vb). The template path builds it only for materials
                // that ask for set 1; staged geosets can meet their materials
                // later (a live host re-sends them on every edit), and the UV
                // workspace's second checker reads it whether or not a layer
                // names it yet (EDIT_MODE_UV_DESIGN.md §10.3), so build it
                // whenever a second unwrap exists. A baked blob brings its own
                // stride, so the interleaved copy has nothing to say about it.
                if (!baked) {
                    const std::vector<Vertex> verticesUv1 = MakeUv1Vertices(sg.vertices, sg.uv1);
                    gg.unskinnedVb1 = rs_.Pipeline().Gfx()->CreateBuffer(
                        {
                            .size = (u32)(sizeof(Vertex) * verticesUv1.size()),
                            .usage = gfx::BufferUsage::Vertex,
                        },
                        verticesUv1.data());
                }
            }

            if (skinInfo && (i32)skinInfo->vertices.size() == gg.vertexCount) {
                std::vector<BoneVertex> bv(gg.vertexCount);
                for (i32 v = 0; v < gg.vertexCount; v++) {
                    const auto& inf = skinInfo->vertices[v];
                    i32 idxArr[4] = {inf.boneIdx[0], inf.boneIdx[1], inf.boneIdx[2],
                                     inf.boneIdx[3]};
                    f32 wtArr[4] = {inf.weight[0], inf.weight[1], inf.weight[2], inf.weight[3]};
                    bls::PackBoneVertex(bv[v], idxArr, wtArr);
                }
                gg.boneVb = rs_.Pipeline().Gfx()->CreateBuffer(
                    {
                        .size = (u32)(sizeof(BoneVertex) * gg.vertexCount),
                        .usage = gfx::BufferUsage::Vertex,
                    },
                    bv.data());
            }

            mi.render.gpuGeosets.push_back(gg);
        }
        mi.render.stagedGeosets.clear();
        if (auto& shared = mi.render.sharedGeometry) {
            for (const GPUGeoset& g : mi.render.gpuGeosets)
                shared->geosets[g.geosetId] = g;
            shared->uploaded = true;
            shared->data.reset();
        }
    }

    // Warcraft III's `HasLODs`: the levels are a ladder the draw switches along
    // only when 1, 2 and 3 each hold as many geosets as level 0. The game draws
    // any other model at level 0 from every distance, so a file with levels for
    // some of its geosets alone still shows the rest. A `.wem` spawn's geosets
    // carry the document's own levels, which are only ever 0 and `wem::kAllLods`.
    static_assert(kGeosetAllLods == ::whiteout::models::wem::kAllLods);
    u32 perLevel[4] = {};
    for (const auto& g : mi.render.gpuGeosets) {
        if (g.lod < 4)
            ++perLevel[g.lod];
    }
    mi.render.hasLods = !mi.render.gpuGeosets.empty() && perLevel[1] == perLevel[0] &&
                        perLevel[2] == perLevel[0] && perLevel[3] == perLevel[0];
    // A host can hide geosets by id before they are uploaded.
    mi.render.ApplyViewHidden();
}

void ModelLoader::CreateNodePalette(Actor& mi) {
    auto& skinning = mi.render.skinning;

    // A geoset is skinned when there is something to read weights *from*.
    // Historically that was always the separate `BoneVertex` stream, so its
    // presence doubled as the test. That stops being true once a format ships
    // its weights inside the interleaved buffer — `.m3` does, and building a
    // second stream to carry the same numbers is exactly what its adapter
    // avoids — so the question is asked directly instead.
    const auto& layouts = rs_.Pipeline().VertexLayouts();
    auto skinnable = [&](const GPUGeoset& geo) {
        if (geo.boneVb != gfx::BufferHandle::Invalid)
            return true;
        return geo.layoutId != core::VertexLayoutCache::kWc3Interleaved &&
               layouts.Has(geo.layoutId, core::VertexSemantic::BoneWeights) &&
               layouts.Has(geo.layoutId, core::VertexSemantic::BoneIndices);
    };

    if (skinning.UsesPerActorPalette()) {
        // Path A: a single CB per actor, shared across every geoset.
        // The CB is sized to the full kMaxBones-slot shader struct so
        // descriptor-binding range checks (Vulkan) don't trip on a
        // smaller buffer — we just never write or read past the
        // actor's actorPaletteSize. The per-geoset slots stay Invalid
        // and `geo.hasSkinning` is still set so the draw path knows
        // skinning is active.
        if (skinning.ActorPaletteCb() == gfx::BufferHandle::Invalid &&
            skinning.ActorPaletteSize() > 0) {
            // Per-actor CB: mapped exactly once per frame per actor in
            // UpdateAnimation. The ring only needs enough slots to
            // cover the in-flight frames (one slot per concurrent
            // frame). Setting a small hint here is essential — every
            // actor instantiates its own CB, so scaling slots with the
            // global default would blow per-actor memory by hundreds of
            // megabytes on PE1-heavy scenes.
            //
            // Initial data is an identity palette so the very first
            // frame's draw — which happens before UpdateAnimation has
            // populated real matrices — reads bind-pose transforms
            // instead of zero matrices (which collapse every skinned
            // vertex to the origin).
            bls::BonePaletteCb identity{};
            for (i32 i = 0; i < bls::kMaxBones; ++i)
                bls::PackBone(identity.bones[i], Matrix44f::identity());
            gfx::BufferHandle cb = rs_.Pipeline().Gfx()->CreateBuffer(
                {
                    .size = sizeof(bls::BonePaletteCb),
                    .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
                    .ringSlotsHint = 4,
                },
                &identity);
            skinning.SetActorPaletteCb(cb);
        }
        for (auto& geo : mi.render.gpuGeosets) {
            if (!skinnable(geo))
                continue;
            geo.hasSkinning = true;
            // geo.bonePaletteCb stays Invalid; draw path falls back to
            // skinning.ActorPaletteCb() — see render_pipeline.cpp.
        }
        return;
    }

    // Path B (fallback): one CB per geoset, unchanged from the
    // pre-Path-A behavior. Used when the actor's palette size would
    // exceed kActorPaletteCap (rare — typically very large WoW rigs).
    // Like the Path A per-actor CB, each per-geoset CB is mapped
    // exactly once per frame, so we only need kFramesInFlight slots.
    bls::BonePaletteCb identity{};
    for (i32 i = 0; i < bls::kMaxBones; ++i)
        bls::PackBone(identity.bones[i], Matrix44f::identity());
    std::unordered_map<i32, i32> bufferBases;
    i32 bufferBones = 0;
    for (auto& geo : mi.render.gpuGeosets) {
        if (!skinnable(geo))
            continue;
        const i32 paletteSize = std::min(skinning.GeosetPaletteSize(geo.geosetId), bls::kMaxBones);
        if (paletteSize > 0 && !bufferBases.contains(geo.geosetId)) {
            bufferBases.emplace(geo.geosetId, bufferBones);
            bufferBones += paletteSize;
        }
        if (geo.bonePaletteCb != gfx::BufferHandle::Invalid)
            continue;
        if (paletteSize <= 0)
            continue;
        geo.bonePaletteCb = rs_.Pipeline().Gfx()->CreateBuffer(
            {
                .size = sizeof(bls::BonePaletteCb),
                .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
                .ringSlotsHint = 4,
            },
            &identity);
        geo.hasSkinning = true;
    }

    // The HD programs' structured-buffer palette (SkinningSystem::BoneBuffer),
    // identity until the first UpdateAnimation like the CBs above.
    if (skinning.BoneBuffer() == gfx::BufferHandle::Invalid && bufferBones > 0) {
        std::vector<bls::ShaderBone> bones(static_cast<usize>(bufferBones));
        for (auto& b : bones)
            bls::PackBone(b, Matrix44f::identity());
        const gfx::BufferHandle sb = rs_.Pipeline().Gfx()->CreateBuffer(
            {
                .size = static_cast<u64>(bones.size()) * sizeof(bls::ShaderBone),
                .elementStride = sizeof(bls::ShaderBone),
                .usage = gfx::BufferUsage::ShaderResource | gfx::BufferUsage::CpuWritable,
                .ringSlotsHint = 4,
            },
            bones.data());
        skinning.SetBoneBuffer(sb, std::move(bufferBases));
    }
}

void ModelLoader::CommitPendingUploads() {
    // Actors flagged by RequestClearAll(), reaped only after the new ones have
    // uploaded: a texture both name is then acquired before it is released,
    // so it never reaches zero references and is not read and decoded again
    // (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.4). Handles first, to avoid
    // mutating the actor map while iterating.
    std::vector<u32> toReap;
    for (auto& [h, mi] : rs_.Scene().Actors().All())
        if (mi->render.stagedClear)
            toReap.push_back(h);

    for (auto& [h, miPtr] : rs_.Scene().Actors().All()) {
        auto* mi = miPtr.get();
        if (mi->render.stagedClear || (!mi->render.stagedDirty && !mi->render.skinDirty))
            continue;

        if (mi->render.stagedDirty) {
            UploadStagedTextures(*mi);

            // Rebuild the actor's table in place. UpdateMaterials (public
            // API, called by the Max plugin's RefreshMaterials) lands here too,
            // which is why its signature survives: MaterialData is unchanged,
            // only its owner moved.
            // Skipped for an actor whose table belongs to another product: its
            // surfaces were built at spawn and there are no MaterialData to
            // drain into a WC3 table that does not exist.
            if (auto* table = Wc3TableFor(mi->render)) {
                auto& mats = table->Materials();
                for (auto& [id, sm] : mi->render.stagedMaterials) {
                    if ((i32)mats.size() <= id)
                        mats.resize(id + 1);
                    mats[id].cpu = sm;
                }
                mi->render.surfaces.resize(mats.size());
            }
            mi->render.stagedMaterials.clear();

            UploadStagedGeosets(*mi);
            mi->render.stagedDirty = false;
        }

        if (mi->render.skinDirty) {
            CreateNodePalette(*mi);
            mi->render.skinDirty = false;
            // A tick that posed it before now had no buffer to write: this
            // frame's upload is still owed (RenderPipeline::RenderViewport).
            mi->paletteFresh = false;
        }
    }
    for (u32 h : toReap)
        DestroyActor(h);
}

} // namespace whiteout::flakes::renderer::model
