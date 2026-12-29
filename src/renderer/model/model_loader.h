#pragma once

// ============================================================================
// ModelLoader — model creation / staging / GPU-upload orchestration.
//
// Public spawn primitives are additive: each call appends one Actor to the
// scene without touching what's already there. Hosts compose multi-unit
// scenes by calling SpawnUnit / SpawnUnitFromSource / SpawnChild repeatedly
// and tracking actor pointers themselves. Use RequestClearAll() to reset
// (asynchronous — the actors get reaped on the next CommitPendingUploads /
// RenderFrame so GPU resource teardown happens on the render thread).
// ============================================================================

#include "types.h" // Matrix44f
#include "io/install_ref.h"
#include "io/wem/wem_profiles.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/model_source.h"
#include "whiteout/flakes/model_types.h"
#include "whiteout/flakes/types.h"

// The profile axis, for the two WEM entry points below. A small header — an
// enum, a descriptor struct and a registry lookup — and the alternative is a
// host naming a profile by integer.
#include <whiteout/models/wem/profile.h>
#if WDX_ENABLE_M2
#include "io/wow/bone_wind_table.h"
#include "io/wow/animation_data_table.h"
#include "io/wow/light_tables.h"
#include "io/wow/wind_settings_table.h"
#endif
#if WDX_ENABLE_D3
#include "io/d3/d3_item_registry.h"
#include "io/d3/d3_sno_cache.h"
// Included rather than forward-declared: the accessor hands out a reference and callers reach through it.
#include "renderer/profiles/diablo3/d3_character_appearance.h"
#endif

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
class FrameTicker;
} // namespace whiteout::flakes::renderer
namespace whiteout::flakes::renderer::effects {
class SpnSpawner;
}
namespace whiteout::flakes::renderer::core {
struct ParticleBehavior;
}
namespace whiteout::flakes::renderer::particle {
struct EmitterDesc;
class Emitter2;
} // namespace whiteout::flakes::renderer::particle
namespace whiteout::sno::d4 {
class Game;
} // namespace whiteout::sno::d4
namespace whiteout::flakes::io {
class IContentProvider;
namespace wow {
class PlaceNames;
}
class M2ModelAdapter;
class M3ModelAdapter;
class WmoModelAdapter;
class D3ModelAdapter;
class D2rAssetCache;
class D2rModelAdapter;
struct D2rOutfit;
class D4AssetCache;
class D4Weathers;
class OwAssetCache;
class OwModelAdapter;
class D4ModelAdapter;
struct D4PlayerDesc;
struct WemDocument;
struct WemSourceResult;
} // namespace whiteout::flakes::io
namespace whiteout::flakes::io {
struct M2ComposedTexture;
namespace wow {
struct WornModel;
}
} // namespace whiteout::flakes::io
namespace whiteout::flakes::renderer::profiles::wow {
class WowCharacterAppearance;
class WowReplaceableTextures;
struct CharacterDress;
} // namespace whiteout::flakes::renderer::profiles::wow
namespace whiteout::flakes::renderer::profiles::sc2_heroes {
class Sc2LightRigs;
class Sc2ModelCatalog;
} // namespace whiteout::flakes::renderer::profiles::sc2_heroes
namespace whiteout::flakes::renderer::profiles::diablo2r {
class D2rUnitAppearance;
}
namespace whiteout::flakes::renderer::profiles::diablo4 {
struct D4WeatherLight;
}

namespace whiteout::flakes::renderer::animation {
struct SkinningData;
}
namespace whiteout::flakes::renderer::assets {
class AssetPreload;
}

namespace whiteout::flakes::renderer::model {

struct Actor;
struct D2rRestyle; // d2r_restyle.h
struct D4Restyle; // d4_restyle.h
struct WowRestyle; // wow_restyle.h
struct WowWornModel;
struct WowWornRead;
struct ModelTemplate;
struct SharedGeometry;
enum class ActorRole : u8;

class ModelLoader {
public:
    explicit ModelLoader(RenderService& rs);
    ~ModelLoader();

    // Spawn one top-level Unit actor from a model reference. Additive — does
    // not clear or touch any other actor. Returns the new Actor* (caller owns
    // the pointer's lifetime via DestroyActor / Clear). The actor's role
    // defaults to ActorRole::Unit; the caller mutates fields like teamColor,
    // playbackSpeed, and animation.SetActiveSequenceIndex on the returned
    // pointer to compose the scene.
    //
    // Dispatches on the *content*, not the name: an `.m2` or `.m3` (by path or
    // by fileDataID) goes through TrySpawnForeign below, and everything else
    // takes the MDX path route. A fileDataID has no extension to branch on,
    // which is why detection is by chunk magic.
    //
    // An id-addressed ref that is neither still returns null:
    // ModelTemplateManager keys its cache on a string and picks MDX vs MDL by
    // extension, so it cannot look one up. Generalising that cache is only
    // worth doing when a second path-addressed format needs it.
    //
    // @p d4Outfit is what a Diablo IV player, mount or NPC wears (null: bare),
    // and @p d4RestOnly reads its rest animation alone, for a picture
    // (D4ModelAdapter::Load); no other model reads either.
    Actor* SpawnUnit(const ContentRef& ref, const Matrix44f& initialTm = Matrix44f::identity(),
                     const io::D4PlayerDesc* d4Outfit = nullptr, bool d4RestOnly = false);

    // Path convenience. Every host reaches this one — a viewer, a plugin and
    // a thumbnail grid all name models by path and always will.
    Actor* SpawnUnit(const std::string& mdxPath,
                     const Matrix44f& initialTm = Matrix44f::identity(),
                     const io::D4PlayerDesc* d4Outfit = nullptr, bool d4RestOnly = false) {
        return SpawnUnit(ContentRef::FromPath(mdxPath), initialTm, d4Outfit, d4RestOnly);
    }

    // Spawn one top-level actor from a live model source (e.g. Max plugin's
    // adapter). Same shape as SpawnUnit; the role defaults to Unit. The Max
    // plugin sets `actor->role = ActorRole::External` after the call so the
    // FrameTicker skips its own evaluation pass.
    // `forceHandle` mirrors SpawnChild's: the particle service mints a handle
    // before the actor exists, and a model particle's `.m2` arrives as a source
    // rather than a template, so this route needs the same door.
    Actor* SpawnUnitFromSource(std::shared_ptr<IModelSource> source,
                               const Matrix44f& initialTm = Matrix44f::identity(),
                               u32 forceHandle = 0);

    // Non-MDX route: reads @p ref once, sniffs the magic, and spawns through
    // SpawnUnitFromSource when it recognises `.wem`, `.m2` or `.m3`. Null for
    // anything else — including every MDX — so SpawnUnit falls through to the
    // path route untouched.
    //
    // WEM is tested first and unconditionally: it is not one of the three
    // formats but a container that becomes one, and its module is in
    // whiteout_lib whatever this build enables. It opens at the document's own
    // default profile, since nothing here can ask.
    Actor* TrySpawnForeign(const ContentRef& ref,
                           const Matrix44f& initialTm = Matrix44f::identity(),
                           const io::D4PlayerDesc* d4Outfit = nullptr, bool d4RestOnly = false);

    // Points the scene at @p product's profile and storage, as recognising one
    // of its files does, before anything of it is parsed. @p what names the
    // file in the log line a switch away from another game prints.
    void SettleForeignProduct(ProductId product, const std::string& what);

    // Spawn one top-level actor from a `.wem`, as @p profile.
    //
    // The profile is an INPUT because a document can carry a material set per
    // profile over one geometry, so "open this file" has as many answers as it
    // has profiles (WEM_INTEGRATION_DESIGN.md §3). `ProfileId::Count` means
    // "decide" — `io::DefaultWemProfile`'s answer — which is what the paths
    // with no user in front of them use: the CLI, a drop on the window, and
    // TrySpawnForeign's own WEM arm.
    //
    // Sets the scene's product from the profile before anything is staged: the
    // product selects the storage every texture reference resolves against, so
    // a WoW model opened into a Warcraft III scene loses every texture.
    Actor* SpawnWem(
        const ContentRef& ref,
        ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Count,
        const Matrix44f& initialTm = Matrix44f::identity());

    // The same, for a document a host has already parsed — which every host
    // with a profile dialog has, because it had to read the file to know what
    // to offer. Re-reading and re-parsing to spawn would do that work twice.
    // `oneSet` is `io::WemStagingOptions::oneSet`: Edit Mode's spawn draws
    // every mesh of its buffer, and passes false.
    Actor* SpawnWemDocument(
        const io::WemDocument& document,
        ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Count,
        const Matrix44f& initialTm = Matrix44f::identity(), const io::WemMdxOptions& mdx = {},
        bool oneSet = true);

    // SpawnWemDocument in its three steps, for a host that converts off the
    // frame (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.7). The first settles the
    // scene for @p document as @p profile (product, mode, art tier) and
    // returns the profile chosen; `io::BuildWemSource` is the second, with
    // the scene's provider and no D3 cache; the third spawns what it built.
    // Only the second may run on another thread, and only for a document
    // that reads nothing through the provider as it converts.
    ::whiteout::models::wem::ProfileId SettleWemProfile(const io::WemDocument& document,
                                                        ::whiteout::models::wem::ProfileId profile);
    Actor* SpawnWemSource(const io::WemDocument& document, const io::WemSourceResult& built,
                          const Matrix44f& initialTm = Matrix44f::identity());

    /// @brief SpawnWemDocument again, under actor @p handle's own handle.
    ///
    /// With @p keepEffects, every particle, ribbon and PopcornFX emitter whose
    /// id the new document still has keeps its object across the respawn —
    /// pool, RNG position, carry, pending squirt, edges, runtime — and takes
    /// the new desc, so an edit reaches a running effect without restarting
    /// it. A PopcornFX emitter is kept only when its effect, replaceable id,
    /// guide and scaling flag are unchanged. Without it, the respawn is a
    /// restart: the same handle seeds the same particles. @p cornSeed fixes
    /// the PopcornFX seed of every emitter made new.
    ///
    /// The old actor is destroyed first (everything it owns is released), so
    /// the new one starts at its playhead's beginning: restoring it is the
    /// caller's. Null when the spawn fails; the old actor is gone either way.
    Actor* RespawnWemDocument(u32 handle, const io::WemDocument& document,
                              ::whiteout::models::wem::ProfileId profile, const Matrix44f& initialTm,
                              const io::WemMdxOptions& mdx, bool oneSet, bool keepEffects,
                              std::optional<u32> cornSeed = std::nullopt);

    // Schedule every actor in the scene for destruction at the next
    // CommitPendingUploads() pass (which runs at the start of RenderFrame).
    // Asynchronous: hosts iterating Actors() between this call and the next
    // RenderFrame will still see the old actors.
    void RequestClearAll();
    void UpdateMaterials(u32 handle, const std::vector<MaterialData>& mats,
                         const std::vector<TextureData>& texs);
    void CommitPendingUploads();

    // Spawn a child of `parent` with the given role and template. Allocates
    // a fresh handle unless `forceHandle != 0` (PE1's sim pre-allocates
    // handles for its own particle tracking). The returned actor is staged,
    // inserted into the scene, and linked into `parent.children`. Caller
    // performs role-specific post-tweaks (sequence index, birth time).
    Actor* SpawnChild(Actor& parent, ActorRole role, std::shared_ptr<ModelTemplate> tmpl,
                      const Matrix44f& initialTm = Matrix44f::identity(), u32 forceHandle = 0);

    // The same, for a child that arrives as a live IModelSource rather than a
    // ModelTemplate. Attachments, PE1 and SPN all name their children by path
    // and resolve a template; an `.m2` has no template to resolve — the format
    // is parsed straight into an adapter — so it links a SpawnUnitFromSource
    // actor into the tree instead of staging one.
    /// Hang @p source on @p parent's attachment with id @p attachmentId, the
    /// way the game hangs an item on an `.m2` attachment, or at its origin.
    /// Null when the parent has no such attachment or the spawn fails. @p pose
    /// goes between it and the place; @p mirrored says that it turns the
    /// model's winding round.
    Actor* AttachChild(Actor& parent, std::optional<i32> attachmentId, std::shared_ptr<IModelSource> source,
                       const Matrix44f& pose = Matrix44f::identity(), bool mirrored = false);
    Actor* SpawnChildFromSource(Actor& parent, ActorRole role, std::shared_ptr<IModelSource> source,
                                u32 forceHandle = 0);

    // What every actor SpawnSharedChild makes from one source shares: the
    // source's one Build(), its skinning tables, and the geometry the first
    // upload makes. The spawning loop holds it; the actors keep the geometry.
    struct SharedSpawn {
        std::shared_ptr<const ModelData> data;
        std::shared_ptr<SharedGeometry> geometry;
        std::shared_ptr<animation::SkinningData> skinning;
    };
    // SpawnChildFromSource for many copies of one model (a WMO's doodads):
    // built once, staged without its vertices, and each geoset uploaded once
    // for all of them.
    Actor* SpawnSharedChild(Actor& parent, ActorRole role, const std::shared_ptr<IModelSource>& source,
                            SharedSpawn& shared);

    // One M2 model particle's geometry model, spawned as a PE1-role child of
    // @p owner. @p key is `EmitterDesc::ChildModelPath()` — a path, or `#<id>`
    // when GPID named the model by fileDataID, which every shipped record does.
    //
    // Not routed through the child-TEMPLATE pipeline the MDX side uses: that
    // cache is keyed on a path and always builds an MdxModelAdapter (see the
    // child-model builder in RenderService, where generalising it is P9's job).
    // The `.m2` is instead parsed once per unique key and shared by every
    // particle naming it — `M2ModelAdapter::Evaluate` is const, and its one
    // mutation (a lazily parsed sequence's keys) is idempotent.
    Actor* SpawnModelParticle(Actor& owner, const std::string& key, const Matrix44f& initialTm,
                              u32 forceHandle);

    // A StarCraft II event's model (`Evt_Splat`, `Evt_Spawn`): @p path's `.m3`
    // as an SPN child of @p owner, parsed once and shared as a model particle's
    // is, with its model space at @p world. Null for one that cannot be read.
    Actor* SpawnSc2EventModel(Actor& owner, const std::string& path, const Matrix44f& world);

    // Recursively destroy an actor: tears down its children first, releases
    // GPU resources, unregisters from replaceables, removes from the scene
    // actor map, and clears the particle service. Also removes the handle
    // from the parent's `children` list and decrements the PE1 instance
    // counter if role == PE1.
    void DestroyActor(u32 handle);

#if WDX_ENABLE_M2
    // What fills a World of Warcraft model's replaceable texture slots. Lives
    // here because the spawn path is its only caller: an `.m2` actor is built
    // from a freshly parsed model every time, so the slots are resolved per
    // spawn rather than cached on a template. Hosts reach it to offer a skin
    // picker (see WowReplaceableTextures::SetVariation). It answers for the
    // active scene's install, as WowCharacters does.
    profiles::wow::WowReplaceableTextures& WowReplaceables();

    // The other half of the same idea, for the models the client dresses
    // rather than skins: geoset selection and the composited body texture.
    // Same lifetime and the same reason for living here.
    profiles::wow::WowCharacterAppearance& WowCharacters();
    /// `BoneWindModifiers` and `WindSettings`, read through the WoW storage the
    /// first time a bone-wind model loads (or a host asks).
    io::wow::BoneWindTable& WowBoneWind();
    io::wow::WindSettingsTable& WowWindSettings();
    /// Light, LightParams and LightData: the zone light every `.m2` is lit by.
    io::wow::LightTables& WowLightTables();
    /// What the game calls the places that light is picked at; read when a host asks.
    io::wow::PlaceNames& WowPlaceNames();
    /// `AnimationData`, for the unit path's forced ground alignment; read the
    /// first time an `.m2` loads through a provider.
    io::wow::AnimationDataTable& WowAnimationData();

    // Re-dress an already-spawned `.m2` in place, at once: runs the same two
    // passes the spawn does against the actor's own adapter, re-stages its
    // textures and changes the models it wears.
    //
    // Nothing else about the actor moves — same handle, same sequence, same
    // cursor — so a host can step "Hair Style" without the document reloading
    // underneath the camera. That only works because geoset visibility became
    // frame state (`FrameState::geosetHidden`) and the composited sheets are
    // scope-owned textures the staging path replaces where they stand; neither
    // touches the geometry, which is the same either way.
    //
    // False when the handle is dead or the actor was not spawned from an `.m2`,
    // which is a caller's cue to fall back to a reload.
    bool RestyleWowModel(u32 actorHandle, const ContentRef& ref);

    /// @brief Read what character @p handle, spawned from @p ref, is in
    ///        @p dress, with the models and textures it lacks, and show nothing
    ///        of it yet. Null for any other actor.
    std::unique_ptr<WowRestyle> PrepareWowRestyle(u32 handle, const ContentRef& ref,
                                                  const profiles::wow::CharacterDress& dress);
    /// @brief Whether every texture of @p next arrived, or cannot be read.
    bool WowRestyleReady(const WowRestyle& next) const;
    /// @brief Put @p next on the actor where it stands. False when it is gone.
    bool ApplyWowRestyle(u32 handle, WowRestyle& next);
    /// @brief The models character @p handle has on now, the body's own second
    ///        ones among them.
    std::vector<WowWornModel> WowWornModels(u32 handle) const;

    /// @brief World map object @p actorHandle's doodad sets besides set 0,
    ///        which is always on. Empty for a dead handle or another format.
    std::vector<u16> WmoDoodadSets(u32 actorHandle);
    /// @brief The names of world map object @p actorHandle's doodad sets, MODS
    ///        order, set 0 first. Empty for a dead handle or another format.
    std::vector<std::string> WmoDoodadSetNames(u32 actorHandle);
    /// @brief Turn @p actorHandle's doodad sets to @p sets, set 0 staying on:
    ///        the ambient its interior batches read (MAVG picks by set) is
    ///        rebuilt and the doodads respawned. False when the handle is
    ///        dead or not a `.wmo`.
    bool SetWmoDoodadSets(u32 actorHandle, std::vector<u16> sets);
#endif

#if WDX_ENABLE_M3
    // What names a StarCraft II / Heroes model's external animation files. The
    // same idea as WowReplaceables one format over: an `.m3` carries no path to
    // its `.m3a`, so the answer comes from the game's own catalog and not from
    // the model. Lives here because the spawn path is its only caller.
    //
    // Hosts reach it to prewarm it off the draw thread (the catalog is ~5,700
    // GameData files) and to report what a model was given.
    profiles::sc2_heroes::Sc2ModelCatalog& Sc2Catalog();

    // The light rigs of the install the last `.m3` was read from (the game's
    // lightdata.xml), which M3StandardShading lights with and the SC2 tonemap
    // exposes with. Here for the catalog's reason: the spawn path is what
    // knows the provider.
    profiles::sc2_heroes::Sc2LightRigs& Sc2LightRigs();
#endif

#if WDX_ENABLE_D3
    // Every parsed Diablo III SNO asset, shared across actors. Lives here for
    // the same reason WowReplaceables does — the spawn path is its only caller
    // — and lazily created, because a session that never opens a `.acr` should
    // not pay for the map.
    //
    // 19,154 actors reference 8,550 distinct appearances and the most-shared is
    // named by 594 of them, so this is what stops one 4.5 MB `.app` being read
    // and parsed 594 times. See D3SnoCache for the four decisions behind it.
    io::D3SnoCache& D3Cache();
    /// @brief The weathers of the active scene's Diablo III install by file
    ///        name, sorted (RenderSettings::SetD3Weather takes one).
    const std::vector<std::string>& D3WeatherNames();

    // Drawable templates, keyed on `(appearanceSno, lookIndex)` and NOT on the
    // `.acr`. An actor contributes nothing to a drawable beyond those two
    // numbers plus its AnimSet, which rides the actor rather than the template
    // — so keying on the file that was asked for would build 594 separate
    // ModelTemplates off one correctly-shared parse.
    /// @brief Get-or-insert: returns the drawable already built for @p fresh's
    ///        `(appearanceSno, lookIndex)`, or records and returns @p fresh.
    std::shared_ptr<io::D3ModelAdapter> D3Drawable(
        const std::shared_ptr<io::D3ModelAdapter>& fresh);

    // What a player character is wearing. WowCharacters()' sibling and lazily
    // created for the same reason.
    profiles::diablo3::D3CharacterAppearance& D3Characters();

    // The item registry the dressing room equips from: the GameBalance Items
    // tables plus a per-item classification read off each item's Actor.
    // Built lazily on first ask, against the active provider.
    io::D3ItemRegistry& D3Items();

    /// @brief Make @p actorHandle's equipment children match its outfit:
    ///        spawn what is newly equipped, despawn what left, and MOVE a
    ///        child whose hardpoint changed (the sheathe toggle) rather than
    ///        respawning it. Runs inside RestyleD3Model, so every outfit
    ///        change syncs; callable on its own for a sheathe-only change.
    void SyncD3Equipment(u32 actorHandle);

    /// @brief The Diablo III adapter @p actorHandle draws through, or null.
    ///
    /// The outfit is addressed by the *appearance*, not by the file that was
    /// asked for, so a host that wants to dress what it is looking at needs the
    /// adapter rather than a path — see D3CharacterAppearance's keying note.
    std::shared_ptr<io::D3ModelAdapter> D3AdapterOf(u32 actorHandle);

    /// @brief Collapse @p actorHandle's Diablo III rig, or release it; this
    ///        actor alone, though its adapter is every actor's of its look.
    ///        Does nothing without a rig or with physics compiled out.
    void SetD3Ragdoll(u32 actorHandle, bool on);
    bool D3Ragdoll(u32 actorHandle) const;

    /// @brief Re-dress @p actorHandle in place after a wardrobe change.
    ///
    /// Returns false when the actor is gone or is not a D3 character, which is
    /// the host's cue to fall back to a reload. Nothing about a restyle needs
    /// one: which geosets draw is frame state, and the materials are a surface
    /// table rebuild plus a re-stage — the same shape as RestyleWowModel, for
    /// the same reason (the document's pose and the camera's framing are not a
    /// function of what the character is wearing).
    bool RestyleD3Model(u32 actorHandle);
    /// A model an outfit hung on @ref D3WornModels's actor.
    struct D3WornModel {
        i32 visualSlot = 0;    ///< native::EVisualSlot
        std::string hardpoint; ///< Of the wearer's
        u32 actor = 0;         ///< Its handle
    };
    /// @brief The helm, shoulders and weapons @p actorHandle wears now.
    std::vector<D3WornModel> D3WornModels(u32 actorHandle) const;
    /// @brief Hold its weapons another way (`D3ModelAdapter::SetWeaponClass`):
    ///        the tag it plays goes on, with the new class's clip. False when
    ///        it already does, or is no D3 actor.
    bool SetD3WeaponClass(u32 actorHandle, i32 weaponClass);

    /// @brief The `.acr` @p snoActor, spawned as a child of @p parent riding
    ///        one of its bones.
    ///
    /// A group 1 TriggerEvent payload: another whole model with its own
    /// Appearance and AnimSet. Null when the actor does not resolve or the
    /// tree is already @ref kMaxD3AttachDepth deep. See
    /// `io/d3/d3_effect_resolver.h` and `renderer/effects/d3_attachment_pool.h`.
    /// @brief One child of a `.prt` whose particles ARE models — eSystemType
    ///        1, 3 and 4, 4,795 of the 21,593 shipped files.
    ///
    /// Unlike @ref SpawnD3ChildActor this does not ride a bone: the engine
    /// spawns a free ACD at a world transform and never pushes another one to
    /// it, so the transform the emitter reported is the whole placement.
    Actor* SpawnD3ParticleActor(Actor& owner, i32 snoActor, const Matrix44f& initialTm,
                                u32 forceHandle);

    /// @p detached places the child at the hardpoint once and leaves it there
    ///  (trigger type 25) instead of riding the bone. It plays animation tag
    ///  @p animTag, the event's, where its set maps one. @p own gives it a
    ///  drawable no other actor shares: a worn item, dyed for its wearer.
    Actor* SpawnD3ChildActor(Actor& parent, i32 snoActor, i32 bone, const Matrix44f& offset,
                             bool detached = false, f32 scale = 1.0f, i32 animTag = 0x11000,
                             bool own = false);
    /// io::d3::D3ActorExpiryFade for @p snoActor.
    f32 D3ActorFadeSeconds(i32 snoActor);

    /// @brief A system one of a Diablo III system's own events spawned
    ///        (`particle::ChildModelEvent::Route::D3System`): an emitter under
    ///        @p owner, held where the event put it. Refused at the child
    ///        `.prt`'s `nMaxInstances` and at the world's live-system cap.
    bool SpawnD3SubSystem(Actor& owner, i32 snoParticle, u32 handle, const Matrix44f& at,
                          f32 driverT);
    /// Where its owner is this tick, while it follows one.
    void PlaceD3SubSystem(u32 handle, const Matrix44f& at);
    /// A stop: 7 removes it now, 26 and 1 wind it down.
    void StopD3SubSystem(u32 handle, i32 stopType);
    /// Drop the systems that have finished, or whose actor is gone.
    void ReapD3SubSystems();
    /// @brief Build, and bind the textures of, every system @p desc's events can
    ///        spawn under @p owner, ahead of the first: so a spawn reuses what
    ///        is already resident instead of asking for assets mid-frame.
    void WarmD3SubSystems(Actor& owner, const void* desc, i32 depth = 0);

    /// @brief Everything a Diablo III actor needs after its Actor exists: the
    ///        surface table, the effects its spawn message starts, and the
    ///        keyframed-attachment pool.
    ///
    /// Shared by the top-level load and by @ref SpawnD3ChildActor, because a
    /// child `.acr` is an actor like any other and has its own effects.
    void SetupD3Actor(Actor& actor, const std::shared_ptr<io::D3ModelAdapter>& d3);
#endif
#if WDX_ENABLE_D2R
    // Every parsed Diablo II Resurrected file, shared across actors: a unit
    // draws parts out of other units' folders and every part reads one
    // skeleton (D2R_MODELS_PLAN.md §3).
    io::D2rAssetCache& D2rCache();

    // What each Diablo II Resurrected unit wears, by unit file. A caller
    // reaching through it includes d2r_unit_appearance.h.
    profiles::diablo2r::D2rUnitAppearance& D2rUnits();

    /// @brief The Diablo II Resurrected adapter @p actorHandle draws through, or null.
    std::shared_ptr<io::D2rModelAdapter> D2rAdapterOf(u32 actorHandle);

    /// @brief Show what @p actorHandle's unit now wears and plays, in place
    ///        (a new clip list rebinds its driver). False when the actor is
    ///        gone, is not a unit, or carries other player items than its
    ///        unit's choices name: the host's cue to reload.
    bool RestyleD2rUnit(u32 actorHandle);

    /// @brief Player @p handle dressed in @p outfit, read but not shown, as
    ///        PrepareD4Restyle does it: an assembly for other items, else only
    ///        what to tell the one there. @p pending is kept where its items
    ///        are the ones wanted. Null when it is no player, or does not read.
    std::unique_ptr<D2rRestyle> PrepareD2rRestyle(u32 handle, const io::D2rOutfit& outfit,
                                                  std::unique_ptr<D2rRestyle> pending = nullptr);
    /// @brief Whether every texture @p next waits for arrived, or cannot be read.
    bool D2rRestyleReady(const D2rRestyle& next) const;
    /// @brief @p next on actor @p handle, whose clip and clock go on. Every
    ///        pointer to the old actor is stale after it. Null when the actor
    ///        is gone or the spawn fails.
    Actor* ApplyD2rRestyle(u32 handle, D2rRestyle& next);
#endif
#if WDX_ENABLE_OVERWATCH
    // Overwatch's looks, materials and catalog, shared by every actor. A host
    // reads the catalog on a task once the storage is up (OwCatalog::Read) and
    // hands it over here.
    io::OwAssetCache& OwCache();

    /// @brief The Overwatch adapter @p actorHandle draws through, or null.
    std::shared_ptr<io::OwModelAdapter> OwAdapterOf(u32 actorHandle);

    /// @brief Refit @p actorHandle to what its adapter's parts now show.
    void RestyleOwModel(u32 actorHandle);
#endif
#if WDX_ENABLE_D4
    // Diablo IV's install as the active scene reads it: its CoreTOC, reader
    // and parsed files, shared by every actor. A host opens it on a task once
    // the storage is up (D4AssetCache::OpenGame) and hands it over here.
    io::D4AssetCache& D4Cache();

    /// @brief Its weathers.
    io::D4Weathers& D4Weathers();
    /// @brief The weather and time of day the settings pick, which lights
    ///        every Diablo IV scene. Good until the next call.
    const profiles::diablo4::D4WeatherLight& D4WeatherLightNow();

    /// @brief The Diablo IV adapter @p actorHandle draws through, or null.
    std::shared_ptr<io::D4ModelAdapter> D4AdapterOf(u32 actorHandle);

    /// @brief Drop @p actorHandle's Diablo IV death ragdoll, or stand it back
    ///        up on its live rig; this actor alone. Does nothing without one
    ///        or with physics compiled out.
    void SetD4Ragdoll(u32 actorHandle, bool on);
    bool D4Ragdoll(u32 actorHandle) const;

    /// @brief Dye @p actorHandle with the install's Dye named @p dyeName
    ///        ("Purple"); empty takes the dye off. False when the actor is
    ///        not a Diablo IV model or no dye has the name.
    bool SetD4Dye(u32 actorHandle, const std::string& dyeName);

    /// @brief Actor @p handle dressed in @p outfit, read but not shown: the
    ///        model built and its textures asked for, the one on screen
    ///        untouched; its colours alone when nothing else differs. A model
    ///        in @p pending that differs from @p outfit in those alone is
    ///        kept. @p actorSno: another Actor in its place, -1 for the one it
    ///        is. Null when it is no dressed Diablo IV actor or the outfit
    ///        does not read.
    std::unique_ptr<D4Restyle> PrepareD4Restyle(u32 handle, const io::D4PlayerDesc& outfit,
                                                std::unique_ptr<D4Restyle> pending = nullptr, i32 actorSno = -1);
    /// @brief Whether every texture @p next waits for arrived, or cannot be read.
    bool D4RestyleReady(const D4Restyle& next) const;
    /// @brief @p next in place of actor @p handle, under its handle: where it
    ///        stood, its clip and clock, its speed and ragdoll carried over.
    ///        Every pointer to the old actor is stale after it. Null when the
    ///        actor is gone or the spawn fails.
    Actor* ApplyD4Restyle(u32 handle, D4Restyle& next);

    /// @brief One particle of a Diablo IV system whose particles are models:
    ///        the actor or appearance @p snoId names, a child of @p owner at
    ///        @p initialTm. Each SNO is read and built once and shared.
    Actor* SpawnD4ParticleActor(Actor& owner, i32 snoId, const Matrix44f& initialTm, u32 forceHandle,
                                const Vector4f& values, const Vector4f& fade);
    /// @brief Place @p handle's model where its emitter put it: @p rendered
    ///        is the rendered transform, before the actor's own scale; and
    ///        give it the particle's @p values and @p fade
    ///        (ChildModelEvent::d4Values, d4Fade).
    void PlaceD4ParticleActor(u32 handle, const Matrix44f& rendered, const Vector4f& values, const Vector4f& fade);
    /// @brief An effect's actor (an AddObject of an `.acr`) in look
    ///        @p lookHash and shader-map state @p state (none: its own
    ///        default), a child of @p parent riding its node @p node at
    ///        @p offset, or put there once when @p detached. Null past
    ///        @ref kMaxD4AttachDepth or when it does not read.
    Actor* SpawnD4EffectActor(Actor& parent, i32 snoId, u32 lookHash, std::optional<u32> state, i32 node,
                              const Matrix44f& offset, bool detached);
    /// @brief The weapons of the dressed players loaded since the last call,
    ///        each on its hardpoint. The ticker calls it once a frame, once
    ///        the player stands in the scene.
    void SpawnPendingD4Attachments();
#endif

private:
    // The per-format half of a spawn: the surface table, the surface list and
    // the shading model, chosen by what @p source actually is.
    //
    // Shared by the file path and the WEM path, because a `.m2` that came out
    // of a `.wem` and one that came out of a `.m2` are the same actor — the
    // whole point of converting to the native model rather than teaching the
    // render path a second vocabulary (WEM_INTEGRATION_DESIGN.md §1).
    //
    // A Warcraft III source is left alone: its table is created on first use by
    // Wc3TableFor and its shading model is the scene's default, so stamping
    // Unlit on it here would take a WC3 model off the WC3 path.
    void FinishNativeActor(Actor& actor, const std::shared_ptr<IModelSource>& source);
    /// @brief @p source, built as @p data, in actor @p handle's place and under
    ///        its handle: where it stood, its clip and clock and speed carried
    ///        over. Null when the actor is gone or the spawn fails.
    Actor* ReplaceActor(u32 handle, const std::shared_ptr<IModelSource>& source, const ModelData& data);
    /// @brief Whether each of @p textures arrived, or cannot be read.
    bool PreloadLanded(const assets::AssetPreload& textures) const;

#if WDX_ENABLE_M2
    /// One of the models @p sheets's character wears, read and dressed.
    WowWornRead ReadWowWorn(const io::wow::WornModel& worn, const std::vector<io::M2ComposedTexture>& sheets);
    /// Make character @p handle's worn models @p wanted: on its attachments, or
    /// posed from its skeleton, where a Dracthyr's horns are (the character
    /// file declares no geoset for them; profiles::wow::BindCollectionsPiece).
    /// @p read holds those read already, by index. One it has on already stays.
    void WearWowModels(u32 handle, io::M2ModelAdapter& character, const std::vector<io::wow::WornModel>& wanted,
                       const std::vector<WowWornRead>* read = nullptr);
#endif

public:
private:
    /// What a respawn hands its registration (RespawnWemDocument): the handle
    /// it spawns under, the emitters it detached, and the PopcornFX seed.
    struct KeptEffects;
    struct Respawn {
        u32 handle = 0;
        KeptEffects* kept = nullptr;
        std::optional<u32> cornSeed;
    };
    Respawn respawn_;

    u32 AddModel(const std::vector<MeshData>& meshes, const std::vector<TextureData>& textures,
                 const std::vector<MaterialData>& materials, const SkeletonData& skeleton,
                 const std::vector<SkinWeightData>& skinWeights,
                 const std::vector<ParticleEmitterConfig>& particleConfigs,
                 const std::vector<effects::RibbonEmitterConfig>& ribbonConfigs,
                 const std::vector<CollisionShapeData>& collisions, u32 forceHandle = 0,
                 SharedSpawn* shared = nullptr);
    u32 AddModelByPath(const std::string& mdxPath, const Matrix44f& initialTm);
    // SpawnUnitFromSource's body, on a Build() already made (shared or not).
    Actor* SpawnUnitFromData(const std::shared_ptr<IModelSource>& source, const ModelData& data,
                             const Matrix44f& initialTm, u32 forceHandle, SharedSpawn* shared);
    // The linking half of SpawnChild, applied to a source-spawned @p child.
    void LinkSourceChild(Actor& parent, Actor& child, ActorRole role);

    // Stage a freshly-allocated Actor against a parsed template — populates
    // staged textures/materials, particle/ribbon/PE1 emitters, and event
    // bindings. The GPU upload is committed in the next CommitPendingUploads()
    // pass. Callers go through SpawnUnit / SpawnUnitFromSource / SpawnChild.
    void StageActor(Actor* mi, std::shared_ptr<ModelTemplate> tmpl);

    // Copy TextureData into an actor's staging map and register any replaceable
    // slot. Shared by the spawn path and the in-place restyle above, which
    // differ only in whether the actor already exists.
    void StageTextures(Actor& mi, const std::vector<TextureData>& textures);

public:
    // Upload a template's shared GPU resources (per-geoset vertex/index/
    // tangent/bone buffers, shared textures). Called automatically on
    // first-spawn from UploadStagedGeosets; the renderer can also call
    // it eagerly via this entry point right after Templates().Tick()
    // picks up a newly-loaded template — that way the first PE1 child
    // referencing the template doesn't pay the upload cost mid-frame.
    // Idempotent (no-op when tmpl.gpuUploaded is already true). Public
    // because FrameTicker calls it from the per-frame template-handoff
    // drain; the private uploadTemplateGpu does the actual work.
    void UploadTemplateGpu(ModelTemplate& tmpl) {
        uploadTemplateGpu(tmpl);
    }

private:
    void SetAttachmentConfigs(u32 handle, const std::vector<AttachmentConfig>& configs);
    void SetPE1Configs(u32 handle, const std::vector<PE1EmitterConfig>& configs);
    /// `.m2` emitters for the direct-source path. The template path registers
    /// its own; without this one a model loaded straight from an IModelSource
    /// (which is what the headless trace harness does) silently has none.
    void SetM2ParticleConfigs(u32 handle, const std::vector<M2ParticleEmitterConfig>& configs);
    /// Push a re-resolved skin's particle colours into the emitters ALREADY
    /// running on @p handle.
    ///
    /// A restyle happens in place — the actor keeps its particles, the way the
    /// client's own `ReplaceParticleColor` writes into a live emitter — so the
    /// new colours have to reach the emitter rather than the next spawn.
    /// Without this a skin change moved every texture and left the fire the
    /// colour of the skin the model was opened with.
    void RestyleWowParticleColors(u32 handle, io::M2ModelAdapter& m2);
    /// Register one `.m2` emitter, choosing the emitter class and the id space
    /// from the desc's output. Shared by the template and direct-source paths so
    /// "which kind of emitter is this" is decided once.
    void AddM2Emitter(u32 handle, i32 index, std::shared_ptr<const particle::EmitterDesc> desc,
                      const core::ParticleBehavior& behavior);
    /// The `.m2` behind @p key (a particle's geometry model, a WMO doodad),
    /// parsed once and shared. Null (and remembered as null) when nothing
    /// resolves it.
    std::shared_ptr<io::M2ModelAdapter> ResolveParticleModel(const std::string& key);
    /// Spawn @p wmo's doodads as `.m2` children of @p actor for the sets its
    /// table holds, replacing any already there.
    void SpawnWmoDoodads(Actor& actor, io::WmoModelAdapter& wmo);
    /// Parse the geometry model and hold its texture slots on the owning actor,
    /// so the first particle birth is not the first time an asset is asked for.
    void PreloadModelParticleGeometry(u32 handle, const std::string& key);
    /// Resolve an emitter's RPID model and hand its emitters to @p parent as
    /// trails, staging their textures on the owning actor at reserved ids.
    /// See M2_TRAIL_EMITTER_DESIGN.md.
    void AttachTrailEmitters(u32 handle, i32 index, particle::Emitter2& parent,
                             const std::string& key, const core::ParticleBehavior& behavior);

    void uploadTemplateGpu(ModelTemplate& tmpl);
    void UploadStagedTextures(Actor& mi);
    void UploadStagedGeosets(Actor& mi);
    void CreateNodePalette(Actor& mi);

    // Acquire AssetManager slots for every unique PE1 + attachment
    // child MDX the actor's template references, and keep the
    // claims on Actor::assetClaims. They outlive frame-to-frame
    // churn and go with the actor. The slot's first Acquire
    // also surfaces the path on the AssetManager needs queue so the
    // host pump can start fetching ahead of the first Birth /
    // attachment-load that actually needs the template.
    void PreloadChildTemplates(Actor& a, const ModelTemplate& tmpl);
    void PreloadChildTemplates(Actor& a, const std::vector<PE1EmitterConfig>& pe1Cfgs,
                               const std::vector<AttachmentConfig>& attachCfgs);

    RenderService& rs_;
#if WDX_ENABLE_D3
    std::unique_ptr<io::D3SnoCache> d3Cache_;
    std::unique_ptr<io::D3ItemRegistry> d3Items_;
    /// One equipment child the outfit put on an actor, by its wearer.
    struct D3EquipChild {
        i32 visualSlot = 0;
        i32 itemGbid = -1;
        i32 actorSno = -1;
        std::string hardpoint;
        f32 scale = 1.0f;
        u32 child = 0;
    };
    std::unordered_map<u32, std::vector<D3EquipChild>> d3Equipment_;
    /// The systems the `.prt` events spawned, by the handle their parent
    /// minted, and the descs they were built from, per (actor, `.prt`).
    struct D3SubSystem {
        u32 owner = 0;
        i32 emitterId = 0;
        u8 output = 0; ///< particle::ParticleOutput
        i32 sno = -1;
    };
    std::unordered_map<u32, D3SubSystem> d3SubSystems_;
    std::unordered_map<u64, std::shared_ptr<const void>> d3SubDescs_;
    // (appearanceSno << 8) | lookIndex -> the adapter built for it. A look
    // index above 255 does not exist in shipped content; the census tops out
    // at eight. Weak: an entry decides whether two actors *share* a drawable,
    // and pinning one after its last actor died would keep a 4.5 MB parse alive
    // outside the cache that budgets those.
    std::unordered_map<u64, std::weak_ptr<io::D3ModelAdapter>> d3Drawables_;
    std::unique_ptr<profiles::diablo3::D3CharacterAppearance> d3Characters_;
    std::vector<std::string> d3Weathers_;
    std::optional<io::InstallRef> d3WeathersOf_;
#endif
#if WDX_ENABLE_D2R
    // Diablo II Resurrected's parsed files, shared by every part and unit that
    // names them. Lazy, as D3's cache is.
    std::unique_ptr<io::D2rAssetCache> d2rCache_;
    std::unique_ptr<profiles::diablo2r::D2rUnitAppearance> d2rUnits_;
#endif
#if WDX_ENABLE_OVERWATCH
    std::unique_ptr<io::OwAssetCache> owCache_;
#endif
#if WDX_ENABLE_D4
    std::unique_ptr<io::D4AssetCache> d4Cache_;
    std::unique_ptr<io::D4Weathers> d4Weathers_;
    // A mesh particle's or an effect actor's model and its build, by SNO,
    // look and shader-map state; a null adapter is a remembered failure.
    struct D4ParticleModel {
        std::shared_ptr<io::D4ModelAdapter> adapter;
        std::shared_ptr<const ModelData> data;
    };
    std::map<std::tuple<i32, u32, std::optional<u32>>, D4ParticleModel> d4ParticleModels_;
    /// The Game they were read with, held so that no other takes its address.
    std::shared_ptr<const sno::d4::Game> d4ParticleGame_;
    std::vector<u32> d4PendingAttachments_;
    // The open install's entry for @p snoId in look @p lookHash (0 its
    // default) and @p state, read on first ask; null without an install.
    const D4ParticleModel* ResolveD4ParticleModel(i32 snoId, u32 lookHash = 0,
                                                  std::optional<u32> state = std::nullopt);
    // Holds @p snoId's textures on @p owner, so a first birth asks for none.
    void PreloadD4ParticleModel(Actor& owner, i32 snoId, u32 lookHash = 0,
                                std::optional<u32> state = std::nullopt);
    // The same for every actor @p adapter's effects add, theirs below them,
    // @p depth levels down.
    void PreloadD4EffectActors(Actor& owner, const io::D4ModelAdapter& adapter, i32 depth);
#endif
#if WDX_ENABLE_M2
    std::unique_ptr<profiles::wow::WowReplaceableTextures> wowReplaceables_;
    std::unique_ptr<profiles::wow::WowCharacterAppearance> wowCharacters_;
    std::unique_ptr<io::wow::BoneWindTable> wowBoneWind_;
    std::unique_ptr<io::wow::WindSettingsTable> wowWindSettings_;
    std::unique_ptr<io::wow::LightTables> wowLightTables_;
    std::unique_ptr<io::wow::PlaceNames> wowPlaceNames_;
    std::unique_ptr<io::wow::AnimationDataTable> wowAnimationData_;
    // Geometry models for M2 model particles, by `EmitterDesc::ChildModelPath()`.
    // A null entry is a remembered failure: an emitter births every frame, and
    // re-reading a model that is not there would re-read it every frame.
    std::unordered_map<std::string, std::shared_ptr<io::M2ModelAdapter>> particleModels_;
    /// What each character has on, by its actor.
    std::unordered_map<u32, std::vector<WowWornModel>> wowWorn_;
#endif
#if WDX_ENABLE_M3
    std::unique_ptr<profiles::sc2_heroes::Sc2ModelCatalog> sc2Catalog_;
    std::unique_ptr<profiles::sc2_heroes::Sc2LightRigs> sc2LightRigs_;
    // The `.m3` models StarCraft II model particles become, by path. Null is a
    // remembered failure, for `particleModels_`' reason.
    std::unordered_map<std::string, std::shared_ptr<io::M3ModelAdapter>> sc2ParticleModels_;
    /// Parse @p key once — with the catalog's external animations, as a
    /// top-level `.m3` gets them — and share it with every particle naming it.
    std::shared_ptr<io::M3ModelAdapter> ResolveSc2ParticleModel(const std::string& key);
    /// Parse the `.m3` a ModelParticles emitter names and hold its texture
    /// slots on @p owner — `PreloadModelParticleGeometry`'s job for StarCraft
    /// II — so the first shell is not the first time its textures are asked for.
    void PreloadSc2ModelParticle(Actor& owner, const std::string& key);
#endif
};

} // namespace whiteout::flakes::renderer::model
